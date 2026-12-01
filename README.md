# 🌐 USBNet — Pico WiFi Bridge + BLE HID Trigger

> **Raspberry Pi Pico acts as a USB Ethernet adapter. WiFi comes from an ESP32-C3 over UART. Trigger a hidden keyboard from your phone over Bluetooth.**

---

## What is this?

A three-chip hardware stack that gives any PC wireless internet through a USB port — with a secret trick up its sleeve:

```
PC ──USB (CDC-NCM)── Pico ──UART/SLIP 1.5Mbaud── ESP32-C3 ──WiFi── Router
                       └── USB HID Keyboard  ◄── BLE UART ◄── Your Phone
```

- **No drivers needed** on Windows 10/11 — the Pico shows up as a standard USB Ethernet adapter (CDC-NCM with automatic WINNCM driver binding).
- **Full layer-2 bridge** — raw Ethernet frames, DHCP works, everything works.
- **BLE trigger** — connect to the ESP32 from any phone, send `hello123`, and the Pico silently becomes a USB keyboard for a few seconds: presses **Win+R**, types **regedit**, hits **Enter** — then goes back to being a network adapter. No USB disconnect, no driver blip.

---

## Hardware

| Part | Role |
|------|------|
| Raspberry Pi Pico (any variant) | USB device — ethernet adapter + HID keyboard |
| ESP32-C3 | WiFi bridge + BLE UART server |

### Wiring

| Signal | Pico pin | ESP32-C3 GPIO |
|--------|----------|---------------|
| UART TX | GP8 (pin 11) | GPIO 4 (RX) |
| UART RX | GP9 (pin 12) | GPIO 5 (TX) |
| GND | Any GND | GND |

Baud rate: **1,500,000**

---

## Project Structure

```
usbnet-main/
├── main.c                  # Pico entry point
├── usb_network.c/h         # TinyUSB NCM bridge + frame dispatch
├── uart_bridge.c/h         # IRQ-driven SLIP over UART (ring buffered)
├── usb_descriptors.c       # USB descriptors: NCM + HID composite
├── hid_keyboard.c/h        # HID keyboard state machine
├── tusb_config.h           # TinyUSB config (NCM + HID enabled)
├── CMakeLists.txt          # Build config
├── esp32c3_bridge/
│   └── esp32c3_bridge.ino  # ESP32-C3 Arduino sketch (WiFi + BLE)
└── prebuilt/               # Pre-built .uf2 files (original, no HID)
```

---

## Building the Pico Firmware

### Prerequisites
- [Raspberry Pi Pico VS Code extension](https://marketplace.visualstudio.com/items?itemName=raspberry-pi.raspberry-pi-pico) (installs SDK + toolchain automatically)
- **or** pico-sdk + cmake + arm-none-eabi-gcc manually

### VS Code (easiest)
1. Open the `usbnet-main/` folder in VS Code
2. The extension detects `CMakeLists.txt` automatically
3. Click **Compile** in the status bar
4. Flash `build/usbnet.uf2`:
   - Hold **BOOTSEL** on the Pico, plug USB, release
   - Drag `usbnet.uf2` onto the `RPI-RP2` drive

### Command line
```bash
cd usbnet-main
mkdir build && cd build
cmake .. -DPICO_BOARD=pico      # or pico2, pico_w
make -j4
# Flash build/usbnet.uf2
```

> ⚠️ The prebuilt `.uf2` files in `/prebuilt/` are the **original** (no HID). You must compile to get the trigger feature.

---

## Flashing the ESP32-C3

1. Open `esp32c3_bridge/esp32c3_bridge.ino` in Arduino IDE
2. Board: **ESP32C3 Dev Module**
3. Edit credentials at the top:
   ```cpp
   const char *SSID = "YourNetwork";
   const char *PASS = "YourPassword";
   ```
4. Flash, then open Serial Monitor at **115200 baud**

---

## Using the BLE Trigger

The ESP32 advertises as **`ESP-Bridge`** via Bluetooth (Nordic UART Service) from the moment it boots — no pairing needed.

### From any phone

| App | Platform | Steps |
|-----|----------|-------|
| **nRF Connect** | iOS / Android | Scan → ESP-Bridge → Nordic UART Service → write `hello123` to RX characteristic |
| **Serial Bluetooth Terminal** | Android | Set mode to BLE + NUS → connect → type `hello123` → send |

You'll receive `OK: triggering keyboard` back and see this on the serial monitor:
```
[BLE] received: 'hello123'
[HID] trigger #1 sent to Pico
```

### What happens on the PC
1. **Win+R** — Run dialog opens
2. **regedit** is typed
3. **Enter** is pressed
4. Pico returns silently to ethernet-only mode

The network adapter **never disconnects** during this — HID runs as a composite interface alongside NCM.

---

## How It Works

### Boot sequence
```
Pico boots → sends MAC handshake (ethertype 0x88B5) over UART every 1s
ESP32 receives MAC → connects to WiFi AS the PC's MAC address
ESP32 sends "WiFi ready" frame (ethertype 0x88B7) → Pico connects USB to PC
PC enumerates adapter → DHCP → internet works
```

### HID trigger path
```
Phone → BLE write "hello123"
  → ESP32 RxCB sets hidPending = true
  → main loop sends SLIP frame (ethertype 0x88B8, cmd=1) to Pico
  → Pico usb_network.c detects 0x88B8 → calls hid_keyboard_trigger()
  → hid_keyboard.c state machine plays key sequence non-blocking
  → returns to idle, network uninterrupted
```

### Stability features
- SLIP mutex uses **100ms timeout** instead of blocking forever — no deadlock if UART stalls
- WiFi **auto-reconnects** with both SDK `setAutoReconnect(true)` and an explicit reconnect loop
- BLE advertising **restarts automatically** on client disconnect
- HID trigger flag is set in BLE callback, consumed in the main loop — no RTOS concerns
- `hidPending` consumed once per loop — triggering while already active is ignored

---

## Serial Monitor Output

```
waiting for pico MAC ok
wifi....
bridge mac: 46:72:90:8C:34:1C
[BLE] advertising as 'ESP-Bridge' (Nordic UART Service)
[BLE] client connected
[BLE] received: 'hello123'
[HID] trigger #1 sent to Pico
[pc->wifi frames=142 dhcpReq=1 txFail=0 err=0x0 macMismatch=0 hidTriggers=1 ble=connected | wifi->pc frames=89 | uartBytes=48291 wifi=3]
[PICO: rxBytesFromEsp=43815 framesOk=542 framesBad=2 uartOverflow=0 usbSentToPc=480 usbDropped=0 framesFromPc=142]
```

---

## License

MIT — see `LICENSE`
