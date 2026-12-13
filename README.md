# Wi-Fi Ghost

Wi-Fi Ghost turns the Stewart PCB's ESP32 into a radio-field light instrument. The ESP32 captures Wi-Fi channel-state information (CSI), compares it with a short room baseline, and turns motion in the radio path into moving light. The Android companion app sends calibration and controls. It also has an optional Radio Constellation mode: the phone scans nearby BLE advertisements and sends only short-lived RSSI-bin counts to the ESP32. The app never saves Bluetooth addresses or names.

This is a first hardware prototype. CSI sensitivity depends on the room, antenna orientation, Wi-Fi traffic, phone, and ESP-IDF build. It is intended to respond to nearby movement, not to identify people or provide precise tracking.

## Hardware

- Stewart PCB with ESP32-WROOM-32E
- WS2812/NeoPixel chain data connected to the schematic's `NEOPIXEL` net (ESP32 GPIO15)
- External 5 V supply sized for the LED chain; connect its ground to PCB ground
- Android phone with Wi-Fi and Bluetooth LE

The LED chain is capped at 64/255 software brightness. This does not replace a correctly sized LED power supply. Test with a short chain first.

## Firmware

The firmware uses ESP-IDF because CSI must be enabled in the Wi-Fi component configuration. It starts the `WiFi-Ghost` access point (`ghost-field`, default address `192.168.4.1`) and listens for control datagrams on UDP port `4210`.

Install ESP-IDF 5.2 or newer and its `idf.py` tools, then from `firmware/`:

```text
idf.py set-target esp32
idf.py build
idf.py -p COMx flash monitor
```

Replace `COMx` with the Stewart board's serial port. Component Manager fetches Espressif's `led_strip` driver during the first build. CSI is enabled by `sdkconfig.defaults`.

## Android companion

Open `android/` in Android Studio and build/install the `app` module. On first run:

1. Join the phone to the `WiFi-Ghost` network (password `ghost-field`). Android may warn that it has no internet; stay connected.
2. Open Wi-Fi Ghost and tap **Link**. The app waits for a board acknowledgement, then sends a small probe packet every 40 ms; those packets give the ESP32 a steady CSI stream.
3. Tap **Calibrate room** and keep the area still for three seconds. Then move a hand or body near the board/strip to disturb the radio path.
4. For **Radio Constellation**, grant the nearby-device permission and choose the mode. The phone scans BLE advertisements while foregrounded and sends only eight aggregate signal-strength bins to the board. No raw addresses or advertised names are retained.

On Android 11 and earlier, Android may label the BLE scan permission as Location. The app uses the permission only to scan BLE advertisements and does not request GPS location.

Controls are sent over UDP, so the app has no browser UI or embedded web server. If Android routes UDP over mobile data, disable mobile data temporarily or keep the phone associated with the board's Wi-Fi.

## What each mode shows

- **Wi-Fi Ghost:** calibration establishes per-subcarrier amplitude baselines. Changes in those CSI amplitudes raise an activity envelope; the firmware turns new activity into traveling pulses and trails.
- **Radio Constellation:** eight anonymous BLE RSSI bands become eight spatial zones along the strip. Nearby signal activity brightens and animates those zones. The phone scans; the ESP32 renders.

The radio constellation scan runs on the phone to avoid asking the ESP32's single 2.4 GHz radio to maintain a phone connection while scanning. Wi-Fi and Bluetooth share that radio on the ESP32 and require time-sliced coexistence.

## Protocol

Android sends UTF-8 datagrams to `192.168.4.1:4210`:

- `WG1 PING`
- `WG1 CAL`
- `WG1 MODE GHOST`
- `WG1 MODE RADIO`
- `WG1 SENS 1..100`
- `WG1 COUNT 1..150`
- `WG1 RBINS n0,n1,n2,n3,n4,n5,n6,n7`

The firmware replies `WG1 ACK <csi-packets> <baseline-frames> <baseline-ready>` to control packets and at most twice per second to probe packets. The app uses these values to show whether CSI is arriving and whether calibration has finished.
