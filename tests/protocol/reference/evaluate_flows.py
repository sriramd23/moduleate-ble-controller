#!/usr/bin/env python3
"""Evaluate the synthetic R2 multi-event reference corpus.

The expected states are authored in JSON; this runner never generates them.
It only calls the reference transition reading and detects deliberate changes
to the written expectations.  It is not T03B, an I/O test, or hardware proof.
"""
from __future__ import annotations

import copy
import json
import pathlib
import sys

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))
import state_model


def compare(want: dict, got: dict) -> list[str]:
    """Compare a literal complete post-event snapshot exactly.

    Subset expectations conceal ownership leaks, so both key sets and nested
    objects must agree.  Authors, not this evaluator, decide every value.
    """
    errors = []
    missing = sorted(set(want) - set(got))
    extra = sorted(set(got) - set(want))
    if missing:
        errors.append(f"result omitted expected fields {missing!r}")
    if extra:
        errors.append(f"result added unaccounted fields {extra!r}")
    for key in sorted(set(want) & set(got)):
        if got[key] != want[key]:
            errors.append(f"{key}: {got[key]!r} != {want[key]!r}")
    return errors


def run(corpus: dict) -> tuple[int, list[str]]:
    failures: list[str] = []
    checks = 0
    if not corpus.get("flows"):
        return 0, ["corpus contains no flows"]
    for flow in corpus["flows"]:
        state = copy.deepcopy(flow["start"])
        steps = flow.get("steps", flow.get("events"))
        if not steps:
            failures.append(f"{flow['id']}: no event steps")
            continue
        for number, step in enumerate(steps, 1):
            try:
                endpoint = flow.get("endpoint", state.get("endpoint"))
                if endpoint not in ("host", "device"):
                    raise ValueError("flow must state endpoint as host or device")
                runner = state_model.r2_apply_host if endpoint == "host" else state_model.r2_apply_device
                state, observed = runner(state, step["event"])
            except Exception as exc:  # a crashed reference does not pass
                failures.append(f"{flow['id']} step {number}: {type(exc).__name__}: {exc}")
                break
            checks += len(step["expect_state"]) + len(step["expect_observed"])
            for error in compare(step["expect_state"], state):
                failures.append(f"{flow['id']} step {number}: {error}")
            for key, value in step["expect_observed"].items():
                if observed.get(key) != value:
                    failures.append(f"{flow['id']} step {number}: observed {key} {observed.get(key)!r} != {value!r}")
    return checks, failures


def _mutate_hidden_ownership(corpus: dict) -> list[str]:
    """Run one altered nested expectation through the actual runner."""
    mutated = copy.deepcopy(corpus)
    for flow in mutated["flows"]:
        for step in flow.get("steps", flow.get("events", [])):
            expected = step.get("expect_state", step.get("expect"))
            if not isinstance(expected, dict):
                continue
            for field in ("tx_pending", "cancellation", "counters", "pending"):
                if field in expected:
                    expected[field] = {"MUTATED": True}
                    _, failures = run(mutated)
                    return [] if failures else ["ownership mutation escaped evaluator"]
    return ["no ownership/pending/counter field available for mutation proof"]


def main(argv: list[str]) -> int:
    root = pathlib.Path(__file__).resolve().parents[1]
    # The early five-flow overlay remains a preserved partial checkpoint.  A
    # no-argument R2 check instead runs every current independently authored
    # full-state corpus.  Positional paths remain useful for a focused review.
    paths = [pathlib.Path(item) for item in argv[1:]]
    if not paths:
        paths = [root / "state-host-flow-vectors-v1.json",
                 root / "state-device-flow-vectors-v1.json"]
        missing = [path for path in paths if not path.exists()]
        if missing:
            print("Missing required R2 full-state corpus: " + ", ".join(str(path) for path in missing))
            return 1
    if not paths:
        print("No R2 full-state flow corpus path was supplied.")
        return 1
    total_flows = total_checks = 0
    failures: list[str] = []
    mutation_count = 0
    for path in paths:
        corpus = json.loads(path.read_text(encoding="utf-8"))
        checks, corpus_failures = run(corpus)
        total_flows += len(corpus["flows"]); total_checks += checks
        # A failing baseline cannot establish mutation sensitivity.
        if not corpus_failures:
            mutation_count += 1
            corpus_failures.extend(_mutate_hidden_ownership(corpus))
        failures.extend(f"{path.name}: {item}" for item in corpus_failures)
        print(f"{path.name}: {len(corpus['flows'])} flows; {checks} authored fields checked")
    print(f"Total: {total_flows} R2 multi-event flows; {total_checks} authored fields; {mutation_count} nested mutations checked")
    if failures:
        print("FAIL")
        print("\n".join(failures))
        return 1
    print("PASS: reference transition cross-check only; no parser, transport, or hardware evidence.")
    return 0


if __name__ == "__main__":
    raise SystemExit(main(sys.argv))
