#ifndef HID_KEYBOARD_H
#define HID_KEYBOARD_H

#include <stdbool.h>
#include <stdint.h>

// Call once per main loop iteration.
// Drives the keyboard sequence state machine; uses tud_task() output.
void hid_keyboard_update(void);

// Trigger the keyboard sequence (Win+R -> "regedit" -> Enter).
// Safe to call from any context. If already running, ignored.
void hid_keyboard_trigger(void);

// Returns true while the keyboard sequence is in progress.
bool hid_keyboard_active(void);

// TinyUSB HID callback — must be called from tud_hid_report_complete_cb
void hid_keyboard_report_complete(uint8_t instance, uint8_t const *report, uint16_t len);

#endif // HID_KEYBOARD_H
