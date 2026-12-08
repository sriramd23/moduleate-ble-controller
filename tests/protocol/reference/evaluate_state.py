#!/usr/bin/env python3
"""Execute tests/protocol/state-vectors-v1.json against the reference state
model, and prove the harness actually catches a flipped expectation.

Review finding A10: the revision-1 checker verified frames but never evaluated
the state annotations, and an isolated copy with a wrong-session rejection
changed to "accept" still passed every check.  This file exists so that cannot
happen again at this phase.

WHAT A PASS MEANS
    Every scenario's expected local class, detail, wire response, next state,
    session action and counter deltas match what this reference reading of
    docs/protocol-v1.md computes, and each listed mutation of an expectation is
    detected.

WHAT A PASS DOES NOT MEAN
    Nothing about any parser, firmware, device or measurement.  The model is
    not production code; T03B must implement these rules independently in C and
    in Python and execute this same corpus in both.

USAGE
    python tests/protocol/reference/evaluate_state.py [path-to-state-vectors.json]
    exit code 0 = every scenario matched and every mutation was caught.
"""

from __future__ import annotations

import copy
import json
import pathlib
import sys

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))
import state_model  # noqa: E402

REQUIRED_KEYS = {
    "device": ("accepted", "local_class", "local_detail", "wire_response",
               "next_run_state", "session_action", "counters"),
    "host": ("accepted", "local_class", "local_detail", "next_phase",
             "session_action", "run_outcome", "counters"),
}

# Deliberate corruptions of an expectation.  Each MUST be detected; a mutation
# that slips through means the harness is not really executing the rule.
MUTATIONS = [
    ("identity/foreign_hello_during_run", "accepted", True,
     "a wrong-session rejection flipped to acceptance"),
    ("identity/foreign_hello_during_run", "local_class", None,
     "a wrong-session rejection with its diagnostic class erased"),
    ("duplicate/exact_retransmission_serves_cache", "session_action",
     "start_run", "a duplicate command turned into a second acquisition"),
    ("duplicate/same_crc_different_recipe_rejected", "local_class", None,
     "a same-CRC replay naming a different recipe accepted as a retransmission"),
    ("duplicate/host_same_crc_different_bytes_rejected", "accepted", True,
     "a same-CRC replay accepted by the host as an identical retransmission"),
    ("recovery/late_completion_cannot_revive", "run_outcome", "COMPLETED",
     "a late completion reviving an aborted run"),
    ("admission/run_refused_selftest_not_supported", "accepted", True,
     "a run admitted without a passing fixture selftest"),
    ("lifecycle/incomplete_channel_set_is_not_completed", "session_action",
     "run_completed", "three channels reported as a completed run"),
    ("timing/result_at_deadline_rejected", "local_class", None,
     "a result finishing exactly at its deadline accepted as a sample"),
    ("sequence/no_wrap_after_65535", "accepted", True,
     "a wrapped sequence accepted as newer"),
    ("stats/refused_during_run", "wire_response", None,
     "a STATS query silently permitted during a run"),
]


def compare(scenario: dict, computed: dict) -> list[str]:
    """Return a list of mismatch descriptions; empty means the scenario holds."""
    problems: list[str] = []
    endpoint = scenario["endpoint"]
    expected = scenario["expect"]

    for key in REQUIRED_KEYS[endpoint]:
        if key not in expected:
            problems.append(f"expectation is missing required key {key!r}")
    if problems:
        return problems

    for key, want in expected.items():
        if key not in computed:
            problems.append(f"model produced no {key!r}")
            continue
        got = computed[key]
        if key == "counters":
            want_clean = {k: v for k, v in want.items() if v}
            got_clean = {k: v for k, v in got.items() if v}
            if want_clean != got_clean:
                problems.append(f"counters {got_clean} != expected {want_clean}")
        elif got != want:
            problems.append(f"{key}: model produced {got!r}, expected {want!r}")
    return problems


def run(corpus: dict) -> tuple[int, list[str], dict]:
    failures: list[str] = []
    checks = 0
    by_group: dict[str, int] = {}
    for scenario in corpus["scenarios"]:
        by_group[scenario["group"]] = by_group.get(scenario["group"], 0) + 1
        try:
            computed = state_model.apply_scenario(copy.deepcopy(scenario))
        except state_model.ModelError as exc:
            failures.append(f"{scenario['id']}: model refused the scenario: {exc}")
            continue
        except Exception as exc:  # noqa: BLE001 - a crash is a real failure
            failures.append(f"{scenario['id']}: model raised {type(exc).__name__}: {exc}")
            continue
        problems = compare(scenario, computed)
        checks += len(scenario["expect"])
        for problem in problems:
            failures.append(f"{scenario['id']}: {problem}")
    return checks, failures, by_group


def run_mutations(corpus: dict) -> list[str]:
    """Every listed mutation must be caught.  One that is not is a defect in
    this harness, reported as a failure rather than passed over."""
    index = {s["id"]: s for s in corpus["scenarios"]}
    escaped: list[str] = []
    for sid, key, value, description in MUTATIONS:
        scenario = index.get(sid)
        if scenario is None:
            escaped.append(f"mutation target {sid!r} does not exist")
            continue
        if key not in scenario["expect"]:
            escaped.append(f"{sid}: mutation key {key!r} is not in the expectation")
            continue
        mutated = copy.deepcopy(scenario)
        if mutated["expect"][key] == value:
            escaped.append(f"{sid}: mutation of {key!r} changes nothing")
            continue
        mutated["expect"][key] = value
        try:
            computed = state_model.apply_scenario(copy.deepcopy(mutated))
            problems = compare(mutated, computed)
        except Exception:  # noqa: BLE001 - a crash also counts as detection
            problems = ["model raised"]
        if not problems:
            escaped.append(f"{sid}: UNDETECTED mutation - {description}")
    return escaped


def main(argv: list[str]) -> int:
    path = pathlib.Path(argv[1]) if len(argv) > 1 else \
        pathlib.Path(__file__).resolve().parents[1] / "state-vectors-v1.json"
    corpus = json.loads(path.read_text(encoding="utf-8"))

    print(f"Executing {path.name} against the reference state model")
    print("Reference model only - NOT the T03B implementation, NOT hardware "
          "evidence.\n")

    checks, failures, by_group = run(corpus)
    escaped = run_mutations(corpus)

    total = len(corpus["scenarios"])
    print(f"{total} scenarios: " +
          ", ".join(f"{k}={v}" for k, v in sorted(by_group.items())))
    device = sum(1 for s in corpus["scenarios"] if s["endpoint"] == "device")
    print(f"{device} device, {total - device} host")
    print(f"{checks} expectation fields compared")
    print(f"{len(MUTATIONS)} deliberate mutations, "
          f"{len(MUTATIONS) - len(escaped)} detected")

    if failures:
        print(f"\n{len(failures)} SCENARIO FAILURES:")
        for failure in failures:
            print(f"  - {failure}")
    if escaped:
        print(f"\n{len(escaped)} MUTATIONS NOT DETECTED:")
        for item in escaped:
            print(f"  - {item}")
    if failures or escaped:
        return 1

    print("\nAll scenarios matched and every mutation was caught. Software "
          "cross-check only; no hardware involved.")
    return 0


if __name__ == "__main__":
    raise SystemExit(main(sys.argv))
