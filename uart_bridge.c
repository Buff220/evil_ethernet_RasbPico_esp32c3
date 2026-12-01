// SLIP-over-UART link to the ESP32-C3.
// Framing is identical to the ESP sketch: END=0xC0, ESC=0xDB, ESC_END=0xDC, ESC_ESC=0xDD.
// Every SLIP frame carries one raw Ethernet frame (no IP/SLIP header tricks).

#include "uart_bridge.h"

#include <hardware/irq.h>
#include <hardware/sync.h>
#include <hardware/uart.h>
#include <pico/stdlib.h>
#include <string.h>

#define SLIP_END 0xC0
#define SLIP_ESC 0xDB
#define SLIP_ESC_END 0xDC
#define SLIP_ESC_ESC 0xDD

// ring buffer sizes must be powers of two
#define RX_RING_SIZE 8192
#define TX_RING_SIZE 16384
#define RX_MASK (RX_RING_SIZE - 1)
#define TX_MASK (TX_RING_SIZE - 1)

#define FRAME_QUEUE_DEPTH 12

static uint8_t rx_ring[RX_RING_SIZE];
static volatile uint32_t rx_head, rx_tail; // head: written by IRQ, tail: read by main

static uint8_t tx_ring[TX_RING_SIZE];
static volatile uint32_t tx_head, tx_tail; // head: written by main, tail: read by IRQ

volatile uint32_t uart_bridge_rx_overflows;
volatile uint32_t uart_bridge_tx_drops;
volatile uint32_t uart_bridge_rx_bytes;
volatile uint32_t uart_bridge_frames_ok;
volatile uint32_t uart_bridge_frames_bad;

// decoded frames waiting to be sent to the USB host (main context only)
static uint8_t frame_q[FRAME_QUEUE_DEPTH][BRIDGE_MAX_FRAME];
static uint16_t frame_len[FRAME_QUEUE_DEPTH];
static uint32_t fq_tail, fq_count;

// decoder state
static uint32_t dec_n;
static bool dec_esc, dec_bad;

// move bytes from the TX ring into the UART FIFO (call with interrupts masked or from the IRQ)
static inline void tx_fill(uart_hw_t *hw) {
  while (!(hw->fr & UART_UARTFR_TXFF_BITS) && tx_tail != tx_head) {
    hw->dr = tx_ring[tx_tail];
    tx_tail = (tx_tail + 1) & TX_MASK;
  }
}

static void uart_irq_handler(void) {
  uart_hw_t *hw = uart_get_hw(BRIDGE_UART);

  // drain RX FIFO into ring
  while (!(hw->fr & UART_UARTFR_RXFE_BITS)) {
    uint8_t c = (uint8_t)hw->dr;
    uart_bridge_rx_bytes++;
    uint32_t next = (rx_head + 1) & RX_MASK;
    if (next != rx_tail) {
      rx_ring[rx_head] = c;
      rx_head = next;
    } else {
      uart_bridge_rx_overflows++;
    }
  }

  // refill TX FIFO from ring
  if (hw->imsc & UART_UARTIMSC_TXIM_BITS) {
    tx_fill(hw);
    if (tx_tail == tx_head) {
      hw_clear_bits(&hw->imsc, UART_UARTIMSC_TXIM_BITS);
      // re-check: main may have queued data after our emptiness test
      __dmb();
      if (tx_tail != tx_head) {
        hw_set_bits(&hw->imsc, UART_UARTIMSC_TXIM_BITS);
      }
    }
  }
}

void uart_bridge_init(void) {
  uart_init(BRIDGE_UART, BRIDGE_BAUD);
  gpio_set_function(BRIDGE_TX_PIN, GPIO_FUNC_UART);
  gpio_set_function(BRIDGE_RX_PIN, GPIO_FUNC_UART);
  gpio_pull_up(BRIDGE_RX_PIN);
  uart_set_hw_flow(BRIDGE_UART, false, false);
  uart_set_format(BRIDGE_UART, 8, 1, UART_PARITY_NONE);
  uart_set_fifo_enabled(BRIDGE_UART, true);

  uart_hw_t *hw = uart_get_hw(BRIDGE_UART);
  // RX interrupt as soon as 1/4 of the FIFO (8 bytes) is filled (+ receive timeout interrupt)
  hw->ifls = (0u << UART_UARTIFLS_TXIFLSEL_LSB) | (1u << UART_UARTIFLS_RXIFLSEL_LSB);
  hw->imsc = UART_UARTIMSC_RXIM_BITS | UART_UARTIMSC_RTIM_BITS; // TX irq is enabled on demand

  int irq = (BRIDGE_UART == uart0) ? UART0_IRQ : UART1_IRQ;
  irq_set_exclusive_handler(irq, uart_irq_handler);
  irq_set_enabled(irq, true);
}

bool uart_bridge_send_frame(const uint8_t *frame, uint16_t len) {
  // worst case: every byte escaped + two END markers
  uint32_t need = 2u * len + 2u;
  uint32_t used = (tx_head - tx_tail) & TX_MASK;
  if (need > (TX_RING_SIZE - 1) - used) {
    uart_bridge_tx_drops++;
    return false;
  }

  uint32_t h = tx_head;
  tx_ring[h] = SLIP_END;
  h = (h + 1) & TX_MASK;
  for (uint16_t i = 0; i < len; i++) {
    uint8_t c = frame[i];
    if (c == SLIP_END) {
      tx_ring[h] = SLIP_ESC;
      h = (h + 1) & TX_MASK;
      tx_ring[h] = SLIP_ESC_END;
    } else if (c == SLIP_ESC) {
      tx_ring[h] = SLIP_ESC;
      h = (h + 1) & TX_MASK;
      tx_ring[h] = SLIP_ESC_ESC;
    } else {
      tx_ring[h] = c;
    }
    h = (h + 1) & TX_MASK;
  }
  tx_ring[h] = SLIP_END;
  h = (h + 1) & TX_MASK;

  __dmb();
  tx_head = h; // publish the whole frame at once
  __dmb();
  // push the first bytes into the FIFO right now (do not rely on the TX interrupt firing by itself),
  // then let the TX interrupt feed the rest
  uart_hw_t *hw = uart_get_hw(BRIDGE_UART);
  uint32_t sv = save_and_disable_interrupts();
  tx_fill(hw);
  if (tx_tail != tx_head) {
    hw_set_bits(&hw->imsc, UART_UARTIMSC_TXIM_BITS);
  }
  restore_interrupts(sv);
  return true;
}

void uart_bridge_poll(void) {
  while (rx_tail != rx_head) {
    // no room for another decoded frame: leave the bytes in the ring until USB drained the queue
    if (fq_count >= FRAME_QUEUE_DEPTH) {
      return;
    }
    uint32_t slot = (fq_tail + fq_count) % FRAME_QUEUE_DEPTH;

    uint8_t c = rx_ring[rx_tail];
    rx_tail = (rx_tail + 1) & RX_MASK;

    if (c == SLIP_END) {
      // a valid Ethernet frame is at least 14 bytes (and not larger than the USB MTU + slack)
      if (!dec_bad && dec_n >= 14) {
        frame_len[slot] = (uint16_t)dec_n;
        fq_count++;
        uart_bridge_frames_ok++;
      } else if (dec_n > 0 || dec_bad) {
        uart_bridge_frames_bad++;
      }
      dec_n = 0;
      dec_esc = false;
      dec_bad = false;
      continue;
    }
    if (dec_esc) {
      c = (c == SLIP_ESC_END) ? SLIP_END : (c == SLIP_ESC_ESC) ? SLIP_ESC : c;
      dec_esc = false;
    } else if (c == SLIP_ESC) {
      dec_esc = true;
      continue;
    }
    if (dec_n < BRIDGE_MAX_FRAME) {
      frame_q[slot][dec_n++] = c;
    } else {
      dec_bad = true; // too long: drop the whole frame
    }
  }
}

const uint8_t *uart_bridge_peek_frame(uint16_t *len) {
  if (!fq_count) {
    return NULL;
  }
  *len = frame_len[fq_tail];
  return frame_q[fq_tail];
}

void uart_bridge_pop_frame(void) {
  if (fq_count) {
    fq_tail = (fq_tail + 1) % FRAME_QUEUE_DEPTH;
    fq_count--;
  }
}
