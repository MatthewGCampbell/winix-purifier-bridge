# Winix purifier → Home Assistant (Arduino UNO R4 WiFi bridge)

This project gives local MQTT / Home Assistant control of a Winix PlasmaWave air purifier (C545-family control board) with no cloud involved. An **Arduino UNO R4 WiFi** takes the place of the purifier's own WiFi module (I&C Technology **WFM60-SFP201**). It speaks the purifier's serial protocol to the main MCU and publishes everything over MQTT, with Home Assistant auto-discovery.

It was reverse-engineered with a Rigol DS1104Z Plus oscilloscope and a Korad bench supply. The capture tools used are in [`tools/`](tools/).


## What you get in Home Assistant

- **Fan**:
  - on/off
  - presets: auto / low / medium / high / turbo / sleep
- **PlasmaWave** switch
- **Air quality**:
  - Good / Fair / Poor (the front-panel LED)
  - **AQI** number
  - **light level**
- **Filter**:
  - age (h)
  - lifetime (h)
  - **% remaining**
- Error code
- **Purifier link** (connectivity) sensor
- **Refresh** button
- **OEM WiFi module** switch: hand control back to the original Winix app at any time.

## Hardware

| Purifier board point | UNO R4 WiFi |
|---|---|
| MCU **TX** (MCU → WiFi; `AT*ICT*…` lines; idles ~4.9 V) | **D0 / RX** through 1 kΩ |
| MCU **RX** (WiFi → MCU; `*ICT*…` lines; WIFI_TP header pad, idles ~4.9 V) | **D1 / TX** through 1 kΩ |
| **Q16 single leg** (WiFi module RESETn; back of board above REG1) | **D2** (LOW = OEM module held in reset) |
| GND | GND |

- **5 V logic**, the same as the UNO R4, so no level shifter is needed.
- Power the Arduino from its own USB supply. Don't wire it to the purifier's 5 V.
- **Safety:** before connecting anything that is earthed (a computer, an oscilloscope) while the purifier is on mains, confirm that its low-voltage supply is isolated from mains.

Board identification and the Q16 RESETn point follow [mill1000/esphome-winix-c545](https://github.com/mill1000/esphome-winix-c545). On this board revision the WiFi module sits on the opposite side from theirs, but the Q16 RESETn point is the same. On this board RESETn idles at ~4.8 V. A 1 kΩ resistor to GND turns the module off, and releasing it boots the module again.

## Protocol (115200 8N1, ASCII)

MCU → module: `AT*ICT*<CMD>=<args>\r`. Module → MCU: `*ICT*<CMD>:<reply>\r\n`.

```
module → *ICT*DEVICEREADY
MCU    → AT*ICT*MCU_READY=1.0.2          module → *ICT*MCU_READY:OK
MCU    → AT*ICT*MIB=32                   module → *ICT*MIB:OK 7596
module → *ICT*ASSOCIATED:0, *ICT*IPALLOCATED:…, *ICT*AWS_IND:MQTT OK / SUBSCRIBE OK / CONNECT OK
cloud  → *ICT*AWS_RECV:A211 <len> {"A04":"03"}      (set attributes)
cloud  → *ICT*AWS_RECV:A212 0                       (request state)
MCU    → AT*ICT*AWS_SEND=A210 {full state}          module → *ICT*AWS_SEND:OK, *ICT*AWS_IND:SEND OK
```

MCU message types:

| Message | Contents |
|---|---|
| A210 | Full state |
| A220 | Sensors only |
| A230 | Error code |
| A240 | Version and filter lifetime |
| A102 | WiFi disconnect |
| `SMODE` | Pairing request (long-press WI-FI) |

| Key | Meaning | Values |
|---|---|---|
| A02 | Power | 0 off / 1 on |
| A03 | Mode | 01 auto / 02 manual (choosing a speed switches to manual) |
| A04 | Fan | 01 low / 02 medium / 03 high / 05 turbo / 06 sleep (sleep also turns plasma off) |
| A07 | PlasmaWave | 0 / 1 |
| A21 | Filter age | hours |
| P01 | Filter lifetime (A240) | hours (6480 on this unit) |
| S07 | Air-quality LED | 1 good / 2 fair / 3 poor |
| S08 | AQI | number |
| S14 | Ambient light | number |
| E01 | Error code (A230) | 00 = none |
| V01 | WiFi module version the MCU remembers | echoes the `MIB:OK` number, e.g. 7596 |
| A05 | Air-quality level, the Winix cloud API's "AQI" attribute | 01 good / 02 fair / 03 poor (04 very poor on some models). Follows S07 on this unit. |
| P04 | unknown | 60 on this unit |
| V02 | MCU firmware | e.g. 1.0.2 |

- **Confirmed on this unit** by capturing the app's commands: A02, A03, A04, A07.
- **Taken from the esphome-winix-c545 source:** the sensor and filter keys (S07, S08, S14, A21, P01).
- **A05** is named `AQI` in hfern/winix, iprak/winix and regaw-leinad/homeassistant-winix-purifiers, all built on the Winix cloud API. Those projects also list A08 child lock, A09 indicator lamp, A15 timer, A16 brightness and S04 PM2.5 for other models. This C545-type unit has never reported them.
- **After a power-up,** the MCU's first A220 reports `"S07":"1.0","S08":"0"` as a warm-up placeholder. The sketch normalises S07 to `"01"`.
- **The purifier keeps its mode, fan and plasma settings** across a power cycle.

## Repository layout

| Path | What |
|---|---|
| [`WinixMqtt/`](WinixMqtt/) | The UNO R4 WiFi sketch: MQTT and HA discovery, OEM-module takeover, restart detection, OTA uploads, USB test console. See its README for setup. |
| [`control-panel.html`](control-panel.html) | Browser control panel. It connects to Mosquitto over WebSockets on port 9001. |
| [`mosquitto-test.conf`](mosquitto-test.conf) | Minimal local test broker: MQTT on 1883, WebSockets on 9001, anonymous. |
| [`update-arduinoOTA.sh`](update-arduinoOTA.sh) | Replaces the bundled Intel-only `arduinoOTA` 1.3.0 tool, which segfaults on Apple silicon, with 1.4.1 ARM64. |
| [`tools/`](tools/) | Python capture and decode tools for the Rigol DS1000Z (LAN SCPI) and the Korad KA-series PSU. |

## Quick start

1. Copy `WinixMqtt/arduino_secrets.example.h` to `WinixMqtt/arduino_secrets.h` and fill it in.
2. In Arduino IDE 2, choose **Arduino UNO R4 WiFi**.
3. Install the libraries **ArduinoMqttClient** and **ArduinoOTA** (by Juraj Andrassy).
4. Upload over USB once.
5. After that, upload over WiFi using the **winix-r4** network port.
6. In Home Assistant, the **Air Purifier** device appears under the MQTT integration.

To test without Home Assistant:

```
mosquitto -c mosquitto-test.conf
python3 -m http.server 8765 --bind 127.0.0.1
```

Then open `http://127.0.0.1:8765/control-panel.html`.

## Tools

The tools in `tools/` drive a Rigol DS1104Z Plus (SCPI on port 5555) and a Korad KA6003P. Edit the `HOST` and `PORT` constants at the top of `uart_probe.py`.

- **`uart_probe.py`:** channel scan, single capture and decode, and PSU control.
- **`uart_watch.py`:** move a probe from pad to pad. It raises a macOS notification when a pad carries UART traffic. `--cycle` power-cycles the target to catch boot output.
- **`uart_listen.py`:** decodes live bursts on one or more channels. It triggers mid-window, so both directions of a request/response are captured together.

Decoding is done on the computer from raw sample memory, so the scope's serial-decode option isn't needed.
