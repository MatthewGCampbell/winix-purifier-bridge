# Arduino build (UNO R4 WiFi, MQTT)

The original bridge: an Arduino UNO R4 WiFi on the purifier's UART, publishing to an MQTT broker with Home Assistant auto-discovery. The UNO R4 is a 5 V board, so it wires straight to the purifier.

| Path | What |
|---|---|
| [`WinixMqtt/`](WinixMqtt/) | The sketch. Its [README](WinixMqtt/README.md) has the wiring, setup, MQTT topics and over-WiFi upload notes. |
| [`control-panel.html`](control-panel.html) | Browser control page. Talks to the broker over MQTT WebSockets. |
| [`panel-config.example.js`](panel-config.example.js) | Broker address and login for the control page. Copy to `panel-config.js` (git-ignored). |
| [`mosquitto-test.conf`](mosquitto-test.conf) | Minimal local test broker: MQTT on 1883, WebSockets on 9001, anonymous. |
| [`update-arduinoOTA.sh`](update-arduinoOTA.sh) | macOS on Apple silicon only: replaces the bundled Intel-only `arduinoOTA` 1.3.0 tool, which segfaults, with 1.4.1 ARM64. |

## Quick start

1. Copy `WinixMqtt/arduino_secrets.example.h` to `WinixMqtt/arduino_secrets.h` and fill it in.
2. In Arduino IDE 2, choose **Arduino UNO R4 WiFi**.
3. Install the libraries **ArduinoMqttClient** and **ArduinoOTA** (by Juraj Andrassy).
4. Upload over USB once. After that you can upload over WiFi using the **winix-r4** network port.
5. In Home Assistant, the **Air Purifier** device appears under the MQTT integration.

## Control page

With a broker that offers MQTT over WebSockets (the Home Assistant Mosquitto add-on does, on port 1884):

1. Copy `panel-config.example.js` to `panel-config.js` and set the broker URL and login.
2. Open `control-panel.html` in a browser.

To try it without Home Assistant, run the test broker and leave `panel-config.js` out; the page then uses `ws://127.0.0.1:9001`:

```
mosquitto -c mosquitto-test.conf
```
