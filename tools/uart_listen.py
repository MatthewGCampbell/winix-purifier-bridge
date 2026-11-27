#!/usr/bin/env python3
"""Listen on one or more scope channels carrying known UART lines and print
every decoded burst. Never touches the bench supply.

  python3 ~/uart_listen.py                       # CH1 only
  python3 ~/uart_listen.py --ch 1 2 --trig 2 --label 1=WIFI-TX 2=MCU-TX
Trigger point sits mid-window so traffic just before the trigger is kept.
Ctrl-C to stop.
"""
import argparse, sys, time, os
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import uart_probe as u, uart_watch as w

ap = argparse.ArgumentParser()
ap.add_argument("--baud", type=int, default=115200)
ap.add_argument("--window", type=float, default=0.48)
ap.add_argument("--ch", type=int, nargs="+", default=[1])
ap.add_argument("--trig", type=int, default=None, help="trigger channel (default first --ch)")
ap.add_argument("--label", nargs="*", default=[], help="e.g. 1=WIFI-TX 2=MCU-TX")
a = ap.parse_args()
trig = a.trig or a.ch[0]
labels = dict(l.split("=", 1) for l in a.label)
name = lambda c: labels.get(str(c), f"CH{c}")

sc = u.Scope()
for c in a.ch:
    u.setup_channel(sc, c)
for c in range(1, 5):
    if c not in a.ch:
        sc.w(f":CHAN{c}:DISP OFF")
sc.w(":TRIG:SWE AUTO"); sc.w(":RUN"); time.sleep(0.5)
# valid depths: 1 ch 1.2M, 2 ch 600k (keeps ~1.25 MSa/s+ over 480 ms and fast readback)
sc.w(":ACQ:MDEP " + ("1200000" if len(a.ch) == 1 else "600000")); time.sleep(0.3)
tdiv = a.window / 12
sc.w(":TRIG:MODE EDGE"); sc.w(f":TRIG:EDG:SOUR CHAN{trig}")
sc.w(":TRIG:EDG:SLOP NEG"); sc.w(":TRIG:EDG:LEV 2.0")
sc.w(f":TIM:SCAL {tdiv}"); sc.w(":TIM:OFFS 0")         # trigger at centre
print(f"listening {', '.join(name(c) for c in a.ch)} @ {a.baud}, trigger on {name(trig)}, "
      f"{a.window*1e3:.0f} ms window", flush=True)
w.notify("UART listen", "Ready", "Pop")
n = 0
while True:
    sc.w(":TRIG:SWE SING"); sc.w(":SING"); time.sleep(0.2)
    while sc.q(":TRIG:STAT?") != "STOP":
        time.sleep(0.1)
    t = time.strftime("%H:%M:%S")
    time.sleep(1.5)                    # let the scope finish storing before RAW readback
    n += 1
    print(f"[{t}] #{n}", flush=True)
    summary = []
    for c in a.ch:
        v = []
        for _ in range(6):
            try:
                v, x = u.read_raw(sc, c)
            except Exception as e:
                print(f"    read error: {e}", flush=True)
            if v:
                break
            time.sleep(0.7)
        if not v:
            print(f"  {name(c)}: readback empty", flush=True); continue
        if max(v) - min(v) < 1:
            print(f"  {name(c)}: (quiet)", flush=True); continue
        bits = [int(s_ > 2.0) for s_ in v]
        data, errs = u.decode(bits, x, a.baud)
        txt = w.show(data.replace(b"\r\n", b"\n").replace(b"\r", b"\n")).strip()
        print(f"  {name(c)}: {len(data)} bytes, {errs} framing errs", flush=True)
        for line in filter(None, (l.strip() for l in txt.splitlines())):
            print(f"      {line}", flush=True)
        if txt:
            summary.append(f"{name(c)}: {txt.splitlines()[0][:60]}")
    w.notify(f"UART #{n}", " | ".join(summary) or "burst", "Tink")
