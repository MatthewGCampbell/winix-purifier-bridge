# Winix purifier → Home Assistant, fully local

Local control of a Winix PlasmaWave air purifier (C545-family control board) with no cloud involved. A small WiFi board takes the place of the purifier's own WiFi module (I&C Technology **WFM60-SFP201**) and speaks its serial protocol to the purifier's main MCU.

There are two builds of the same bridge. Pick one:

| | [ESPHome](esphome/) | [Arduino](arduino/) |
|---|---|---|
| Board | Seeed Studio XIAO ESP32-C6 | Arduino UNO R4 WiFi |
| Talks to Home Assistant by | ESPHome native API | MQTT with auto-discovery |
| Logic level | 3.3 V, needs a level shifter | 5 V, wires straight in |
| Control page | served by the board itself | `control-panel.html` over MQTT WebSockets |
| Updates over WiFi | yes | yes (ArduinoOTA) |
| Status | in daily use | the original; works, no longer in daily use |

The protocol was reverse-engineered with a Rigol DS1104Z Plus oscilloscope and a Korad bench supply. The capture tools are in [`tools/`](tools/) and the protocol is written up in [`docs/protocol.md`](docs/protocol.md).

## What you get in Home Assistant

- **Fan**: on/off, with presets auto / low / medium / high / turbo / sleep
- **PlasmaWave** switch
- **Air quality**: Good / Fair / Poor (the front-panel LED), the **AQI** number and the **ambient light** level
- **Mode** (auto / manual) and the **fan speed** actually running
- **Filter**: age (h), lifetime (h) and **% remaining**
- **Error code**
- **Purifier link** (is the purifier answering?) and a **Refresh** button
- A way to send any raw attribute, e.g. `{"A04":"03"}`
- Optional **OEM WiFi module** switch, to hand control back to the original Winix app

## Where to connect on the purifier

| Purifier board point | What it is |
|---|---|
| MCU **TX** | MCU → WiFi module. Carries `AT*ICT*…` lines, idles ~4.9 V. |
| MCU **RX** (WIFI_TP1 header pad) | WiFi module → MCU. Carries `*ICT*…` lines, idles ~4.9 V. |
| **Q16 single leg** (back of the board, above REG1) | The WiFi module's RESETn. Low = OEM module held in reset. Idles ~4.8 V. |
| GND (WIFI_TP1 GND pad) | Ground |

- The purifier's signals are **5 V logic**.
- **Q16 has to be shorted to GND. The bridge won't work without it.** Its single leg is the OEM WiFi module's RESETn. Held low, it keeps the factory WiFi module switched off; left high, the module keeps talking on the same line. The photo below shows the short. The one alternative is to drive the leg low from a spare pin, which lets you switch the original app back on.
- **Safety:** before connecting anything that is earthed (a computer, an oscilloscope) while the purifier is on mains, confirm that its low-voltage supply is isolated from mains.

| Back of the board | Front of the board |
|---|---|
| <img src="docs/images/uart-taps-back.jpg" alt="Back of the purifier control board with the RX and TX points circled and a wire soldered to each" width="380"> | <img src="docs/images/uart-taps-front.jpg" alt="Front of the purifier control board with the RX and TX points circled beside the WFM60-SFP201 WiFi module" width="380"> |
| RX and TX marked where the wires are soldered on. Q16, REG1 and the WIFI_TP1 pads are also in view. | RX and TX marked beside the WiFi module (WFM60-SFP201). |

| Q16, shorted |
|---|
| <img src="docs/images/q16-short.png" alt="Close-up of Q16 with a fine wire soldered from its single leg, around the part, to the leg beside R32" width="300"> |
| The short on Q16: a fine wire from the single leg, around the part, to the leg beside R32. |

Board identification and the Q16 RESETn point follow [mill1000/esphome-winix-c545](https://github.com/mill1000/esphome-winix-c545). On this board revision the WiFi module sits on the opposite side from theirs, but the Q16 point is the same.

Per-board wiring is in each build's README: [ESPHome](esphome/README.md#wiring), [Arduino](arduino/WinixMqtt/README.md#wiring).

## Repository layout

| Path | What |
|---|---|
| [`esphome/`](esphome/) | ESPHome build: the `winix_bridge` component, a ready config for the XIAO ESP32-C6, the control page and a hardware-free test. |
| [`arduino/`](arduino/) | Arduino build: the `WinixMqtt` sketch for the UNO R4 WiFi, its MQTT control page and a test broker config. |
| [`docs/protocol.md`](docs/protocol.md) | The serial protocol: handshake, message types, attribute codes. |
| [`tools/`](tools/) | Python capture and decode tools for the Rigol DS1000Z (LAN SCPI) and the Korad KA-series PSU. |

## Tools

The tools in `tools/` drive a Rigol DS1104Z Plus (SCPI on port 5555) and a Korad KA6003P. Edit the `HOST` and `PORT` constants at the top of `uart_probe.py`.

- **`uart_probe.py`:** channel scan, single capture and decode, and PSU control.
- **`uart_watch.py`:** move a probe from pad to pad. It raises a macOS notification when a pad carries UART traffic. `--cycle` power-cycles the target to catch boot output.
- **`uart_listen.py`:** decodes live bursts on one or more channels. It triggers mid-window, so both directions of a request/response are captured together.

Decoding is done on the computer from raw sample memory, so the scope's serial-decode option isn't needed.

## Credits

- [mill1000/esphome-winix-c545](https://github.com/mill1000/esphome-winix-c545) for the board identification, the Q16 reset point and the sensor key names.
- [hfern/winix](https://github.com/hfern/winix), [iprak/winix](https://github.com/iprak/winix) and [regaw-leinad/homeassistant-winix-purifiers](https://github.com/regaw-leinad/homeassistant-winix-purifiers) for the cloud API attribute names.

This project is not affiliated with Winix.
