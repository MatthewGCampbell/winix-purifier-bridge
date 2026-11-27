#!/usr/bin/env python3
"""UART hunter for Rigol DS1104Z Plus over LAN SCPI (port 5555).

  uart_probe.py scan                 # idle level + activity on CH1-4
  uart_probe.py cap 1 [2 ...] [--tdiv 0.005] [--baud auto] [--invert] [--cycle]
                                     # single-shot capture on CHn, decode 8N1
                                     # --cycle: Korad output off -> arm -> on
  uart_probe.py psu [status|on|off|set V A]   # Korad KA6003P on USB
Decoding is done here from raw sample memory, no scope decode option needed.
"""
import argparse, socket, sys, time

HOST, PORT = "192.168.0.216", 5555
BAUDS = [300, 1200, 2400, 4800, 9600, 14400, 19200, 28800, 38400, 57600,
         74880, 115200, 230400, 250000, 460800, 500000, 921600, 1000000,
         1500000, 2000000, 3000000]


class Scope:
    def __init__(self):
        self.s = socket.create_connection((HOST, PORT), timeout=10)

    def w(self, c):
        self.s.sendall((c + "\n").encode())

    def q(self, c):
        self.w(c)
        buf = b""
        while not buf.endswith(b"\n"):
            buf += self.s.recv(65536)
        return buf.decode().strip()

    def qbin(self, c):
        self.w(c)
        buf = b""
        while len(buf) < 2:
            buf += self.s.recv(65536)
        n = int(buf[1:2])
        while len(buf) < 2 + n:
            buf += self.s.recv(65536)
        total = int(buf[2:2 + n])
        need = 2 + n + total + 1
        while len(buf) < need:
            buf += self.s.recv(1 << 20)
        return buf[2 + n:2 + n + total]

    def fnum(self, c):
        v = float(self.q(c))
        return None if v > 1e30 else v


class Korad:
    PORT = "/dev/cu.usbmodem003A3BB204521"

    def __init__(self):
        import serial
        self.p = serial.Serial(self.PORT, 9600, timeout=0.5)

    def q(self, c):
        self.p.reset_input_buffer(); self.p.write(c.encode()); time.sleep(0.15)
        return self.p.read(64).decode(errors="replace")

    def w(self, c):
        self.p.write(c.encode()); time.sleep(0.15)

    def status(self):
        st = self.q("STATUS?").encode("latin-1")
        on = bool(st and st[0] & 0x40)
        return (f"set {self.q('VSET1?')} V / {self.q('ISET1?')} A, "
                f"out {'ON' if on else 'OFF'}: {self.q('VOUT1?')} V {self.q('IOUT1?')} A")


def setup_channel(sc, ch, vdiv=1.0):
    sc.w(f":CHAN{ch}:DISP ON")
    sc.w(f":CHAN{ch}:COUP DC")
    sc.w(f":CHAN{ch}:SCAL {vdiv}")
    sc.w(f":CHAN{ch}:OFFS {-3 * vdiv}")   # puts 0 V near bottom, ~5 V visible


def scan(sc):
    sc.w(":TRIG:SWE AUTO"); sc.w(":TIM:SCAL 0.002"); sc.w(":RUN")
    for ch in range(1, 5):
        setup_channel(sc, ch)
    time.sleep(1.5)
    print("ch   Vmin    Vmax    Vavg   guess")
    for ch in range(1, 5):
        vmin = sc.fnum(f":MEAS:ITEM? VMIN,CHAN{ch}")
        vmax = sc.fnum(f":MEAS:ITEM? VMAX,CHAN{ch}")
        vavg = sc.fnum(f":MEAS:ITEM? VAVG,CHAN{ch}")
        g = "?"
        if vmax is not None and vmin is not None:
            if vmax < 0.3:
                g = "GND / floating / unconnected"
            elif vmax - vmin < 0.3:
                g = f"steady {vavg:.2f} V (VCC, or idle TX - try cap during boot)"
            else:
                g = "ACTIVITY - likely TX, run cap"
        f = lambda v: "  -- " if v is None else f"{v:6.2f}"
        print(f"{ch}  {f(vmin)}  {f(vmax)}  {f(vavg)}   {g}")


def read_raw(sc, ch):
    sc.w(f":WAV:SOUR CHAN{ch}"); sc.w(":WAV:MODE RAW"); sc.w(":WAV:FORM BYTE")
    pre = sc.q(":WAV:PRE?").split(",")
    pts = int(pre[2]); xinc = float(pre[4])
    yinc, yorig, yref = float(pre[7]), float(pre[8]), float(pre[9])
    data = bytearray()
    step = 250000
    for start in range(1, pts + 1, step):
        sc.w(f":WAV:STAR {start}"); sc.w(f":WAV:STOP {min(start + step - 1, pts)}")
        data += sc.qbin(":WAV:DATA?")
    volts = [(b - yorig - yref) * yinc for b in data]
    return volts, xinc


def runs(bits):
    out, cur, n = [], bits[0], 0
    for b in bits:
        if b == cur:
            n += 1
        else:
            out.append((cur, n)); cur, n = b, 1
    out.append((cur, n))
    return out


def estimate_baud(bits, xinc):
    widths = sorted(n for _, n in runs(bits)[1:-1])
    if not widths:
        return None
    # shortest pulses ~ 1 bit; take the 5th percentile to ignore glitches
    w = widths[max(0, len(widths) // 20)]
    raw = 1 / (w * xinc)
    return min(BAUDS, key=lambda b: abs(b - raw) / b), raw


def decode(bits, xinc, baud):
    spb = 1 / (baud * xinc)
    out, i, n, errs = [], 0, len(bits), 0
    while i < n - 1:
        if bits[i] == 1 and bits[i + 1] == 0:       # falling edge = start bit
            s = i + 1
            if s + int(9.5 * spb) >= n:
                break
            if bits[int(s + 0.5 * spb)] != 0:
                i += 1; continue
            v = 0
            for k in range(8):
                v |= bits[int(s + (1.5 + k) * spb)] << k
            if bits[int(s + 9.5 * spb)] != 1:
                errs += 1
            out.append(v)
            i = int(s + 9.5 * spb)
        else:
            i += 1
    return bytes(out), errs


def cap(sc, chans, tdiv, baud, invert, timeout, cycle=False, maxv=5.5):
    ch = chans[0]                       # trigger source
    for c in chans:
        setup_channel(sc, c)
    sc.w(":TRIG:SWE AUTO"); sc.w(":TIM:SCAL 0.002"); sc.w(":RUN"); time.sleep(1.0)
    vmax = sc.fnum(f":MEAS:ITEM? VMAX,CHAN{ch}") or 0
    level = vmax / 2 if vmax > 0.8 else 1.5
    psu = None
    if cycle:
        psu = Korad()
        vset = float(psu.q("VSET1?"))
        if vset > maxv:
            sys.exit(f"Korad set to {vset} V > {maxv} V limit; fix with 'psu set' or pass --maxv")
        print("PSU:", psu.status())
        psu.w("OUT0"); time.sleep(1.5)
    sc.w(":TRIG:MODE EDGE"); sc.w(f":TRIG:EDG:SOUR CHAN{ch}")
    sc.w(f":TRIG:EDG:SLOP {'POS' if invert else 'NEG'}")
    sc.w(f":TRIG:EDG:LEV {level}")
    sc.w(f":TIM:SCAL {tdiv}"); sc.w(":TIM:OFFS " + str(5 * tdiv))  # trigger near left edge
    sc.w(":ACQ:MDEP AUTO")
    sc.w(":TRIG:SWE SING"); sc.w(":SING")
    time.sleep(0.5)
    msg = f"armed, trig CH{ch} @ {level:.2f} V, {12*tdiv*1e3:.0f} ms window"
    if psu:
        print(msg, "- powering target on"); psu.w("OUT1")
    else:
        print(msg, "- power-cycle / poke the target now")
    t0 = time.time()
    while sc.q(":TRIG:STAT?") != "STOP":
        if time.time() - t0 > timeout:
            print("no trigger (timeout)"); sc.w(":STOP"); return
        time.sleep(0.2)
    for c in chans:
        print(f"\n======== CH{c} ========")
        volts, xinc = read_raw(sc, c)
        print(f"{len(volts)} samples @ {1/xinc/1e6:.1f} MSa/s, {min(volts):.2f}..{max(volts):.2f} V")
        if max(volts) - min(volts) < 0.5:
            print("no swing on this channel"); continue
        th = (max(volts) + min(volts)) / 2
        bits = [int((v > th) != invert) for v in volts]
        if baud == "auto":
            est = estimate_baud(bits, xinc)
            if not est:
                print("no edges captured"); continue
            b, raw = est
            print(f"shortest pulse -> {raw:.0f} baud, using {b}")
        else:
            b = int(baud)
        data, errs = decode(bits, xinc, b)
        print(f"{len(data)} bytes, {errs} framing errors (many errors => wrong baud/idle polarity)")
        print("---- text ----")
        print(data.decode("latin-1").replace("\r", ""))
        print("---- hex ----")
        print(data[:512].hex(" "))


if __name__ == "__main__":
    ap = argparse.ArgumentParser()
    sub = ap.add_subparsers(dest="cmd", required=True)
    sub.add_parser("scan")
    c = sub.add_parser("cap")
    c.add_argument("ch", type=int, nargs="+")
    c.add_argument("--tdiv", type=float, default=0.005)
    c.add_argument("--baud", default="auto")
    c.add_argument("--invert", action="store_true")
    c.add_argument("--timeout", type=float, default=60)
    c.add_argument("--cycle", action="store_true")
    c.add_argument("--maxv", type=float, default=5.5)
    pp = sub.add_parser("psu")
    pp.add_argument("action", nargs="?", default="status", choices=["status", "on", "off", "set"])
    pp.add_argument("vals", nargs="*", type=float)
    a = ap.parse_args()
    if a.cmd == "psu":
        k = Korad()
        if a.action == "on": k.w("OUT1")
        elif a.action == "off": k.w("OUT0")
        elif a.action == "set":
            v, i = a.vals
            k.w(f"VSET1:{v:05.2f}"); k.w(f"ISET1:{i:.3f}")
        print(k.status()); sys.exit()
    sc = Scope()
    if a.cmd == "scan":
        scan(sc)
    else:
        cap(sc, a.ch, a.tdiv, a.baud, a.invert, a.timeout, a.cycle, a.maxv)
