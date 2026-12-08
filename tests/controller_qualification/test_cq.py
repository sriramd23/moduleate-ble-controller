"""Unit tests for tools/controller_qualification/cq.py (stdlib unittest).

Every trace below is a SYNTHETIC TEST FIXTURE built in memory; none of it is,
or may be stored as, physical evidence.
"""
import json
import os
import sys
import tempfile
import unittest
import zlib

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)),
                                "..", "..", "tools", "controller_qualification"))
import cq  # noqa: E402


class Trace:
    """Builds framed QT1 lines with consecutive ls/ps (fixture only)."""

    def __init__(self):
        self.lines, self.ls, self.ps = [], 0, {"D": 0, "B": 0}

    def rec(self, kind, prefix="I (1) brq: ", **f):
        self.ls += 1
        p = f.get("p")
        if p is not None and "ps" not in f:
            self.ps[p] += 1
            f["ps"] = self.ps[p]
        order = ["p", "ps"] + [k for k in f if k not in ("p", "ps")]
        body = "QT1 ls=%d k=%s" % (self.ls, kind)
        body += "".join(" %s=%s" % (k, f[k]) for k in order if k in f)
        self.lines.append("%s%s *%08X" % (prefix, body, zlib.crc32(body.encode()) & 0xFFFFFFFF))
        return self

    def boot(self):
        self.ls = 0
        self.ps = {"D": 0, "B": 0}
        return self.rec("BOOT", schema=1, src="T15-PREP-22OCT", t=0, ph_active=5, tx_ok=0,
                        e_btn=1)

    def cnt(self, t, dd=0, bd=0, bdrop=0):
        return self.rec("CNT", t=t, qhw=0, dd=dd, dps=self.ps["D"], bd=bd, bps=self.ps["B"],
                        bdrop=bdrop)


def scenario(cycles, lat_after_batch=6500, tx_status=0, cons_n=1, cons_ep=None,
             cnt_at_end=True, idx=0):
    """Isolated press/release cycles; baseline neutral TX first."""
    tr = Trace().boot()
    tr.rec("RAW", p="D", t=100, m=0, v=1, ep=1)
    tr.rec("TX", p="B", t0=200, t1=300, it=1, gen=1, ep=1, ph=3, st=0, rc=0, r="000000000000")
    t, bs, it, buttons = 1000, 0, 1, 0
    for _ in range(cycles):
        for val in (1, 0):
            bs += 1
            it += 1
            bit = 1 << idx
            buttons = (buttons | bit) if val else (buttons & ~bit)
            tr.rec("RAW", p="D", t=t, m=(1 << idx) if val else 0, v=1, ep=1)
            tr.rec("BATCH", p="D", t=t + 10000, bs=bs, ep=1, fl=0, n=1,
                   e="1:%d:%d" % (idx, val), q=1)
            tr.rec("CONS", p="B", t=t + 15000, it=it, n=cons_n, f=bs, l=bs,
                   ep=1 if cons_ep is None else cons_ep, ph=5)
            tr.rec("TX", p="B", t0=t + 10000 + lat_after_batch - 500,
                   t1=t + 10000 + lat_after_batch, it=it, gen=1, ep=1, ph=5, st=tx_status,
                   rc=0, r="%02X0000000000" % buttons)
            if tx_status != 0:
                buttons = (buttons & ~bit) if val else (buttons | bit)
            t += 100000
    if cnt_at_end:
        tr.cnt(t)
        tr.lines.append("CQ_CAPTURE_END reason=complete")
    return tr


class StatsTests(unittest.TestCase):
    def test_nearest_rank_boundaries(self):
        self.assertIsNone(cq.nearest_rank([], 95))
        self.assertEqual(cq.nearest_rank([7], 95), 7)
        self.assertEqual(cq.nearest_rank(list(range(1, 21)), 95), 19)
        self.assertEqual(cq.nearest_rank(list(range(1, 101)), 95), 95)
        self.assertEqual(cq.nearest_rank(list(range(1, 102)), 95), 96)
        self.assertEqual(cq.nearest_rank([1, 2, 3, 4], 50), 2)

    def test_empty_stats_are_unknown_not_zero(self):
        s = cq.stats([])
        self.assertEqual(s["n"], 0)
        self.assertIsNone(s["median_nearest_rank_us"])
        self.assertIsNone(s["max_us"])

    def test_over_target_is_strict(self):
        self.assertEqual(cq.stats([30000, 30001])["over_30000_us"], 1)


class McuTests(unittest.TestCase):
    def test_pass_requires_500_eligible(self):
        r = cq.analyze_mcu(scenario(250).lines)
        self.assertEqual(r["integrity_errors"], [])
        self.assertEqual(r["raw_poll_to_sdk_return"]["n"], 500)
        self.assertEqual(r["raw_poll_to_sdk_return"]["max_us"], 16500)
        self.assertEqual(r["debounced_edge_to_sdk_return"]["max_us"], 6500)
        self.assertEqual(r["verdict"], "PASS")

    def test_insufficient_and_empty(self):
        self.assertEqual(cq.analyze_mcu(scenario(249).lines)["verdict"], "INSUFFICIENT")
        r = cq.analyze_mcu([])
        self.assertEqual(r["verdict"], "INSUFFICIENT")
        self.assertIsNone(r["raw_poll_to_sdk_return"]["p95_nearest_rank_us"])

    def test_over_30ms_fails_and_counts(self):
        r = cq.analyze_mcu(scenario(250, lat_after_batch=21000).lines)
        self.assertEqual(r["verdict"], "FAIL")
        self.assertEqual(r["raw_poll_to_sdk_return"]["over_30000_us"], 500)

    def test_all_buttons(self):
        for idx in (0, 1, 2):
            r = cq.analyze_mcu(scenario(3, idx=idx).lines)
            names = {s["button"] for s in r["samples"] if s["status"] == "eligible"}
            self.assertEqual(names, {cq.BUTTONS[idx][0]})

    def test_failed_submission_preserved(self):
        r = cq.analyze_mcu(scenario(2, tx_status=4).lines)
        self.assertTrue(all(s["status"] == "failed" for s in r["samples"]))
        self.assertEqual(r["excluded_by_reason"]["submit_failed"], 4)
        self.assertEqual(r["mcu_summary"][0]["sdk_submissions_failed"], 4)

    def test_coalesced_and_epoch_mismatch_rejected(self):
        r = cq.analyze_mcu(scenario(1, cons_n=2).lines)
        self.assertEqual(r["excluded_by_reason"], {"coalesced_batches": 2})
        r = cq.analyze_mcu(scenario(1, cons_ep=2).lines)
        self.assertEqual(r["excluded_by_reason"], {"epoch_changed": 2})

    def test_tail_after_last_counter_excluded(self):
        tr = scenario(1, cnt_at_end=False)
        r = cq.analyze_mcu(tr.lines)
        self.assertEqual(r["excluded_by_reason"], {"after_last_counter_record": 2})

    def test_encoder_unsupported(self):
        tr = Trace().boot()
        tr.rec("BATCH", p="D", t=10, bs=1, ep=1, fl=0, n=1, e="2:0:-1", q=1).cnt(20)
        r = cq.analyze_mcu(tr.lines)
        self.assertEqual(r["samples"][0]["status"], "unsupported")
        self.assertEqual(r["mcu_summary"][0]["debounced_mcu_edges"], {"enc-1": 1})

    def test_ambiguous_concurrent_raw(self):
        tr = Trace().boot()
        tr.rec("RAW", p="D", t=100, m=0, v=1, ep=1)
        tr.rec("TX", p="B", t0=200, t1=300, it=1, gen=1, ep=1, ph=3, st=0, rc=0,
               r="000000000000")
        tr.rec("RAW", p="D", t=1000, m=1, v=1, ep=1)
        tr.rec("RAW", p="D", t=5000, m=3, v=1, ep=1)  # RIGHT raw changes in window
        tr.rec("BATCH", p="D", t=11000, bs=1, ep=1, fl=0, n=1, e="1:0:1", q=1)
        tr.rec("CONS", p="B", t=16000, it=2, n=1, f=1, l=1, ep=1, ph=5)
        tr.rec("TX", p="B", t0=16500, t1=17000, it=2, gen=1, ep=1, ph=5, st=0, rc=0,
               r="010000000000")
        tr.cnt(20000)
        r = cq.analyze_mcu(tr.lines)
        self.assertEqual(r["integrity_errors"], [])
        self.assertEqual(r["excluded_by_reason"], {"concurrent_raw_activity": 1})

    def test_integrity_failures_invalidate(self):
        good = scenario(250).lines
        cases = {
            "crc": [good[0], good[1].replace("m=0", "m=1")] + good[2:],
            "truncated": good[:5] + [good[5][:-6]] + good[6:],
            "ls_gap": good[:3] + good[4:],
            "before_boot": good[1:],
        }
        for name, lines in cases.items():
            self.assertEqual(cq.analyze_mcu(lines)["verdict"], "INVALID", name)

    def test_loss_counters_and_unknown(self):
        for kw in ({"dd": 1}, {"bd": 2}, {"bdrop": 1}, {"dd": "-"}):
            tr = scenario(250, cnt_at_end=False)
            tr.cnt(10 ** 9, **kw)
            self.assertEqual(cq.analyze_mcu(tr.lines)["verdict"], "INVALID", kw)

    def test_producer_gap_clock_regression_schema(self):
        tr = Trace().boot()
        tr.rec("RAW", p="D", ps=2, t=10, m=0, v=1, ep=1).cnt(20)
        self.assertIn("producer_sequence_gap",
                      [e["error"] for e in cq.analyze_mcu(tr.lines)["integrity_errors"]])
        tr = Trace().boot()
        tr.rec("RAW", p="D", t=50, m=0, v=1, ep=1).rec("RAW", p="D", t=40, m=1, v=1, ep=1)
        self.assertIn("clock_regression",
                      [e["error"] for e in cq.analyze_mcu(tr.lines)["integrity_errors"]])
        tr = Trace().rec("BOOT", schema=2, src="T15-PREP-22OCT", t=0, ph_active=5, tx_ok=0,
                         e_btn=1)
        self.assertEqual(cq.analyze_mcu(tr.lines)["verdict"], "INVALID")

    def test_reset_second_boot_isolated(self):
        a, b = scenario(1), scenario(1)
        r = cq.analyze_mcu(a.lines + b.lines)
        self.assertEqual(r["boots"], 2)
        self.assertEqual(r["integrity_errors"], [])
        self.assertEqual(r["raw_poll_to_sdk_return"]["n"], 4)

    def test_epoch_regression_invalid(self):
        tr = Trace().boot()
        tr.rec("BATCH", p="D", t=10, bs=1, ep=3, fl=0, n=1, e="1:3:1", q=1)
        tr.rec("BATCH", p="D", t=20, bs=2, ep=2, fl=0, n=1, e="1:3:0", q=1).cnt(30)
        self.assertIn("epoch_regression",
                      [e["error"] for e in cq.analyze_mcu(tr.lines)["integrity_errors"]])


def host_lines(records):
    out = ["HQ1 seq=1 qpc=1 k=START schema=1 tool=cq_rawinput qpf=10000000 duration_s=60 "
           "path=%5C%5C%3F%5CHID"]
    for i, body in enumerate(records, 2):
        out.append("HQ1 seq=%d qpc=%d %s" % (i, i, body))
    return out


def mouse(bd=0, bu=0, wheel="-", dx=0, dy=0):
    return "k=MOUSE flags=0x0000 bflags=0x0000 bd=0x%X bu=0x%X wheel=%s dx=%d dy=%d abs=0" % (
        bd, bu, wheel, dx, dy)


class HostTests(unittest.TestCase):
    END = "k=END reason=duration errors=0 ignored_other=5 selected_present=1"

    def test_counts_and_signed_wheel(self):
        r = cq.analyze_host(host_lines([mouse(bd=1), mouse(bu=1), mouse(bd=6), mouse(bu=6),
                                        mouse(wheel=120), mouse(wheel=120), mouse(wheel=60),
                                        mouse(wheel=-240), mouse(dx=3, dy=-2), self.END]))
        self.assertEqual(r["validity"], "VALID")
        self.assertEqual(r["host_received_button_flags"]["LEFT"], {"down": 1, "up": 1})
        self.assertEqual(r["host_received_button_flags"]["MIDDLE"], {"down": 1, "up": 1})
        w = r["wheel"]
        self.assertEqual((w["positive_units"], w["positive_detent_equiv_120"],
                          w["positive_remainder_units"]), (300, 2, 60))
        self.assertEqual((w["negative_units"], w["negative_detent_equiv_120"],
                          w["negative_remainder_units"]), (240, 2, 0))
        self.assertEqual(r["movement"]["dy_sum"], -2)

    def test_truncation_gap_and_missing_device(self):
        self.assertEqual(cq.analyze_host(host_lines([mouse(bd=1)]))["validity"], "INVALID")
        lines = host_lines([mouse(bd=1), self.END])
        self.assertEqual(cq.analyze_host([lines[0], lines[2]])["validity"], "INVALID")
        r = cq.analyze_host(host_lines(["k=REMOVAL", self.END]))
        self.assertEqual(r["validity"], "INVALID")
        r = cq.analyze_host(host_lines(["k=REMOVAL", "k=ARRIVAL revalidated=1", self.END]))
        self.assertEqual(r["validity"], "VALID")
        self.assertEqual(cq.analyze_host([])["validity"], "INVALID")

    def test_logger_error_and_bad_record(self):
        r = cq.analyze_host(host_lines(["k=ERR where=GetRawInputData code=5", self.END]))
        self.assertEqual(r["validity"], "INVALID")
        r = cq.analyze_host(host_lines(["k=MOUSE bd=zz", self.END]))
        self.assertEqual(r["validity"], "INVALID")


class CliTests(unittest.TestCase):
    def test_exclusive_create_and_errors(self):
        with tempfile.TemporaryDirectory() as d:
            log = os.path.join(d, "mcu.log")
            with open(log, "w", encoding="utf-8") as fh:
                fh.write("\n".join(scenario(1).lines) + "\n")
            out = os.path.join(d, "r.json")
            self.assertEqual(cq.main(["mcu", log, "--out", out]), 0)
            with open(out, encoding="utf-8") as fh:
                self.assertEqual(json.load(fh)["verdict"], "INSUFFICIENT")
            self.assertEqual(cq.main(["mcu", log, "--out", out]), 2)  # never overwrite
            self.assertEqual(cq.main(["host", os.path.join(d, "missing"), "--out",
                                      os.path.join(d, "h.json")]), 2)
            man = os.path.join(d, "m.json")
            self.assertEqual(cq.main(["manifest-template", "--out", man]), 0)
            with open(man, encoding="utf-8") as fh:
                m = json.load(fh)
            self.assertIsNone(m["declared_physical_counts"]["LEFT"])
            self.assertFalse(m["confirmed_by_operator"])


if __name__ == "__main__":
    unittest.main()
