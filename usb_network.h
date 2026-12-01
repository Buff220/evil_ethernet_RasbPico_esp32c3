// USB Ethernet (CDC-NCM / ECM / RNDIS) <-> UART SLIP bridge for the ESP32-C3
// MIT licensed; based on the usbnet project by Matthew Bennett and TinyUSB's net_lwip_webserver example.

#ifndef USB_NETWORK_H
#define USB_NETWORK_H

#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

bool usb_network_init(void);
bool usb_network_is_up(void);
void usb_network_update(void); // call as fast as possible from the main loop

#ifdef __cplusplus
}
#endif

#endif // USB_NETWORK_H
