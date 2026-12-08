#!/usr/bin/env python3
"""Author the independent synthetic T03A-R2 host-flow corpus.

This file writes literal expected host states.  It does not import or call
state_model.py, evaluate_flows.py, or any production/session implementation.
The frame helper is only a byte-construction aid; lifecycle expectations below
are authored by hand from docs/protocol-v1.md §10--§11.
"""
from __future__ import annotations

import argparse
import copy
import json
import pathlib
import sys

HERE = pathlib.Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
import derive as d  # noqa: E402

S = d.SESSION_A
B = d.BOOT_A
R = d.RUN_A
S2 = d.SESSION_B
B2 = d.BOOT_B
R2 = d.RUN_B
N = d.NONCE_A
N2 = 0x13579BDF


def pending(type_code: int, seq: int, sent_ms: int, *, consumed: bool = False,
            target_run_id: int | None = None,
            reason_code: int | None = None) -> dict:
    value = {
        "type": type_code,
        "type_name": d.TYPE_NAME[type_code],
        "seq": seq,
        "sent_ms": sent_ms,
        "consumed": consumed,
    }
    if target_run_id is not None:
        value["target_run_id"] = target_run_id
    if reason_code is not None:
        value["reason_code"] = reason_code
    return value


def host(**over: object) -> dict:
    state = {
        "endpoint": "host",
        "phase": "RUNNING",
        "session_id": S,
        "boot_id": B,
        "run_id": R,
        "host_nonce": N,
        "admit_seq": 4,
        "pending": [],
        "samples": [],
        "run_outcome": None,
        "missed_heartbeats": 0,
        "now_ms": 10000,
        "outbound_quiescent_ms": None,
        "selftest_overall": d.ST_PASS,
        "tx_seq": 5,
        "last_rx_seq": 0,
        "last_rx_logical_hex": None,
        "counters": {},
    }
    state.update(over)
    return state


def frame(type_code: int, payload: bytes, *, session_id: int = S,
          boot_id: int = B, run_id: int = 0, seq: int = 1,
          reply_to_seq: int = 0) -> dict:
    logical = d.logical_frame(type_code, payload, session_id=session_id,
                              boot_id=boot_id, run_id=run_id, seq=seq,
                              reply_to_seq=reply_to_seq)
    return {
        "kind": "rx_frame",
        "now_ms": 0,
        "wire_hex": d.wire(logical).hex(),
        "logical_hex": logical.hex(),
        "decoded": d.decode_fields(logical),
    }


def event_frame(type_code: int, payload: bytes, *, now_ms: int, **kw: int) -> dict:
    event = frame(type_code, payload, **kw)
    event["now_ms"] = now_ms
    return event


def counters(state: dict, **delta: int) -> dict:
    out = copy.deepcopy(state["counters"])
    for key, value in delta.items():
        out[key] = out.get(key, 0) + value
    return out


def step(event: dict, observed: dict, state: dict) -> dict:
    return {"event": event, "expect_observed": observed,
            "expect_state": copy.deepcopy(state)}


def flow_timeout_once() -> dict:
    start = host(phase="RUN_PENDING", pending=[pending(d.RUN_START, 4, 9000)],
                 now_ms=10000)
    first = copy.deepcopy(start)
    first["now_ms"] = 10000
    first["pending"] = []
    first["phase"] = "RECOVERING"
    first["run_outcome"] = "ABORTED"
    first["samples"] = []
    first["selftest_overall"] = None
    first["outbound_quiescent_ms"] = None
    first["counters"] = counters(start, rejected_TE_DEADLINE=1)
    second = copy.deepcopy(first)
    second["now_ms"] = 10001
    return {
        "id": "host/timeout_consumed_once_on_repeated_ticks",
        "description": "RUN_START timeout is consumed once; a repeated tick is inert",
        "start": start,
        "steps": [
            step({"kind": "tick", "now_ms": 10000},
                 {"accepted": False, "action": "run_timeout_teardown",
                  "expired": ["RUN_START"]}, first),
            step({"kind": "tick", "now_ms": 10001},
                 {"accepted": False, "action": "no_expiry", "expired": []}, second),
        ],
    }


def flow_heartbeat_misses() -> dict:
    start = host(phase="RUNNING", pending=[pending(d.HEARTBEAT, 13, 9000)],
                 now_ms=10000, missed_heartbeats=0, tx_seq=14)
    one = copy.deepcopy(start)
    one["now_ms"] = 10000
    one["pending"] = []
    one["missed_heartbeats"] = 1
    one["counters"] = counters(start, rejected_TE_DEADLINE=1,
                                missed_heartbeat=1)
    two = copy.deepcopy(one)
    send_two = copy.deepcopy(one)
    send_two["now_ms"] = 10000
    send_two["pending"] = [pending(d.HEARTBEAT, 14, 10000)]
    send_two["tx_seq"] = 15
    two["now_ms"] = 11000
    two["pending"] = []
    two["tx_seq"] = 15
    two["missed_heartbeats"] = 2
    two["counters"] = counters(one, rejected_TE_DEADLINE=1,
                                missed_heartbeat=1)
    three = copy.deepcopy(two)
    three["now_ms"] = 12000
    send_three = copy.deepcopy(two)
    send_three["now_ms"] = 11000
    send_three["pending"] = [pending(d.HEARTBEAT, 15, 11000)]
    send_three["tx_seq"] = 16
    three["pending"] = []
    three["tx_seq"] = 16
    three["missed_heartbeats"] = 3
    three["phase"] = "RECOVERING"
    three["run_outcome"] = "ABORTED"
    three["samples"] = []
    three["selftest_overall"] = None
    three["outbound_quiescent_ms"] = None
    three["counters"] = counters(two, rejected_TE_DEADLINE=1,
                                  missed_heartbeat=1)
    return {
        "id": "host/three_distinct_heartbeat_misses_teardown",
        "description": "Three separately authorized heartbeat requests expire before recovery",
        "start": start,
        "steps": [
            step({"kind": "tick", "now_ms": 10000},
                 {"accepted": False, "action": "heartbeat_timeout",
                  "expired": ["HEARTBEAT"]}, one),
            step({"kind": "send_heartbeat", "now_ms": 10000, "seq": 14},
                 {"accepted": True, "action": "heartbeat_sent"}, send_two),
            step({"kind": "tick", "now_ms": 11000},
                 {"accepted": False, "action": "heartbeat_timeout",
                  "expired": ["HEARTBEAT"]}, two),
            step({"kind": "send_heartbeat", "now_ms": 11000, "seq": 15},
                 {"accepted": True, "action": "heartbeat_sent"}, send_three),
            step({"kind": "tick", "now_ms": 12000},
                 {"accepted": False, "action": "heartbeat_loss_teardown",
                  "expired": ["HEARTBEAT"]}, three),
        ],
    }


def flow_aborted() -> list[dict]:
    payload = d.pl_aborted(7, d.TO_ABORTED, d.DS_OK)
    start = host(phase="RUNNING", pending=[pending(
        d.ABORT, 50, 1000, target_run_id=R, reason_code=7)], now_ms=1200)
    accepted = copy.deepcopy(start)
    accepted["now_ms"] = 1201
    accepted["pending"] = []
    accepted["phase"] = "TERMINATED"
    accepted["run_outcome"] = "ABORTED"
    accepted["last_rx_seq"] = 60
    accepted["last_rx_logical_hex"] = frame(
        d.ABORTED, payload, run_id=R, seq=60, reply_to_seq=50)["logical_hex"]
    accepted["counters"] = counters(start, accepted=1)
    good = event_frame(d.ABORTED, payload, now_ms=1201, run_id=R, seq=60,
                       reply_to_seq=50)
    flows = [{
        "id": "host/aborted_accepts_matching_run_reason_correlation",
        "description": "ABORTED is accepted only with matching run, reason and correlation",
        "start": start,
        "steps": [step(good, {"accepted": True, "action": "run_aborted"}, accepted)],
    }]

    wrong_run = copy.deepcopy(start)
    wrong_run["now_ms"] = 1201
    wrong_run["last_rx_seq"] = 60
    wrong_run["last_rx_logical_hex"] = event_frame(
        d.ABORTED, payload, now_ms=1201, run_id=R2, seq=60,
        reply_to_seq=50)["logical_hex"]
    wrong_run["counters"] = counters(start, rejected_TE_IDENTITY=1)
    flows.append({
        "id": "host/aborted_wrong_run_id_rejected",
        "description": "ABORTED with a different run identity cannot terminate the run",
        "start": start,
        "steps": [step(event_frame(d.ABORTED, payload, now_ms=1201,
                                    run_id=R2, seq=60, reply_to_seq=50),
                        {"accepted": False, "action": "run_identity_rejected"},
                        wrong_run)],
    })

    wrong_reason = copy.deepcopy(start)
    wrong_reason["now_ms"] = 1201
    wrong_reason["last_rx_seq"] = 60
    wrong_reason["last_rx_logical_hex"] = event_frame(
        d.ABORTED, d.pl_aborted(8, d.TO_ABORTED, d.DS_OK), now_ms=1201,
        run_id=R, seq=60, reply_to_seq=50)["logical_hex"]
    wrong_reason["counters"] = counters(start, rejected_TE_PAYLOAD=1)
    flows.append({
        "id": "host/aborted_reason_echo_rejected",
        "description": "ABORTED with a non-echoed reason is rejected",
        "start": start,
        "steps": [step(event_frame(d.ABORTED,
                                    d.pl_aborted(8, d.TO_ABORTED, d.DS_OK),
                                    now_ms=1201, run_id=R, seq=60,
                                    reply_to_seq=50),
                        {"accepted": False, "action": "abort_reason_rejected"},
                        wrong_reason)],
    })

    wrong_correlation = copy.deepcopy(start)
    wrong_correlation["now_ms"] = 1201
    wrong_correlation["last_rx_seq"] = 60
    wrong_correlation["last_rx_logical_hex"] = event_frame(
        d.ABORTED, payload, now_ms=1201, run_id=R, seq=60,
        reply_to_seq=51)["logical_hex"]
    wrong_correlation["counters"] = counters(start, rejected_TE_SEQUENCE=1)
    flows.append({
        "id": "host/aborted_wrong_correlation_rejected",
        "description": "ABORTED naming a non-pending request is rejected",
        "start": start,
        "steps": [step(event_frame(d.ABORTED, payload, now_ms=1201,
                                    run_id=R, seq=60, reply_to_seq=51),
                        {"accepted": False, "action": "correlation_rejected"},
                        wrong_correlation)],
    })
    return flows


def flow_stale_recovery() -> dict:
    start = host(phase="RECOVERING", run_outcome="ABORTED", now_ms=5000,
                 pending=[], outbound_quiescent_ms=5000, last_rx_seq=12)
    end = copy.deepcopy(start)
    end["now_ms"] = 5001
    end["counters"] = counters(start, rejected_TE_STATE=1)
    stale = event_frame(d.HEARTBEAT_ACK,
                        d.pl_heartbeat_ack(d.RS_RUNNING, 123456),
                        now_ms=5001, session_id=S, boot_id=B, run_id=R,
                        seq=20, reply_to_seq=13)
    end["last_rx_seq"] = 12
    return {
        "id": "host/recovery_discards_stale_old_session_frame",
        "description": "Old-session traffic after teardown cannot rebind or revive the run",
        "start": start,
        "steps": [step(stale, {"accepted": False,
                                "action": "discard_old_session_traffic"}, end)],
    }


def flow_rebind_boundary() -> dict:
    start = host(phase="RECOVERING", session_id=S, boot_id=B, run_id=0,
                 host_nonce=N, run_outcome="ABORTED", now_ms=5000,
                 pending=[], outbound_quiescent_ms=5000, tx_seq=20,
                 last_rx_seq=12)
    before = copy.deepcopy(start)
    before["now_ms"] = 7999
    exact = copy.deepcopy(before)
    exact["now_ms"] = 8000
    exact["session_id"] = S2
    exact["boot_id"] = 0
    exact["host_nonce"] = N2
    exact["phase"] = "CONNECTING"
    exact["pending"] = [pending(d.HELLO, 1, 8000)]
    exact["tx_seq"] = 2
    exact["admit_seq"] = 0
    exact["samples"] = []
    exact["selftest_overall"] = None
    exact["missed_heartbeats"] = 0
    exact["outbound_quiescent_ms"] = None
    exact["last_rx_seq"] = 0
    exact["last_rx_logical_hex"] = None
    rebound_payload = d.pl_hello_ack(1, N2, "LP-MSPM0G3507", 0,
                                      b"FIRMWARE", b"DRIVER01", 1, 1,
                                      b"HWUID001", d.MAX_PAYLOAD, 4)
    rebound = copy.deepcopy(exact)
    rebound["now_ms"] = 8001
    rebound["pending"] = []
    rebound["phase"] = "SESSION"
    rebound["boot_id"] = B2
    rebound["last_rx_seq"] = 1
    rebound["last_rx_logical_hex"] = frame(
        d.HELLO_ACK, rebound_payload, session_id=S2, boot_id=B2,
        run_id=0, seq=1, reply_to_seq=1)["logical_hex"]
    rebound["counters"] = counters(exact, accepted=1)
    return {
        "id": "host/recovery_quiet_boundary_then_fresh_rebind",
        "description": "Quiet interval is strict; exact boundary creates a fresh session and nonce",
        "start": start,
        "steps": [
            step({"kind": "connect_attempt", "now_ms": 7999,
                  "new_session_id": S2, "new_host_nonce": N2},
                 {"accepted": False, "action": "quiet_interval_not_elapsed"}, before),
            step({"kind": "connect_attempt", "now_ms": 8000,
                  "new_session_id": S2, "new_host_nonce": N2},
                 {"accepted": True, "action": "send_fresh_hello"}, exact),
            step(event_frame(d.HELLO_ACK, rebound_payload, now_ms=8001,
                             session_id=S2, boot_id=B2, run_id=0, seq=1,
                             reply_to_seq=1),
                 {"accepted": True, "action": "bind_fresh_session"}, rebound),
        ],
    }


def flow_transport_quiescent() -> dict:
    start = host(phase="RECOVERING", run_outcome="ABORTED", now_ms=4000,
                 pending=[], outbound_quiescent_ms=None)
    marked = copy.deepcopy(start)
    marked["now_ms"] = 4000
    marked["outbound_quiescent_ms"] = 4000
    blocked = copy.deepcopy(marked)
    blocked["now_ms"] = 6999
    ready = copy.deepcopy(marked)
    ready["now_ms"] = 7000
    ready["phase"] = "CONNECTING"
    ready["session_id"] = S2
    ready["boot_id"] = 0
    ready["host_nonce"] = N2
    ready["run_id"] = 0
    ready["admit_seq"] = 0
    ready["selftest_overall"] = None
    ready["pending"] = [pending(d.HELLO, 1, 7000)]
    ready["tx_seq"] = 2
    ready["samples"] = []
    ready["missed_heartbeats"] = 0
    ready["outbound_quiescent_ms"] = None
    ready["last_rx_seq"] = 0
    ready["last_rx_logical_hex"] = None
    return {
        "id": "host/transport_quiescent_starts_quiet_interval",
        "description": "Reconnect cannot begin before the full quiet interval",
        "start": start,
        "steps": [
            step({"kind": "transport_quiescent", "now_ms": 4000},
                 {"accepted": True, "action": "start_quiet_interval"}, marked),
            step({"kind": "connect_attempt", "now_ms": 6999},
                 {"accepted": False, "action": "quiet_interval_not_elapsed"}, blocked),
            step({"kind": "connect_attempt", "now_ms": 7000,
                  "new_session_id": S2, "new_host_nonce": N2},
                 {"accepted": True, "action": "send_fresh_hello"}, ready),
        ],
    }


def flow_successful_lifecycle() -> dict:
    recipe = d.RECIPE_A.hex()
    start = host(phase="SESSION", run_id=0, admit_seq=0,
                 selftest_overall=None, now_ms=0, tx_seq=1)
    selftest_req = copy.deepcopy(start)
    selftest_req["now_ms"] = 1
    selftest_req["phase"] = "SELFTEST_PENDING"
    selftest_req["tx_seq"] = 2
    selftest_req["pending"] = [pending(d.SELFTEST_REQ, 1, 1)]
    selftest_payload = d.pl_selftest_result(d.ST_PASS, 4, 4, 0)
    selftest_done = copy.deepcopy(selftest_req)
    selftest_done["now_ms"] = 2
    selftest_done["pending"] = []
    selftest_done["phase"] = "READY"
    selftest_done["selftest_overall"] = d.ST_PASS
    selftest_done["last_rx_seq"] = 1
    selftest_done["last_rx_logical_hex"] = frame(
        d.SELFTEST_RESULT, selftest_payload, seq=1, reply_to_seq=1)["logical_hex"]
    selftest_done["counters"] = counters(selftest_req, accepted=1)
    run_start = copy.deepcopy(selftest_done)
    run_start["now_ms"] = 3
    run_start["phase"] = "RUN_PENDING"
    run_start["run_id"] = R
    run_start["run_outcome"] = None
    run_start["samples"] = []
    run_start["admit_seq"] = 0
    run_start["tx_seq"] = 3
    run_start["pending"] = [pending(d.RUN_START, 2, 3,
                                     target_run_id=R)]
    run_start["pending"][0]["recipe_sha256"] = recipe
    accepted_payload = d.pl_run_accepted(d.RECIPE_A[:8], 4)
    run_accepted = copy.deepcopy(run_start)
    run_accepted["now_ms"] = 4
    run_accepted["phase"] = "RUNNING"
    run_accepted["admit_seq"] = 2
    run_accepted["pending"] = []
    run_accepted["last_rx_seq"] = 2
    run_accepted["last_rx_logical_hex"] = frame(
        d.RUN_ACCEPTED, accepted_payload, run_id=R, seq=2,
        reply_to_seq=2)["logical_hex"]
    run_accepted["counters"] = counters(run_start, accepted=1)
    steps = [
        step({"kind": "send_request", "now_ms": 1, "type": d.SELFTEST_REQ},
             {"accepted": True, "action": "send_request"}, selftest_req),
        step(event_frame(d.SELFTEST_RESULT, selftest_payload, now_ms=2,
                         seq=1, reply_to_seq=1),
             {"accepted": True, "action": "record_selftest_pass"}, selftest_done),
        step({"kind": "send_request", "now_ms": 3, "type": d.RUN_START,
              "run_id": R, "recipe_sha256": recipe,
              "record_committed": True},
             {"accepted": True, "action": "send_request"}, run_start),
        step(event_frame(d.RUN_ACCEPTED, accepted_payload, now_ms=4, run_id=R,
                         seq=2, reply_to_seq=2),
             {"accepted": True, "action": "run_admitted"}, run_accepted),
    ]
    current = run_accepted
    for index in range(4):
        payload = d.pl_sample(index, 0, index * 100,
                              d.profile1_config_readback(index),
                              1000 + index * 100, 1100 + index * 100,
                              1200 + index * 100)
        nxt = copy.deepcopy(current)
        nxt["now_ms"] = 5 + index
        nxt["last_rx_seq"] = 3 + index
        nxt["last_rx_logical_hex"] = frame(
            d.SAMPLE, payload, run_id=R, seq=3 + index,
            reply_to_seq=2)["logical_hex"]
        nxt["samples"].append({"channel_index": index,
                                "sample_index": 0,
                                "payload_hex": payload.hex()})
        nxt["counters"] = counters(current, accepted=1)
        steps.append(step(event_frame(d.SAMPLE, payload, now_ms=5 + index,
                                      run_id=R, seq=3 + index,
                                      reply_to_seq=2),
                          {"accepted": True, "action": "store_sample"}, nxt))
        current = nxt
    complete_payload = d.pl_run_complete(d.TO_COMPLETED, 4, 4, d.DS_OK,
                                         2000, 0)
    completed = copy.deepcopy(current)
    completed["now_ms"] = 9
    completed["phase"] = "TERMINATED"
    completed["run_outcome"] = "COMPLETED"
    completed["pending"] = []
    completed["last_rx_seq"] = 7
    completed["last_rx_logical_hex"] = frame(
        d.RUN_COMPLETE, complete_payload, run_id=R, seq=7,
        reply_to_seq=2)["logical_hex"]
    completed["counters"] = counters(current, accepted=1)
    steps.append(step(event_frame(d.RUN_COMPLETE, complete_payload, now_ms=9,
                                  run_id=R, seq=7, reply_to_seq=2),
                      {"accepted": True, "action": "commit_complete_run"},
                      completed))
    next_run = copy.deepcopy(completed)
    next_run["now_ms"] = 10
    next_run["phase"] = "RUN_PENDING"
    next_run["run_id"] = R2
    next_run["run_outcome"] = None
    next_run["samples"] = []
    next_run["admit_seq"] = 0
    next_run["tx_seq"] = 4
    next_run["pending"] = [pending(d.RUN_START, 3, 10, target_run_id=R2)]
    next_run["pending"][0]["recipe_sha256"] = recipe
    steps.append(step({"kind": "send_request", "now_ms": 10,
                        "type": d.RUN_START, "run_id": R2,
                        "recipe_sha256": recipe, "record_committed": True},
                       {"accepted": True, "action": "send_request"}, next_run))
    return {"id": "host/successful_selftest_run_samples_completion_next_run",
            "description": "Successful HELLO-bound session runs selftest, four samples, completion, then queues the next run",
            "start": start, "steps": steps}


def flow_full_hello_lifecycle() -> dict:
    """A complete fresh-binding path with literal states at every event."""
    recipe = d.RECIPE_A.hex()
    old = host(phase="RECOVERING", session_id=S, boot_id=B, run_id=0,
               host_nonce=N, run_outcome="ABORTED", now_ms=100,
               outbound_quiescent_ms=100, selftest_overall=None, tx_seq=1)
    connecting = copy.deepcopy(old)
    connecting.update(now_ms=3100, phase="CONNECTING", session_id=S2,
                      boot_id=0, host_nonce=N2, run_id=0, admit_seq=0,
                      pending=[pending(d.HELLO, 1, 3100)], tx_seq=2,
                      last_rx_seq=0, last_rx_logical_hex=None,
                      outbound_quiescent_ms=None, samples=[],
                      missed_heartbeats=0, selftest_overall=None)
    ack_payload = d.pl_hello_ack(1, N2, "LP-MSPM0G3507", 0,
                                  b"FIRMWARE", b"DRIVER01", 1, 1,
                                  b"HWUID001", d.MAX_PAYLOAD, 4)
    session = copy.deepcopy(connecting)
    session.update(now_ms=3101, phase="SESSION", boot_id=B2, pending=[],
                   last_rx_seq=1,
                   last_rx_logical_hex=frame(
                       d.HELLO_ACK, ack_payload, session_id=S2, boot_id=B2,
                       seq=1, reply_to_seq=1)["logical_hex"],
                   counters=counters(connecting, accepted=1))
    selftest = copy.deepcopy(session)
    selftest.update(now_ms=3102, phase="SELFTEST_PENDING", tx_seq=3,
                    pending=[pending(d.SELFTEST_REQ, 2, 3102)])
    selftest_payload = d.pl_selftest_result(d.ST_PASS, 4, 4, 0)
    ready = copy.deepcopy(selftest)
    ready.update(now_ms=3103, phase="READY", pending=[],
                 selftest_overall=d.ST_PASS, last_rx_seq=2,
                 last_rx_logical_hex=frame(
                     d.SELFTEST_RESULT, selftest_payload, session_id=S2,
                     boot_id=B2, seq=2, reply_to_seq=2)["logical_hex"],
                 counters=counters(selftest, accepted=1))
    run_start = copy.deepcopy(ready)
    run_start.update(now_ms=3104, phase="RUN_PENDING", run_id=R,
                     run_outcome=None, samples=[], admit_seq=0, tx_seq=4,
                     pending=[pending(d.RUN_START, 3, 3104,
                                      target_run_id=R)])
    run_start["pending"][0]["recipe_sha256"] = recipe
    accepted_payload = d.pl_run_accepted(d.RECIPE_A[:8], 4)
    running = copy.deepcopy(run_start)
    running.update(now_ms=3105, phase="RUNNING", admit_seq=3, pending=[],
                   last_rx_seq=3,
                   last_rx_logical_hex=frame(
                       d.RUN_ACCEPTED, accepted_payload, session_id=S2,
                       boot_id=B2, run_id=R, seq=3,
                       reply_to_seq=3)["logical_hex"],
                   counters=counters(run_start, accepted=1))
    steps = [
        step({"kind": "connect_attempt", "now_ms": 3100,
              "new_session_id": S2, "new_host_nonce": N2},
             {"accepted": True, "action": "send_fresh_hello"}, connecting),
        step(event_frame(d.HELLO_ACK, ack_payload, now_ms=3101,
                         session_id=S2, boot_id=B2, seq=1,
                         reply_to_seq=1),
             {"accepted": True, "action": "bind_fresh_session"}, session),
        step({"kind": "send_request", "now_ms": 3102,
              "type": d.SELFTEST_REQ},
             {"accepted": True, "action": "send_request"}, selftest),
        step(event_frame(d.SELFTEST_RESULT, selftest_payload, now_ms=3103,
                         session_id=S2, boot_id=B2, seq=2,
                         reply_to_seq=2),
             {"accepted": True, "action": "record_selftest_pass"}, ready),
        step({"kind": "send_request", "now_ms": 3104,
              "type": d.RUN_START, "run_id": R,
              "recipe_sha256": recipe, "record_committed": True},
             {"accepted": True, "action": "send_request"}, run_start),
        step(event_frame(d.RUN_ACCEPTED, accepted_payload, now_ms=3105,
                         session_id=S2, boot_id=B2, run_id=R, seq=3,
                         reply_to_seq=3),
             {"accepted": True, "action": "run_admitted"}, running),
    ]
    current = running
    for index in range(4):
        seq = 4 + index
        payload = d.pl_sample(index, 0, index * 100,
                              d.profile1_config_readback(index),
                              2000 + index * 100, 2100 + index * 100,
                              2200 + index * 100)
        nxt = copy.deepcopy(current)
        nxt.update(now_ms=3106 + index, last_rx_seq=seq,
                   last_rx_logical_hex=frame(
                       d.SAMPLE, payload, session_id=S2, boot_id=B2,
                       run_id=R, seq=seq, reply_to_seq=3)["logical_hex"],
                   counters=counters(current, accepted=1))
        nxt["samples"].append({"channel_index": index,
                                "sample_index": 0,
                                "payload_hex": payload.hex()})
        steps.append(step(event_frame(d.SAMPLE, payload, now_ms=3106 + index,
                                      session_id=S2, boot_id=B2, run_id=R,
                                      seq=seq, reply_to_seq=3),
                          {"accepted": True, "action": "store_sample"}, nxt))
        current = nxt
    complete_payload = d.pl_run_complete(d.TO_COMPLETED, 4, 4, d.DS_OK,
                                         2600, 0)
    completed = copy.deepcopy(current)
    completed.update(now_ms=3110, phase="TERMINATED",
                     run_outcome="COMPLETED", pending=[], last_rx_seq=8,
                     last_rx_logical_hex=frame(
                         d.RUN_COMPLETE, complete_payload, session_id=S2,
                         boot_id=B2, run_id=R, seq=8,
                         reply_to_seq=3)["logical_hex"],
                     counters=counters(current, accepted=1))
    steps.append(step(event_frame(d.RUN_COMPLETE, complete_payload, now_ms=3110,
                                  session_id=S2, boot_id=B2, run_id=R,
                                  seq=8, reply_to_seq=3),
                      {"accepted": True, "action": "commit_complete_run"},
                      completed))
    next_run = copy.deepcopy(completed)
    next_run.update(now_ms=3111, phase="RUN_PENDING", run_id=R2,
                    run_outcome=None, samples=[], admit_seq=0, tx_seq=5,
                    pending=[pending(d.RUN_START, 4, 3111,
                                     target_run_id=R2)])
    next_run["pending"][0]["recipe_sha256"] = recipe
    steps.append(step({"kind": "send_request", "now_ms": 3111,
                       "type": d.RUN_START, "run_id": R2,
                       "recipe_sha256": recipe, "record_committed": True},
                      {"accepted": True, "action": "send_request"}, next_run))
    return {"id": "host/full_hello_selftest_run_completion_next_run",
            "description": "Fresh HELLO binding through selftest, four samples, completion and next run request",
            "start": old, "steps": steps}


def flow_missing_selftest_gate() -> dict:
    recipe = d.RECIPE_A.hex()
    start = host(phase="READY", run_id=0, selftest_overall=None,
                 pending=[], tx_seq=1, now_ms=20)
    return {"id": "host/run_rejected_without_selftest_or_record_gate",
            "description": "RUN_START requires real selftest PASS and committed record preconditions",
            "start": start,
            "steps": [step({"kind": "send_request", "now_ms": 20,
                             "type": d.RUN_START, "run_id": R,
                             "recipe_sha256": recipe,
                             "record_committed": True},
                            {"accepted": False,
                             "action": "run_precondition_missing"}, start)]}


def flow_invalid_selftest_counts() -> dict:
    start = host(phase="SELFTEST_PENDING", pending=[pending(
        d.SELFTEST_REQ, 1, 30)], tx_seq=2, now_ms=30,
                 selftest_overall=None)
    payload = d.pl_selftest_result(d.ST_PASS, 0, 0, 0)
    end = copy.deepcopy(start)
    end["now_ms"] = 31
    end["last_rx_seq"] = 1
    end["last_rx_logical_hex"] = frame(
        d.SELFTEST_RESULT, payload, seq=1, reply_to_seq=1)["logical_hex"]
    end["counters"] = counters(start, rejected_TE_PAYLOAD=1)
    return {"id": "host/selftest_pass_with_invalid_counts_rejected",
            "description": "PASS with zero attempted/passed counts cannot satisfy selftest gate",
            "start": start,
            "steps": [step(event_frame(d.SELFTEST_RESULT, payload, now_ms=31,
                                        seq=1, reply_to_seq=1),
                            {"accepted": False,
                             "action": "selftest_counts_rejected"}, end)]}


def flow_wrong_reply_phase() -> dict:
    recipe = d.RECIPE_A.hex()
    start = host(phase="SESSION", pending=[pending(
        d.RUN_START, 2, 40, target_run_id=R)], tx_seq=3, now_ms=40,
                 run_id=R, selftest_overall=d.ST_PASS)
    start["pending"][0]["recipe_sha256"] = recipe
    payload = d.pl_run_accepted(d.RECIPE_A[:8], 4)
    end = copy.deepcopy(start)
    end["now_ms"] = 41
    end["last_rx_seq"] = 1
    end["last_rx_logical_hex"] = frame(
        d.RUN_ACCEPTED, payload, run_id=R, seq=1,
        reply_to_seq=2)["logical_hex"]
    end["counters"] = counters(start, rejected_TE_STATE=1)
    return {"id": "host/run_accepted_wrong_reply_phase_rejected",
            "description": "RUN_ACCEPTED cannot be accepted while the host is in SESSION",
            "start": start,
            "steps": [step(event_frame(d.RUN_ACCEPTED, payload, now_ms=41,
                                        run_id=R, seq=1, reply_to_seq=2),
                            {"accepted": False, "action": "reply_phase_rejected"},
                            end)]}


def flow_multiple_expiry() -> dict:
    start = host(phase="RUNNING", pending=[
        pending(d.HEARTBEAT, 13, 100), pending(d.STATS_REQ, 14, 100)],
        now_ms=100, tx_seq=15)
    end = copy.deepcopy(start)
    end["now_ms"] = 1100
    end["phase"] = "RECOVERING"
    end["pending"] = []
    end["samples"] = []
    end["selftest_overall"] = None
    end["outbound_quiescent_ms"] = None
    end["run_outcome"] = "ABORTED"
    end["missed_heartbeats"] = 1
    end["counters"] = counters(start, rejected_TE_DEADLINE=2,
                                missed_heartbeat=1)
    return {"id": "host/simultaneous_expiry_counts_each_pending_once",
            "description": "Simultaneous heartbeat and stats deadlines overlap counters and teardown once",
            "start": start,
            "steps": [step({"kind": "tick", "now_ms": 1100},
                            {"accepted": False,
                             "action": "request_timeout_teardown",
                             "expired": ["HEARTBEAT", "STATS_REQ"]}, end)]}


def flow_rollover_timeout() -> dict:
    sent = 0xFFFFFF00
    now = 0x000002E8
    start = host(phase="RUN_PENDING", pending=[pending(
        d.RUN_START, 4, sent, target_run_id=R)], now_ms=sent, tx_seq=5)
    end = copy.deepcopy(start)
    end["now_ms"] = now
    end["phase"] = "RECOVERING"
    end["pending"] = []
    end["run_outcome"] = "ABORTED"
    end["samples"] = []
    end["selftest_overall"] = None
    end["outbound_quiescent_ms"] = None
    end["counters"] = counters(start, rejected_TE_DEADLINE=1)
    return {"id": "host/timeout_equality_across_u32_rollover",
            "description": "Exact 1000 ms RUN_START deadline expires across u32 rollover",
            "start": start,
            "steps": [step({"kind": "tick", "now_ms": now},
                            {"accepted": False, "action": "run_timeout_teardown",
                             "expired": ["RUN_START"]}, end)]}


def flow_last_tx_sequence() -> dict:
    start = host(phase="SESSION", run_id=0, selftest_overall=None,
                 pending=[], tx_seq=65535, now_ms=50)
    end = copy.deepcopy(start)
    end["now_ms"] = 50
    end["phase"] = "RECOVERING"
    end["pending"] = []
    end["selftest_overall"] = None
    end["outbound_quiescent_ms"] = None
    end["tx_seq"] = 65536
    return {"id": "host/last_tx_sequence_tears_down",
            "description": "The final sequence 65535 is sent once and the host enters recovery",
            "start": start,
            "steps": [step({"kind": "send_request", "now_ms": 50,
                             "type": d.SELFTEST_REQ, "seq": 65535},
                            {"accepted": True,
                             "action": "last_sequence_sent_teardown"}, end)]}


def flow_selftest_cancel_retry_past_old_deadline() -> dict:
    """Batch23/R2: a timely matched selftest ABORTED retires the cancelled
    SELFTEST_REQ (section 10.4), so a fresh request owns the next deadline."""
    start = host(phase="SESSION", run_id=0, admit_seq=0, selftest_overall=None,
                 pending=[], now_ms=0, tx_seq=1)
    first = copy.deepcopy(start)
    first.update(now_ms=0, phase="SELFTEST_PENDING", tx_seq=2,
                 pending=[pending(d.SELFTEST_REQ, 1, 0)])
    abort = copy.deepcopy(first)
    abort.update(now_ms=100, tx_seq=3,
                 pending=[pending(d.SELFTEST_REQ, 1, 0),
                          pending(d.ABORT, 2, 100, target_run_id=0,
                                  reason_code=7)])
    aborted_payload = d.pl_aborted(7, d.TO_ABORTED, d.DS_OK)
    cancelled = copy.deepcopy(abort)
    cancelled.update(now_ms=150, phase="SESSION", pending=[], last_rx_seq=1,
                     last_rx_logical_hex=frame(
                         d.ABORTED, aborted_payload, seq=1,
                         reply_to_seq=2)["logical_hex"],
                     counters=counters(abort, accepted=1))
    retry = copy.deepcopy(cancelled)
    retry.update(now_ms=200, phase="SELFTEST_PENDING", tx_seq=4,
                 pending=[pending(d.SELFTEST_REQ, 3, 200)])
    old_deadline = copy.deepcopy(retry)
    old_deadline["now_ms"] = 5000
    before_new_deadline = copy.deepcopy(retry)
    before_new_deadline["now_ms"] = 5199
    result_payload = d.pl_selftest_result(d.ST_PASS, 4, 4, 0)
    passed = copy.deepcopy(before_new_deadline)
    passed.update(now_ms=5199, phase="READY", pending=[],
                  selftest_overall=d.ST_PASS, last_rx_seq=2,
                  last_rx_logical_hex=frame(
                      d.SELFTEST_RESULT, result_payload, seq=2,
                      reply_to_seq=3)["logical_hex"],
                  counters=counters(before_new_deadline, accepted=1))
    no_expiry = {"accepted": False, "action": "no_expiry", "expired": []}
    return {"id": "host/r2_selftest_cancel_then_retry_past_old_deadline",
            "description": "Timely matched selftest ABORTED retires the cancelled request; a fresh selftest survives the old deadline and passes",
            "start": start,
            "steps": [
                step({"kind": "send_request", "now_ms": 0,
                      "type": d.SELFTEST_REQ, "seq": 1},
                     {"accepted": True, "action": "send_request"}, first),
                step({"kind": "send_request", "now_ms": 100, "type": d.ABORT,
                      "seq": 2, "reason_code": 7},
                     {"accepted": True, "action": "send_request"}, abort),
                step(event_frame(d.ABORTED, aborted_payload, now_ms=150,
                                 seq=1, reply_to_seq=2),
                     {"accepted": True, "action": "selftest_cancelled"},
                     cancelled),
                step({"kind": "send_request", "now_ms": 200,
                      "type": d.SELFTEST_REQ, "seq": 3},
                     {"accepted": True, "action": "send_request"}, retry),
                step({"kind": "tick", "now_ms": 5000}, no_expiry, old_deadline),
                step({"kind": "tick", "now_ms": 5199}, no_expiry,
                     before_new_deadline),
                step(event_frame(d.SELFTEST_RESULT, result_payload,
                                 now_ms=5199, seq=2, reply_to_seq=3),
                     {"accepted": True, "action": "record_selftest_pass"},
                     passed),
            ]}


def flow_selftest_cancel_keeps_heartbeat() -> dict:
    """Batch23/R2: selftest cancellation cleanup leaves an unrelated pending
    heartbeat owned; its own ACK later retires it inside its 1000 ms budget."""
    start = host(phase="SESSION", run_id=0, admit_seq=0, selftest_overall=None,
                 pending=[], now_ms=0, tx_seq=1)
    selftest = copy.deepcopy(start)
    selftest.update(now_ms=0, phase="SELFTEST_PENDING", tx_seq=2,
                    pending=[pending(d.SELFTEST_REQ, 1, 0)])
    heartbeat = copy.deepcopy(selftest)
    heartbeat.update(now_ms=100, tx_seq=3,
                     pending=[pending(d.SELFTEST_REQ, 1, 0),
                              pending(d.HEARTBEAT, 2, 100)])
    abort = copy.deepcopy(heartbeat)
    abort.update(now_ms=200, tx_seq=4,
                 pending=[pending(d.SELFTEST_REQ, 1, 0),
                          pending(d.HEARTBEAT, 2, 100),
                          pending(d.ABORT, 3, 200, target_run_id=0,
                                  reason_code=9)])
    aborted_payload = d.pl_aborted(9, d.TO_ABORTED, d.DS_OK)
    cancelled = copy.deepcopy(abort)
    cancelled.update(now_ms=300, phase="SESSION",
                     pending=[pending(d.HEARTBEAT, 2, 100)], last_rx_seq=1,
                     last_rx_logical_hex=frame(
                         d.ABORTED, aborted_payload, seq=1,
                         reply_to_seq=3)["logical_hex"],
                     counters=counters(abort, accepted=1))
    retry = copy.deepcopy(cancelled)
    retry.update(now_ms=400, phase="SELFTEST_PENDING", tx_seq=5,
                 pending=[pending(d.HEARTBEAT, 2, 100),
                          pending(d.SELFTEST_REQ, 4, 400)])
    ack_payload = d.pl_heartbeat_ack(d.RUN_STATE_VALUE["RS_SELFTEST"], 500000)
    acked = copy.deepcopy(retry)
    acked.update(now_ms=500, pending=[pending(d.SELFTEST_REQ, 4, 400)],
                 last_rx_seq=2,
                 last_rx_logical_hex=frame(
                     d.HEARTBEAT_ACK, ack_payload, seq=2,
                     reply_to_seq=2)["logical_hex"],
                 counters=counters(retry, accepted=1))
    old_deadline = copy.deepcopy(acked)
    old_deadline["now_ms"] = 5000
    result_payload = d.pl_selftest_result(d.ST_PASS, 4, 4, 0)
    passed = copy.deepcopy(old_deadline)
    passed.update(now_ms=5300, phase="READY", pending=[],
                  selftest_overall=d.ST_PASS, last_rx_seq=3,
                  last_rx_logical_hex=frame(
                      d.SELFTEST_RESULT, result_payload, seq=3,
                      reply_to_seq=4)["logical_hex"],
                  counters=counters(old_deadline, accepted=1))
    return {"id": "host/r2_selftest_cancel_retains_unrelated_heartbeat",
            "description": "Selftest cancellation retires only the cancelled selftest; the pending heartbeat keeps ownership and the fresh selftest passes after the old deadline",
            "start": start,
            "steps": [
                step({"kind": "send_request", "now_ms": 0,
                      "type": d.SELFTEST_REQ, "seq": 1},
                     {"accepted": True, "action": "send_request"}, selftest),
                step({"kind": "send_heartbeat", "now_ms": 100, "seq": 2},
                     {"accepted": True, "action": "heartbeat_sent"}, heartbeat),
                step({"kind": "send_request", "now_ms": 200, "type": d.ABORT,
                      "seq": 3, "reason_code": 9},
                     {"accepted": True, "action": "send_request"}, abort),
                step(event_frame(d.ABORTED, aborted_payload, now_ms=300,
                                 seq=1, reply_to_seq=3),
                     {"accepted": True, "action": "selftest_cancelled"},
                     cancelled),
                step({"kind": "send_request", "now_ms": 400,
                      "type": d.SELFTEST_REQ, "seq": 4},
                     {"accepted": True, "action": "send_request"}, retry),
                step(event_frame(d.HEARTBEAT_ACK, ack_payload, now_ms=500,
                                 seq=2, reply_to_seq=2),
                     {"accepted": True, "action": "liveness_confirmed"}, acked),
                step({"kind": "tick", "now_ms": 5000},
                     {"accepted": False, "action": "no_expiry", "expired": []},
                     old_deadline),
                step(event_frame(d.SELFTEST_RESULT, result_payload,
                                 now_ms=5300, seq=3, reply_to_seq=4),
                     {"accepted": True, "action": "record_selftest_pass"},
                     passed),
            ]}


def batch23_flows() -> list[dict]:
    return [flow_selftest_cancel_retry_past_old_deadline(),
            flow_selftest_cancel_keeps_heartbeat()]


def corpus() -> dict:
    flows = [flow_timeout_once(), flow_heartbeat_misses()]
    flows.extend(flow_aborted())
    flows.extend([flow_stale_recovery(), flow_rebind_boundary(),
                  flow_transport_quiescent(), flow_successful_lifecycle(),
                  flow_full_hello_lifecycle(),
                  flow_missing_selftest_gate(), flow_invalid_selftest_counts(),
                  flow_wrong_reply_phase(), flow_multiple_expiry(),
                  flow_rollover_timeout(), flow_last_tx_sequence()])
    # Batch23 flows are appended; the original 17 flow objects are unchanged.
    flows.extend(batch23_flows())
    return {
        "schema_version": 1,
        "protocol_version": 1,
        "contract_revision": 2,
        "task": "T03A-R2-HOST-CORPUS",
        "purpose": "Independent literal multi-event host lifecycle expectations",
        "execution": "Authored expectations only; no model-under-test is imported.",
        "evidence_origin": "synthetic only",
        "state_field_note": "Every start and expected state is complete; pending contains only bounded active requests, each with consumed=false and explicit target/reason metadata where applicable. Expired requests are removed after one consumption.",
        "flows": flows,
    }


def main(argv: list[str]) -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--out", type=pathlib.Path,
                        default=HERE.parent / "state-host-flow-vectors-v1.json")
    parser.add_argument("--check", action="store_true",
                        help="compare authored bytes with the existing output")
    args = parser.parse_args(argv)
    raw = (json.dumps(corpus(), indent=2, sort_keys=False) + "\n").encode("utf-8")
    if args.check:
        if not args.out.exists() or args.out.read_bytes() != raw:
            print("FAIL: output differs from independently authored bytes")
            return 1
        print(f"PASS: {len(corpus()['flows'])} host flows; byte equality verified")
        return 0
    args.out.write_bytes(raw)
    print(f"wrote {args.out} ({len(corpus()['flows'])} host flows, {len(raw)} bytes)")
    return 0


if __name__ == "__main__":
    raise SystemExit(main(sys.argv[1:]))
