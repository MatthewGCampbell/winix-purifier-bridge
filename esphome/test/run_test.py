#!/usr/bin/env python3
"""End-to-end test of the winix_bridge ESPHome component, with no hardware.

Runs the component as a native program (ESPHome "host" build of winix-host.yaml)
with its UART attached to a pseudo-terminal. This script plays the purifier's
MCU on the other end of that terminal, and plays Home Assistant over the native
API, then checks both sides against what the Arduino sketch did.

    cd esphome/test
    ../.venv/bin/esphome compile winix-host.yaml
    ../.venv/bin/python run_test.py
"""

import asyncio
import os
from pathlib import Path
import pty
import re
import subprocess
import sys
import time
import tty

from aioesphomeapi import APIClient

HERE = Path(__file__).resolve().parent
RUN = HERE / ".run"
PROGRAM = HERE / ".esphome/build/winix-host-test/.pioenvs/winix-host-test/program"
API_PORT = 6153

results = []


def check(name, ok, detail=""):
    results.append(ok)
    print(f"  {'PASS' if ok else 'FAIL'}  {name}" + (f"   [{detail}]" if detail and not ok else ""))


class FakeMcu:
    """The purifier's main MCU, as observed on the real unit with the scope."""

    def __init__(self, loop):
        self.master, self.slave = pty.openpty()
        tty.setraw(self.master)
        tty.setraw(self.slave)
        os.set_blocking(self.master, False)
        self.alive = True
        self.pairing = False  # after SMODE: answer DEVICEREADY but don't go on to MIB
        self.fresh_boot = True  # A240 and the "1.0" A220 are only sent after an MCU boot
        self.p01 = "6480"
        self.attrs = {
            "A02": "1", "A03": "02", "A04": "02", "A05": "01", "A07": "1",
            "A21": "120", "S07": "01", "S08": "12", "S14": "220",
        }
        self.rx = []  # every line the "WiFi module" (the component) sent us
        self.buf = b""
        loop.add_reader(self.master, self._readable)

    @property
    def port(self):
        return os.ttyname(self.slave)

    def send(self, line):
        os.write(self.master, line.encode() + b"\r")

    def send_raw(self, data):
        os.write(self.master, data)

    def json(self, keys=None):
        items = self.attrs.items() if keys is None else [(k, self.attrs[k]) for k in keys]
        return "{" + ",".join(f'"{k}":"{v}"' for k, v in items) + "}"

    def send_state(self):
        self.send("AT*ICT*AWS_SEND=A210 " + self.json())

    def _readable(self):
        try:
            self.buf += os.read(self.master, 4096)
        except BlockingIOError:
            return
        while b"\n" in self.buf:
            raw, self.buf = self.buf.split(b"\n", 1)
            line = raw.rstrip(b"\r").decode(errors="replace")
            if line:
                self.rx.append(line)
                if self.alive:
                    self._handle(line)

    def _handle(self, line):
        if line == "*ICT*DEVICEREADY":
            self.send("AT*ICT*MCU_READY=1.0.2")
        elif line == "*ICT*MCU_READY:OK":
            if not self.pairing:
                self.send("AT*ICT*MIB=32")
        elif line == "*ICT*AWS_IND:CONNECT OK":
            self.pairing = False
            if self.fresh_boot:
                self.fresh_boot = False
                self.send(f'AT*ICT*AWS_SEND=A240 {{"P01":"{self.p01}","P04":"60","V01":"7596","V02":"1.0.2"}}')
                self.send('AT*ICT*AWS_SEND=A220 {"S07":"1.0","S08":"0","S14":"220"}')
        elif line == "*ICT*AWS_RECV:A212 0":
            self.send_state()
        elif m := re.fullmatch(r"\*ICT\*AWS_RECV:A211 (\d+) (\{.*\})", line):
            if int(m.group(1)) != len(m.group(2)):
                return  # a real MCU would drop a bad length; the test then fails on the missing state
            for key, value in re.findall(r'"(\w+)":"([^"]*)"', m.group(2)):
                self.attrs[key] = value
                if key == "A04":
                    self.attrs["A03"] = "02"  # choosing a speed switches to manual
                    if value == "06":
                        self.attrs["A07"] = "0"  # sleep also turns plasma off
            self.send_state()

    def clear(self):
        self.rx.clear()


class Ha:
    """Home Assistant's side: the ESPHome native API."""

    def __init__(self):
        self.client = APIClient("127.0.0.1", API_PORT, None)
        self.keys = {}
        self.states = {}
        self.services = {}

    async def connect(self):
        for _ in range(50):
            try:
                await self.client.connect(login=True)
                break
            except Exception:  # noqa: BLE001 - program still starting
                await asyncio.sleep(0.2)
        else:
            raise RuntimeError("could not reach the host program's API")
        entities, services = await self.client.list_entities_services()
        self.keys = {e.name or "(device)": e.key for e in entities}
        self.by_key = {e.key: (e.name or "(device)") for e in entities}
        self.entities = {e.name or "(device)": e for e in entities}
        self.services = {s.name: s for s in services}
        self.client.subscribe_states(self._on_state)

    def _on_state(self, state):
        self.states[self.by_key.get(state.key, state.key)] = state

    def value(self, name):
        state = self.states.get(name)
        if state is None or getattr(state, "missing_state", False):
            return None
        return state.state

    def preset(self):
        state = self.states.get("(device)")
        return None if state is None else state.preset_mode


async def until(predicate, timeout=3.0):
    end = time.monotonic() + timeout
    while time.monotonic() < end:
        if predicate():
            return True
        await asyncio.sleep(0.02)
    return predicate()


def start_program(log_name):
    log = open(RUN / log_name, "w")
    return subprocess.Popen([str(PROGRAM)], cwd=HERE, stdout=log, stderr=subprocess.STDOUT,
                            env={**os.environ, "ESPHOME_PREFDIR": str(RUN / "prefs")})


async def main():
    if not PROGRAM.exists():
        sys.exit(f"build it first: ../.venv/bin/esphome compile winix-host.yaml  (missing {PROGRAM})")
    RUN.mkdir(exist_ok=True)
    (RUN / "prefs").mkdir(exist_ok=True)
    for old in (RUN / "prefs").glob("*"):
        old.unlink()

    mcu = FakeMcu(asyncio.get_running_loop())
    link = Path("/tmp/winix-fake-mcu")  # ESPHome only accepts a /dir/name port path
    link.unlink(missing_ok=True)
    link.symlink_to(mcu.port)

    proc = start_program("program-1.log")
    ha = Ha()
    try:
        await ha.connect()

        print("1. Boot handshake")
        await until(lambda: ha.value("Purifier link") is True and ha.value("AQI") == 12, 5)
        want = ["*ICT*DEVICEREADY", "*ICT*MCU_READY:OK", "*ICT*MIB:OK 7596", "*ICT*ASSOCIATED:0",
                "*ICT*AWS_IND:MQTT OK", "*ICT*AWS_IND:SUBSCRIBE OK", "*ICT*AWS_IND:CONNECT OK",
                "*ICT*AWS_RECV:A212 0"]
        check("module start-up lines, in the sketch's order", mcu.rx[:8] == want, mcu.rx[:10])
        acks = mcu.rx[8:]
        check("each AWS_SEND acked with AWS_SEND:OK + AWS_IND:SEND OK (A240, A220, A210)",
              acks == ["*ICT*AWS_SEND:OK", "*ICT*AWS_IND:SEND OK"] * 3, acks)
        check("purifier link on", ha.value("Purifier link") is True)
        check("fan on, preset medium", ha.value("(device)") is True and ha.preset() == "medium", ha.states.get("(device)"))
        check("fan offers the six presets", list(ha.entities["(device)"].supported_preset_modes) ==
              ["auto", "low", "medium", "high", "turbo", "sleep"], ha.entities["(device)"].supported_preset_modes)
        check("PlasmaWave on", ha.value("PlasmaWave") is True)
        check("OEM WiFi module off", ha.value("OEM WiFi module") is False)
        check("AQI 12", ha.value("AQI") == 12, ha.value("AQI"))
        check("light level 220", ha.value("Light level") == 220)
        check("filter age 120 h", ha.value("Filter age") == 120)
        check("filter lifetime 6480 h", ha.value("Filter lifetime") == 6480)
        check("filter remaining 99 %", ha.value("Filter remaining") == 99, ha.value("Filter remaining"))
        check("air quality 'Good' (S07 '1.0' normalised)", ha.value("Air quality") == "Good", ha.value("Air quality"))
        check("air quality level (A05) 1", ha.value("Air quality level (A05)") == 1)
        check("mode 'Manual', fan speed 'Medium'", ha.value("Mode") == "Manual" and ha.value("Fan speed") == "Medium",
              (ha.value("Mode"), ha.value("Fan speed")))

        print("2. Fan and PlasmaWave commands")
        fan = ha.keys["(device)"]
        mcu.clear()
        ha.client.fan_command(fan, preset_mode="high")
        await until(lambda: ha.preset() == "high")
        check("preset high sends the cloud's exact line", mcu.rx[:1] == ['*ICT*AWS_RECV:A211 12 {"A04":"03"}'], mcu.rx)
        check("state follows the MCU's report: high", ha.preset() == "high", ha.preset())

        mcu.clear()
        ha.client.fan_command(fan, preset_mode="sleep")
        await until(lambda: ha.preset() == "sleep" and ha.value("PlasmaWave") is False)
        check("preset sleep -> A04 06", mcu.rx[:1] == ['*ICT*AWS_RECV:A211 12 {"A04":"06"}'], mcu.rx)
        check("sleep reported, PlasmaWave follows the purifier (off)",
              ha.preset() == "sleep" and ha.value("PlasmaWave") is False)
        check("fan speed text 'Sleep'", ha.value("Fan speed") == "Sleep", ha.value("Fan speed"))

        mcu.clear()
        ha.client.fan_command(fan, preset_mode="auto")
        await until(lambda: ha.preset() == "auto")
        check("preset auto -> A03 01", mcu.rx[:1] == ['*ICT*AWS_RECV:A211 12 {"A03":"01"}'], mcu.rx)
        check("auto reported", ha.preset() == "auto")
        check("mode text 'Auto'", ha.value("Mode") == "Auto", ha.value("Mode"))

        for preset, code in (("low", "01"), ("medium", "02"), ("turbo", "05")):
            mcu.clear()
            ha.client.fan_command(fan, preset_mode=preset)
            await until(lambda p=preset: ha.preset() == p)
            check(f"preset {preset} -> A04 {code}",
                  mcu.rx[:1] == [f'*ICT*AWS_RECV:A211 12 {{"A04":"{code}"}}'] and ha.preset() == preset, mcu.rx)

        mcu.clear()
        ha.client.fan_command(fan, state=False)
        await until(lambda: ha.value("(device)") is False)
        check("turn off -> A02 0", mcu.rx[:1] == ['*ICT*AWS_RECV:A211 11 {"A02":"0"}'] and ha.value("(device)") is False, mcu.rx)

        mcu.clear()
        ha.client.fan_command(fan, state=True, preset_mode="high")
        await until(lambda: ha.value("(device)") is True and ha.preset() == "high")
        check("turn on with preset -> A02 1 then A04 03",
              [l for l in mcu.rx if "A211" in l] == ['*ICT*AWS_RECV:A211 11 {"A02":"1"}', '*ICT*AWS_RECV:A211 12 {"A04":"03"}'], mcu.rx)

        mcu.clear()
        ha.client.switch_command(ha.keys["PlasmaWave"], True)
        await until(lambda: ha.value("PlasmaWave") is True)
        check("PlasmaWave on -> A07 1", mcu.rx[:1] == ['*ICT*AWS_RECV:A211 11 {"A07":"1"}'] and ha.value("PlasmaWave") is True, mcu.rx)
        mcu.clear()
        ha.client.switch_command(ha.keys["PlasmaWave"], False)
        await until(lambda: ha.value("PlasmaWave") is False)
        check("PlasmaWave off -> A07 0", mcu.rx[:1] == ['*ICT*AWS_RECV:A211 11 {"A07":"0"}'] and ha.value("PlasmaWave") is False, mcu.rx)

        print("3. Refresh, raw actions, front-panel changes, errors")
        mcu.clear()
        ha.client.button_command(ha.keys["Refresh state"])
        await until(lambda: "*ICT*AWS_RECV:A212 0" in mcu.rx)
        check("refresh button -> A212", mcu.rx[:1] == ["*ICT*AWS_RECV:A212 0"], mcu.rx)

        mcu.clear()
        await ha.client.execute_service(ha.services["send_raw"], {"attrs": '{"A04":"01","A07":"1"}'})
        await until(lambda: ha.preset() == "low" and ha.value("PlasmaWave") is True)
        check("send_raw action -> A211 with the right length",
              mcu.rx[:1] == ['*ICT*AWS_RECV:A211 22 {"A04":"01","A07":"1"}'] and ha.preset() == "low", mcu.rx)
        mcu.clear()
        await ha.client.execute_service(ha.services["send_line"], {"line": "*ICT*AWS_IND:MQTT OK"})
        await until(lambda: bool(mcu.rx))
        check("send_line action passes the line through", mcu.rx[:1] == ["*ICT*AWS_IND:MQTT OK"], mcu.rx)

        mcu.attrs.update({"A02": "1", "A03": "02", "A04": "05", "A07": "0", "A21": "3240"})
        mcu.clear()
        mcu.send_state()  # someone pressed buttons on the purifier
        await until(lambda: ha.preset() == "turbo")
        check("front-panel change shows up (turbo, plasma off, filter 50 %)",
              ha.preset() == "turbo" and ha.value("PlasmaWave") is False and ha.value("Filter remaining") == 50,
              (ha.preset(), ha.value("Filter remaining")))
        mcu.send('AT*ICT*AWS_SEND=A220 {"S07":"03","S08":"151","S14":"7"}')
        await until(lambda: ha.value("Air quality") == "Poor")
        check("A220 sensor update (Poor, AQI 151, light 7)",
              ha.value("Air quality") == "Poor" and ha.value("AQI") == 151 and ha.value("Light level") == 7)
        mcu.send('AT*ICT*AWS_SEND=A230 {"E01":"02"}')
        await until(lambda: ha.value("Error code (E01)") == "02")
        check("A230 error code", ha.value("Error code (E01)") == "02", ha.value("Error code (E01)"))
        mcu.clear()
        mcu.send("AT*ICT*FOO=1")
        await until(lambda: bool(mcu.rx))
        check("unknown request gets a generic ack", mcu.rx[:1] == ["*ICT*FOO:OK"], mcu.rx)
        mcu.clear()
        mcu.send("garbage that is not a command")
        await asyncio.sleep(0.3)
        check("non-protocol text is ignored", mcu.rx == [], mcu.rx)

        print("4. Purifier power cycle")
        mcu.alive = False  # purifier unplugged
        mcu.clear()
        ha.client.button_command(ha.keys["Refresh state"])
        t0 = time.monotonic()
        await until(lambda: ha.value("Purifier link") is False, 5)
        took = time.monotonic() - t0
        check("link goes off ~3 s after an unanswered request", ha.value("Purifier link") is False and 2.5 < took < 4.0, f"{took:.1f}s")
        mcu.clear()
        await asyncio.sleep(6.5)
        retries = mcu.rx.count("*ICT*DEVICEREADY")
        check("while down: full re-handshake attempt every 3 s", retries == 2 and mcu.rx.count("*ICT*AWS_RECV:A212 0") == 2, mcu.rx)

        mcu.send_raw(b"\x00\x00\xff")  # power edge shows up as junk bytes
        mcu.attrs.update({"A04": "02", "A07": "1"})
        mcu.fresh_boot = True
        mcu.alive = True
        mcu.clear()
        t0 = time.monotonic()
        await until(lambda: ha.value("Purifier link") is True, 5)
        took = time.monotonic() - t0
        check("link back after the power edge", ha.value("Purifier link") is True and took < 3.5, f"{took:.1f}s")
        check("re-handshake starts with DEVICEREADY", mcu.rx[:1] == ["*ICT*DEVICEREADY"], mcu.rx[:3])
        await until(lambda: ha.preset() == "medium")
        check("state restored after reboot (medium, plasma on)", ha.preset() == "medium" and ha.value("PlasmaWave") is True)

        print("5. MCU-initiated flows")
        mcu.clear()
        mcu.send("AT*ICT*AWS_SEND=A102 {}")
        await until(lambda: "*ICT*AWS_RECV:A212 0" in mcu.rx)
        check("A102 (WiFi disconnect): acks, DISCONNECTED, then re-handshake",
              mcu.rx[:4] == ["*ICT*AWS_SEND:OK", "*ICT*AWS_IND:SEND OK", "*ICT*AWS_IND:DISCONNECTED", "*ICT*DEVICEREADY"], mcu.rx)
        await asyncio.sleep(0.5)

        mcu.clear()
        mcu.pairing = True
        mcu.send("AT*ICT*SMODE=1")  # long-press WI-FI on the purifier
        await until(lambda: "*ICT*AWS_RECV:A212 0" in mcu.rx, 4)
        seq = [l for l in mcu.rx if "AWS_SEND" not in l and "SEND OK" not in l]
        ok = (seq[:5] == ["*ICT*SMODE:OK", "*ICT*DEVICEREADY", "*ICT*MCU_READY:OK", "*ICT*AP_STARTED:OK", "*ICT*AP_STOPED:OK"]
              and seq[5] == "*ICT*ASSOCIATED:0"
              and re.fullmatch(r"\*ICT\*IPALLOCATED:\d+\.\d+\.\d+\.\d+ 255\.255\.255\.0 0\.0\.0\.0 0\.0\.0\.0", seq[6])
              and seq[7:9] == ["*ICT*AWS_IND:CONNECT OK", "*ICT*AWS_RECV:A212 0"])
        check("pairing request (SMODE): fake AP start/stop sequence", bool(ok), seq)

        print("6. OEM WiFi module hand-back")
        await asyncio.sleep(0.5)
        mcu.clear()
        ha.client.switch_command(ha.keys["OEM WiFi module"], True)
        await until(lambda: ha.value("OEM WiFi module") is True)
        mcu.attrs["A04"] = "03"
        mcu.send_state()  # MCU talking to the OEM module; we only listen
        await until(lambda: ha.preset() == "high")
        ha.client.fan_command(fan, preset_mode="low")
        await asyncio.sleep(4)
        check("OEM on: switch on, nothing at all sent to the MCU (no acks, polls or commands)",
              ha.value("OEM WiFi module") is True and mcu.rx == [], mcu.rx)
        check("OEM on: still listening - state keeps updating", ha.preset() == "high", ha.preset())
        mcu.clear()
        ha.client.switch_command(ha.keys["OEM WiFi module"], False)
        await until(lambda: ha.value("Purifier link") is True and "*ICT*AWS_RECV:A212 0" in mcu.rx, 3)
        check("OEM off: takes over again with DEVICEREADY",
              ha.value("OEM WiFi module") is False and mcu.rx[:1] == ["*ICT*DEVICEREADY"], mcu.rx[:3])

        print("7. Filter lifetime survives a restart")
        mcu.p01 = "4320"
        mcu.send('AT*ICT*AWS_SEND=A240 {"P01":"4320","P04":"60","V01":"7596","V02":"1.0.2"}')
        await until(lambda: ha.value("Filter lifetime") == 4320)
        check("new A240 lifetime published", ha.value("Filter lifetime") == 4320, ha.value("Filter lifetime"))
        await asyncio.sleep(1.5)  # let the preference write reach disk
        await ha.client.disconnect()
        proc.terminate()
        proc.wait(5)

        mcu.fresh_boot = False  # the purifier did not reboot, so it will NOT resend A240
        mcu.clear()
        proc = start_program("program-2.log")
        ha = Ha()
        await ha.connect()
        await until(lambda: ha.value("Purifier link") is True and ha.value("Filter lifetime") is not None, 5)
        check("after restart: lifetime 4320 from flash, not the 6480 default",
              ha.value("Filter lifetime") == 4320, ha.value("Filter lifetime"))
        log1 = (RUN / "program-1.log").read_text(errors="replace")
        log2 = (RUN / "program-2.log").read_text(errors="replace")
        check("first run logged the default, second run logged the load",
              "No saved A240" in log1 and "Loaded filter lifetime from flash: 4320" in log2)
        await ha.client.disconnect()
    finally:
        proc.terminate()
        try:
            proc.wait(5)
        except subprocess.TimeoutExpired:
            proc.kill()

    print(f"\n{sum(results)}/{len(results)} checks passed")
    sys.exit(0 if all(results) else 1)


if __name__ == "__main__":
    asyncio.run(main())
