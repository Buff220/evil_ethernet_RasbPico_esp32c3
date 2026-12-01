/*
 * USB descriptors for the Pico WiFi bridge + HID keyboard composite device.
 *
 * Configuration: NCM (network) + HID (keyboard) composite.
 * The HID interface sits idle until the ESP32 sends a trigger frame (ethertype 0x88B8).
 */

#include <pico/unique_id.h>
#include <tusb.h>

// String Descriptor Index
enum {
  STRID_LANGID = 0,
  STRID_MANUFACTURER,
  STRID_PRODUCT,
  STRID_SERIAL,
  STRID_NET_INTERFACE,
  STRID_MAC,
  STRID_HID_INTERFACE,
};

// Interface numbers
enum {
  ITF_NUM_NET_CDC = 0,  // NCM control
  ITF_NUM_NET_DATA,     // NCM data
  ITF_NUM_HID,          // HID keyboard
  ITF_NUM_TOTAL
};

// Endpoint numbers
#define EPNUM_NET_NOTIF  0x81
#define EPNUM_NET_OUT    0x02
#define EPNUM_NET_IN     0x82
#define EPNUM_HID        0x83  // HID IN only (keyboard)

//--------------------------------------------------------------------+
// Device Descriptor
//--------------------------------------------------------------------+
tusb_desc_device_t const desc_device = {
  .bLength            = sizeof(tusb_desc_device_t),
  .bDescriptorType    = TUSB_DESC_DEVICE,
  .bcdUSB             = 0x0210,
  .bDeviceClass       = TUSB_CLASS_MISC,
  .bDeviceSubClass    = MISC_SUBCLASS_COMMON,
  .bDeviceProtocol    = MISC_PROTOCOL_IAD,
  .bMaxPacketSize0    = CFG_TUD_ENDPOINT0_SIZE,
  .idVendor           = 0xCafe,
  .idProduct          = 0x4025,  // fixed PID for NCM+HID composite
  .bcdDevice          = 0x0102,
  .iManufacturer      = STRID_MANUFACTURER,
  .iProduct           = STRID_PRODUCT,
  .iSerialNumber      = STRID_SERIAL,
  .bNumConfigurations = 1
};

uint8_t const *tud_descriptor_device_cb(void) {
  return (uint8_t const *)&desc_device;
}

//--------------------------------------------------------------------+
// HID Report Descriptor (boot-compatible keyboard)
//--------------------------------------------------------------------+
uint8_t const desc_hid_report[] = {
  TUD_HID_REPORT_DESC_KEYBOARD()
};

uint8_t const *tud_hid_descriptor_report_cb(uint8_t instance) {
  (void)instance;
  return desc_hid_report;
}

//--------------------------------------------------------------------+
// Configuration Descriptor
//--------------------------------------------------------------------+

// NCM uses 2 interfaces; HID uses 1.
// Total: TUD_CONFIG_DESC_LEN + TUD_CDC_NCM_DESC_LEN + TUD_HID_INOUT_DESC_LEN
// HID here is IN-only (keyboard never needs OUT).
#define HID_DESC_LEN  (9 + 9 + 7)   // interface + HID class + 1 EP
#define CONFIG_TOTAL_LEN  (TUD_CONFIG_DESC_LEN + TUD_CDC_NCM_DESC_LEN + HID_DESC_LEN)

static uint8_t const config_descriptor[] = {
  // --- Config header ---
  TUD_CONFIG_DESCRIPTOR(1, ITF_NUM_TOTAL, 0, CONFIG_TOTAL_LEN, 0x00, 100),

  // --- NCM network ---
  TUD_CDC_NCM_DESCRIPTOR(ITF_NUM_NET_CDC, STRID_NET_INTERFACE, STRID_MAC,
                         EPNUM_NET_NOTIF, 64,
                         EPNUM_NET_OUT, EPNUM_NET_IN, CFG_TUD_NET_ENDPOINT_SIZE,
                         CFG_TUD_NET_MTU),

  // --- HID keyboard (IN only, interrupt, 8ms poll) ---
  // Interface descriptor
  9, TUSB_DESC_INTERFACE,
  ITF_NUM_HID, 0,          // interface number, alt setting
  1,                        // num endpoints
  TUSB_CLASS_HID, 0,        // class, subclass (0 = no boot subclass via IAD path)
  HID_ITF_PROTOCOL_KEYBOARD, // protocol
  STRID_HID_INTERFACE,      // interface string

  // HID descriptor
  9, HID_DESC_TYPE_HID,
  U16_TO_U8S_LE(0x0111),   // HID 1.11
  0,                         // country code
  1,                         // num descriptors
  HID_DESC_TYPE_REPORT,
  U16_TO_U8S_LE(sizeof(desc_hid_report)),

  // Endpoint descriptor
  7, TUSB_DESC_ENDPOINT,
  EPNUM_HID,                 // EP address (IN)
  TUSB_XFER_INTERRUPT,
  U16_TO_U8S_LE(8),          // max packet size (boot keyboard report = 8 bytes)
  8                          // bInterval: 8ms
};

uint8_t const *tud_descriptor_configuration_cb(uint8_t index) {
  (void)index;
  return config_descriptor;
}

//--------------------------------------------------------------------+
// BOS + MS OS 2.0 (for automatic NCM driver binding on Windows 10+)
//--------------------------------------------------------------------+
#define BOS_TOTAL_LEN     (TUD_BOS_DESC_LEN + TUD_BOS_MICROSOFT_OS_DESC_LEN)
#define MS_OS_20_DESC_LEN 0xB2

uint8_t const desc_bos[] = {
  TUD_BOS_DESCRIPTOR(BOS_TOTAL_LEN, 1),
  TUD_BOS_MS_OS_20_DESCRIPTOR(MS_OS_20_DESC_LEN, 1)
};

uint8_t const *tud_descriptor_bos_cb(void) {
  return desc_bos;
}

uint8_t const desc_ms_os_20[] = {
  U16_TO_U8S_LE(0x000A), U16_TO_U8S_LE(MS_OS_20_SET_HEADER_DESCRIPTOR),
  U32_TO_U8S_LE(0x06030000), U16_TO_U8S_LE(MS_OS_20_DESC_LEN),

  U16_TO_U8S_LE(0x0008), U16_TO_U8S_LE(MS_OS_20_SUBSET_HEADER_CONFIGURATION),
  0, 0, U16_TO_U8S_LE(MS_OS_20_DESC_LEN - 0x0A),

  U16_TO_U8S_LE(0x0008), U16_TO_U8S_LE(MS_OS_20_SUBSET_HEADER_FUNCTION),
  ITF_NUM_NET_CDC, 0, U16_TO_U8S_LE(MS_OS_20_DESC_LEN - 0x0A - 0x08),

  U16_TO_U8S_LE(0x0014), U16_TO_U8S_LE(MS_OS_20_FEATURE_COMPATBLE_ID),
  'W','I','N','N','C','M',0x00,0x00, 0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,

  U16_TO_U8S_LE(MS_OS_20_DESC_LEN - 0x0A - 0x08 - 0x08 - 0x14),
  U16_TO_U8S_LE(MS_OS_20_FEATURE_REG_PROPERTY),
  U16_TO_U8S_LE(0x0007), U16_TO_U8S_LE(0x002A),
  'D',0,'e',0,'v',0,'i',0,'c',0,'e',0,'I',0,'n',0,'t',0,'e',0,'r',0,'f',0,'a',0,'c',0,'e',0,
  'G',0,'U',0,'I',0,'D',0,'s',0,0,0,
  U16_TO_U8S_LE(0x0050),
  '{',0,'1',0,'2',0,'3',0,'4',0,'5',0,'6',0,'7',0,'8',0,'-',0,
  '0',0,'D',0,'0',0,'8',0,'-',0,
  '4',0,'3',0,'F',0,'D',0,'-',0,
  '8',0,'B',0,'3',0,'E',0,'-',0,
  '1',0,'2',0,'7',0,'C',0,'A',0,'8',0,'A',0,'F',0,'F',0,'F',0,'9',0,'D',0,
  '}',0,0,0,0,0
};

TU_VERIFY_STATIC(sizeof(desc_ms_os_20) == MS_OS_20_DESC_LEN, "MS OS 2.0 descriptor size mismatch");

bool tud_vendor_control_xfer_cb(uint8_t rhport, uint8_t stage, tusb_control_request_t const *request) {
  if (stage != CONTROL_STAGE_SETUP) return true;
  if (request->bmRequestType_bit.type == TUSB_REQ_TYPE_VENDOR &&
      request->bRequest == 1 && request->wIndex == 7) {
    uint16_t total_len;
    memcpy(&total_len, desc_ms_os_20 + 8, 2);
    return tud_control_xfer(rhport, request, (void *)(uintptr_t)desc_ms_os_20, total_len);
  }
  return false;
}

//--------------------------------------------------------------------+
// String Descriptors
//--------------------------------------------------------------------+
// MAC address is defined in usb_network.c
extern uint8_t tud_network_mac_address[6];

static char const *string_desc_arr[] = {
  [STRID_LANGID]        = (const char[]){0x09, 0x04},
  [STRID_MANUFACTURER]  = "Raspberry Pi Pico",
  [STRID_PRODUCT]       = "Pico WiFi USB Ethernet+KB",
  [STRID_SERIAL]        = NULL,
  [STRID_NET_INTERFACE] = "Pico WiFi Bridge",
  // STRID_MAC handled separately
  [STRID_HID_INTERFACE] = "Pico HID Keyboard",
};

static uint16_t _desc_str[32 + 1];

uint16_t const *tud_descriptor_string_cb(uint8_t index, uint16_t langid) {
  (void)langid;
  unsigned int chr_count = 0;

  switch (index) {
    case STRID_LANGID:
      memcpy(&_desc_str[1], string_desc_arr[0], 2);
      chr_count = 1;
      break;

    case STRID_SERIAL: {
      pico_unique_board_id_t id;
      pico_get_unique_board_id(&id);
      for (unsigned i = 0; i < sizeof(id.id); i++) {
        _desc_str[1 + chr_count++] = "0123456789ABCDEF"[(id.id[i] >> 4) & 0xf];
        _desc_str[1 + chr_count++] = "0123456789ABCDEF"[(id.id[i] >> 0) & 0xf];
      }
      break;
    }

    case STRID_MAC:
      for (unsigned i = 0; i < sizeof(tud_network_mac_address); i++) {
        _desc_str[1 + chr_count++] = "0123456789ABCDEF"[(tud_network_mac_address[i] >> 4) & 0xf];
        _desc_str[1 + chr_count++] = "0123456789ABCDEF"[(tud_network_mac_address[i] >> 0) & 0xf];
      }
      break;

    default:
      if (index >= sizeof(string_desc_arr) / sizeof(string_desc_arr[0])) return NULL;
      const char *str = string_desc_arr[index];
      if (!str) return NULL;
      chr_count = strlen(str);
      size_t const max_count = sizeof(_desc_str) / sizeof(_desc_str[0]) - 1;
      if (chr_count > max_count) chr_count = max_count;
      for (size_t i = 0; i < chr_count; i++) _desc_str[1 + i] = str[i];
      break;
  }

  _desc_str[0] = (uint16_t)((TUSB_DESC_STRING << 8) | (2 * chr_count + 2));
  return _desc_str;
}
