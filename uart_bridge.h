// SLIP-over-UART link to the ESP32-C3 (interrupt driven, ring buffered)
#ifndef UART_BRIDGE_H
#define UART_BRIDGE_H

#include <stdbool.h>
#include <stdint.h>

// Wiring (Pico UART1):  Pico GP8 (TX, pin 11) -> ESP GPIO4 (RX)
//                       Pico GP9 (RX, pin 12) <- ESP GPIO5 (TX)
//                       GND <-> GND
#define BRIDGE_UART uart1
// valid UART1 pairs: TX 4/8/20/24 with RX 5/9/21/25 (UART0: TX 0/12/16 with RX 1/13/17, then use uart0)
#define BRIDGE_TX_PIN 8
#define BRIDGE_RX_PIN 9
#define BRIDGE_BAUD 1500000 // must match BAUD in the ESP32 sketch

#define BRIDGE_MAX_FRAME 1536 // largest Ethernet frame we will buffer

void uart_bridge_init(void);

// SLIP-encode and queue one Ethernet frame for the ESP. Returns false if the TX buffer is full.
bool uart_bridge_send_frame(const uint8_t *frame, uint16_t len);

// Decode bytes received from the ESP into complete frames. Call often from the main loop.
void uart_bridge_poll(void);

// Oldest complete frame received from the ESP (NULL if none). Valid until uart_bridge_pop_frame().
const uint8_t *uart_bridge_peek_frame(uint16_t *len);
void uart_bridge_pop_frame(void);

// Statistics (for debugging)
extern volatile uint32_t uart_bridge_rx_overflows;
extern volatile uint32_t uart_bridge_tx_drops;
extern volatile uint32_t uart_bridge_rx_bytes;   // raw bytes received from the ESP
extern volatile uint32_t uart_bridge_frames_ok;  // complete frames decoded from the ESP
extern volatile uint32_t uart_bridge_frames_bad; // runt/oversized frames discarded

#endif
