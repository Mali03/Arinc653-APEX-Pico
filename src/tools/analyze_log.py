"""SD kayit dosyasi (log_XXXX.csv) analizi (DR-02, FR-4.5, FR-4.6.12, B5).

Denetlenenler:
  - baslik "tick_us,partition,event,level,action,data", her satir 6 alan
  - tick_us artan sirada, seviye INFO/WARN/ERROR/FATAL
  - P2_PROC SAMPLE kayitlari ~1 Hz, buyuk bosluk yok
  - --uart verilirse: UART'taki her HM olayinin SD'de ERROR kaydi var mi,
    enjeksiyon sira numaralari (seq) birebir eslesiyor mu (B5)

Kullanim:  python tools/analyze_log.py E:/log_0043.csv [--uart run.txt]
Cikis kodu: 0 = tum kriterler saglandi, 1 = basarisiz.
"""

import argparse
import collections
import re
import sys

HEADER = "tick_us,partition,event,level,action,data"
LEVELS = {"INFO", "WARN", "ERROR", "FATAL"}
RE_SEQ = re.compile(r"\bseq=(\d+)")
RE_UART_HM = re.compile(r"\[HM\] P(\d) (\w+) -> (\w+) \(detay=0x[0-9A-F]+, inj=#(\d+)\)")


def parse_sd(text):
    lines = [ln.rstrip("\r") for ln in text.splitlines() if ln.strip()]
    recs, errors = [], []
    if not lines or lines[0] != HEADER:
        errors.append(f"baslik hatali: {lines[0] if lines else '(bos dosya)'!r}")
        body = lines
    else:
        body = lines[1:]
    for n, ln in enumerate(body, start=2):
        f = ln.split(",", 5)
        if len(f) != 6 or not f[0].isdigit():
            errors.append(f"satir {n}: bicim hatali: {ln[:60]!r}")
            continue
        if f[3] not in LEVELS:
            errors.append(f"satir {n}: gecersiz seviye {f[3]!r}")
        recs.append(dict(t=int(f[0]), part=f[1], event=f[2], level=f[3], action=f[4], data=f[5]))
    return recs, errors


def analyze(recs, errors, uart_text=None):
    ok = not errors
    for e in errors[:10]:
        print("HATA:", e)
    print(f"{len(recs)} kayit")
    if not recs:
        return False
    back = [i for i in range(1, len(recs)) if recs[i]["t"] < recs[i - 1]["t"]]
    print(f"sure: {(recs[-1]['t'] - recs[0]['t']) / 1e6:.1f} s, zaman geri gidisi: {len(back)}")
    ok &= not back

    by_level = collections.Counter(r["level"] for r in recs)
    print("seviye:", dict(by_level))
    by_ev = collections.Counter((r["part"], r["event"]) for r in recs if r["level"] != "INFO")
    for (p, ev), c in sorted(by_ev.items()):
        print(f"  {p:<8} {ev:<16} {c}")

    samples = [r["t"] for r in recs if r["event"] == "SAMPLE"]
    if len(samples) > 1:
        gaps = [(b - a) / 1e6 for a, b in zip(samples, samples[1:])]
        rate = (len(samples) - 1) / ((samples[-1] - samples[0]) / 1e6)
        print(f"SAMPLE: {len(samples)} kayit, {rate:.2f} Hz, max aralik {max(gaps):.2f} s")
        ok &= abs(rate - 1.0) <= 0.1

    if uart_text is not None:
        uart_hm = RE_UART_HM.findall(uart_text)
        sd_err = [r for r in recs if r["level"] == "ERROR"]
        uart_seq = sorted(int(s) for *_, s in uart_hm if s != "0")
        sd_seq = sorted(int(m.group(1)) for r in sd_err if (m := RE_SEQ.search(r["data"])) and m.group(1) != "0")
        print(f"B5: UART HM olayi={len(uart_hm)}, SD ERROR kaydi={len(sd_err)}, "
              f"enjeksiyon seq UART={len(uart_seq)} SD={len(sd_seq)}")
        missing = sorted(set(uart_seq) - set(sd_seq))
        if missing:
            print("SD'de olmayan seq:", missing[:20])
        ok &= len(uart_hm) == len(sd_err) and uart_seq == sd_seq

    print("\nSONUC:", "GECTI" if ok else "KALDI")
    return ok


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("sd_log")
    ap.add_argument("--uart", help="ayni kosunun UART kaydi (B5 karsilastirmasi)")
    a = ap.parse_args(argv)
    with open(a.sd_log, encoding="ascii", errors="replace") as f:
        recs, errors = parse_sd(f.read())
    uart = None
    if a.uart:
        with open(a.uart, "rb") as f:
            uart = f.read().decode("ascii", "replace")
    return 0 if analyze(recs, errors, uart) else 1


if __name__ == "__main__":
    sys.exit(main())
