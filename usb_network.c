// USB Ethernet <-> ESP32-C3 layer-2 bridge using TinyUSB.
//
//   PC  --USB (NCM+HID)--  Pico  --UART/SLIP--  ESP32-C3  --WiFi--  router/internet
//
// The Pico has no IP stack at all: it just moves raw Ethernet frames in both directions.
// The PC's DHCP/ARP/TCP traffic goes straight through the ESP to your WiFi router.
//
// Handshake: the ESP needs to know the PC's MAC so it can join WiFi "as the PC".
// The Pico announces it with a special 20 byte frame (ethertype 0x88B5):
//   FF:FF:FF:FF:FF:FF | 00:00:00:00:00:00 | 88 B5 | <6 byte host MAC>
// and repeats it every second so the ESP can be (re)booted at any time.
//
// HID trigger: ESP sends ethertype 0x88B8 with 1-byte payload (cmd=1 = run keyboard sequence).

#include <pico/stdlib.h>
#include <pico/unique_id.h>
#include <string.h>
#include <tusb.h>

#include "uart_bridge.h"
#include "usb_network.h"
#include "hid_keyboard.h"

uint8_t tud_network_mac_address[6];

#define HANDSHAKE_PERIOD_MS 1000

static uint32_t pc_frames   = 0;
static uint32_t usb_tx_ok   = 0;
static uint32_t usb_tx_drop = 0;

static bool rx_blocked = false;
static uint32_t last_handshake_ms = 0;
static bool was_ready = false;

#define USB_CONNECT_TIMEOUT_MS 30000
static bool usb_connected = false;
static bool esp_ready     = false;

static void send_handshake(void) {
  uint8_t f[20];
  memset(f, 0xFF, 6);
  memset(f + 6, 0x00, 6);
  f[12] = 0x88;
  f[13] = 0xB5;
  memcpy(f + 14, tud_network_mac_address, 6);
  uart_bridge_send_frame(f, sizeof(f));
}

static void send_stats(void) {
  uint8_t f[14 + 28];
  memset(f, 0xFF, 6);
  memset(f + 6, 0x00, 6);
  f[12] = 0x88;
  f[13] = 0xB6;
  uint32_t v[7] = {
    uart_bridge_rx_bytes,    uart_bridge_frames_ok,  uart_bridge_frames_bad,
    uart_bridge_rx_overflows, usb_tx_ok,              usb_tx_drop,
    pc_frames
  };
  memcpy(f + 14, v, sizeof(v));
  uart_bridge_send_frame(f, sizeof(f));
}

// ---------------------------------------------------------------------------
// TinyUSB network callbacks
// ---------------------------------------------------------------------------

void tud_network_init_cb(void) {
  rx_blocked = false;
}

bool tud_network_recv_cb(const uint8_t *src, uint16_t size) {
  pc_frames++;
  if (size >= 14) {
    if (!uart_bridge_send_frame(src, size)) {
      rx_blocked = true;
      return false;
    }
  }
  tud_network_recv_renew();
  return true;
}

uint16_t tud_network_xmit_cb(uint8_t *dst, void *ref, uint16_t arg) {
  memcpy(dst, ref, arg);
  return arg;
}

// ---------------------------------------------------------------------------
// Public API
// ---------------------------------------------------------------------------

bool usb_network_init(void) {
  pico_unique_board_id_t board_id;
  pico_get_unique_board_id(&board_id);
  memcpy(tud_network_mac_address, &board_id.id[2], 6);
  tud_network_mac_address[0] &= (uint8_t)~0x01;
  tud_network_mac_address[0] |= 0x02;

  uart_bridge_init();

  if (!tud_init(PICO_TUD_RHPORT)) {
    return false;
  }
  tud_disconnect();
  send_handshake();
  return true;
}

bool usb_network_is_up(void) {
  return tud_ready();
}

void usb_network_update(void) {
  tud_task();
  uart_bridge_poll();
  hid_keyboard_update();

  // Retry a PC->ESP frame that was refused (UART queue was full)
  if (rx_blocked) {
    rx_blocked = false;
    tud_network_recv_renew();
  }

  // Process frames from ESP -> PC
  uint16_t len;
  const uint8_t *frame;
  while ((frame = uart_bridge_peek_frame(&len)) != NULL) {

    // 0x88B7: ESP says WiFi is connected
    if (len >= 14 && frame[12] == 0x88 && frame[13] == 0xB7) {
      esp_ready = true;
      uart_bridge_pop_frame();
      continue;
    }

    // 0x88B8: HID keyboard trigger from ESP
    if (len >= 15 && frame[12] == 0x88 && frame[13] == 0xB8) {
      uint8_t cmd = frame[14];
      if (cmd == 1) {
        hid_keyboard_trigger();
      }
      uart_bridge_pop_frame();
      continue;
    }

    // Normal Ethernet frame -> USB host
    if (!tud_ready()) {
      uart_bridge_pop_frame();
      usb_tx_drop++;
      continue;
    }
    if (len > CFG_TUD_NET_MTU || !tud_network_can_xmit(len)) {
      if (len > CFG_TUD_NET_MTU) {
        uart_bridge_pop_frame();
        continue;
      }
      break; // USB busy, retry next iteration
    }
    tud_network_xmit((void *)frame, len);
    usb_tx_ok++;
    uart_bridge_pop_frame();
  }

  uint32_t now = to_ms_since_boot(get_absolute_time());

  if (!usb_connected && (esp_ready || now > USB_CONNECT_TIMEOUT_MS)) {
    usb_connected = true;
    tud_connect();
  }

  bool ready = tud_ready();
  if ((now - last_handshake_ms) >= HANDSHAKE_PERIOD_MS || (ready && !was_ready)) {
    last_handshake_ms = now;
    send_handshake();
    send_stats();
  }
  was_ready = ready;
}
