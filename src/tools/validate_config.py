#!/usr/bin/env python3
"""Statik yapilandirma dogrulayicisi ve uretecisi (FR-4.1.5 - FR-4.1.10).

Kullanim:
    python validate_config.py <system.json> --out-dir <dizin> [--corrupt-crc]

Basarili olursa:
    <dizin>/config_gen.c   : yapilandirma blob'u + CRC-32 (imaja girer)
    <dizin>/partitions_memory.ld, partitions_sections.ld : linker betigine dahil edilir
Hata durumunda E-03 bicimiyle (isterler Sekil 3.3) hata yazar ve 1 ile cikar.

Blob bicimi (little-endian) kernel/config.c ile birebir ayni olmalidir:
    baslik   16 B : 'APX1', ver u16, n_part u8, n_win u8, n_port u8, n_hm u8, pad u16,
                    major_ms u16, minor_ms u16
    partition 36 B: id u8, flags u8 (bit0 ayricalikli), periph_mask u16, name[16], stack_bytes u32,
                    mem_base u32, mem_size u32, period_ms u16, pad u16
    pencere    8 B: partition u8, pad u8, offset_ms u16, duration_ms u16, pad u16
    port      28 B: name[16], type u8, src u8, dst_mask u8, pad u8, max_msg u16,
                    depth u16, refresh_ms u16, pad u16
    hm         4 B: event u8, action u8, pad u16
"""

import argparse
import json
import struct
import sys
import zlib
from pathlib import Path

BLOB_VERSION = 3
MAX_PARTITIONS = 4            # FR-4.1.1, K-06
MAX_NAME = 16                 # FR-4.1.2
MPU_ALIGN = 32                # ARMv8-M MPU: 32 bayt taneciklik
SRAM_START = 0x20060000       # cekirdek RAM'i 0x20000000-0x2005FFFF (CMakeLists RAM_LENGTH 0x60000)
SRAM_END = 0x20080000         # SCRATCH_X/Y (0x20080000+) cekirdek stack'leri icin ayrilmis
MAX_MSG = 128
MAX_DEPTH = 32
MAX_WINDOWS = 64
PORT_POOL_BYTES = 8192        # kernel/ports.h ile ayni

PERIPHERALS = {               # bit -> MPU bolgesi kernel/mpu.c'de eslenir
    "I2C0": 0, "I2C1": 1, "SPI0": 2, "SPI1": 3,
    "UART0": 4, "UART1": 5, "SIO": 6, "TIMER0": 7,
}
PORT_TYPES = {"sampling": 0, "queuing": 1}
HM_EVENTS = {
    "TIME_OVERRUN": 0, "MEM_VIOLATION": 1, "PORT_UNAUTH": 2,
    "I2C_ERROR": 3, "SD_MISSING": 4, "SENSOR_MISSING": 5,
    "SD_ERROR": 6,
}
HM_ACTIONS = {"LOG": 0, "RESTART": 1, "STOP": 2}


class ConfigError(Exception):
    """Dogrulama hatasi: baslik, ihlal edilen kural ve ayrinti satirlari."""

    def __init__(self, title, rule, detail=None):
        super().__init__(rule)
        self.title = title
        self.rule = rule
        self.detail = detail


def _int(value, what):
    if isinstance(value, int):
        return value
    if isinstance(value, str):
        try:
            return int(value, 0)
        except ValueError:
            pass
    raise ConfigError("Yapilandirma okunamadi", f"{what} sayi degil: {value!r}")


def _name(p):
    return f"P{p['id']}"


def validate(cfg):
    """Yapilandirmayi dogrular, normallestirilmis sozluk dondurur."""
    T_PART = "Partition yapilandirmasi dogrulanamadi"
    T_SCHED = "Zamanlama tablosu dogrulanamadi"
    T_PORT = "Port yapilandirmasi dogrulanamadi"
    T_HM = "Saglik izleme tablosu dogrulanamadi"

    # ---- zaman cercevesi (FR-4.1.3, FR-4.1.5) ----
    major = _int(cfg.get("major_frame_ms"), "major_frame_ms")
    minor = _int(cfg.get("minor_frame_ms"), "minor_frame_ms")
    if major <= 0 or minor <= 0:
        raise ConfigError(T_SCHED, "frame sureleri pozitif olmali",
                          f"major={major} ms, minor={minor} ms")
    if major % minor != 0:
        raise ConfigError(T_SCHED, "major frame, minor frame'in tam kati degil",
                          f"major={major} ms, minor={minor} ms (izin: major = k x minor)")

    # ---- partition'lar (FR-4.1.1, 4.1.2, 4.1.8) ----
    parts_in = cfg.get("partitions", [])
    if not 1 <= len(parts_in) <= MAX_PARTITIONS:
        raise ConfigError(T_PART, f"partition sayisi 1..{MAX_PARTITIONS} olmali",
                          f"tanimli: {len(parts_in)}")
    parts = []
    for p in parts_in:
        pid = _int(p.get("id"), "partition id")
        name = str(p.get("name", ""))
        q = {
            "id": pid, "name": name,
            "stack_bytes": _int(p.get("stack_bytes"), f"P{pid} stack_bytes"),
            "mem_base": _int(p.get("mem_base"), f"P{pid} mem_base"),
            "mem_size": _int(p.get("mem_size"), f"P{pid} mem_size"),
            "periph_mask": 0,
            # ARINC 653 partition periyodu: is bu sure icinde bitmeli (varsayilan minor frame)
            "period_ms": _int(p.get("period_ms", minor), f"P{pid} period_ms"),
            # Ayricalikli partition MPU ile kisitlanmaz; yalniz gerekcesiyle izinli (K-04)
            "privileged": bool(p.get("privileged", False)),
        }
        if q["privileged"] and not str(p.get("privileged_reason", "")).strip():
            raise ConfigError(T_PART, "ayricalikli partition icin privileged_reason zorunlu",
                              f"Partition: P{pid}")
        if not 1 <= pid <= MAX_PARTITIONS:
            raise ConfigError(T_PART, f"partition kimligi 1..{MAX_PARTITIONS} olmali",
                              f"Partition: id={pid}")
        if any(x["id"] == pid for x in parts):
            raise ConfigError(T_PART, "partition kimligi benzersiz degil", f"Partition: P{pid}")
        if not 1 <= len(name) <= MAX_NAME or not name.isascii():
            raise ConfigError(T_PART, f"ad 1..{MAX_NAME} ASCII karakter olmali",
                              f"Partition: P{pid} ad={name!r}")
        base, size = q["mem_base"], q["mem_size"]
        if base % MPU_ALIGN or size % MPU_ALIGN or size < MPU_ALIGN:
            raise ConfigError(T_PART, f"bellek bolgesi MPU hizalama kuralina uymuyor ({MPU_ALIGN} bayt)",
                              f"Partition: P{pid} [0x{base:08X}, boyut 0x{size:X}]")
        if base < SRAM_START or base + size > SRAM_END:
            raise ConfigError(T_PART, "bellek bolgesi partition RAM alani (0x20060000-0x20080000) disinda",
                              f"Partition: P{pid} [0x{base:08X}-0x{base + size:08X}]")
        st = q["stack_bytes"]
        if st <= 0 or st % 8 or st >= size:
            raise ConfigError(T_PART, "stack boyutu 8'in kati ve bolgeden kucuk olmali",
                              f"Partition: P{pid} stack={st} B, bolge={size} B")
        per_ms = q["period_ms"]
        if per_ms <= 0 or per_ms % minor or major % per_ms:
            raise ConfigError(T_PART, "partition periyodu minor frame'in kati ve major frame'in boleni olmali",
                              f"Partition: P{pid} period={per_ms} ms, minor={minor} ms, major={major} ms")
        for per in p.get("peripherals", []):
            if per not in PERIPHERALS:
                raise ConfigError(T_PART, "bilinmeyen cevre birimi", f"Partition: P{pid} {per!r}")
            q["periph_mask"] |= 1 << PERIPHERALS[per]
        parts.append(q)

    for i, a in enumerate(parts):
        for b in parts[i + 1:]:
            if a["mem_base"] < b["mem_base"] + b["mem_size"] and b["mem_base"] < a["mem_base"] + a["mem_size"]:
                raise ConfigError(T_PART, "partition bellek bolgeleri cakisiyor",
                                  f"Partition: {_name(a)} [0x{a['mem_base']:08X}-0x{a['mem_base'] + a['mem_size']:08X}], "
                                  f"{_name(b)} [0x{b['mem_base']:08X}-0x{b['mem_base'] + b['mem_size']:08X}]")
    ids = {p["id"] for p in parts}

    # ---- zamanlama tablosu (FR-4.1.4, 4.1.6, 4.1.7) ----
    windows = []
    for w in cfg.get("schedule", []):
        pid = _int(w.get("partition"), "pencere partition")
        off = _int(w.get("offset_ms"), "offset_ms")
        dur = _int(w.get("duration_ms"), "duration_ms")
        if pid not in ids:
            raise ConfigError(T_SCHED, "pencere tanimsiz partition'a ait", f"Partition: P{pid}")
        if dur <= 0 or off < 0:
            raise ConfigError(T_SCHED, "pencere suresi pozitif, ofset negatif olmamali",
                              f"Partition: P{pid} [{off}-{off + dur} ms]")
        if w.get("every_minor"):
            if off + dur > minor:
                raise ConfigError(T_SCHED, "her minor frame'de tekrar eden pencere minor frame'i asiyor",
                                  f"Partition: P{pid} [{off}-{off + dur} ms], minor={minor} ms")
            windows += [(pid, off + k * minor, dur) for k in range(major // minor)]
        else:
            windows.append((pid, off, dur))

    if not windows:
        raise ConfigError(T_SCHED, "zamanlama tablosu bos")
    if len(windows) > MAX_WINDOWS:
        raise ConfigError(T_SCHED, f"pencere sayisi en fazla {MAX_WINDOWS} olabilir", f"tanimli: {len(windows)}")
    total = sum(d for _, _, d in windows)
    if total > major:
        raise ConfigError(T_SCHED, "pencere surelerinin toplami major frame'i asiyor",
                          f"toplam={total} ms, major={major} ms")
    for pid, off, dur in windows:
        if off + dur > major:
            raise ConfigError(T_SCHED, "pencere major frame disina tasiyor",
                              f"Partition: P{pid} [{off}-{off + dur} ms], major={major} ms")
    windows.sort(key=lambda w: w[1])
    for (pa, oa, da), (pb, ob, db) in zip(windows, windows[1:]):
        if ob < oa + da:
            raise ConfigError(T_SCHED, "partition pencereleri cakisiyor",
                              f"Partition: P{pa} [{oa}-{oa + da} ms], P{pb} [{ob}-{ob + db} ms]")
    for pid in ids:
        if not any(w[0] == pid for w in windows):
            raise ConfigError(T_SCHED, "partition'a hic pencere atanmamis", f"Partition: P{pid}")
    for q in parts:   # her periyotta en az bir pencere baslamali
        per_ms = q["period_ms"]
        for k in range(major // per_ms):
            if not any(w[0] == q["id"] and k * per_ms <= w[1] < (k + 1) * per_ms for w in windows):
                raise ConfigError(T_SCHED, "partition'in bir periyodunda hic penceresi yok",
                                  f"Partition: {_name(q)} periyot [{k * per_ms}-{(k + 1) * per_ms} ms]")

    # ---- portlar (FR-4.4.1) ----
    pool = 0
    ports = []
    for p in cfg.get("ports", []):
        name = str(p.get("name", ""))
        ptype = p.get("type")
        if not 1 <= len(name) <= MAX_NAME or not name.isascii():
            raise ConfigError(T_PORT, f"port adi 1..{MAX_NAME} ASCII karakter olmali", f"Port: {name!r}")
        if any(x["name"] == name for x in ports):
            raise ConfigError(T_PORT, "port adi benzersiz degil", f"Port: {name}")
        if ptype not in PORT_TYPES:
            raise ConfigError(T_PORT, "port turu sampling veya queuing olmali", f"Port: {name} tur={ptype!r}")
        src = _int(p.get("src"), f"{name} src")
        dst = [_int(d, f"{name} dst") for d in p.get("dst", [])]
        if src != 0 and src not in ids:
            raise ConfigError(T_PORT, "kaynak partition tanimsiz (0 = cekirdek)", f"Port: {name} src=P{src}")
        if not dst or any(d not in ids for d in dst) or src in dst:
            raise ConfigError(T_PORT, "hedef partition listesi gecersiz", f"Port: {name} dst={dst}")
        max_msg = _int(p.get("max_msg"), f"{name} max_msg")
        if not 1 <= max_msg <= MAX_MSG:
            raise ConfigError(T_PORT, f"en buyuk mesaj boyutu 1..{MAX_MSG} bayt olmali", f"Port: {name} max_msg={max_msg}")
        depth = _int(p.get("depth", 1), f"{name} depth")
        refresh = _int(p.get("refresh_ms", 0), f"{name} refresh_ms")
        if ptype == "queuing" and not 1 <= depth <= MAX_DEPTH:
            raise ConfigError(T_PORT, f"kuyruk derinligi 1..{MAX_DEPTH} olmali", f"Port: {name} depth={depth}")
        if ptype == "sampling" and refresh <= 0:
            raise ConfigError(T_PORT, "sampling port yenileme suresi pozitif olmali", f"Port: {name}")
        ports.append({
            "name": name, "type": PORT_TYPES[ptype], "src": src,
            "dst_mask": sum(1 << (d - 1) for d in dst),
            "max_msg": max_msg, "depth": depth if ptype == "queuing" else 1,
            "refresh_ms": refresh,
        })
        slots = depth if ptype == "queuing" else 1
        pool += -(-slots * max_msg // 4) * 4 + -(-slots * 2 // 4) * 4
        if pool > PORT_POOL_BYTES:
            raise ConfigError(T_PORT, f"port tamponlarinin toplami {PORT_POOL_BYTES} bayti asiyor",
                              f"Port: {name} (toplam {pool} B)")

    # ---- saglik izleme tablosu (FR-4.6.2) ----
    hm = {}
    for h in cfg.get("hm_table", []):
        ev, act = h.get("event"), h.get("action")
        if ev not in HM_EVENTS:
            raise ConfigError(T_HM, "bilinmeyen olay turu", f"Olay: {ev!r}")
        if act not in HM_ACTIONS:
            raise ConfigError(T_HM, "eylem LOG, RESTART veya STOP olmali", f"Olay: {ev} eylem={act!r}")
        if ev in hm:
            raise ConfigError(T_HM, "olay turu birden fazla tanimli", f"Olay: {ev}")
        hm[ev] = act
    for ev in HM_EVENTS:          # tanimsiz olaylar icin varsayilan: kaydet
        hm.setdefault(ev, "LOG")

    return {
        "major": major, "minor": minor,
        "partitions": sorted(parts, key=lambda p: p["id"]),
        "windows": windows, "ports": ports,
        "hm": [(HM_EVENTS[e], HM_ACTIONS[a]) for e, a in sorted(hm.items(), key=lambda x: HM_EVENTS[x[0]])],
    }


def build_blob(n):
    out = bytearray(struct.pack("<4sHBBBBHHH", b"APX1", BLOB_VERSION, len(n["partitions"]),
                                len(n["windows"]), len(n["ports"]), len(n["hm"]), 0,
                                n["major"], n["minor"]))
    for p in n["partitions"]:
        out += struct.pack("<BBH16sIIIHH", p["id"], 1 if p["privileged"] else 0, p["periph_mask"], p["name"].encode("ascii"),
                           p["stack_bytes"], p["mem_base"], p["mem_size"], p["period_ms"], 0)
    for pid, off, dur in n["windows"]:
        out += struct.pack("<BBHHH", pid, 0, off, dur, 0)
    for p in n["ports"]:
        out += struct.pack("<16sBBBBHHHH", p["name"].encode("ascii"), p["type"], p["src"],
                           p["dst_mask"], 0, p["max_msg"], p["depth"], p["refresh_ms"], 0)
    for ev, act in n["hm"]:
        out += struct.pack("<BBH", ev, act, 0)
    return bytes(out)


def crc32(data):
    """IEEE 802.3 CRC-32 (zlib ile ayni; kernel/config.c ayni algoritmayi kullanir)."""
    return zlib.crc32(data) & 0xFFFFFFFF


def render_c(blob, crc):
    rows = []
    for i in range(0, len(blob), 12):
        rows.append("    " + ", ".join(f"0x{b:02X}" for b in blob[i:i + 12]) + ",")
    return (
        "/* OTOMATIK URETILDI: tools/validate_config.py - elle degistirmeyin. */\n"
        "#include <stdint.h>\n\n"
        f"const uint32_t g_apex_config_len = {len(blob)}u;\n"
        f"const uint32_t g_apex_config_crc = 0x{crc:08X}u;\n"
        f"const uint8_t g_apex_config_blob[{len(blob)}] __attribute__((aligned(4))) = {{\n"
        + "\n".join(rows) + "\n};\n"
    )


def render_ld_memory(n):
    """Linker MEMORY bolgeleri (config/ld/memory_extra.incl tarafindan dahil edilir)."""
    lines = ["/* OTOMATIK URETILDI: tools/validate_config.py - partition bellek bolgeleri */",
             "MEMORY", "{"]
    for p in n["partitions"]:
        lines.append(f"    APEX_P{p['id']}(rw) : ORIGIN = 0x{p['mem_base']:08X}, LENGTH = 0x{p['mem_size']:X}")
    lines.append("}")
    lowest = min(p["mem_base"] for p in n["partitions"])
    lines.append(f"__apex_partitions_start = 0x{lowest:08X};")
    return "\n".join(lines) + "\n"


def render_ld_sections(n):
    """Partition bolumleri: stack en altta (tasma bolge disina cikar, FR-4.3.12),
    sonra .data (yuklenme adresi FLASH'ta, yeniden baslatmada kopyalanir, FR-4.6.5)
    ve .bss. Kod, partition degiskenlerini PARTITION_DATA/BSS(n) ile isaretler."""
    lines = ["/* OTOMATIK URETILDI: tools/validate_config.py - partition bolumleri */", "SECTIONS", "{"]
    present = {p["id"]: p for p in n["partitions"]}
    for p in n["partitions"]:
        i = p["id"]
        lines += [
            f"    .p{i}_stack (NOLOAD) : ALIGN(32)",
            f"    {{ __p{i}_stack_start = .; . += 0x{p['stack_bytes']:X}; __p{i}_stack_end = .; }} > APEX_P{i}",
            f"    .p{i}_data : ALIGN(4)",
            f"    {{ __p{i}_data_start = .; *(.p{i}.data*) . = ALIGN(4); __p{i}_data_end = .; }} > APEX_P{i} AT> FLASH",
            f"    __p{i}_data_load = LOADADDR(.p{i}_data);",
            f"    .p{i}_bss (NOLOAD) : ALIGN(4)",
            f"    {{ __p{i}_bss_start = .; *(.p{i}.bss*) . = ALIGN(4); __p{i}_bss_end = .; }} > APEX_P{i}",
        ]
    lines.append("}")
    for i in range(1, MAX_PARTITIONS + 1):   # tanimsiz partition'lar icin bos semboller
        if i not in present:
            for s in ("stack_start", "stack_end", "data_start", "data_end", "data_load", "bss_start", "bss_end"):
                lines.append(f"__p{i}_{s} = 0;")
    return "\n".join(lines) + "\n"


def report_error(e):
    print(f"[HATA] {e.title}", file=sys.stderr)
    print(f"  Kural    : {e.rule}", file=sys.stderr)
    if e.detail:
        print(f"  {e.detail}", file=sys.stderr)
    print("Derleme durduruldu (hata kodu != 0)", file=sys.stderr)


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("config")
    ap.add_argument("--out-dir", required=True)
    ap.add_argument("--corrupt-crc", action="store_true",
                    help="test: imaja yanlis CRC yaz (FR-4.1.12 guvenli durum testi)")
    args = ap.parse_args(argv)

    try:
        with open(args.config, encoding="utf-8") as f:
            cfg = json.load(f)
        n = validate(cfg)
    except json.JSONDecodeError as e:
        report_error(ConfigError("Yapilandirma okunamadi", "gecersiz JSON", str(e)))
        return 1
    except ConfigError as e:
        report_error(e)
        return 1

    blob = build_blob(n)
    crc = crc32(blob)
    if args.corrupt_crc:
        crc ^= 0xDEADBEEF

    out = Path(args.out_dir)
    out.mkdir(parents=True, exist_ok=True)
    (out / "config_gen.c").write_text(render_c(blob, crc), encoding="ascii")
    (out / "partitions_memory.ld").write_text(render_ld_memory(n), encoding="ascii")
    (out / "partitions_sections.ld").write_text(render_ld_sections(n), encoding="ascii")
    print(f"[OK] Yapilandirma gecerli, CRC-32 imaja yazildi (0x{crc:08X}, "
          f"{len(n['partitions'])} partition, {len(n['windows'])} pencere, {len(n['ports'])} port)")
    return 0


if __name__ == "__main__":
    sys.exit(main())
