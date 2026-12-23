"""analyze_timing.py / analyze_log.py / inject_campaign.py birim testleri (sentetik kayitlarla).

Calistirma (src/ dizininden):  python -m unittest discover -s tools/tests -v
"""

import argparse
import contextlib
import io
import sys
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import analyze_log as al  # noqa: E402
import analyze_timing as at  # noqa: E402
import inject_campaign as ic  # noqa: E402


def timing_block(major=1005, windows=10050, max_us=(90, 40, 30, 30), overruns=(0, 0, 0, 0), switch=77):
    rows = "\n".join(
        f"P{p}    {10 if p < 4 else 100} ms       {windows}       15      {max_us[p - 1]}      0     {overruns[p - 1]}"
        for p in range(1, 5))
    return (f"---- timing: major={major}, minor 10 ms / major 100 ms ----\n"
            "part  periyot  pencere   ort_us  max_us  >100us  asim\n"
            f"{rows}\n"
            f"gecis_max={switch} us, kesme_gecikme_max=13 us, kacirilan_alarm=0, sapma>100us toplam=0\n")


def uart_log(n_samples=1000, step_ms=10, timing=None, extra=""):
    csv = "".join(f"[{2240 + i * step_ms:8d}] -0.002,0.005,1.052,-1.2,2.4,-0.4\r\n" for i in range(n_samples))
    return ("[    2000] Sistem baslatiliyor\r\n"
            "[   12013] durum: major=98, hm_olay=0, uart_atilan=0, klog_atilan=0\r\n"
            + csv + (timing if timing is not None else timing_block()) + extra)


def run_timing(text, **kw):
    a = argparse.Namespace(min_major=1000, jitter_us=100, switch_us=100, allow_overruns=False)
    for k, v in kw.items():
        setattr(a, k, v)
    with contextlib.redirect_stdout(io.StringIO()):
        return at.evaluate(at.parse(text), a)


class AnalyzeTiming(unittest.TestCase):
    def test_clean_run_passes(self):  # NFR-P-01..05
        self.assertTrue(run_timing(uart_log()))

    def test_crlf_doubled_log_parses(self):  # metin modunda yazilmis kayit (CR CR LF)
        self.assertTrue(run_timing(uart_log().replace("\n", "\r\n")))

    def test_too_few_major_frames(self):  # NFR-P-05
        self.assertFalse(run_timing(uart_log(timing=timing_block(major=500, windows=5000))))

    def test_jitter_over_limit(self):  # NFR-P-01
        self.assertFalse(run_timing(uart_log(timing=timing_block(max_us=(150, 40, 30, 30)))))

    def test_switch_over_limit(self):  # NFR-P-02
        self.assertFalse(run_timing(uart_log(timing=timing_block(switch=120))))

    def test_overrun_fails_unless_allowed(self):  # FR-4.2.11
        log = uart_log(timing=timing_block(overruns=(0, 0, 0, 2)))
        self.assertFalse(run_timing(log))
        self.assertTrue(run_timing(log, allow_overruns=True))

    def test_missing_samples_detected(self):  # NFR-P-03
        r = at.parse(uart_log(step_ms=20))
        self.assertGreater(at.csv_stats(r["csv_t"])["missing"], 0)
        self.assertFalse(run_timing(uart_log(step_ms=20)))

    def test_reboot_detected(self):
        self.assertFalse(run_timing(uart_log(extra="[    2000] Sistem baslatiliyor\r\n")))

    def test_last_timing_report_wins(self):
        log = uart_log(timing=timing_block(major=100, windows=1000) + timing_block())
        self.assertEqual(at.parse(log)["timing"]["major"], 1005)

    def test_csv_interleaved_in_report(self):  # P3 CSV ve konsol satirlarini karistirir
        tb = timing_block().splitlines(keepends=True)
        tb.insert(3, "[   50535] -0.005,0.005,1.049,-1.2,2.2,-0.2\r\n")
        self.assertEqual(len(at.parse(uart_log(timing="".join(tb)))["timing"]["rows"]), 4)


SD_OK = ("tick_us,partition,event,level,action,data\n"
         "2234000,SYS,BOOT,INFO,LOG,boot=43\n"
         + "".join(f"{3000000 + i * 1000000},P2_PROC,SAMPLE,INFO,LOG,seq={i * 100} az=1.050\n" for i in range(30))
         + "40500000,P2,MEM_VIOLATION,ERROR,RESTART,t_us=40490000 detail=536880932 seq=1\n"
         "42500000,P4,TIME_OVERRUN,ERROR,LOG,t_us=42490000 detail=12 seq=0\n")
UART_HM = ("[   10491] [HM] P2 MEM_VIOLATION -> RESTART (detay=0x20002724, inj=#1)\r\n"
           "[   12491] [HM] P4 TIME_OVERRUN -> LOG (detay=0x0000000C, inj=#0)\r\n")


def run_log(sd, uart=None):
    recs, errors = al.parse_sd(sd)
    with contextlib.redirect_stdout(io.StringIO()):
        return al.analyze(recs, errors, uart)


class AnalyzeLog(unittest.TestCase):
    def test_valid_log_passes(self):  # DR-02
        self.assertTrue(run_log(SD_OK))

    def test_b5_uart_matches_sd(self):  # B5
        self.assertTrue(run_log(SD_OK, UART_HM))

    def test_b5_missing_record(self):
        sd = "\n".join(ln for ln in SD_OK.splitlines() if "seq=1" not in ln) + "\n"
        self.assertFalse(run_log(sd, UART_HM))

    def test_bad_header(self):
        self.assertFalse(run_log(SD_OK.replace("tick_us,", "time,", 1)))

    def test_bad_level_and_format(self):
        recs, errors = al.parse_sd(SD_OK + "43000000,P1,X,DEBUG,LOG,a\nbozuk satir\n")
        self.assertEqual(len(errors), 2)

    def test_time_going_backwards(self):
        self.assertFalse(run_log(SD_OK + "1000,P1,I2C_ERROR,ERROR,LOG,x seq=0\n"))

    def test_data_may_contain_commas(self):  # data son alan: split(",", 5)
        recs, errors = al.parse_sd(SD_OK + "43000000,P1,X,WARN,LOG,a=1,b=2\n")
        self.assertFalse(errors)
        self.assertEqual(recs[-1]["data"], "a=1,b=2")


class InjectCampaignPlan(unittest.TestCase):
    def test_plan_counts_and_targets(self):  # NFR-E-06: her turden 20
        plan = ic.build_plan(20)
        self.assertEqual(len(plan), 120)
        for t in range(1, 7):
            self.assertEqual(sum(1 for tt, _ in plan if tt == t), 20)
        self.assertFalse([1 for t, p in plan if t in ic.MEM_TYPES and p == 4])  # K-04

    def test_consecutive_injections_hit_different_partitions(self):  # FR-4.6.7 tetiklenmesin
        plan = ic.build_plan(20)
        self.assertTrue(all(a[1] != b[1] for a, b in zip(plan, plan[1:])))


if __name__ == "__main__":
    unittest.main()
