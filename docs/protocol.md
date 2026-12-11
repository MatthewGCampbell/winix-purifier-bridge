# Serial protocol (115200 8N1, ASCII, 5 V logic)

The link between the purifier's main MCU and its WiFi module (I&C Technology WFM60-SFP201). Both bridges in this repo speak it in place of that module.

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
- **After a power-up,** the MCU's first A220 reports `"S07":"1.0","S08":"0"` as a warm-up placeholder. Both bridges normalise S07 to `"01"`.
- **The purifier keeps its mode, fan and plasma settings** across a power cycle.

## Behaviour worth knowing

- **Every change is answered with a full A210** within a few milliseconds, so neither bridge guesses the new state: it waits for the report.
- **A240 (filter lifetime, versions) is only sent when the purifier itself boots.** Both bridges store it (EEPROM on the UNO R4, flash preferences on the ESP32) and fall back to 6480 h until one has been seen. Requests for it while the MCU is running are ignored; `DEVICEREADY`, `CONNECT OK`, `DISCONNECTED` then `CONNECT OK`, A241 and A242 were all tried.
- **A220** is a sensors-only update (S07 / S08 / S14). The bridges merge A210, A220, A230 and A240 into one state.
- **In auto mode, A04 shows the speed the purifier picked.**
- **The OEM module must be kept quiet.** It shares the MCU RX line, so while it runs it talks over the bridge. Its RESETn is the single leg of Q16: hold that low (an output pin, or a permanent link to GND).
- **Restart detection:** the bridges ask for state every 30 s while the purifier answers, and re-send the boot handshake every 3 s while it is silent. Junk on the MCU TX line followed by 1.5 s of quiet (a power edge) also triggers a new handshake.
