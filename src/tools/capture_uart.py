"""UART ciktisini belirli sure kaydeder; istenen anlarda konsol komutu gonderir.

Kullanim:  python tools/capture_uart.py COM4 110 --out run.txt --cmd 50:timing --cmd 105:timing
           --cmd <saniye>:<komut>  (birden cok verilebilir; ornek: 108:health)
"""

import argparse
import sys
import time

import serial


def capture(port, secs, cmds, baud=115200):
    cmds = sorted(cmds)
    s = serial.Serial(port, baud, timeout=0.05)
    buf = bytearray()
    t0 = time.time()
    while time.time() - t0 < secs:
        if cmds and time.time() - t0 >= cmds[0][0]:
            s.write((cmds.pop(0)[1] + "\r").encode())
        buf.extend(s.read(4096))
    s.close()
    return bytes(buf.replace(b"\x00", b""))


def parse_cmd(text):
    at, _, cmd = text.partition(":")
    return float(at), cmd


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("port")
    ap.add_argument("seconds", type=float)
    ap.add_argument("--out", required=True)
    ap.add_argument("--cmd", action="append", type=parse_cmd, default=[])
    a = ap.parse_args(argv)
    data = capture(a.port, a.seconds, a.cmd)
    with open(a.out, "wb") as f:
        f.write(data)
    print(f"{len(data)} bayt -> {a.out}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
