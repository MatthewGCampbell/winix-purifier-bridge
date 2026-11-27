#!/usr/bin/env python3
"""Live UART finder: move scope probe CH1 from pad to pad, get a Mac alert when
a pad carries UART-looking data.

  python3 ~/uart_watch.py            # passive: wait for traffic on each pad
  python3 ~/uart_watch.py --cycle    # also power-cycle the Korad once per new
                                     # 3.3 V-ish pad to catch boot chatter
Ctrl-C to quit. Uses uart_probe.py (same folder) for scope/PSU access.
"""
import argparse, subprocess, sys, time
from collections import Counter
sys.path.insert(0, __import__("os").path.dirname(__file__))
import uart_probe as u

CH = 1


def notify(title, msg, sound="Glass"):
    msg = msg.replace('"', "'").replace("\\", "/")[:200]
    subprocess.run(["osascript", "-e",
                    f'display notification "{msg}" with title "{title}" sound name "{sound}"'],
                   check=False)


def level(sc):
    """Quick look at the probe in AUTO sweep: (vmin, vmax) or None."""
    sc.w(":TRIG:SWE AUTO"); sc.w(":TIM:SCAL 0.005"); sc.w(":TIM:OFFS 0"); sc.w(":RUN")
    time.sleep(0.6)
    a = sc.fnum(f":MEAS:ITEM? VMIN,CHAN{CH}")
    b = sc.fnum(f":MEAS:ITEM? VMAX,CHAN{CH}")
    return None if a is None or b is None else (a, b)


def describe(lv):
    if lv is None:
        return "?", "no reading"
    lo, hi = lv
    if hi < 0.4:
        return "low", f"flat {hi:.2f} V  (GND, or line held low)"
    if hi - lo < 0.4:
        return "high", f"flat {hi:.2f} V  (VCC, or idle UART line - waiting for traffic)"
    return "toggle", f"{lo:.2f}..{hi:.2f} V  ACTIVITY"


def clean_bits(volts):
    hi = max(volts); lo = min(volts)
    t_lo, t_hi = lo + 0.3 * (hi - lo), lo + 0.7 * (hi - lo)
    b, s = [], 1 if volts[0] > (hi + lo) / 2 else 0
    for v in volts:
        if s and v < t_lo: s = 0
        elif not s and v > t_hi: s = 1
        b.append(s)
    # merge glitches (< 3 samples) into neighbours
    runs = []
    for lv, n in u.runs(b):
        if runs and (n < 3 or runs[-1][0] == lv):
            runs[-1] = (runs[-1][0], runs[-1][1] + n)
        else:
            runs.append((lv, n))
    out = []
    for lv, n in runs:
        out.extend([lv] * n)
    return out, runs


def analyse(volts, xinc):
    """Return (is_uart, baud, data, errs, why)."""
    if max(volts) - min(volts) < 0.8:
        return False, None, b"", 0, "no swing"
    bits, runs = clean_bits(volts)
    lows = [n for lv, n in runs[1:-1] if lv == 0]
    if len(lows) < 4:
        return False, None, b"", 0, f"only {len(lows)} low pulses"
    if runs[-1][0] == 0 and runs[-1][1] * xinc > 0.05:
        return False, None, b"", 0, "line rests LOW (not idle-high UART)"
    # bit time = most common short pulse width
    shortest = sorted(n for _, n in runs[1:-1])[max(0, len(runs) // 20)]
    raw = 1 / (shortest * xinc)
    baud = min(u.BAUDS, key=lambda b: abs(b - raw) / b)
    spb = 1 / (baud * xinc)
    if spb < 4:
        return False, baud, b"", 0, f"sample rate too low for ~{baud} baud"
    # UART low pulses are 1..9 whole bits
    good = sum(1 for n in lows if n / spb <= 9.6 and abs(n / spb - round(n / spb)) < 0.25)
    fit = good / len(lows)
    data, errs = u.decode(bits, xinc, baud)
    ok = fit > 0.85 and len(data) >= 2 and errs <= max(1, len(data) // 10)
    why = f"{baud} baud, {fit*100:.0f}% pulses bit-aligned, {len(data)} bytes, {errs} framing errs"
    return ok, baud, data, errs, why


def capture(sc, window, timeout, psu=None):
    tdiv = window / 12
    sc.w(":RUN"); time.sleep(0.3)
    # only accepted while running; keep >= ~5 MSa/s so 115200 baud decodes
    sc.w(":ACQ:MDEP " + ("12000000" if window > 0.5 else "1200000"))
    sc.w(":TRIG:MODE EDGE"); sc.w(f":TRIG:EDG:SOUR CHAN{CH}"); sc.w(":TRIG:EDG:SLOP NEG")
    sc.w(":TRIG:EDG:LEV 1.2")
    sc.w(f":TIM:SCAL {tdiv}"); sc.w(f":TIM:OFFS {5 * tdiv}")
    sc.w(":TRIG:SWE SING"); sc.w(":SING"); time.sleep(0.4)
    if psu:
        psu.w("OUT1")
    t0 = time.time()
    while sc.q(":TRIG:STAT?") != "STOP":
        if time.time() - t0 > timeout:
            sc.w(":STOP")
            return None
        time.sleep(0.15)
    time.sleep(0.5)                    # let the scope finish storing the capture
    for _ in range(3):
        volts, xinc = u.read_raw(sc, CH)
        if volts:
            return volts, xinc
        time.sleep(1)
    return None


def show(data):
    txt = "".join(chr(c) if 32 <= c < 127 or c in (10, 13) else "." for c in data)
    return txt.replace("\r", "")


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--cycle", action="store_true",
                    help="power-cycle target once per new high pad to catch boot output")
    ap.add_argument("--window", type=float, default=0.24, help="capture length, s")
    ap.add_argument("--wait", type=float, default=4, help="seconds to wait for traffic per try")
    ap.add_argument("--maxv", type=float, default=5.5)
    a = ap.parse_args()

    sc = u.Scope()
    u.setup_channel(sc, CH)
    for c in (2, 3, 4):
        sc.w(f":CHAN{c}:DISP OFF")
    psu = None
    if a.cycle:
        psu = u.Korad()
        if float(psu.q("VSET1?")) > a.maxv:
            sys.exit("Korad setpoint above --maxv, refusing to power-cycle")
        print("PSU:", psu.status())

    print("watching CH1 - move the probe; Ctrl-C to stop\n")
    notify("UART watch", "Started - move probe CH1 between pads", "Pop")
    last_kind, cycled_here, found = None, False, set()
    while True:
        kind, desc = describe(level(sc))
        if kind == "?":
            continue
        if kind != last_kind:
            print(f"[{time.strftime('%H:%M:%S')}] probe: {desc}")
            if kind == "low":            # probe lifted / moved: next high pin is new
                cycled_here = False
            last_kind = kind
        if kind == "low" or kind == "?":
            time.sleep(0.5)
            continue
        use_psu = None
        if psu and kind == "high" and not cycled_here:
            print("   power-cycling target to catch boot output...")
            psu.w("OUT0"); time.sleep(1.5)
            use_psu, cycled_here = psu, True
        cap = capture(sc, a.window if not use_psu else max(a.window, 2.4),
                      a.wait if not use_psu else 8, use_psu)
        if cap is None:
            if use_psu:
                print(f"[{time.strftime('%H:%M:%S')}] no traffic in 8 s after power-on - "
                      "not an active line at boot (VCC, or a quiet RX)")
            continue
        volts, xinc = cap
        ok, baud, data, errs, why = analyse(volts, xinc)
        stamp = time.strftime('%H:%M:%S')
        if ok:
            print(f"[{stamp}] *** UART-like: {why}")
            print("    text:", show(data)[:300])
            print("    hex :", data[:64].hex(" "))
            key = (baud, data[:8])
            if key not in found:
                found.add(key)
                notify(f"UART found @ {baud} baud", show(data)[:120] or data[:24].hex(" "))
        else:
            print(f"[{stamp}] edges seen, not UART-like: {why}")


if __name__ == "__main__":
    try:
        main()
    except KeyboardInterrupt:
        print("\nstopped")
