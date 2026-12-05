"""UART kaydindan zamanlama ve dayaniklilik analizi (FR-4.2, NFR-P-01..05, NFR-E).

Girdi: tools/capture_uart.py ile alinmis ham UART kaydi (icinde en az bir
"timing" raporu olmali). Denetlenenler:
  - son timing raporu: major frame sayisi >= --min-major (NFR-P-05),
    her partition icin pencere baslangic sapmasi max <= --jitter-us,
    >100 us pencere sayisi 0, sure asimi 0 (--allow-overruns ile atlanir),
    gecis suresi <= --switch-us, kacirilan alarm 0 (NFR-P-01/02)
  - CSV ornekleri: 100 Hz (10 ms aralik), kayip ornek, satir uzunlugu <= 80 B (NFR-P-03)
  - "durum" satirlari: UART/klog atilan 0; beklenmeyen yeniden acilis / FATAL yok

Kullanim:  python tools/analyze_timing.py run.txt [--min-major 1000] [--allow-overruns]
Cikis kodu: 0 = tum kriterler saglandi, 1 = basarisiz.
"""

import argparse
import re
import statistics
import sys

RE_CSV = re.compile(r"^\[\s*(\d+)\] -?\d+\.\d+,-?\d+\.\d+,-?\d+\.\d+,-?\d+\.\d,-?\d+\.\d,-?\d+\.\d\r?$")
RE_TIMING_HDR = re.compile(r"---- timing: major=(\d+), minor (\d+) ms / major (\d+) ms ----")
RE_TIMING_ROW = re.compile(r"^P(\d)\s+(\d+) ms\s+(\d+)\s+(\d+)\s+(\d+)\s+(\d+)\s+(\d+)")
RE_TIMING_SUM = re.compile(r"gecis_max=(\d+) us, kesme_gecikme_max=(\d+) us, "
                           r"kacirilan_alarm=(\d+), sapma>100us toplam=(\d+)")
RE_STATUS = re.compile(r"durum: major=(\d+), hm_olay=(\d+), uart_atilan=(\d+), klog_atilan=(\d+)")
RE_HM = re.compile(r"\[HM\] P(\d) (\w+) -> (\w+) \(")


def parse(text):
    lines = [ln for ln in text.splitlines() if ln.strip()]  # CR CR LF kayitlari bos satir uretir
    r = {"csv_t": [], "csv_maxlen": 0, "timing": None, "status": None, "boots": 0,
         "fatal": 0, "hm": []}
    i = 0
    while i < len(lines):
        ln = lines[i]
        m = RE_CSV.match(ln)
        if m:
            r["csv_t"].append(int(m.group(1)))
            r["csv_maxlen"] = max(r["csv_maxlen"], len(ln.rstrip("\r")) + 2)  # + CRLF
        elif "Sistem baslatiliyor" in ln:
            r["boots"] += 1
        elif "[FATAL]" in ln:
            r["fatal"] += 1
        elif (m := RE_STATUS.search(ln)):
            r["status"] = tuple(int(g) for g in m.groups())
        elif (m := RE_HM.search(ln)):
            r["hm"].append((int(m.group(1)), m.group(2), m.group(3)))
        elif (m := RE_TIMING_HDR.search(ln)):
            t = {"major": int(m.group(1)), "minor_ms": int(m.group(2)), "major_ms": int(m.group(3)),
                 "rows": {}, "sum": None}
            j = i + 1
            while j < len(lines) and j < i + 40:  # arada CSV satirlari olabilir
                if (rm := RE_TIMING_ROW.match(lines[j])):
                    p = int(rm.group(1))
                    t["rows"][p] = dict(period_ms=int(rm.group(2)), windows=int(rm.group(3)),
                                        avg_us=int(rm.group(4)), max_us=int(rm.group(5)),
                                        over100=int(rm.group(6)), overruns=int(rm.group(7)))
                elif (sm := RE_TIMING_SUM.search(lines[j])):
                    t["sum"] = dict(switch_max=int(sm.group(1)), irq_lat=int(sm.group(2)),
                                    missed=int(sm.group(3)), over100=int(sm.group(4)))
                    break
                j += 1
            if t["sum"]:
                r["timing"] = t  # son tam rapor gecerli
            i = j
        i += 1
    return r


def csv_stats(ts, period_ms=10):
    if len(ts) < 2:
        return None
    d = [b - a for a, b in zip(ts, ts[1:])]
    missing = sum(max(0, round(x / period_ms) - 1) for x in d)
    span = ts[-1] - ts[0]
    return dict(n=len(ts), span_s=span / 1000, rate_hz=(len(ts) - 1) / (span / 1000) if span else 0,
                mean_ms=statistics.mean(d), max_ms=max(d), missing=missing)


def evaluate(r, a):
    ok = True
    checks = []

    def check(name, cond, value):
        nonlocal ok
        ok &= bool(cond)
        checks.append((name, "OK" if cond else "KALDI", value))

    t = r["timing"]
    if not t:
        print("timing raporu bulunamadi")
        return False
    print(f"timing: major={t['major']} ({t['major'] * t['major_ms'] / 1000:.0f} s), "
          f"minor {t['minor_ms']} ms / major {t['major_ms']} ms\n")
    print("part  periyot  pencere  ort_us  max_us  >100us  asim")
    for p, row in sorted(t["rows"].items()):
        print(f"P{p}    {row['period_ms']:>4} ms  {row['windows']:>7}  {row['avg_us']:>6}  "
              f"{row['max_us']:>6}  {row['over100']:>6}  {row['overruns']:>4}")
    print()
    check(f"major frame >= {a.min_major} (NFR-P-05)", t["major"] >= a.min_major, t["major"])
    worst = max(row["max_us"] for row in t["rows"].values())
    check(f"pencere sapmasi max <= {a.jitter_us} us (NFR-P-01)", worst <= a.jitter_us, f"{worst} us")
    check("sapma > 100 us pencere = 0", t["sum"]["over100"] == 0, t["sum"]["over100"])
    check(f"gecis suresi max <= {a.switch_us} us (NFR-P-02)", t["sum"]["switch_max"] <= a.switch_us,
          f"{t['sum']['switch_max']} us")
    check("kacirilan alarm = 0", t["sum"]["missed"] == 0, t["sum"]["missed"])
    overruns = sum(row["overruns"] for row in t["rows"].values())
    if not a.allow_overruns:
        check("sure asimi = 0 (FR-4.2.11)", overruns == 0, overruns)
    windows = {p: row["windows"] for p, row in t["rows"].items()}
    expected = t["major"] * t["major_ms"] // t["minor_ms"]
    # Sayaclar raporun basindaki major degerinden biraz sonra okunur: >= beklenen,
    # partition'lar arasinda en fazla 1 pencere fark (ayni minor frame icinde okunduysa)
    check("her partition her minor frame'de calisti",
          min(windows.values()) >= expected - 1 and max(windows.values()) - min(windows.values()) <= 1,
          f"{windows}, beklenen >= {expected}")

    cs = csv_stats(r["csv_t"])
    if cs:
        check("CSV ornek hizi ~100 Hz (NFR-P-03)", abs(cs["rate_hz"] - 100) <= 1 or a.allow_overruns,
              f"{cs['rate_hz']:.2f} Hz")
        check("kayip CSV ornegi = 0", cs["missing"] == 0 or a.allow_overruns,
              f"{cs['missing']} (max aralik {cs['max_ms']} ms, {cs['n']} ornek)")
        check("CSV satiri <= 80 B (NFR-P-03)", r["csv_maxlen"] <= 80, f"{r['csv_maxlen']} B")
    else:
        check("CSV ornekleri var", False, 0)
    if r["status"]:
        check("UART/klog atilan = 0 (FR-4.5.8)", r["status"][2] == 0 and r["status"][3] == 0,
              f"uart={r['status'][2]}, klog={r['status'][3]}")
    check("beklenmeyen yeniden acilis yok", r["boots"] <= 1, f"{r['boots']} acilis")
    check("FATAL / guvenli durum yok", r["fatal"] == 0, r["fatal"])
    if r["hm"] and not a.allow_overruns:
        check("HM olayi yok", False, f"{len(r['hm'])} olay: {r['hm'][:3]}")

    w = max(len(c[0]) for c in checks)
    for name, res, val in checks:
        print(f"{name:<{w}}  {res:<5}  {val}")
    print("\nSONUC:", "GECTI" if ok else "KALDI")
    return ok


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("log")
    ap.add_argument("--min-major", type=int, default=1000)
    ap.add_argument("--jitter-us", type=int, default=100)
    ap.add_argument("--switch-us", type=int, default=100)
    ap.add_argument("--allow-overruns", action="store_true",
                    help="hata enjeksiyonlu kosularda sure asimi/HM olaylarini hata sayma")
    a = ap.parse_args(argv)
    with open(a.log, "rb") as f:
        text = f.read().decode("ascii", "replace")
    return 0 if evaluate(parse(text), a) else 1


if __name__ == "__main__":
    sys.exit(main())
