# WinixMqtt: UNO R4 WiFi purifier bridge

The UNO R4 WiFi replaces the purifier's own WiFi module (I&C WFM60-SFP201) on the
main MCU's UART and connects the purifier to Home Assistant over MQTT.

## Wiring

All purifier signals are 5 V logic. The UNO R4 is a 5 V board, so you don't need a level shifter.

| Purifier point | What it is | UNO R4 WiFi pin |
|---|---|---|
| **CH2 line**: carries `AT*ICT*…`, idles ~4.9 V | MCU **TX** (MCU → WiFi) | **D0 (RX)** |
| **CH1 line**: carries `*ICT*…`, ~4.9 V pad on WIFI_TP1 | MCU **RX** (WiFi → MCU) | **D1 (TX) through a 1 kΩ resistor** |
| **Q16 single leg** (back of board, above REG1, toward R73/R32) | WiFi module RESETn | **D2** |
| **GND** (WIFI_TP1 GND pad) | Ground | **GND** |

```
 Purifier board                         UNO R4 WiFi
 ─────────────                          ───────────
 MCU TX  (CH2 line)  ─────────────────▶ D0 / RX
 MCU RX  (CH1 line)  ◀──[ 1 kΩ ]─────── D1 / TX
 Q16 single leg      ◀───────────────── D2      (LOW = OEM WiFi held in reset)
 GND                 ────────────────── GND
```

- **1 kΩ on D1:** if the OEM module ever drives that line at the same time, this resistor limits the current, so neither chip is damaged.
- **D2 to Q16:** the sketch pulls D2 low to keep the OEM module off. The Home Assistant switch "OEM WiFi module" releases it again, so you can bring the original app back without touching the wiring. With the Arduino unplugged, D2 floats and the purifier behaves as stock.
- **Power:** while testing on the bench, power the R4 from USB-C. To power it from the purifier later, its 5 V/GND header (labelled 5V GND on the board) can feed the R4's **5V** pin. Don't plug in USB at the same time.

## Setup

1. Copy `arduino_secrets.example.h` to `arduino_secrets.h` and fill in with your WiFi credentials and MQTT broker details (e.g. the Mosquitto add-on in Home Assistant).
2. Arduino IDE → board **Arduino UNO R4 WiFi** → upload. Library: **ArduinoMqttClient**, which is already installed.
3. Open Serial Monitor at 115200 to watch the traffic:
   - `<- MCU:` lines are what the MCU sent.
   - `-> MCU:` lines are what the sketch sent.

## What shows up in Home Assistant (MQTT discovery)

- **Fan**: on/off, plus presets auto / low / medium / high / turbo / sleep.
- **PlasmaWave** switch.
- **Sensors**: air quality (Good / Fair / Poor), AQI, light level, filter age, filter lifetime, filter % remaining, air-quality level (A05), error code, purifier link.
- **OEM WiFi module** switch (config): ON hands the purifier back to the original module and app.
- **Refresh state** button.

Raw MQTT topics:

| Topic | Direction | Contents |
|---|---|---|
| `winix/state` | from purifier | latest full state JSON |
| `winix/event` | from purifier | A230 / E01 events |
| `winix/debug/rx` | from purifier | every MCU line |
| `winix/set/raw` | to purifier | any attribute JSON, e.g. `{"A04":"03"}` |

The full protocol write-up is in [`docs/protocol.md`](../../docs/protocol.md).

## Protocol notes (captured with the scope)

```
MCU  → AT*ICT*MCU_READY=1.0.2      ← *ICT*MCU_READY:OK
MCU  → AT*ICT*MIB=32               ← *ICT*MIB:OK 7596
cmd  → *ICT*AWS_RECV:A211 12 {"A04":"03"}
MCU  → AT*ICT*AWS_SEND=A210 {"A02":"1","A03":"02","A04":"03",...}  ← *ICT*AWS_SEND:OK
```

All confirmed on this unit by capturing the app's commands:

- A02: power, 0/1
- A03: mode. 01 = auto, 02 = manual. Choosing a fan speed switches to manual.
- A04: fan. 01 low / 02 med / 03 high / 05 turbo / 06 sleep.
  - In auto, A04 shows the speed the purifier picked.
  - Sleep also turns plasma off.
- A07: plasma, 0/1
- A230 `{"E01":"00"|"02"}`: error code. Published raw.

Sensor keys, named by the esphome-winix-c545 project (same MCU protocol):

- **S07**: air-quality indicator LED. 1 Good / 2 Fair / 3 Poor. The sketch also publishes it as `aq_text`.
- **S08**: AQI number.
- **S14**: ambient light level.
- **A21**: filter age in hours.
- **P01**: filter lifetime in hours. It arrives in an **A240** message.
- **filter_remaining**: `100 × (1 − A21/P01)`, computed by the sketch.
- **A240 values** (P01, P04, V01, V02) are only sent when the purifier boots. The sketch saves them in the R4's EEPROM, so filter lifetime and % remaining survive an Arduino restart or OTA update. While nothing is saved yet, the sketch uses the captured lifetime (6480 h). The MCU ignores requests for A240 while it's running; DEVICEREADY, CONNECT OK, DISCONNECTED→CONNECT OK, A241 and A242 were all tried. Debug topic `winix/set/mcu_line` sends any raw line to the MCU.
- **A220**: a sensor-only update with S07/S08/S14. The sketch merges A210, A220, A230 and A240 into one `winix/state` JSON.
- **A05**: air-quality level, the Winix cloud API's "AQI" attribute. Follows S07 on this unit.

## Uploading over WiFi

The sketch includes ArduinoOTA. In the Arduino IDE, pick the network port **winix-r4** and press Upload. The password is `SECRET_OTA_PASS` in `arduino_secrets.h`.

Mac-specific setup:
- `platform.local.txt` from `ArduinoOTA/extras/renesas` is copied into `~/Library/Arduino15/packages/arduino/hardware/renesas_uno/1.6.0/`. It must be copied again after a core update.
- The bundled arduinoOTA 1.3.0 tool is Intel-only and segfaults on Apple silicon. Replace it with the official 1.4.1 ARM64 build using [`../update-arduinoOTA.sh`](../update-arduinoOTA.sh); the old tool is kept as `arduinoOTA.bak`. Run the script again if an Arduino AVR core update restores the old tool.

Add `-t 60` to the `arduinoOTA` pattern in `platform.local.txt`. The sketch is ~88 KB, and the tool's default 10 s timeout reports "Error flashing" even when the board does reboot. The sketch publishes its build time on `winix/firmware`, so you can confirm which upload is running.

If `arduino-cli` says "port not found" (mDNS discovery flake), call the tool directly:
`arduinoOTA -address <ip> -port 65280 -username arduino -password <pw> -sketch WinixMqtt.ino.bin -upload /sketch -b -t 60`

Command line:
`arduino-cli upload --fqbn arduino:renesas_uno:unor4wifi -p <arduino-ip> --protocol network --upload-field password=… arduino/WinixMqtt`
