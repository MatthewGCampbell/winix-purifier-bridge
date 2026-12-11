# ESPHome build (Seeed Studio XIAO ESP32-C6)

The purifier bridge as an ESPHome external component, `winix_bridge`, with a ready-to-flash config for the XIAO ESP32-C6. It does everything the [Arduino build](../arduino/) does, using the ESPHome native API instead of MQTT, and serves its own control page.

| Path | What |
|---|---|
| [`air-purifier.yaml`](air-purifier.yaml) | Device config for the XIAO ESP32-C6. |
| [`secrets.example.yaml`](secrets.example.yaml) | Copy to `secrets.yaml` (git-ignored) and fill in. |
| [`components/winix_bridge/`](components/winix_bridge/) | The component. |
| [`panel/panel.js`](panel/panel.js) | The control page the board serves. |
| [`test/`](test/) | Runs the component on your computer against a simulated purifier. No hardware needed. |

## Parts

- Seeed Studio XIAO ESP32-C6
- A 4-channel bidirectional logic level converter, BSS138 type (the Adafruit / SparkFun style board)
- Three wires to the purifier: MCU TX, MCU RX, GND. Plus 5 V for the converter's high side.

## Wiring

The purifier is 5 V logic and the XIAO is 3.3 V, so both data lines go through the converter.

| Purifier | Converter | XIAO ESP32-C6 |
|---|---|---|
| MCU **TX** (`AT*ICT*…` lines) | HV1 ↔ LV1 | **D7** / GPIO17 (UART RX) |
| MCU **RX** (`*ICT*…` lines, WIFI_TP1 pad) | HV2 ↔ LV2 | **D8** / GPIO19 (UART TX) |
| 5 V | **HV** | |
| | **LV** | **3V3** |
| GND | GND (both sides) | GND |
| **Q16 single leg** → GND, on the purifier board | | |

Where these points are on the purifier board is in the [main README](../README.md#where-to-connect-on-the-purifier).

- **Q16 to GND** holds the purifier's own WiFi module in reset for good. Without it the module keeps talking on the MCU RX line and the two fight. If you would rather switch the original app back on from Home Assistant, wire Q16 to a spare pin instead and see [Keeping the OEM module switchable](#keeping-the-oem-module-switchable).
- **Power both sides of the converter.** With HV unpowered, its pull-ups couple the channels together and the board hears an echo of its own lines.
- **Don't use D6 (GPIO16) for the UART.** The ESP32-C6 boot ROM prints on that pin at reset, and the purifier would read it as garbage.
- **Power:** USB-C on the bench, or the purifier's 5 V into the XIAO's 5V pin. Never both at once.

## Install

### With the ESPHome command line

```
cd esphome
cp secrets.example.yaml secrets.yaml      # fill it in
esphome run air-purifier.yaml             # first time over USB, afterwards over WiFi
```

Home Assistant then discovers the device; it asks for the `api_encryption_key` from your `secrets.yaml`.

By default the config fetches the component from this repository on GitHub. To build the copy in your clone instead (when changing the component):

```
esphome -s component_source components run air-purifier.yaml
```

### With the Home Assistant ESPHome Device Builder

1. Create a device and paste in `air-purifier.yaml`.
2. Add `api_encryption_key` and `fallback_ap_password` to the builder's Secrets (or write the values inline).
3. Copy [`panel/panel.js`](panel/panel.js) to `/config/esphome/panel/panel.js` on Home Assistant. If you don't want the custom control page, delete the `js_include`, `js_url` and `css_url` lines instead and you get the stock ESPHome page.
4. Install.

## What it adds to Home Assistant

| Entity | Type | Source |
|---|---|---|
| Air Purifier | fan: on/off, presets auto / low / medium / high / turbo / sleep | A02, A03, A04 |
| Plasmawave | switch | A07 |
| AQI | sensor | S08 |
| AQI Indicator | text sensor: Good / Fair / Poor | S07 |
| Light Intensity | sensor | S14 |
| Mode | text sensor: Auto / Manual | A03 |
| Fan Speed | text sensor: the speed actually running, also in auto | A04 |
| Filter Age, Filter Lifetime | sensors (hours) | A21, P01 |
| Filter remaining | sensor (%) | 100 − 100 × A21 / P01 |
| Air quality level (A05) | sensor | A05 |
| Error code (E01) | text sensor | E01 |
| Purifier link | binary sensor: is the purifier answering? | |
| Refresh state | button: asks for a full report now | |
| Raw attribute | text: send any attribute change, e.g. `{"A04":"03"}` | |

Two actions are also exposed, for debugging:

- `esphome.air_purifier_send_raw` with `attrs: '{"A04":"03"}'`: the same as the Raw attribute entity.
- `esphome.air_purifier_send_line` with `line: '*ICT*AWS_IND:CONNECT OK'`: sends any line to the purifier's MCU.

Nothing is shown optimistically. The purifier answers every change with a full state report within a few milliseconds, and that report is what updates the entities.

## Control page

Open `http://air-purifier.local/` (or the board's IP address). It shows the state tiles, power, fan presets, PlasmaWave, a raw attribute box and a live log of the lines going to and from the purifier.

The page has to be opened from the board. The board refuses commands from pages loaded anywhere else.

## Component reference

```yaml
external_components:
  - source: github://MatthewGCampbell/winix-purifier-bridge@main
    components: [winix_bridge]

uart:
  id: purifier_uart
  rx_pin: GPIO17
  tx_pin: GPIO19
  baud_rate: 115200            # must be 115200

winix_bridge:
  id: winix
  uart_id: purifier_uart
  default_filter_lifetime: 6480   # hours, used until the purifier reports its own (optional)
  module_version: 7596            # what the OEM module answers AT*ICT*MIB=32 with (optional)
  # oem_reset_pin: ...            # only if Q16 is wired to a pin (optional)
```

| Platform | Keys |
|---|---|
| `fan` | (the platform itself) |
| `switch` | `plasmawave`, `oem_wifi` |
| `sensor` | `aqi`, `light_level`, `filter_age`, `filter_lifetime`, `filter_remaining`, `air_quality_level` |
| `text_sensor` | `air_quality`, `mode`, `fan_speed`, `error_code` |
| `binary_sensor` | `link` |
| `button` | `refresh` |

Every key is optional. From a lambda, `id(winix).send_attrs("{\"A04\":\"03\"}")` sends an attribute change, `id(winix).send_line(...)` sends a raw line and `id(winix).request_state()` asks for a full report.

### Keeping the OEM module switchable

If Q16 goes to a GPIO instead of GND, the component holds the OEM module in reset itself and can release it on request:

```yaml
winix_bridge:
  id: winix
  uart_id: purifier_uart
  oem_reset_pin:
    number: GPIO20          # D9
    mode:
      output: true
      open_drain: true

switch:
  - platform: winix_bridge
    oem_wifi:
      name: OEM WiFi module
```

While that switch is on, the original module and app are in control: the bridge lets go of its TX pin and only listens. Q16 idles near 5 V, so check the level your pin sees before wiring it to a 3.3 V board.

## Test without hardware

`test/` builds the component as a native program and drives it against a simulated purifier MCU on a pseudo-terminal: the handshake, every command, sensor updates, link loss and recovery, and the saved filter lifetime.

```
cd esphome/test
esphome compile winix-host.yaml
python run_test.py
```

It needs the `esphome` Python package (which brings `aioesphomeapi`) and runs on macOS and Linux.

## Troubleshooting

Watch the log (`esphome logs air-purifier.yaml`, or the Traffic box on the control page). Lines to the purifier show as `-> MCU:` and lines from it as `<- MCU:`.

| What you see | Likely cause |
|---|---|
| Only `-> MCU:` lines, Purifier link off | TX and RX swapped, or the converter's HV side has no 5 V. |
| `<- MCU:` lines that repeat your own `*ICT*…` lines | An echo: the converter's HV side is unpowered, or both data wires are on the same purifier pad. Real replies start with `AT*ICT*`. |
| Replies arrive but commands do nothing | The OEM module is still running. Check Q16 is held low. |
| Board unreachable after flashing | Wrong WiFi details. Join the "Air purifier Fallback Hotspot" network and enter them in the page that opens. |
