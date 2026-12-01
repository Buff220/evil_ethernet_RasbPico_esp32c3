// Raspberry Pi Pico: USB Ethernet adapter whose "cable" is a UART link to an ESP32-C3 (WiFi).
#include <pico/stdlib.h>

#include "usb_network.h"

int main(void) {
#ifdef PICO_DEFAULT_LED_PIN
  gpio_init(PICO_DEFAULT_LED_PIN);
  gpio_set_dir(PICO_DEFAULT_LED_PIN, GPIO_OUT);
#endif

  if (!usb_network_init()) {
    // could not start USB: blink fast forever
    for (;;) {
#ifdef PICO_DEFAULT_LED_PIN
      gpio_xor_mask(1u << PICO_DEFAULT_LED_PIN);
#endif
      sleep_ms(100);
    }
  }

  for (;;) {
    usb_network_update();
#ifdef PICO_DEFAULT_LED_PIN
    gpio_put(PICO_DEFAULT_LED_PIN, usb_network_is_up()); // LED on = PC has enabled the network interface
#endif
  }
}
