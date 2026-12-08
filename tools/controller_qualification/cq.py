"""T15-PREP-22OCT offline evidence analyzer (Python standard library only).

Subcommands (each writes JSON with exclusive create; never overwrites):
  mcu  LOG --out REPORT    QT1 MCU trace -> integrity, MCU summary, timing
  host LOG --out REPORT    HQ1 Raw Input log -> host summary (separate domain)
  manifest-template --out FILE   human trial manifest, every fact null

MCU and host results are never combined and their clocks never subtracted.
Exit codes: 0 analysis written (any verdict), 2 usage/IO error.
"""
import argparse
import json
import re
import sys
import zlib

TARGET_US = 30000
MIN_ELIGIBLE = 500
QT_RE = re.compile(r"(QT1 [ -~]*?) \*([0-9A-F]{8})")
HQ_PREFIX = "HQ1 "
REQ = {
    "BOOT": ("schema", "src", "t", "ph_active", "tx_ok", "e_btn"),
    "RAW": ("p", "ps", "t", "m", "v", "ep"),
    "BATCH": ("p", "ps", "t", "bs", "ep", "fl", "n", "e", "q"),
    "CONS": ("p", "ps", "t", "it", "n", "f", "l", "ep", "ph"),
    "OWN": ("p", "ps", "t", "it", "rdy", "gen", "ph", "ep", "lat", "flt", "ftot"),
    "TX": ("p", "ps", "t0", "t1", "it", "gen", "ep", "ph", "st", "rc", "r"),
    "CNT": ("t", "qhw", "dd", "dps", "bd", "bps", "bdrop"),
    "ERR": ("what",),
}
BUTTONS = {0: ("LEFT", 0x01), 1: ("RIGHT", 0x02), 2: ("MIDDLE", 0x04)}
CONTROL_BITS = 0x0F


class CqError(Exception):
    pass


def nearest_rank(sorted_vals, pct):
    """Nearest-rank percentile (in-sample); None for no data."""
    n = len(sorted_vals)
    if n == 0:
        return None
    rank = (pct * n + 99) // 100
    return sorted_vals[max(rank, 1) - 1]


def stats(values):
    v = sorted(values)
    return {
        "n": len(v),
        "median_nearest_rank_us": nearest_rank(v, 50),
        "p95_nearest_rank_us": nearest_rank(v, 95),
        "max_us": v[-1] if v else None,
        "over_30000_us": sum(1 for x in v if x > TARGET_US),
    }


def parse_mcu_lines(lines):
    """Returns (records, integrity_errors). Records carry line numbers."""
    recs, errs = [], []
    for no, raw in enumerate(lines, 1):
        if "QT1 " not in raw:
            if re.search(r"\bQT\d+\b", raw) or "QUAL_TRACE_FORMAT_ERROR" in raw or "lseq exhausted" in raw:
                errs.append({"line": no, "error": "unknown_or_broken_trace"})
            continue
        m = QT_RE.search(raw)
        if not m or raw[m.end():].strip():
            errs.append({"line": no, "error": "truncated_or_unframed"})
            continue
        payload, crc = m.group(1), m.group(2)
        if "%08X" % (zlib.crc32(payload.encode("ascii")) & 0xFFFFFFFF) != crc:
            errs.append({"line": no, "error": "crc_mismatch"})
            continue
        fields = {}
        for tok in payload.split(" ")[1:]:
            k, sep, val = tok.partition("=")
            if not sep or k in fields:
                errs.append({"line": no, "error": "malformed_field"})
                fields = None
                break
            fields[k] = val
        if fields is None:
            continue
        kind = fields.get("k")
        if kind not in REQ or "ls" not in fields:
            errs.append({"line": no, "error": "unknown_kind"})
            continue
        missing = [k for k in REQ[kind] if k not in fields]
        if missing:
            errs.append({"line": no, "error": "missing_fields", "fields": missing})
            continue
        try:
            for key, val in fields.items():
                if key not in ("k", "p", "src", "e", "r", "what") and val != "-":
                    int(val, 0)
            if kind == "TX" and not re.fullmatch(r"[0-9A-F]{12}", fields["r"]):
                raise ValueError("report")
            if kind == "BOOT" and (fields["ph_active"], fields["tx_ok"], fields["e_btn"]) != ("5", "0", "1"):
                raise ValueError("unsupported policy constants")
            for key in ("v", "q", "rdy", "lat", "dx", "bx"):
                if key in fields and fields[key] not in ("0", "1", "-"):
                    raise ValueError("boolean")
            if kind == "BATCH":
                edges = edges_of(fields)
                if len(edges) != int(fields["n"]) or len(edges) > 5:
                    raise ValueError("edge count")
                if any(not ((k == 1 and 0 <= i <= 3 and v in (0, 1)) or
                            (k == 2 and i == 0 and v in (-1, 1))) for k, i, v in edges):
                    raise ValueError("edge value")
            if kind in ("RAW", "BATCH", "CONS", "OWN", "TX"):
                expected = "D" if kind in ("RAW", "BATCH") else "B"
                if fields["p"] != expected:
                    raise ValueError("producer")
            for key in ("t", "t0", "t1", "ps", "ls", "bs", "ep", "it"):
                if key in fields and int(fields[key]) < 0:
                    raise ValueError("negative identity/time")
        except (ValueError, TypeError):
            errs.append({"line": no, "error": "invalid_field_value"})
            continue
        fields["_line"] = no
        recs.append(fields)
    return recs, errs


def _num(rec, key):
    val = rec.get(key)
    if val is None or val == "-":
        return None
    return int(val, 0)


def split_boots(recs, errs):
    boots, cur = [], None
    for r in recs:
        try:
            ls = int(r["ls"])
            if r["k"] == "BOOT":
                if r["schema"] != "1" or r["src"] != "T15-PREP-22OCT":
                    errs.append({"line": r["_line"], "error": "unknown_schema"})
                if ls != 1:
                    errs.append({"line": r["_line"], "error": "boot_not_first_record"})
                cur = {"boot": r, "recs": [], "last_ls": ls}
                boots.append(cur)
                continue
            if cur is None:
                errs.append({"line": r["_line"], "error": "record_before_boot"})
                continue
            if ls != cur["last_ls"] + 1:
                errs.append({"line": r["_line"], "error": "logger_sequence_gap"})
            cur["last_ls"] = ls
            if r["k"] == "ERR":
                errs.append({"line": r["_line"], "error": "firmware_format_error"})
                continue
            for key in ("t", "t0", "t1", "ps", "bs", "ep", "it", "n", "f", "l", "m", "v",
                        "q", "st", "ph", "gen", "fl"):
                if key in r and r[key] != "-":
                    r[key] = int(r[key], 0)
            cur["recs"].append(r)
        except ValueError:
            errs.append({"line": r["_line"], "error": "bad_integer"})
    return boots


def check_boot(b, errs):
    last_ps, last_t, last_bs, last_ep = {}, {}, None, None
    for r in b["recs"]:
        k = r["k"]
        t = r["t0"] if k == "TX" else r["t"]
        if k == "TX" and r["t1"] < r["t0"]:
            errs.append({"line": r["_line"], "error": "clock_regression"})
        if k == "CNT":
            for key in ("dd", "bd", "bdrop"):
                v = _num(r, key)
                if v is None:
                    errs.append({"line": r["_line"], "error": "counter_unknown_" + key})
                elif v != 0:
                    errs.append({"line": r["_line"], "error": "loss_" + key})
            if r.get("dx") == "1" or r.get("bx") == "1":
                errs.append({"line": r["_line"], "error": "producer_sequence_exhausted"})
            p = "C"
        else:
            p = r["p"]
            if p not in ("D", "B"):
                errs.append({"line": r["_line"], "error": "unknown_producer"})
                continue
            if r["ps"] != last_ps.get(p, 0) + 1:
                errs.append({"line": r["_line"], "error": "producer_sequence_gap"})
            last_ps[p] = r["ps"]
        if p in last_t and t < last_t[p]:
            errs.append({"line": r["_line"], "error": "clock_regression"})
        last_t[p] = t
        if k == "BATCH":
            if last_bs is not None and r["bs"] != last_bs + 1:
                errs.append({"line": r["_line"], "error": "batch_sequence_gap"})
            if last_ep is not None and r["ep"] < last_ep:
                errs.append({"line": r["_line"], "error": "epoch_regression"})
            last_bs, last_ep = r["bs"], r["ep"]
    if b["recs"] and b["recs"][-1]["k"] == "CNT":
        last = b["recs"][-1]
        for p, key in (("D", "dps"), ("B", "bps")):
            if _num(last, key) != last_ps.get(p, 0):
                errs.append({"line": last["_line"], "error": "undrained_or_missing_tail_" + p})
    else:
        errs.append({"error": "no_final_counter_boundary"})


def edges_of(batch):
    if batch["e"] == "-":
        return []
    out = []
    for e in batch["e"].split(","):
        kind, idx, val = (int(x) for x in e.split(":"))
        out.append((kind, idx, val))
    return out


def match_boot(b, boot_index):
    """Conservative pairing; every candidate edge yields one sample record."""
    boot = b["boot"]
    ph_active, tx_ok, e_btn = int(boot["ph_active"]), int(boot["tx_ok"]), int(boot["e_btn"])
    recs = b["recs"]
    raws = [r for r in recs if r["k"] == "RAW"]
    batches = [r for r in recs if r["k"] == "BATCH"]
    cons = [r for r in recs if r["k"] == "CONS"]
    txs = [r for r in recs if r["k"] == "TX"]
    cnt_lines = [r["_line"] for r in recs if r["k"] == "CNT"]
    last_cnt_line = cnt_lines[-1] if cnt_lines else -1
    samples = []
    for bt in batches:
        edges = edges_of(bt)
        for edge in edges:
            kind, idx, val = edge
            s = {"boot": boot_index, "batch_seq": bt["bs"], "epoch": bt["ep"],
                 "edge": "%d:%d:%d" % edge, "line": bt["_line"]}
            samples.append(s)
            if kind != e_btn or idx not in BUTTONS:
                s["status"] = "unsupported"
                s["reason"] = "encoder_or_enable_attribution_unsupported"
                continue
            s["button"] = BUTTONS[idx][0]
            s["status"] = "rejected"
            if bt["fl"] != 0 or len(edges) != 1:
                s["reason"] = "batch_not_isolated"
                continue
            if bt["q"] != 1:
                s["reason"] = "batch_dropped"
                continue
            c = [x for x in cons if x["f"] <= bt["bs"] <= x["l"]]
            if len(c) != 1:
                s["reason"] = "not_consumed" if not c else "ambiguous_consumption"
                continue
            c = c[0]
            if c["n"] != 1:
                s["reason"] = "coalesced_batches"
                continue
            if c["ep"] != bt["ep"]:
                s["reason"] = "epoch_changed"
                continue
            if c["ph"] != ph_active:
                s["reason"] = "owner_not_active"
                continue
            it_tx = [x for x in txs if x["it"] == c["it"]]
            if not it_tx:
                s["reason"] = "no_submission_in_iteration"
                continue
            tx = it_tx[0]
            if tx["st"] != tx_ok:
                s["status"] = "failed"
                s["reason"] = "submit_failed"
                s["tx_status"] = tx["st"]
                continue
            if tx.get("rc") != "0":
                s["reason"] = "sdk_result_unknown_or_failed"
                continue
            if tx["ep"] != bt["ep"]:
                s["reason"] = "epoch_changed_at_submit"
                continue
            prev = [x for x in txs if x["_line"] < tx["_line"] and x["st"] == tx_ok
                    and x["gen"] == tx["gen"] and x["ep"] == tx["ep"]]
            if not prev:
                s["reason"] = "no_baseline_report"
                continue
            before, after = int(prev[-1]["r"][0:2], 16), int(tx["r"][0:2], 16)
            bit = BUTTONS[idx][1]
            want = (before | bit) if val == 1 else (before & ~bit)
            if (before & bit) == (after & bit) or after != want:
                s["reason"] = "report_mismatch"
                continue
            prior = [x for x in raws if x["t"] <= bt["t"]]
            if not prior or ((prior[-1]["m"] >> idx) & 1) != val:
                s["reason"] = "raw_inconsistent"
                continue
            j = len(prior) - 1
            while j > 0 and ((prior[j - 1]["m"] >> idx) & 1) == val:
                j -= 1
            if j == 0:
                s["reason"] = "raw_baseline_missing"
                continue
            raw = prior[j]
            if raw["ep"] != bt["ep"] or tx["ph"] != ph_active:
                s["reason"] = "raw_or_submit_epoch_phase_mismatch"
                continue
            if any(x["v"] != 1 for x in prior[j:]):
                s["reason"] = "raw_invalid_sample"
                continue
            other = CONTROL_BITS & ~(1 << idx)
            window = [x for x in raws if raw["t"] <= x["t"] <= tx["t1"]]
            if any(x["v"] != 1 or x["ep"] != bt["ep"] for x in window):
                s["reason"] = "invalid_or_cross_epoch_raw_window"
                continue
            if any(x["k"] == "OWN" and raw["t"] <= x["t"] <= tx["t1"]
                   and (x["ep"] != bt["ep"] or x["ph"] != ph_active or x["rdy"] != "1"
                        or x["lat"] != "0") for x in recs):
                s["reason"] = "owner_transition_in_window"
                continue
            base = prior[j - 1]["m"] & other
            if any((x["m"] & other) != base for x in window):
                s["reason"] = "concurrent_raw_activity"
                continue
            if any(x is not bt and raw["t"] <= x["t"] <= tx["t1"] for x in batches):
                s["reason"] = "concurrent_batch"
                continue
            if not raw["t"] <= bt["t"] <= c["t"] <= tx["t0"] <= tx["t1"]:
                s["reason"] = "clock_order"
                continue
            if tx["_line"] > last_cnt_line:
                s["reason"] = "after_last_counter_record"
                continue
            s["status"] = "eligible"
            s.pop("reason", None)
            s["raw_poll_to_sdk_return_us"] = tx["t1"] - raw["t"]
            s["debounced_edge_to_sdk_return_us"] = tx["t1"] - bt["t"]
            s["sdk_call_us"] = tx["t1"] - tx["t0"]
    return samples


def mcu_summary(boots):
    out = []
    for b in boots:
        counts = {}
        for r in b["recs"]:
            if r["k"] == "BATCH":
                for kind, idx, val in edges_of(r):
                    key = "enc%+d" % val if kind != int(b["boot"]["e_btn"]) else \
                        "btn%d_%s" % (idx, "press" if val else "release")
                    counts[key] = counts.get(key, 0) + 1
        txs = [r for r in b["recs"] if r["k"] == "TX"]
        ok = int(b["boot"]["tx_ok"])
        out.append({"debounced_mcu_edges": counts,
                    "sdk_submissions_ok": sum(1 for r in txs if r["st"] == ok),
                    "sdk_submissions_failed": sum(1 for r in txs if r["st"] != ok)})
    return out


def analyze_mcu(lines):
    lines = list(lines)
    recs, errs = parse_mcu_lines(lines)
    boots = split_boots(recs, errs)
    for b in boots:
        check_boot(b, errs)
    samples = []
    for i, b in enumerate(boots):
        samples.extend(match_boot(b, i))
    elig = [s for s in samples if s["status"] == "eligible"]
    raw_vals = [s["raw_poll_to_sdk_return_us"] for s in elig]
    edge_vals = [s["debounced_edge_to_sdk_return_us"] for s in elig]
    reasons = {}
    for s in samples:
        if s["status"] != "eligible":
            reasons[s["reason"]] = reasons.get(s["reason"], 0) + 1
    complete = bool(lines and lines[-1].strip() == "CQ_CAPTURE_END reason=complete")
    if errs:
        verdict = "INVALID"
    elif len(elig) < MIN_ELIGIBLE:
        verdict = "INSUFFICIENT"
    elif not complete:
        verdict = "INCOMPLETE"
    else:
        verdict = "PASS" if stats(raw_vals)["p95_nearest_rank_us"] <= TARGET_US else "FAIL"
    return {
        "tool": "cq.py mcu", "schema": 1, "evidence_origin": "mcu_trace_log",
        "clock_domain": "mcu_us (esp_timer_get_time); never compared with host clocks",
        "not_measured": ["physical contact onset", "radio/air latency", "host receipt",
                         "screen response", "ENABLE and wheel latency (unsupported)"],
        "verdict": verdict,
        "capture_complete": complete,
        "verdict_basis": "p95 raw_poll_to_sdk_return <= 30000 us with >= 500 eligible "
                         "button edges and zero integrity errors",
        "integrity_errors": errs, "boots": len(boots),
        "mcu_summary": mcu_summary(boots),
        "raw_poll_to_sdk_return": stats(raw_vals),
        "debounced_edge_to_sdk_return": stats(edge_vals),
        "excluded_by_reason": reasons, "samples": samples,
    }


def analyze_host(lines):
    errs, start, end, seq = [], None, None, 0
    btn = {n: {"down": 0, "up": 0} for n in ("LEFT", "RIGHT", "MIDDLE")}
    bits = {"LEFT": 1, "RIGHT": 2, "MIDDLE": 4}
    wheel = {"packets": 0, "positive_units": 0, "negative_units": 0}
    move = {"dx_sum": 0, "dy_sum": 0, "absolute_packets": 0}
    dev = {"removals": 0, "reattach": 0, "present_at_end": None}
    present = True
    last_qpc = None
    for no, line in enumerate(lines, 1):
        line = line.rstrip("\r\n")
        if not line:
            continue
        if not line.startswith(HQ_PREFIX):
            errs.append({"line": no, "error": "unknown_line"})
            continue
        f = {}
        for tok in line[len(HQ_PREFIX):].split(" "):
            k, sep, v = tok.partition("=")
            if not sep or k in f:
                errs.append({"line": no, "error": "malformed_field"})
            f[k] = v
        try:
            n = int(f.get("seq", ""))
        except ValueError:
            errs.append({"line": no, "error": "bad_seq"})
            continue
        if n != seq + 1:
            errs.append({"line": no, "error": "sequence_gap"})
        seq = n
        try:
            qpc = int(f["qpc"])
            if qpc < 0 or (last_qpc is not None and qpc < last_qpc):
                raise ValueError("regression")
            last_qpc = qpc
        except (KeyError, ValueError):
            errs.append({"line": no, "error": "host_clock_invalid"})
        k = f.get("k")
        if end is not None:
            errs.append({"line": no, "error": "record_after_end"})
        if k == "START":
            if start is not None or f.get("schema") != "1":
                errs.append({"line": no, "error": "bad_start"})
            start = f
            try:
                if int(f["qpf"]) <= 0 or not f["path"] or int(f["duration_s"]) <= 0:
                    raise ValueError("start")
            except (KeyError, ValueError):
                errs.append({"line": no, "error": "invalid_start_metadata"})
        elif start is None:
            errs.append({"line": no, "error": "record_before_start"})
        elif k == "MOUSE":
            if not present:
                errs.append({"line": no, "error": "mouse_while_missing"})
            try:
                bd, bu = int(f["bd"], 0), int(f["bu"], 0)
                w = None if f.get("wheel", "-") == "-" else int(f["wheel"])
                dx, dy = int(f["dx"]), int(f["dy"])
                if bd & ~7 or bu & ~7 or bd < 0 or bu < 0 or f.get("abs") not in ("0", "1"):
                    raise ValueError("flags")
                if w is not None and not -32768 <= w <= 32767:
                    raise ValueError("wheel")
            except (KeyError, ValueError):
                errs.append({"line": no, "error": "bad_mouse_record"})
                continue
            for name, bit in bits.items():
                btn[name]["down"] += 1 if bd & bit else 0
                btn[name]["up"] += 1 if bu & bit else 0
            if w is not None:
                wheel["packets"] += 1
                wheel["positive_units" if w > 0 else "negative_units"] += abs(w)
            if f.get("abs") == "1":
                move["absolute_packets"] += 1
            else:
                move["dx_sum"] += dx
                move["dy_sum"] += dy
        elif k == "REMOVAL":
            dev["removals"] += 1
            present = False
        elif k == "ARRIVAL":
            if present or f.get("revalidated") != "1":
                errs.append({"line": no, "error": "unvalidated_arrival"})
            dev["reattach"] += 1
            present = True
        elif k == "ERR":
            errs.append({"line": no, "error": "logger_error", "detail": f})
        elif k == "END":
            end = f
        else:
            errs.append({"line": no, "error": "unknown_kind"})
    if start is None:
        errs.append({"error": "no_start"})
    if end is None:
        errs.append({"error": "no_end_truncated"})
    elif end.get("reason") not in ("duration", "stop"):
        errs.append({"error": "abnormal_end", "reason": end.get("reason")})
    if end is not None and (end.get("errors") != "0" or end.get("selected_present") != "1"):
        errs.append({"error": "unclean_end"})
    dev["present_at_end"] = present if start is not None else None
    if start is not None and not present:
        errs.append({"error": "device_missing_at_end"})
    for key in ("positive", "negative"):
        u = wheel[key + "_units"]
        wheel[key + "_detent_equiv_120"] = u // 120
        wheel[key + "_remainder_units"] = u % 120
    return {
        "tool": "cq.py host", "schema": 1, "evidence_origin": "host_raw_input_log",
        "clock_domain": "host QPC ticks; never compared with MCU clocks",
        "validity": "INVALID" if errs else "VALID",
        "integrity_errors": errs,
        "device_path": start.get("path") if start else None,
        "host_received_button_flags": btn, "wheel": wheel, "movement": move,
        "device": dev,
        "note": "Received flags/units are host observations, not physical operator "
                "counts; a wheel packet is not necessarily one detent (120-unit "
                "convention, remainder reported).",
    }


MANIFEST = {
    "manifest_schema": 1, "trial_id": None, "trial_type": None, "operator": None,
    "date_local": None, "firmware_build_id": None, "elf_sha256": None,
    "host_os_build": None, "host_device_path": None, "declared_pace": None,
    "declared_physical_counts": {"LEFT": None, "RIGHT": None, "MIDDLE": None,
                                 "ENABLE_cycles": None, "detents_up": None,
                                 "detents_down": None},
    "mcu_log_file": None, "host_log_file": None, "start_definition": None,
    "end_definition": None, "retries": None, "failures_observed": None,
    "operator_notes": None, "confirmed_by_operator": False,
}


def write_json(path, obj):
    try:
        with open(path, "x", encoding="utf-8") as fh:
            json.dump(obj, fh, indent=2, sort_keys=True)
            fh.write("\n")
    except OSError as exc:
        raise CqError("cannot create %s: %s" % (path, exc))


def read_lines(path):
    try:
        with open(path, "r", encoding="utf-8", errors="replace", newline="") as fh:
            return fh.read().splitlines()
    except OSError as exc:
        raise CqError("cannot read %s: %s" % (path, exc))


def main(argv=None):
    ap = argparse.ArgumentParser(prog="cq.py", description=__doc__.splitlines()[0])
    sub = ap.add_subparsers(dest="cmd", required=True)
    for name in ("mcu", "host"):
        p = sub.add_parser(name)
        p.add_argument("log")
        p.add_argument("--out", required=True)
    p = sub.add_parser("manifest-template")
    p.add_argument("--out", required=True)
    args = ap.parse_args(argv)
    try:
        if args.cmd == "manifest-template":
            write_json(args.out, MANIFEST)
            return 0
        lines = read_lines(args.log)
        result = analyze_mcu(lines) if args.cmd == "mcu" else analyze_host(lines)
        result["input_file"] = args.log
        write_json(args.out, result)
        print(result.get("verdict", result.get("validity")))
        return 0
    except CqError as exc:
        print("error: %s" % exc, file=sys.stderr)
        return 2


if __name__ == "__main__":
    sys.exit(main())
