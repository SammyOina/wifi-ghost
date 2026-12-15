# Wi-Fi Ghost



https://github.com/user-attachments/assets/4b9d39e0-3a8c-4b31-8473-130028f566a7





Wi-Fi Ghost turns an ESP32-WROOM board into a radio-field light instrument. The ESP32 captures Wi-Fi channel-state information (CSI), compares it with a short room baseline, and turns motion in the radio path into moving light. The Android companion app sends calibration and controls. It also has an optional Radio Constellation mode: the phone scans nearby BLE advertisements and sends only short-lived RSSI-bin counts to the ESP32. The app never saves Bluetooth addresses or names.

This is a first hardware prototype. CSI sensitivity depends on the room, antenna orientation, Wi-Fi traffic, phone, and ESP-IDF build. It is intended to respond to nearby movement, not to identify people or provide precise tracking.

## Hardware

- ESP32-WROOM-32E board
- WS2812/NeoPixel chain data connected to the schematic's `NEOPIXEL` net (ESP32 GPIO15)
- External 5 V supply sized for the LED chain; connect its ground to PCB ground
- Android phone with Wi-Fi and Bluetooth LE

The LED chain is capped at 64/255 software brightness. This does not replace a correctly sized LED power supply. Test with a short chain first.

## Firmware

The firmware uses ESP-IDF because CSI must be enabled in the Wi-Fi component configuration. It starts the `WiFi-Ghost` access point (`ghost-field`, default address `192.168.4.1`) and listens for control datagrams on UDP port `4210`. The Arduino installation is not required for this build.

The firmware was built with ESP-IDF 6.1.1 for ESP32. Activate your ESP-IDF environment, then run these commands from the repository root.

```text
cd firmware
idf.py set-target esp32
idf.py build
```

Component Manager fetches the pinned Espressif `led_strip` driver during the first build. CSI is enabled by `sdkconfig.defaults`. If you have an existing generated `sdkconfig`, check that `CONFIG_ESP_WIFI_CSI_ENABLED=y` is set.

### Flash and test

Flashing replaces the board's existing firmware. Identify the serial port first. On Linux, a USB serial adapter often appears as `/dev/ttyUSB0` or `/dev/ttyACM0`. Your account needs read/write access to the port. On this host the connected CH340 adapter appeared as `/dev/ttyUSB0`, owned by group `uucp`. If access is denied, arrange serial access through your distribution's device permissions and start a new login session if you changed group membership.

From `firmware/`, replace the port as appropriate and run the following when ready to overwrite the board.

```text
idf.py -p /dev/ttyUSB0 flash monitor
```

Look for the Wi-Fi Ghost ready message in the serial monitor. Exit the monitor with Ctrl-]. Join `WiFi-Ghost` from the phone and follow the companion steps below. Start with a short, externally powered LED strip and a shared ground.

For a computer-only UDP check, join the board's Wi-Fi from the computer and run the following from the repository root. The board accepts one Wi-Fi client at a time, so disconnect the phone first.

```text
python3 scripts/ghost_probe.py --calibrate --seconds 5
```

Keep the area still during calibration. The probe reports acknowledgements, the CSI packet count and baseline readiness. It exits with a failure status if CSI does not increase or calibration does not finish. Omit `--calibrate` to leave the baseline unchanged.

## Android companion

Open `android/` in Android Studio and build/install the `app` module. The command-line build uses JDK 17 and Android SDK Platform 34.

```text
cd android
./gradlew :app:assembleDebug
```

The debug APK is written to `app/build/outputs/apk/debug/app-debug.apk`. On first run

1. Join the phone to the `WiFi-Ghost` network (password `ghost-field`). Android may warn that it has no internet; stay connected.
2. Open Wi-Fi Ghost and tap **Link to the board**. The app sends a small probe packet every 40 ms and displays the board’s acknowledgement and CSI status.
3. Tap **Calibrate room** and keep the area still for three seconds. Then move a hand or body near the board/strip to disturb the radio path.
4. For **Radio Constellation**, grant the nearby-device permission and choose the mode. The phone sends only eight aggregate signal-strength bins to the board. No raw addresses or advertised names are retained.

The board link and BLE scan run in a foreground service after you tap **Link to the board**. Allow notifications to see the link and its **Unlink** action in the notification drawer. You can switch to the Pixel Camera while linked. Android may limit background scanning or networking under battery restrictions.

On Android 11 and earlier, Android may label the BLE scan permission as Location. The app uses the permission only to scan BLE advertisements and does not request GPS location.

Controls are sent over UDP, so the app has no browser UI or embedded web server. If Android routes UDP over mobile data, disable mobile data temporarily or keep the phone associated with the board's Wi-Fi.

## What each mode shows

- **Wi-Fi Ghost:** tap **Calibrate room** while the phone and surroundings are still. The detector normalizes CSI amplitudes, measures stationary variation, and requires sustained deviation before lighting a bar from the center. Cyan indicates lower detected activity, green and yellow indicate intermediate activity, and red indicates higher activity. A noisy calibration is rejected. This remains an experimental indicator of changes in the radio path.
- **Radio Constellation:** eight anonymous BLE RSSI bands become eight zones along the strip. Each zone fills according to its advertisement count, up to 40 per 1.2-second window. The app displays the same counts. Repeated advertisements from one device can contribute multiple counts.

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

The firmware replies `WG1 ACK <csi-packets> <baseline-frames> <baseline-ready> <motion-score> <trigger-threshold> <state>` to control packets and at most twice per second to probe packets. The score and threshold are on a 0–100 scale. States 0 through 5 mean uncalibrated, calibrating, still, moving, noisy calibration, and no recent CSI. The app also accepts older acknowledgements.

Run the detector's synthetic tests from the repository root.

```text
gcc -std=c11 -Wall -Wextra -Werror firmware/tests/test_motion_detector.c firmware/main/motion_detector.c -lm -o /tmp/wg-test-motion
/tmp/wg-test-motion
```

These tests exercise the algorithm with constructed signals. They cannot establish motion accuracy on a real PCB. Compare several still and moving trials after calibration before relying on the indicator.
