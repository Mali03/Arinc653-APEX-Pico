"""Hata enjeksiyonu kampanyasi (FR-4.7, NFR-E-06): her turden N enjeksiyon.

Karta UART konsolundan "inj <tur> <Pn>" komutlari gonderir, ciktiyi kaydeder ve
her enjeksiyonun (1) beklenen HM olayiyla, ayni sira numarasiyla yakalandigini,
(2) yeniden baslatma eylemi olan olaylarda partition'in yeniden kuruldugunu,
(3) hicbir partition'in devre disi kalmadigini ve diger partition'larin
pencerelerini kacirmadigini dogrular. Test derlemesi (APEX_TEST_BUILD) gerekir.

Kullanim:  python tools/inject_campaign.py COM4 [--per-type 20] [--gap 0.35] [--log out.txt]
Cikis kodu: 0 = tum kriterler saglandi, 1 = basarisiz.
"""

import argparse
import re
import sys
import time

import serial

EXPECTED_EVENT = {1: "MEM_VIOLATION", 2: "MEM_VIOLATION", 3: "MEM_VIOLATION",
                  4: "MEM_VIOLATION", 5: "TIME_OVERRUN", 6: "PORT_UNAUTH"}
TYPE_NAMES = {1: "cekirdek RAM yazma", 2: "baska partition okuma", 3: "XN calistirma",
              4: "stack tasmasi", 5: "sure asimi", 6: "yetkisiz port"}
MEM_TYPES = {1, 2, 3}          # ayricalikli P4'e uygulanamaz (K-04)
UNPRIV = [1, 2, 3]
ALL = [1, 2, 3, 4]

RE_INJ = re.compile(r"\[INJ\] #(\d+) \S+ -> P(\d)")
RE_HM = re.compile(r"\[HM\] P(\d) (\w+) -> (\w+) \(detay=0x[0-9A-F]+, inj=#(\d+)\)")
RE_RESTART = re.compile(r"\[HM\] P(\d) yeniden baslatildi")
RE_TIMING = re.compile(r"^P(\d)\s+\d+ ms\s+(\d+)\s+(\d+)\s+(\d+)\s+(\d+)\s+(\d+)", re.M)
RE_SWITCH = re.compile(r"gecis_max=(\d+) us.*kacirilan_alarm=(\d+), sapma>100us toplam=(\d+)")
RE_HEALTH = re.compile(r"^P(\d) \S+\s+(\w+)\s+(\S+)\s+ihlal=(\d+).* yb=(\d+)", re.M)


def build_plan(per_type):
    """Partition basina kuyruk; round-robin ile ardisik enjeksiyonlar farkli
    partition'lara gider (FR-4.6.7 devre disi kuralini tetiklememek icin)."""
    queues = {p: [] for p in ALL}
    for t in range(1, 7):
        targets = UNPRIV if t in MEM_TYPES else ALL
        for k in range(per_type):
            queues[targets[k % len(targets)]].append(t)
    plan = []
    while any(queues.values()):
        for p in ALL:
            if queues[p]:
                plan.append((queues[p].pop(0), p))
    return plan


def run(port, plan, gap, boot_wait):
    s = serial.Serial(port, 115200, timeout=0.05)
    buf = bytearray()

    def pump(secs):
        end = time.time() + secs
        while time.time() < end:
            buf.extend(s.read(4096))

    pump(boot_wait)
    for i, (t, p) in enumerate(plan):
        s.write(f"inj {t} P{p}\r".encode())
        pump(gap)
        if (i + 1) % 20 == 0:
            print(f"  {i + 1}/{len(plan)} gonderildi", flush=True)
    pump(2.0)                       # son yeniden baslatmalar
    for cmd in ("timing", "health"):
        s.write(f"{cmd}\r".encode())
        pump(1.0)
    s.close()
    return buf.replace(b"\x00", b"").decode("ascii", "replace")


def evaluate(text, plan, per_type):
    sent = {int(m.group(1)): int(m.group(2)) for m in RE_INJ.finditer(text)}
    hm = {}
    restart_actions = {p: 0 for p in ALL}
    for m in RE_HM.finditer(text):
        part, ev, act, seq = int(m.group(1)), m.group(2), m.group(3), int(m.group(4))
        if seq:
            hm[seq] = (part, ev, act)
        if act == "RESTART":
            restart_actions[part] += 1
    restarts = {p: 0 for p in ALL}
    for m in RE_RESTART.finditer(text):
        restarts[int(m.group(1))] += 1

    # Konsol sira numaralari 1'den baslar ve plan sirasini izler
    per_type_ok = {t: 0 for t in range(1, 7)}
    failures = []
    for seq, (t, p) in enumerate(plan, start=1):
        got = hm.get(seq)
        if sent.get(seq) != p:
            failures.append(f"#{seq} tur {t} P{p}: konsol kabul etmedi")
        elif not got or got[0] != p or got[1] != EXPECTED_EVENT[t]:
            failures.append(f"#{seq} tur {t} P{p}: beklenen {EXPECTED_EVENT[t]}, gelen {got}")
        else:
            per_type_ok[t] += 1

    ok = not failures
    print("\nTur                       gonderilen  yakalanan")
    for t in range(1, 7):
        print(f"{t} {TYPE_NAMES[t]:<24} {per_type:>9} {per_type_ok[t]:>10}")
        ok &= per_type_ok[t] == per_type

    print("\nPartition  RESTART-eylemi  yeniden-kurulum  durum      ihlal")
    health = {int(m.group(1)): m for m in RE_HEALTH.finditer(text)}
    for p in ALL:
        h = health.get(p)
        state = h.group(2) if h else "?"
        print(f"P{p}         {restart_actions[p]:>14} {restarts[p]:>16}  {state:<9} {h.group(4) if h else '?':>6}")
        ok &= restarts[p] == restart_actions[p] and state not in ("DISABLED", "STOPPED", "?")

    # B5: HM olaylarinin hepsi SD'ye ERROR kaydi olarak yazilmali (P4 -> SD)
    hm_tot = re.search(r"---- health: olay=(\d+), kayip=(\d+), hm_log_atilan=(\d+)", text)
    sd = re.search(r"sd_hm_kaydi=(\d+)", text)
    if hm_tot and sd:
        print(f"\nHM olay={hm_tot.group(1)}, kayip={hm_tot.group(2)}, hm_log_atilan={hm_tot.group(3)}, "
              f"SD'ye yazilan={sd.group(1)}")
        ok &= hm_tot.group(2) == "0" and hm_tot.group(3) == "0" and sd.group(1) == hm_tot.group(1)
    else:
        print("\nhealth/SD sayaci bulunamadi")
        ok = False

    sw = RE_SWITCH.search(text)
    if sw:
        print(f"\ngecis_max={sw.group(1)} us, kacirilan_alarm={sw.group(2)}, sapma>100us={sw.group(3)}")
        ok &= sw.group(2) == "0" and sw.group(3) == "0"
    else:
        print("\ntiming raporu bulunamadi")
        ok = False
    for name in ("DEVRE DISI", "gecersiz komut", "FATAL"):
        if name in text:
            print(f"UYARI: ciktida '{name}' var")
            ok = False
    for f in failures[:20]:
        print("HATA:", f)
    print("\nSONUC:", "GECTI" if ok else "KALDI")
    return ok


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("port")
    ap.add_argument("--per-type", type=int, default=20)
    ap.add_argument("--gap", type=float, default=0.35, help="enjeksiyonlar arasi saniye")
    ap.add_argument("--boot-wait", type=float, default=3.0)
    ap.add_argument("--log", help="ham UART ciktisinin yazilacagi dosya")
    a = ap.parse_args(argv)
    plan = build_plan(a.per_type)
    print(f"{len(plan)} enjeksiyon, ~{len(plan) * a.gap + a.boot_wait + 4:.0f} s")
    text = run(a.port, plan, a.gap, a.boot_wait)
    if a.log:
        with open(a.log, "w", encoding="utf-8", newline="") as f:
            f.write(text)
    return 0 if evaluate(text, plan, a.per_type) else 1


if __name__ == "__main__":
    sys.exit(main())
