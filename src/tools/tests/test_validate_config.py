"""validate_config.py birim testleri (FR-4.1.1 - FR-4.1.10, alternatif akislar A1.1-A1.3).

Calistirma (src/ dizininden):  python -m unittest discover -s tools/tests -v
"""

import copy
import json
import re
import struct
import sys
import tempfile
import unittest
import zlib
from pathlib import Path

TOOLS = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(TOOLS))
import validate_config as vc  # noqa: E402

BASE_CFG = json.loads((TOOLS.parent / "config" / "system.json").read_text(encoding="utf-8"))


def cfg_with(**changes):
    c = copy.deepcopy(BASE_CFG)
    c.update(changes)
    return c


class ValidConfig(unittest.TestCase):
    def test_project_config_is_valid(self):
        n = vc.validate(BASE_CFG)
        self.assertEqual(len(n["partitions"]), 4)
        self.assertEqual(n["major"] % n["minor"], 0)

    def test_blob_layout_and_crc(self):  # FR-4.1.10
        n = vc.validate(BASE_CFG)
        blob = vc.build_blob(n)
        magic, ver, np_, nw, npo, nhm, _, major, minor = struct.unpack_from("<4sHBBBBHHH", blob)
        self.assertEqual((magic, ver), (b"APX1", 3))
        self.assertEqual(len(blob), 16 + 36 * np_ + 8 * nw + 28 * npo + 4 * nhm)
        self.assertEqual((major, minor), (100, 10))
        self.assertEqual(vc.crc32(blob), zlib.crc32(blob) & 0xFFFFFFFF)

    def test_main_writes_outputs(self):
        with tempfile.TemporaryDirectory() as d:
            cfg_path = Path(d) / "c.json"
            cfg_path.write_text(json.dumps(BASE_CFG), encoding="utf-8")
            self.assertEqual(vc.main([str(cfg_path), "--out-dir", d]), 0)
            self.assertIn("g_apex_config_crc", (Path(d) / "config_gen.c").read_text())
            self.assertIn("APEX_P4", (Path(d) / "partitions_memory.ld").read_text())
            self.assertIn("__p4_stack_start", (Path(d) / "partitions_sections.ld").read_text())

    def test_corrupt_crc_option_changes_crc(self):  # FR-4.1.12 test destegi
        with tempfile.TemporaryDirectory() as d:
            cfg_path = Path(d) / "c.json"
            cfg_path.write_text(json.dumps(BASE_CFG), encoding="utf-8")
            vc.main([str(cfg_path), "--out-dir", d])
            good = (Path(d) / "config_gen.c").read_text()
            vc.main([str(cfg_path), "--out-dir", d, "--corrupt-crc"])
            self.assertNotEqual(good, (Path(d) / "config_gen.c").read_text())


class RejectedConfig(unittest.TestCase):
    def assertRejected(self, cfg, rule_fragment):
        with self.assertRaises(vc.ConfigError) as cm:
            vc.validate(cfg)
        self.assertIn(rule_fragment, cm.exception.rule)

    def test_major_not_multiple_of_minor(self):  # FR-4.1.5, A1.2
        self.assertRejected(cfg_with(minor_frame_ms=30), "tam kati")

    def test_overlapping_windows(self):  # FR-4.1.6, A1.1
        sched = copy.deepcopy(BASE_CFG["schedule"])
        sched[1]["offset_ms"] = 1
        self.assertRejected(cfg_with(schedule=sched), "cakisiyor")

    def test_windows_exceed_major_frame(self):  # FR-4.1.7, A1.2
        sched = [{"partition": 1, "offset_ms": 0, "duration_ms": 60},
                 {"partition": 2, "offset_ms": 60, "duration_ms": 50}]
        parts = BASE_CFG["partitions"][:2]
        self.assertRejected(cfg_with(schedule=sched, partitions=parts), "asiyor")

    def test_overlapping_memory(self):  # FR-4.1.8, A1.3
        parts = copy.deepcopy(BASE_CFG["partitions"])
        parts[1]["mem_base"] = "0x20062000"
        self.assertRejected(cfg_with(partitions=parts), "cakisiyor")

    def test_misaligned_memory(self):  # FR-4.1.8, A1.3
        parts = copy.deepcopy(BASE_CFG["partitions"])
        parts[0]["mem_size"] = "0x4010"
        self.assertRejected(cfg_with(partitions=parts), "hizalama")

    def test_too_many_partitions(self):  # FR-4.1.1, A1.3
        parts = copy.deepcopy(BASE_CFG["partitions"])
        extra = dict(parts[0], id=5, name="P5", mem_base="0x20074000")
        self.assertRejected(cfg_with(partitions=parts + [extra]), "partition sayisi")

    def test_name_too_long(self):  # FR-4.1.2
        parts = copy.deepcopy(BASE_CFG["partitions"])
        parts[0]["name"] = "A" * 17
        self.assertRejected(cfg_with(partitions=parts), "ASCII")

    def test_partition_without_window(self):
        sched = [w for w in BASE_CFG["schedule"] if w["partition"] != 4]
        self.assertRejected(cfg_with(schedule=sched), "pencere atanmamis")

    def test_period_not_dividing_major(self):
        parts = copy.deepcopy(BASE_CFG["partitions"])
        parts[3]["period_ms"] = 30
        self.assertRejected(cfg_with(partitions=parts), "periyodu")

    def test_period_without_window(self):
        parts = copy.deepcopy(BASE_CFG["partitions"])[:2]
        sched = [{"partition": 1, "offset_ms": 0, "duration_ms": 2, "every_minor": True},
                 {"partition": 2, "offset_ms": 2, "duration_ms": 2}]   # yalniz ilk minor frame'de
        self.assertRejected(cfg_with(partitions=parts, schedule=sched), "periyodunda")

    def test_privileged_needs_reason(self):  # K-04
        parts = copy.deepcopy(BASE_CFG["partitions"])
        parts[0]["privileged"] = True
        parts[0].pop("privileged_reason", None)
        self.assertRejected(cfg_with(partitions=parts), "privileged_reason")

    def test_port_bad_destination(self):  # FR-4.4.1
        ports = copy.deepcopy(BASE_CFG["ports"])
        ports[0]["dst"] = [9]
        self.assertRejected(cfg_with(ports=ports), "hedef")

    def test_port_pool_overflow(self):  # FR-4.4: tamponlar cekirdek havuzuna sigmali
        ports = copy.deepcopy(BASE_CFG["ports"])
        ports.append({"name": "BIG", "type": "queuing", "max_msg": 128, "depth": 32, "src": 1, "dst": [2]})
        self.assertRejected(cfg_with(ports=ports), "asiyor")

    def test_unknown_hm_action(self):  # FR-4.6.2
        hm = copy.deepcopy(BASE_CFG["hm_table"])
        hm[0]["action"] = "REBOOT"
        self.assertRejected(cfg_with(hm_table=hm), "eylem")

    def test_hm_events_match_firmware(self):  # FR-4.6.2: olay numaralari C tarafiyla ayni olmali
        src = TOOLS.parent
        names = re.search(r"k_event_names\[.*?\{(.*?)\};", (src / "kernel/hm.c").read_text(encoding="utf-8"), re.S)
        firmware = re.findall(r'"(\w+)"', names.group(1))
        self.assertEqual(firmware, sorted(vc.HM_EVENTS, key=vc.HM_EVENTS.get))
        for path, prefix in (("kernel/config.h", "HM_EV_"), ("apex/apex.h", "APEX_EV_")):
            enum = re.findall(rf"^\s*{prefix}(\w+)", (src / path).read_text(encoding="utf-8"), re.M)
            self.assertEqual(enum, firmware, path)

    def test_sd_error_event(self):  # calisirken olusan SD yazma hatasi
        n = vc.validate(cfg_with(hm_table=[{"event": "SD_ERROR", "action": "RESTART"}]))
        self.assertIn((vc.HM_EVENTS["SD_ERROR"], vc.HM_ACTIONS["RESTART"]), n["hm"])

    def test_error_output_format(self):  # FR-4.1.9: ihlal eden partition ve kural yazilir
        with tempfile.TemporaryDirectory() as d:
            sched = copy.deepcopy(BASE_CFG["schedule"])
            sched[1]["offset_ms"] = 1
            cfg_path = Path(d) / "bad.json"
            cfg_path.write_text(json.dumps(cfg_with(schedule=sched)), encoding="utf-8")
            import io
            from contextlib import redirect_stderr
            buf = io.StringIO()
            with redirect_stderr(buf):
                rc = vc.main([str(cfg_path), "--out-dir", d])
            self.assertEqual(rc, 1)
            out = buf.getvalue()
            self.assertIn("[HATA]", out)
            self.assertIn("Kural", out)
            self.assertIn("P1", out)
            self.assertIn("Derleme durduruldu", out)


if __name__ == "__main__":
    unittest.main()
