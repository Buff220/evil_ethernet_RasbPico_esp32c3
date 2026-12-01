// HID keyboard state machine for the Pico WiFi bridge.
//
// Sequence triggered by ethertype 0x88B8 from the ESP32:
//   1. Press Win+R (hold both, release both)
//   2. Wait 600ms for the Run dialog to open
//   3. Type "regedit"
//   4. Press Enter
//   5. Wait 10s total from trigger, then stop (all keys released)
//
// The HID interface is always enumerated (composite with NCM).
// When idle it sends no reports; it only becomes active on trigger.

#include "hid_keyboard.h"

#include <pico/stdlib.h>
#include <tusb.h>
#include <string.h>

// HID keycodes (HID Usage Table, page 0x07)
#define HID_KEY_NONE    0x00
#define HID_KEY_A       0x04
#define HID_KEY_D       0x07
#define HID_KEY_E       0x08
#define HID_KEY_G       0x0A
#define HID_KEY_I       0x0C
#define HID_KEY_R       0x15
#define HID_KEY_T       0x17
#define HID_KEY_ENTER   0x28
#define HID_MOD_LGUI    0x08  // Left Win / Super

// A "key action": modifier mask + up to 1 key, duration in ms
typedef struct {
  uint8_t modifier;
  uint8_t keycode;   // 0 = release (all keys up)
  uint32_t hold_ms;  // how long to hold before next step
} KeyAction;

// Win+R -> pause -> r-e-g-e-d-i-t -> Enter
// Each character: press then release (hold_ms = press duration, 0-keycode release follows)
static const KeyAction sequence[] = {
  // Win+R down
  { HID_MOD_LGUI, HID_KEY_R,     80  },
  // Win+R up
  { 0,            HID_KEY_NONE,  600 }, // wait for Run dialog
  // 'r'
  { 0,            HID_KEY_R,     60  },
  { 0,            HID_KEY_NONE,  40  },
  // 'e'
  { 0,            HID_KEY_E,     60  },
  { 0,            HID_KEY_NONE,  40  },
  // 'g'
  { 0,            HID_KEY_G,     60  },
  { 0,            HID_KEY_NONE,  40  },
  // 'e'
  { 0,            HID_KEY_E,     60  },
  { 0,            HID_KEY_NONE,  40  },
  // 'd'
  { 0,            HID_KEY_D,     60  },
  { 0,            HID_KEY_NONE,  40  },
  // 'i'
  { 0,            HID_KEY_I,     60  },
  { 0,            HID_KEY_NONE,  40  },
  // 't'
  { 0,            HID_KEY_T,     60  },
  { 0,            HID_KEY_NONE,  40  },
  // Enter
  { 0,            HID_KEY_ENTER, 80  },
  { 0,            HID_KEY_NONE,  100 },
};

#define SEQ_LEN (sizeof(sequence) / sizeof(sequence[0]))
#define HID_INSTANCE 0

typedef enum {
  HID_IDLE,
  HID_WAIT_READY,   // waiting for USB HID to be ready to send
  HID_SENDING,      // step submitted, waiting for report_complete callback
  HID_HOLD,         // holding the key for hold_ms, then advance
} HidState;

static volatile bool triggered = false; // set from main loop, cleared internally

static HidState state = HID_IDLE;
static uint32_t step = 0;
static uint32_t step_start_ms = 0;
static bool report_sent = false; // set by tud_hid_report_complete_cb

void hid_keyboard_trigger(void) {
  if (state == HID_IDLE) {
    triggered = true;
  }
}

bool hid_keyboard_active(void) {
  return state != HID_IDLE;
}

// Called by TinyUSB when a HID report has been delivered to the host.
void hid_keyboard_report_complete(uint8_t instance, uint8_t const *report, uint16_t len) {
  (void)instance; (void)report; (void)len;
  report_sent = true;
}

static void send_step(uint32_t s) {
  if (s >= SEQ_LEN) return;
  uint8_t keycodes[6] = {0};
  if (sequence[s].keycode) keycodes[0] = sequence[s].keycode;
  tud_hid_keyboard_report(0, sequence[s].modifier, keycodes);
}

void hid_keyboard_update(void) {
  uint32_t now = to_ms_since_boot(get_absolute_time());

  switch (state) {
    case HID_IDLE:
      if (triggered) {
        triggered = false;
        step = 0;
        report_sent = false;
        state = HID_WAIT_READY;
      }
      break;

    case HID_WAIT_READY:
      if (!tud_hid_ready()) break; // USB not ready yet, spin
      send_step(step);
      state = HID_SENDING;
      break;

    case HID_SENDING:
      if (!report_sent) break; // wait for USB to ACK
      report_sent = false;
      step_start_ms = now;
      state = HID_HOLD;
      break;

    case HID_HOLD:
      if (now - step_start_ms < sequence[step].hold_ms) break;
      step++;
      if (step >= SEQ_LEN) {
        // ensure all keys are released at the end
        uint8_t keycodes[6] = {0};
        if (tud_hid_ready()) tud_hid_keyboard_report(0, 0, keycodes);
        state = HID_IDLE;
        break;
      }
      if (!tud_hid_ready()) {
        state = HID_WAIT_READY;
      } else {
        send_step(step);
        state = HID_SENDING;
      }
      break;
  }
}

// TinyUSB callback: host sent us a SET_REPORT (e.g. LED state like Caps Lock).
// We don't care, but the callback must exist.
void tud_hid_set_report_cb(uint8_t instance, uint8_t report_id,
                            hid_report_type_t report_type,
                            uint8_t const *buffer, uint16_t bufsize) {
  (void)instance; (void)report_id; (void)report_type;
  (void)buffer; (void)bufsize;
}

// TinyUSB callback: host asks for a GET_REPORT (e.g. current key state).
uint16_t tud_hid_get_report_cb(uint8_t instance, uint8_t report_id,
                                hid_report_type_t report_type,
                                uint8_t *buffer, uint16_t reqlen) {
  (void)instance; (void)report_id; (void)report_type;
  memset(buffer, 0, reqlen < 8 ? reqlen : 8);
  return reqlen < 8 ? reqlen : 8;
}

// TinyUSB callback: report successfully delivered.
void tud_hid_report_complete_cb(uint8_t instance, uint8_t const *report, uint16_t len) {
  hid_keyboard_report_complete(instance, report, len);
}
