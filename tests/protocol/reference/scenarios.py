#!/usr/bin/env python3
"""Author tests/protocol/state-vectors-v1.json: typed session-state scenarios.

Each scenario carries a COMPLETE starting state, one typed event and the
expected local class, wire response, next state, session action and counter
deltas.  No prose state names, no "same as this frame", no unspecified cache.

Reproducibility tooling for T03A-R, not production code.  The scenarios are
executed by tests/protocol/reference/evaluate_state.py against
tests/protocol/reference/state_model.py; T03B must execute the same corpus in
both C and Python.  Nothing here is a measurement: every clock value, identity
and raw code is injected synthetic test data.

Run:  python tests/protocol/reference/scenarios.py [--out PATH]
"""

from __future__ import annotations

import argparse
import json
import pathlib
import sys

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))
import derive as d  # noqa: E402

SCENARIOS: list[dict] = []

S, B, R = d.SESSION_A, d.BOOT_A, d.RUN_A
S_OTHER, B_OTHER, R_NEXT = d.SESSION_B, d.BOOT_B, d.RUN_B


# ----------------------------------------------------------------------
# Start-state builders.  Every field is emitted explicitly.
# ----------------------------------------------------------------------
def device_state(**over) -> dict:
    state = {
        "endpoint": "device",
        "run_state": "RS_READY",
        "work_active": False,
        "epoch_valid": True,
        "boot_id": B,
        "bound_session_id": S,
        "selftest_overall": None,
        "last_rx_seq": 0,
        "tx_seq": 1,
        "highest_run_id": 0,
        "active_run_id": 0,
        "admit_seq": 0,
        "selftest_req_seq": 0,
        "cache": None,
        "now_ms": 10000,
        "run_start_ms": None,
        "last_owner_hb_ms": None,
        "selftest_start_ms": None,
        "uptime_us": 123456,
        "samples": [],
        "first_driver_status": d.DS_OK,
        "partial_frame": None,
        "cancellation_completes": True,
        "counters": {},
    }
    state.update(over)
    return state


def host_state(**over) -> dict:
    state = {
        "endpoint": "host",
        "phase": "RUNNING",
        "session_id": S,
        "boot_id": B,
        "run_id": R,
        "host_nonce": d.NONCE_A,
        "admit_seq": 4,
        "pending": [],
        "samples": [],
        "run_outcome": None,
        "missed_heartbeats": 0,
        "now_ms": 10000,
        "outbound_quiescent_ms": None,
        "selftest_overall": None,
        "tx_seq": 5,
        "last_rx_seq": 0,
        "last_rx_logical_hex": None,
    }
    state.update(over)
    return state


def pending(mtype: int, seq: int, sent_ms: int) -> dict:
    return {"type": mtype, "type_name": d.TYPE_NAME[mtype], "seq": seq,
            "sent_ms": sent_ms}


def rx(mtype: int, payload: bytes, *, session_id=S, boot_id=B, run_id=0,
       seq=1, reply_to_seq=0) -> dict:
    logical = d.logical_frame(mtype, payload, session_id=session_id,
                              boot_id=boot_id, run_id=run_id, seq=seq,
                              reply_to_seq=reply_to_seq)
    return {
        "kind": "rx_frame",
        "wire_hex": d.wire(logical).hex(),
        "logical_hex": logical.hex(),
        "decoded": d.decode_fields(logical),
    }


def expect(**kw) -> dict:
    return kw


def scn(sid: str, group: str, findings: list[str], description: str,
        start: dict, event: dict, expected: dict, *, notes: str = "",
        wire_vector_id: str | None = None) -> None:
    entry = {
        "id": sid,
        "group": group,
        "endpoint": start["endpoint"],
        "review_findings": findings,
        "description": description,
        "start": start,
        "event": event,
        "expect": expected,
        "origin": "synthetic",
    }
    if wire_vector_id:
        entry["wire_vector_id"] = wire_vector_id
    if notes:
        entry["notes"] = notes
    SCENARIOS.append(entry)


HB = d.pl_heartbeat_ack(d.RS_RUNNING, 123456)
RUN_START_PL = d.pl_run_start(d.RECIPE_A)
HELLO_PL = d.pl_hello(1, 1, d.NONCE_A)


def err_payload(klass: int, detail: str, offending_type: int,
                offending_seq: int) -> str:
    return d.pl_error(klass, d.DETAIL[klass][detail], offending_type,
                      offending_seq).hex()


def wire_error(klass: int, detail: str, offending_type: int,
               offending_seq: int) -> dict:
    return {"type_name": "ERROR", "reply_to_seq": offending_seq,
            "payload_hex": err_payload(klass, detail, offending_type,
                                       offending_seq)}


# ======================================================================
# A1 - duplicates, replay and the bounded cache
# ======================================================================
def build_duplicates() -> None:
    abort_frame = rx(d.ABORT, d.pl_abort(1), run_id=R, seq=50)
    cached_response = {"type_name": "ABORTED", "reply_to_seq": 50,
                       "payload_hex": d.pl_aborted(1, d.TO_ABORTED, d.DS_OK).hex()}
    start = device_state(run_state="RS_READY", last_rx_seq=50, tx_seq=9,
                         highest_run_id=R,
                         cache={"request_logical_hex": abort_frame["logical_hex"],
                                "response": cached_response})
    scn("duplicate/exact_retransmission_serves_cache", "duplicates", ["A1"],
        "byte-identical retransmission of the last accepted command is served "
        "from the cache without re-executing anything",
        start, abort_frame,
        expect(accepted=False, local_class=None, local_detail=None,
               wire_response=dict(cached_response, cached=True),
               next_run_state="RS_READY", session_action="none",
               counters={"duplicate": 1}),
        notes="Comparison is over the complete validated logical bytes, not a "
              "CRC or a hash. No second acquisition, no renewed deadline.",
        wire_vector_id="duplicate/exact_retransmission")

    # Searched CRC collision, host to device: two RUN_START frames naming
    # DIFFERENT recipes but sharing sequence 4 and one CRC.
    recipe_a, recipe_b, shared_crc = d.search_crc_collision(
        d.RUN_START,
        lambda i: d.pl_run_start(d.RECIPE_A[:28] + i.to_bytes(4, "big")),
        session_id=S, boot_id=B, run_id=R, seq=4)
    lg_a = d.logical_frame(d.RUN_START, recipe_a, session_id=S, boot_id=B,
                           run_id=R, seq=4)
    frame_b = rx(d.RUN_START, recipe_b, run_id=R, seq=4)
    assert lg_a[-2:] == bytes.fromhex(frame_b["logical_hex"])[-2:]
    assert recipe_a[:32] != recipe_b[:32]
    scn("duplicate/same_crc_different_recipe_rejected", "duplicates", ["A1"],
        "a RUN_START sharing the cached frame's sequence and CRC but naming a "
        "different recipe is a replay, not a retransmission",
        device_state(run_state="RS_READY", selftest_overall=d.ST_PASS,
                     last_rx_seq=4, tx_seq=11, highest_run_id=R,
                     cache={"request_logical_hex": lg_a.hex(),
                            "response": {"type_name": "RUN_ACCEPTED",
                                         "reply_to_seq": 4,
                                         "payload_hex": d.pl_run_accepted(
                                             recipe_a[:8], 4).hex()}}),
        frame_b,
        expect(accepted=False, local_class="TE_SEQUENCE",
               local_detail="DUPLICATE_DIFFERENT_BYTES", wire_response=None,
               next_run_state="RS_READY", session_action="none",
               counters={"replay": 1, "rejected_TE_SEQUENCE": 1}),
        notes=f"Both frames carry CRC 0x{shared_crc:04X} and sequence 4 and "
              "differ in recipe_sha256, the field that decides what is "
              "measured. Under a CRC-equality cache the device would answer "
              "the stored RUN_ACCEPTED echoing the FIRST recipe while the host "
              "believed the second was admitted. Exact logical-byte comparison "
              "closes it; the frame is rejected locally with no reply, because "
              "a frame failing sequence trust is not attributable to a trusted "
              "request.",
        wire_vector_id="duplicate/run_start_crc_collision_b")

    # The same defect in the device-to-host direction, where the host applies
    # its own separately defined duplicate rule and never replies.
    sample_a, sample_b, sample_crc = d.search_crc_collision(
        d.SAMPLE,
        lambda i: d.pl_sample(0, 0, 4660, d.profile1_config_readback(0),
                              1000 + i, 17000, 18500),
        session_id=S, boot_id=B, run_id=R, seq=40, reply_to_seq=4)
    lg_sample_a = d.logical_frame(d.SAMPLE, sample_a, session_id=S, boot_id=B,
                                  run_id=R, seq=40, reply_to_seq=4)
    scn("duplicate/host_same_crc_different_bytes_rejected", "duplicates",
        ["A1", "A3"],
        "the host rejects a SAMPLE sharing the previous frame's sequence and "
        "CRC but differing in its timestamp bytes",
        host_state(last_rx_seq=40, last_rx_logical_hex=lg_sample_a.hex(),
                   samples=[{"channel_index": 0, "sample_index": 0,
                             "payload_hex": sample_a.hex()}]),
        rx(d.SAMPLE, sample_b, run_id=R, seq=40, reply_to_seq=4),
        expect(accepted=False, local_class="TE_SEQUENCE",
               local_detail="DUPLICATE_DIFFERENT_BYTES", next_phase="RUNNING",
               session_action="none", run_outcome=None,
               counters={"replay": 1, "rejected_TE_SEQUENCE": 1}),
        notes=f"Both frames carry CRC 0x{sample_crc:04X} and sequence 40. The "
              "host's duplicate rule is defined separately from the device's "
              "command cache: the host never answers a device reply, so an "
              "exact duplicate is counted and dropped and a differing one is "
              "rejected. No cached response is ever re-sent by the host.",
        wire_vector_id="duplicate/sample_crc_collision_b")

    scn("duplicate/same_seq_different_bytes_rejected", "duplicates", ["A1"],
        "same sequence, different reason code, different CRC",
        device_state(run_state="RS_RUNNING", active_run_id=R, admit_seq=4,
                     highest_run_id=R, last_rx_seq=50, tx_seq=9,
                     run_start_ms=9000, last_owner_hb_ms=9500,
                     cache={"request_logical_hex": abort_frame["logical_hex"],
                            "response": cached_response}),
        rx(d.ABORT, d.pl_abort(2), run_id=R, seq=50),
        expect(accepted=False, local_class="TE_SEQUENCE",
               local_detail="DUPLICATE_DIFFERENT_BYTES", wire_response=None,
               next_run_state="RS_RUNNING", session_action="none",
               counters={"replay": 1, "rejected_TE_SEQUENCE": 1}),
        notes="Treating this as a retransmission would let a stale ABORT kill "
              "a live run.",
        wire_vector_id="duplicate/same_seq_different_bytes")

    scn("duplicate/stale_outside_cache_rejected", "duplicates", ["A1", "A7"],
        "an older correctly formed command arriving after newer traffic is "
        "outside the one-entry cache and is rejected, never re-executed",
        device_state(run_state="RS_RUNNING", active_run_id=R, admit_seq=4,
                     highest_run_id=R, last_rx_seq=52, tx_seq=12,
                     run_start_ms=9000, last_owner_hb_ms=9500,
                     cache={"request_logical_hex": abort_frame["logical_hex"],
                            "response": cached_response}),
        rx(d.HEARTBEAT, b"", run_id=R, seq=48),
        expect(accepted=False, local_class="TE_SEQUENCE",
               local_detail="NOT_INCREASING", wire_response=None,
               next_run_state="RS_RUNNING", session_action="none",
               counters={"replay": 1, "rejected_TE_SEQUENCE": 1}),
        wire_vector_id="duplicate/stale_outside_cache")

    run_frame = rx(d.RUN_START, RUN_START_PL, run_id=R, seq=4)
    accepted_response = {"type_name": "RUN_ACCEPTED", "reply_to_seq": 4,
                         "payload_hex": d.pl_run_accepted(d.RECIPE_A[:8], 4).hex()}
    scn("duplicate/run_start_after_terminal_no_reexecution", "duplicates",
        ["A1", "A7"],
        "an exact duplicate RUN_START arriving after the run has terminated "
        "re-sends the cached RUN_ACCEPTED and starts no second acquisition",
        device_state(run_state="RS_READY", last_rx_seq=4, tx_seq=14,
                     highest_run_id=R, selftest_overall=d.ST_PASS,
                     cache={"request_logical_hex": run_frame["logical_hex"],
                            "response": accepted_response}),
        run_frame,
        expect(accepted=False, local_class=None, local_detail=None,
               wire_response=dict(accepted_response, cached=True),
               next_run_state="RS_READY", session_action="none",
               counters={"duplicate": 1}),
        notes="Duplicate arrivals stay harmless. Re-executing a terminal run "
              "id is impossible because the cached response is replayed "
              "instead of the command.")


# ======================================================================
# A2 - partial frames and the receiver's timers
# ======================================================================
def build_framing() -> None:
    scn("framing/partial_expiry_without_new_bytes", "framing", ["A2"],
        "a partial frame expires on a timer tick even though no further byte "
        "has arrived",
        device_state(partial_frame={"age_start_ms": 8000, "bytes_held": 10},
                     now_ms=8000),
        {"kind": "tick", "now_ms": 10000},
        expect(accepted=False, local_class="TE_DEADLINE",
               local_detail="PARTIAL_FRAME_EXPIRY", wire_response=None,
               next_run_state="RS_READY", session_action="drop_partial_frame",
               counters={"partial_expiry": 1, "rejected_TE_DEADLINE": 1}),
        notes="Equality is expiry: 10000 - 8000 == 2000 ms expires. Callers "
              "can expire a partial frame with no new input.")

    scn("framing/partial_age_not_reset_by_fragment", "framing", ["A2"],
        "the age of a partial frame runs from its first non-zero byte and is "
        "not restarted by a later fragment",
        device_state(partial_frame={"age_start_ms": 8000, "bytes_held": 14,
                                    "last_fragment_ms": 9500}, now_ms=9500),
        {"kind": "tick", "now_ms": 10000},
        expect(accepted=False, local_class="TE_DEADLINE",
               local_detail="PARTIAL_FRAME_EXPIRY", wire_response=None,
               next_run_state="RS_READY", session_action="drop_partial_frame",
               counters={"partial_expiry": 1, "rejected_TE_DEADLINE": 1}),
        notes="A fragment at 9500 ms does not buy another 2000 ms. Without "
              "this rule a slow trickle of bytes could hold the buffer open "
              "indefinitely.")

    scn("framing/idle_delimiters_start_no_timer", "framing", ["A2"],
        "delimiters on an idle line leave no partial frame, so nothing expires",
        device_state(partial_frame=None, now_ms=8000),
        {"kind": "tick", "now_ms": 12000},
        expect(accepted=False, local_class=None, local_detail=None,
               wire_response=None, next_run_state="RS_READY",
               session_action="none", counters={}),
        wire_vector_id="framing/empty_block_delimiter_only")


# ======================================================================
# A3 - correlation
# ======================================================================
def build_correlation() -> None:
    scn("correlation/delayed_ack_cannot_satisfy_next", "correlation", ["A3"],
        "a HEARTBEAT_ACK correlated to heartbeat 12 cannot satisfy the "
        "outstanding heartbeat 13",
        host_state(pending=[pending(d.HEARTBEAT, 13, 9800)], now_ms=10000),
        rx(d.HEARTBEAT_ACK, HB, run_id=R, seq=30, reply_to_seq=12),
        expect(accepted=False, local_class="TE_SEQUENCE",
               local_detail="CORRELATION_MISMATCH", next_phase="RUNNING",
               session_action="none", run_outcome=None,
               counters={"rejected_TE_SEQUENCE": 1}),
        notes="Independent per-direction counters cannot say which request a "
              "reply answers. Without reply_to_seq a late ACK would silently "
              "renew the next heartbeat's deadline.",
        wire_vector_id="correlation/heartbeat_ack_for_seq_12")

    scn("correlation/unsolicited_reply_ignored", "correlation", ["A3"],
        "a device response carrying reply_to_seq 0 correlates to nothing",
        host_state(phase="RUN_PENDING",
                   pending=[pending(d.RUN_START, 4, 9900)], now_ms=10000),
        rx(d.RUN_ACCEPTED, d.pl_run_accepted(d.RECIPE_A[:8], 4), run_id=R,
           seq=31, reply_to_seq=0),
        expect(accepted=False, local_class="TE_SEQUENCE",
               local_detail="CORRELATION_MISMATCH", next_phase="RUN_PENDING",
               session_action="none", run_outcome=None,
               counters={"rejected_TE_SEQUENCE": 1}),
        wire_vector_id="correlation/device_reply_without_correlation")

    scn("correlation/late_reply_never_accepted", "correlation", ["A3", "A9"],
        "a correctly correlated HEARTBEAT_ACK arriving exactly at its 1000 ms "
        "budget is late, and lateness is never forgiven retroactively",
        host_state(pending=[pending(d.HEARTBEAT, 13, 9000)], now_ms=10000),
        rx(d.HEARTBEAT_ACK, HB, run_id=R, seq=30, reply_to_seq=13),
        expect(accepted=False, local_class="TE_DEADLINE",
               local_detail="RESPONSE_DEADLINE", next_phase="RUNNING",
               session_action="late_reply_never_accepted", run_outcome=None,
               counters={"rejected_TE_DEADLINE": 1}),
        notes="Strict equality expiry, matching D16 for the driver, so one "
              "rule holds across the whole system.")

    scn("correlation/sample_wrong_admitting_sequence", "correlation", ["A3"],
        "a SAMPLE correlating to a sequence that did not admit this run is "
        "not evidence about this run",
        host_state(samples=[], admit_seq=4),
        rx(d.SAMPLE, d.pl_sample(0, 0, 4660, d.profile1_config_readback(0),
                                 1000, 17000, 18500), run_id=R, seq=32,
           reply_to_seq=99),
        expect(accepted=False, local_class="TE_SEQUENCE",
               local_detail="CORRELATION_MISMATCH", next_phase="RUNNING",
               session_action="none", run_outcome=None,
               counters={"rejected_TE_SEQUENCE": 1}))

    scn("correlation/host_request_correlation_is_zero", "correlation", ["A3"],
        "the device accepts a heartbeat whose reply_to_seq is 0, as every "
        "host request must be",
        device_state(run_state="RS_RUNNING", active_run_id=R, admit_seq=4,
                     highest_run_id=R, last_rx_seq=12, tx_seq=20,
                     run_start_ms=9000, last_owner_hb_ms=9500),
        rx(d.HEARTBEAT, b"", run_id=R, seq=13),
        expect(accepted=True, local_class=None, local_detail=None,
               wire_response={"type_name": "HEARTBEAT_ACK", "reply_to_seq": 13,
                              "payload_hex": d.pl_heartbeat_ack(d.RS_RUNNING,
                                                                123456).hex()},
               next_run_state="RS_RUNNING", session_action="renew_liveness",
               counters={"accepted": 1}),
        notes="Only a valid new owner heartbeat renews device liveness.")


# ======================================================================
# A4 - boot epoch, reset and the limits of what a reset proves
# ======================================================================
def build_epoch() -> None:
    scn("epoch/absent_provider_blocks_session", "epoch", ["A4", "RQ04"],
        "with no valid boot epoch the device opens no session and sends "
        "nothing at all",
        device_state(run_state="RS_IDLE", bound_session_id=0, epoch_valid=False,
                     boot_id=0, tx_seq=0),
        rx(d.HELLO, HELLO_PL, boot_id=0, seq=1),
        expect(accepted=False, local_class="TE_RESOURCE",
               local_detail="EPOCH_UNAVAILABLE", wire_response=None,
               next_run_state="RS_IDLE", session_action="none",
               counters={"rejected_TE_RESOURCE": 1}),
        notes="No HELLO_ACK and no ERROR with boot_id 0 or an invented boot "
              "identity. The failure is surfaced through the device's local "
              "diagnostic interface; the host observes only a handshake "
              "timeout and must not infer the cause from silence.")

    scn("epoch/lost_mid_session_invalidates", "epoch", ["A4", "RQ04"],
        "epoch validity lost during a bound session stops the session rather "
        "than continuing to issue frames under a known-invalid identity",
        device_state(run_state="RS_READY", epoch_valid=False, tx_seq=6),
        {"kind": "tick", "now_ms": 11000},
        expect(accepted=False, local_class="TE_RESOURCE",
               local_detail="EPOCH_UNAVAILABLE", wire_response=None,
               next_run_state="RS_FAULT", session_action="invalidate",
               counters={"rejected_TE_RESOURCE": 1}))

    scn("epoch/reset_before_admission", "epoch", ["A4"],
        "the device rebooted before admitting the run, so the host's frame "
        "carries a dead epoch",
        device_state(run_state="RS_READY", boot_id=B_OTHER, last_rx_seq=3,
                     selftest_overall=d.ST_PASS, tx_seq=4),
        rx(d.RUN_START, RUN_START_PL, boot_id=B, run_id=R, seq=4),
        expect(accepted=False, local_class="TE_IDENTITY",
               local_detail="BOOT_MISMATCH", wire_response=None,
               next_run_state="RS_READY", session_action="none",
               counters={"rejected_TE_IDENTITY": 1}),
        notes="Silent: a frame naming a boot epoch that is not the current "
              "one is not attributable to the bound owner, so it is counted "
              "and dropped rather than answered.")

    scn("epoch/observed_change_aborts_run", "epoch", ["A4"],
        "the host observes a changed boot epoch during a run and can never "
        "record PASS for it",
        host_state(phase="RUNNING", pending=[pending(d.HEARTBEAT, 13, 9800)]),
        rx(d.HEARTBEAT_ACK, HB, boot_id=B_OTHER, run_id=R, seq=30,
           reply_to_seq=13),
        expect(accepted=False, local_class="TE_IDENTITY",
               local_detail="BOOT_MISMATCH", next_phase="RECOVERING",
               session_action="invalidate", run_outcome="ABORTED",
               counters={"rejected_TE_IDENTITY": 1}),
        notes="What is guaranteed: once a reset is OBSERVED, an aborted run "
              "cannot revive. What is not: receiving a completion does not "
              "prove the device is currently alive.")

    scn("epoch/buffered_old_reply_after_change", "epoch", ["A4"],
        "a completion buffered from before the reset arrives after the host "
        "has already bound a new epoch",
        host_state(phase="RECOVERING", boot_id=B_OTHER, run_outcome="ABORTED"),
        rx(d.RUN_COMPLETE,
           d.pl_run_complete(d.TO_COMPLETED, 4, 4, d.DS_OK, 74000, 0),
           boot_id=B, run_id=R, seq=8, reply_to_seq=4),
        expect(accepted=False, local_class="TE_STATE",
               local_detail="NOT_LEGAL_IN_STATE", next_phase="RECOVERING",
               session_action="discard_old_session_traffic",
               run_outcome="ABORTED",
               counters={"rejected_TE_STATE": 1}),
        notes="The record stays ABORTED. A late completion never turns a "
              "transport timeout into a success.")

    scn("epoch/completion_received_before_unobserved_reset", "epoch", ["A4"],
        "a completion that arrives before any reset is observed is accepted, "
        "and that acceptance proves less than it looks",
        host_state(phase="RUNNING",
                   samples=[{"channel_index": c, "sample_index": 0,
                             "payload_hex": d.pl_sample(
                                 c, 0, 4660 + c, d.profile1_config_readback(c),
                                 1000, 17000, 18500).hex()} for c in range(4)]),
        rx(d.RUN_COMPLETE,
           d.pl_run_complete(d.TO_COMPLETED, 4, 4, d.DS_OK, 74000, 0),
           run_id=R, seq=8, reply_to_seq=4),
        expect(accepted=True, local_class=None, local_detail=None,
               next_phase="TERMINATED", session_action="commit_complete_run",
               run_outcome="COMPLETED", counters={"accepted": 1}),
        notes="LIMITATION, stated rather than hidden: receipt of a buffered "
              "completion does not prove the device is currently alive, nor "
              "that no reset happened after acquisition finished. Only an "
              "observed epoch change can establish that, and Q18 gates whether "
              "a real device can supply a fresh epoch at all.")


# ======================================================================
# A5 - identity precedence and session ownership
# ======================================================================
def build_identity() -> None:
    running = dict(run_state="RS_RUNNING", active_run_id=R, admit_seq=4,
                   highest_run_id=R, last_rx_seq=12, tx_seq=20,
                   run_start_ms=9000, last_owner_hb_ms=9500)

    scn("identity/foreign_hello_during_run", "identity", ["A5"],
        "a HELLO from a different session does not touch a live run",
        device_state(**running),
        rx(d.HELLO, HELLO_PL, session_id=S_OTHER, boot_id=0, seq=1),
        expect(accepted=False, local_class="TE_IDENTITY",
               local_detail="SESSION_MISMATCH", wire_response=None,
               next_run_state="RS_RUNNING", session_action="none",
               counters={"rejected_TE_IDENTITY": 1}),
        notes="Session is compared before boot, so stale foreign traffic can "
              "never overwrite the host binding or abort another owner's run.")

    scn("identity/owner_hello_while_live_refused", "identity", ["A5", "RQ03"],
        "even the current owner cannot re-handshake over its own live run",
        device_state(**running),
        rx(d.HELLO, HELLO_PL, session_id=S, boot_id=0, seq=13),
        expect(accepted=False, local_class="TE_STATE",
               local_detail="NOT_QUIESCENT",
               wire_response=wire_error(d.TE_STATE, "NOT_QUIESCENT", d.HELLO, 13),
               next_run_state="RS_RUNNING", session_action="none",
               counters={"rejected_TE_STATE": 1}),
        notes="A current-owner HELLO retransmission cannot reset a live task. "
              "This one is answered because it is attributable to the bound "
              "owner; the foreign HELLO above is not.")

    scn("identity/unbound_non_hello_is_te_state", "identity", ["A5", "RQ02"],
        "in unbound RS_IDLE every non-HELLO message is TE_STATE and is never "
        "answered",
        device_state(run_state="RS_IDLE", bound_session_id=0, tx_seq=0),
        rx(d.HEARTBEAT, b"", run_id=R, seq=1),
        expect(accepted=False, local_class="TE_STATE",
               local_detail="NOT_LEGAL_IN_STATE", wire_response=None,
               next_run_state="RS_IDLE", session_action="none",
               counters={"rejected_TE_STATE": 1}))

    scn("identity/hello_nonzero_boot_rejected", "identity", ["A5", "A8"],
        "HELLO is the only frame permitted to carry boot_id 0, and it must",
        device_state(run_state="RS_IDLE", bound_session_id=0, tx_seq=0),
        rx(d.HELLO, HELLO_PL, boot_id=B, seq=1),
        expect(accepted=False, local_class="TE_IDENTITY",
               local_detail="NONZERO_BOOT_IN_HELLO", wire_response=None,
               next_run_state="RS_IDLE", session_action="none",
               counters={"rejected_TE_IDENTITY": 1}),
        wire_vector_id="payload/hello_with_nonzero_boot")

    scn("identity/different_session_old_boot", "identity", ["A5"],
        "a frame from another session carrying a stale epoch fails on session "
        "first, so the boot comparison is never reached",
        device_state(**running),
        rx(d.HEARTBEAT, b"", session_id=S_OTHER, boot_id=B_OTHER, run_id=R,
           seq=13),
        expect(accepted=False, local_class="TE_IDENTITY",
               local_detail="SESSION_MISMATCH", wire_response=None,
               next_run_state="RS_RUNNING", session_action="none",
               counters={"rejected_TE_IDENTITY": 1}))

    scn("identity/run_id_zero_during_run", "identity", ["A5", "A8"],
        "run-scoped traffic carrying run_id 0 while a run is active",
        device_state(**running),
        rx(d.HEARTBEAT, b"", run_id=0, seq=13),
        expect(accepted=False, local_class="TE_IDENTITY",
               local_detail="RUN_MISMATCH",
               wire_response=wire_error(d.TE_IDENTITY, "RUN_MISMATCH",
                                        d.HEARTBEAT, 13),
               next_run_state="RS_RUNNING", session_action="none",
               counters={"rejected_TE_IDENTITY": 1}),
        notes="Answered, because the bound owner named the wrong run rather "
              "than the frame being foreign. This is the one identity fault "
              "that is response-eligible.",
        wire_vector_id="payload/run_id_zero_during_run")

    scn("identity/wrong_run_id_during_run", "identity", ["A5"],
        "the bound owner names a run the device is not executing",
        device_state(**running),
        rx(d.ABORT, d.pl_abort(1), run_id=R_NEXT, seq=13),
        expect(accepted=False, local_class="TE_IDENTITY",
               local_detail="RUN_MISMATCH",
               wire_response=wire_error(d.TE_IDENTITY, "RUN_MISMATCH", d.ABORT, 13),
               next_run_state="RS_RUNNING", session_action="none",
               counters={"rejected_TE_IDENTITY": 1}),
        notes="A stale ABORT for another run must not stop this one.")

    scn("identity/fault_quiescent_accepts_fresh_hello", "identity",
        ["A5", "RQ03"],
        "a recoverable FAULT with no work outstanding may bind a fresh session",
        device_state(run_state="RS_FAULT", work_active=False,
                     bound_session_id=S, selftest_overall=d.ST_PASS,
                     last_rx_seq=30, tx_seq=25, highest_run_id=R),
        rx(d.HELLO, HELLO_PL, session_id=S, boot_id=0, seq=31),
        expect(accepted=True, local_class=None, local_detail=None,
               wire_response={"type_name": "HELLO_ACK", "reply_to_seq": 31,
                              "payload_hex": d.pl_hello_ack(
                                  1, d.NONCE_A, d.LABEL_A, d.CAP_SINGLE_SHOT,
                                  d.FW_BUILD_A, d.DRV_SRC_A, 0, 0,
                                  b"\x00" * 8, d.MAX_PAYLOAD, 4).hex()},
               next_run_state="RS_SESSION", session_action="bind",
               counters={"accepted": 1}),
        notes="Binding clears the old per-session selftest, correlation and "
              "sequence/run caches. It does not clear boot-local diagnostic "
              "counters, which survive until the next boot.")

    scn("identity/fault_non_quiescent_refuses_hello", "identity",
        ["A5", "RQ03"],
        "a FAULT with a callback still outstanding is not quiescent and binds "
        "nothing",
        device_state(run_state="RS_FAULT", work_active=True,
                     bound_session_id=S, last_rx_seq=30, tx_seq=25),
        rx(d.HELLO, HELLO_PL, session_id=S, boot_id=0, seq=31),
        expect(accepted=False, local_class="TE_STATE",
               local_detail="NOT_QUIESCENT",
               wire_response=wire_error(d.TE_STATE, "NOT_QUIESCENT", d.HELLO, 31),
               next_run_state="RS_FAULT", session_action="none",
               counters={"rejected_TE_STATE": 1}))


# ======================================================================
# A6 - lifecycle, selftest and terminal outcomes
# ======================================================================
def build_lifecycle() -> None:
    scn("lifecycle/selftest_req_enters_selftest", "lifecycle", ["A6", "RQ06"],
        "SELFTEST_REQ moves a quiescent bound device into RS_SELFTEST and "
        "invalidates any previous PASS",
        device_state(run_state="RS_READY", selftest_overall=d.ST_PASS,
                     last_rx_seq=2, tx_seq=3),
        rx(d.SELFTEST_REQ, b"", seq=3),
        expect(accepted=True, local_class=None, local_detail=None,
               wire_response=None, next_run_state="RS_SELFTEST",
               session_action="clear_selftest", counters={"accepted": 1}),
        notes="No result is emitted at admission. The device runs its own "
              "5000 ms local budget, independent of the host's request budget.")

    for overall, name in ((d.ST_NOT_SUPPORTED, "not_supported"),
                          (d.ST_PASS, "pass"),
                          (d.ST_FAIL, "fail")):
        scn(f"lifecycle/selftest_completes_{name}", "lifecycle", ["A6"],
            f"the selftest finishes reporting {name.replace('_', ' ')}",
            device_state(run_state="RS_SELFTEST", work_active=True,
                         selftest_req_seq=3, selftest_start_ms=9000,
                         last_rx_seq=3, tx_seq=3),
            {"kind": "selftest_done", "now_ms": 10000, "overall": overall,
             "attempted": 4 if overall != d.ST_NOT_SUPPORTED else 0,
             "passed": 4 if overall == d.ST_PASS else 0, "detail_flags": 0},
            expect(accepted=True, local_class=None, local_detail=None,
                   wire_response={"type_name": "SELFTEST_RESULT",
                                  "reply_to_seq": 3,
                                  "payload_hex": d.pl_selftest_result(
                                      overall,
                                      4 if overall != d.ST_NOT_SUPPORTED else 0,
                                      4 if overall == d.ST_PASS else 0, 0).hex()},
                   next_run_state="RS_READY", session_action="record_selftest",
                   counters={}),
            notes="A PASS injected by a test is synthetic/native_test data. It "
                  "is never a stand-in for real fixture evidence, and a "
                  "diagnostic record cannot be promoted into a qualifying one "
                  "by relabelling its origin."
            if overall == d.ST_PASS else "")

    for overall, name in ((d.ST_NOT_SUPPORTED, "not_supported"),
                          (d.ST_FAIL, "fail"),
                          (d.ST_NOT_PERFORMED, "not_performed")):
        scn(f"admission/run_refused_selftest_{name}", "lifecycle",
            ["A6", "RQ01"],
            f"a normal RUN_START is refused while the recorded selftest is "
            f"{name.replace('_', ' ')}",
            device_state(run_state="RS_READY", selftest_overall=overall,
                         last_rx_seq=3, tx_seq=4),
            rx(d.RUN_START, RUN_START_PL, run_id=R, seq=4),
            expect(accepted=False, local_class="TE_STATE",
                   local_detail="SELFTEST_NOT_PASSED",
                   wire_response=wire_error(d.TE_STATE, "SELFTEST_NOT_PASSED",
                                            d.RUN_START, 4),
                   next_run_state="RS_READY", session_action="none",
                   counters={"rejected_TE_STATE": 1}),
            notes="Normal bench admission requires a real fixture selftest "
                  "PASS. Early unqualified ADC bring-up is a separate T06 "
                  "diagnostic build with no route through this protocol (D27).")

    scn("admission/run_refused_while_selftest_pending", "lifecycle",
        ["A6", "RQ06"],
        "no fresh run may start while the previous selftest may still be "
        "running",
        device_state(run_state="RS_SELFTEST", work_active=True,
                     selftest_req_seq=3, selftest_start_ms=9000,
                     last_rx_seq=3, tx_seq=3),
        rx(d.RUN_START, RUN_START_PL, run_id=R, seq=4),
        expect(accepted=False, local_class="TE_STATE",
               local_detail="NOT_QUIESCENT",
               wire_response=wire_error(d.TE_STATE, "NOT_QUIESCENT",
                                        d.RUN_START, 4),
               next_run_state="RS_SELFTEST", session_action="none",
               counters={"rejected_TE_STATE": 1}))

    scn("lifecycle/run_admitted_after_pass", "lifecycle", ["A6"],
        "a profile-1 RUN_START with a recorded PASS and a fresh run id is "
        "admitted",
        device_state(run_state="RS_READY", selftest_overall=d.ST_PASS,
                     last_rx_seq=3, tx_seq=4, highest_run_id=0),
        rx(d.RUN_START, RUN_START_PL, run_id=R, seq=4),
        expect(accepted=True, local_class=None, local_detail=None,
               wire_response={"type_name": "RUN_ACCEPTED", "reply_to_seq": 4,
                              "payload_hex": d.pl_run_accepted(
                                  d.RECIPE_A[:8], 4).hex()},
               next_run_state="RS_RUNNING", session_action="start_run",
               counters={"accepted": 1}),
        wire_vector_id="catalogue/run_start")

    scn("lifecycle/second_run_while_running", "lifecycle", ["A6", "A7"],
        "a different run id while a run is live is a resource conflict, not a "
        "new run",
        device_state(run_state="RS_RUNNING", active_run_id=R, admit_seq=4,
                     highest_run_id=R, last_rx_seq=12, tx_seq=20,
                     selftest_overall=d.ST_PASS, run_start_ms=9000,
                     last_owner_hb_ms=9500),
        rx(d.RUN_START, RUN_START_PL, run_id=R_NEXT, seq=13),
        expect(accepted=False, local_class="TE_STATE",
               local_detail="NOT_QUIESCENT",
               wire_response=wire_error(d.TE_STATE, "NOT_QUIESCENT",
                                        d.RUN_START, 13),
               next_run_state="RS_RUNNING", session_action="none",
               counters={"rejected_TE_STATE": 1}),
        notes="RS_RUNNING is not quiescent, so the quiescence rule fires "
              "before the resource rule. One owner, one run.")

    scn("lifecycle/run_id_must_increase", "lifecycle", ["A7"],
        "re-using a terminal run id with a fresh sequence cannot re-execute it",
        device_state(run_state="RS_READY", selftest_overall=d.ST_PASS,
                     last_rx_seq=9, tx_seq=15, highest_run_id=R),
        rx(d.RUN_START, RUN_START_PL, run_id=R, seq=10),
        expect(accepted=False, local_class="TE_IDENTITY",
               local_detail="RUN_MISMATCH",
               wire_response=wire_error(d.TE_IDENTITY, "RUN_MISMATCH",
                                        d.RUN_START, 10),
               next_run_state="RS_READY", session_action="none",
               counters={"rejected_TE_IDENTITY": 1}),
        notes="Run ids increase monotonically within a session, terminal runs "
              "included, so a completed run can never be repeated.")

    scn("lifecycle/next_run_after_terminal", "lifecycle", ["A6", "A7"],
        "a strictly greater run id after a terminal run is admitted normally",
        device_state(run_state="RS_READY", selftest_overall=d.ST_PASS,
                     last_rx_seq=9, tx_seq=15, highest_run_id=R),
        rx(d.RUN_START, RUN_START_PL, run_id=R_NEXT, seq=10),
        expect(accepted=True, local_class=None, local_detail=None,
               wire_response={"type_name": "RUN_ACCEPTED", "reply_to_seq": 10,
                              "payload_hex": d.pl_run_accepted(
                                  d.RECIPE_A[:8], 4).hex()},
               next_run_state="RS_RUNNING", session_action="start_run",
               counters={"accepted": 1}))

    scn("lifecycle/heartbeat_outside_running", "lifecycle", ["A6"],
        "a heartbeat in RS_READY is legal and reports the device's actual state",
        device_state(run_state="RS_READY", last_rx_seq=5, tx_seq=6),
        rx(d.HEARTBEAT, b"", run_id=0, seq=6),
        expect(accepted=True, local_class=None, local_detail=None,
               wire_response={"type_name": "HEARTBEAT_ACK", "reply_to_seq": 6,
                              "payload_hex": d.pl_heartbeat_ack(
                                  d.RS_READY, 123456).hex()},
               next_run_state="RS_READY", session_action="none",
               counters={"accepted": 1}),
        notes="Liveness outside a run neither starts nor renews a run timer.")

    scn("lifecycle/normal_completion", "lifecycle", ["A6"],
        "four unique valid samples produce a COMPLETED terminal outcome",
        device_state(run_state="RS_RUNNING", active_run_id=R, admit_seq=4,
                     highest_run_id=R, last_rx_seq=12, tx_seq=20,
                     run_start_ms=9000, last_owner_hb_ms=9800,
                     samples=[{"channel_index": c, "sample_index": 0}
                              for c in range(4)]),
        {"kind": "run_finished", "now_ms": 10000, "run_elapsed_us": 74000,
         "missed_heartbeats": 0},
        expect(accepted=False, local_class=None, local_detail=None,
               wire_response={"type_name": "RUN_COMPLETE", "reply_to_seq": 4,
                              "payload_hex": d.pl_run_complete(
                                  d.TO_COMPLETED, 4, 4, d.DS_OK, 74000, 0).hex()},
               next_run_state="RS_READY", session_action="run_completed",
               counters={}),
        notes="Terminal outcome is a separate enumeration from lifecycle "
              "state, so 'COMPLETED' never doubles as a device state.")

    scn("lifecycle/incomplete_channel_set_is_not_completed", "lifecycle",
        ["A6"],
        "three channels acquired cannot report COMPLETED however many frames "
        "were sent",
        device_state(run_state="RS_RUNNING", active_run_id=R, admit_seq=4,
                     highest_run_id=R, last_rx_seq=12, tx_seq=20,
                     run_start_ms=9000, last_owner_hb_ms=9800,
                     samples=[{"channel_index": c, "sample_index": 0}
                              for c in range(3)]),
        {"kind": "run_finished", "now_ms": 10000, "run_elapsed_us": 74000,
         "missed_heartbeats": 0},
        expect(accepted=False, local_class=None, local_detail=None,
               wire_response={"type_name": "RUN_COMPLETE", "reply_to_seq": 4,
                              "payload_hex": d.pl_run_complete(
                                  d.TO_FAILED, 4, 3, d.DS_UNMAPPED, 74000,
                                  0).hex()},
               next_run_state="RS_READY", session_action="run_failed",
               counters={}),
        notes="Success by count alone is impossible: the outcome is keyed on "
              "the set of (run, channel, sample_index) actually acquired.")

    scn("lifecycle/failure_emits_no_sample", "lifecycle", ["A6", "A9"],
        "a failed conversion terminates the run and fabricates no sample data",
        device_state(run_state="RS_RUNNING", active_run_id=R, admit_seq=4,
                     highest_run_id=R, last_rx_seq=12, tx_seq=20,
                     run_start_ms=9000, last_owner_hb_ms=9800,
                     samples=[{"channel_index": 0, "sample_index": 0}]),
        {"kind": "conversion_failed", "now_ms": 10000,
         "driver_status_wire": 0x03, "elapsed_us": 21000},
        expect(accepted=False, local_class=None, local_detail=None,
               wire_response={"type_name": "RUN_COMPLETE", "reply_to_seq": 4,
                              "payload_hex": d.pl_run_complete(
                                  d.TO_FAILED, 4, 1, 0x03, 21000, 0).hex()},
               next_run_state="RS_READY", session_action="run_failed",
               counters={}),
        notes="RUN_COMPLETE carries the FIRST observed non-OK driver status, "
              "not a numeric 'worst', because the statuses are not ordered.")

    scn("lifecycle/abort_during_run", "lifecycle", ["A6"],
        "an owner ABORT stops acquisition and yields the ABORTED terminal "
        "outcome",
        device_state(run_state="RS_RUNNING", active_run_id=R, admit_seq=4,
                     highest_run_id=R, last_rx_seq=12, tx_seq=20,
                     run_start_ms=9000, last_owner_hb_ms=9800),
        rx(d.ABORT, d.pl_abort(1), run_id=R, seq=13),
        expect(accepted=True, local_class=None, local_detail=None,
               wire_response={"type_name": "ABORTED", "reply_to_seq": 13,
                              "payload_hex": d.pl_aborted(
                                  1, d.TO_ABORTED, d.DS_OK).hex()},
               next_run_state="RS_READY", session_action="abort_run",
               counters={"accepted": 1}),
        notes="A manual-power abort stops acquisition. It cannot claim that "
              "any rail was shut down; power is a circuit property (K6).")

    scn("lifecycle/abort_cancels_selftest", "lifecycle", ["A6", "RQ06"],
        "ABORT with run_id 0 cancels a running selftest and creates no run "
        "record",
        device_state(run_state="RS_SELFTEST", work_active=True,
                     selftest_req_seq=3, selftest_start_ms=9000,
                     last_rx_seq=3, tx_seq=3),
        rx(d.ABORT, d.pl_abort(2), run_id=0, seq=4),
        expect(accepted=True, local_class=None, local_detail=None,
               wire_response={"type_name": "ABORTED", "reply_to_seq": 4,
                              "payload_hex": d.pl_aborted(
                                  2, d.TO_ABORTED, d.DS_OK).hex()},
               next_run_state="RS_SESSION", session_action="cancel_selftest",
               counters={"accepted": 1}),
        notes="No run, no RUN_COMPLETE and no sample record. Successful "
              "cancellation clears the pending selftest and any PASS, and no "
              "late SELFTEST_RESULT may follow.")

    scn("lifecycle/selftest_cancellation_unresolved_goes_fault", "lifecycle",
        ["A6", "RQ06"],
        "cancellation that cannot be completed within the response budget "
        "cannot advertise completion",
        device_state(run_state="RS_SELFTEST", work_active=True,
                     selftest_req_seq=3, selftest_start_ms=9000,
                     last_rx_seq=3, tx_seq=3, cancellation_completes=False),
        rx(d.ABORT, d.pl_abort(2), run_id=0, seq=4),
        expect(accepted=True, local_class=None, local_detail=None,
               wire_response=None, next_run_state="RS_FAULT",
               session_action="fault_non_quiescent",
               counters={"accepted": 1}),
        notes="ABORTED is sent only when cancellation is complete. An "
              "unresolved cancellation leaves a non-quiescent FAULT, which "
              "refuses HELLO, STATS and any fresh work.")

    scn("lifecycle/abort_run_id_zero_when_quiescent", "lifecycle",
        ["A6", "RQ06"],
        "ABORT with run_id 0 outside a selftest is not an invented "
        "cancellation",
        device_state(run_state="RS_READY", last_rx_seq=5, tx_seq=6),
        rx(d.ABORT, d.pl_abort(1), run_id=0, seq=6),
        expect(accepted=False, local_class="TE_STATE",
               local_detail="NO_ACTIVE_RUN",
               wire_response=wire_error(d.TE_STATE, "NO_ACTIVE_RUN", d.ABORT, 6),
               next_run_state="RS_READY", session_action="none",
               counters={"rejected_TE_STATE": 1}))

    scn("lifecycle/host_loss_aborts_run", "lifecycle", ["A6", "RQ03"],
        "3000 ms with no valid owner heartbeat expires the run, with equality "
        "expiring first",
        device_state(run_state="RS_RUNNING", active_run_id=R, admit_seq=4,
                     highest_run_id=R, last_rx_seq=12, tx_seq=20,
                     run_start_ms=6000, last_owner_hb_ms=7000, now_ms=7000),
        {"kind": "tick", "now_ms": 10000},
        expect(accepted=False, local_class="TE_DEADLINE",
               local_detail="HOST_LOSS", wire_response=None,
               next_run_state="RS_FAULT",
               session_action="abort_run_host_loss",
               counters={"missed_heartbeat": 1}),
        notes="Supervision runs on the device's own receipt times. Only a "
              "valid new owner heartbeat renews it; duplicates, foreign frames "
              "and other traffic do not.")

    scn("lifecycle/run_wall_time_expiry", "lifecycle", ["A6"],
        "a run exceeding its 30000 ms wall time is terminated as FAILED",
        device_state(run_state="RS_RUNNING", active_run_id=R, admit_seq=4,
                     highest_run_id=R, last_rx_seq=12, tx_seq=20,
                     run_start_ms=0, last_owner_hb_ms=29000, now_ms=29000,
                     samples=[{"channel_index": 0, "sample_index": 0}]),
        {"kind": "tick", "now_ms": 30000},
        expect(accepted=False, local_class="TE_DEADLINE",
               local_detail="RUN_DEADLINE",
               wire_response={"type_name": "RUN_COMPLETE", "reply_to_seq": 4,
                              "payload_hex": d.pl_run_complete(
                                  d.TO_FAILED, 4, 1, d.DS_OK,
                                  30000000, 0).hex()},
               next_run_state="RS_READY", session_action="run_failed",
               counters={}),
        notes="30000 ms is a provisional engineering limit from K6, not a "
              "measured bench figure.")

    scn("lifecycle/selftest_local_budget_expiry", "lifecycle", ["RQ06"],
        "an unfinished selftest at its 5000 ms local budget is non-passing",
        device_state(run_state="RS_SELFTEST", work_active=True,
                     selftest_req_seq=3, selftest_start_ms=5000, now_ms=9000,
                     last_rx_seq=3, tx_seq=3),
        {"kind": "tick", "now_ms": 10000},
        expect(accepted=False, local_class="TE_DEADLINE",
               local_detail="SELFTEST_EXPIRY", wire_response=None,
               next_run_state="RS_FAULT",
               session_action="selftest_expired_not_passing", counters={}),
        notes="The device's local budget begins at admission and is separate "
              "from the host's 5000 ms request budget; the two can expire at "
              "different moments.")


# ======================================================================
# A7 - finite non-wrapping sequences
# ======================================================================
def build_sequences() -> None:
    scn("sequence/boundary_65535_accepted", "sequence", ["A7"],
        "65535 is the last usable sequence in a session and is accepted",
        device_state(run_state="RS_READY", last_rx_seq=65534, tx_seq=20),
        rx(d.HEARTBEAT, b"", run_id=0, seq=65535),
        expect(accepted=True, local_class=None, local_detail=None,
               wire_response={"type_name": "HEARTBEAT_ACK",
                              "reply_to_seq": 65535,
                              "payload_hex": d.pl_heartbeat_ack(
                                  d.RS_READY, 123456).hex()},
               next_run_state="RS_READY", session_action="none",
               counters={"accepted": 1}))

    scn("sequence/no_wrap_after_65535", "sequence", ["A7"],
        "sequence 1 after 65535 is not 'newer'; there is no wrap in a session",
        device_state(run_state="RS_READY", last_rx_seq=65535, tx_seq=20),
        rx(d.HEARTBEAT, b"", run_id=0, seq=1),
        expect(accepted=False, local_class="TE_SEQUENCE",
               local_detail="NOT_INCREASING", wire_response=None,
               next_run_state="RS_READY", session_action="none",
               counters={"replay": 1, "rejected_TE_SEQUENCE": 1}),
        notes="This replaces the revision-1 rule that accepted a wrap as "
              "newer. A half-range comparison cannot prove indefinite "
              "freshness; a finite session can.")

    scn("sequence/gap_is_accepted_and_counted", "sequence", ["A7"],
        "corruption can lose frames, so gaps are permitted and counted",
        device_state(run_state="RS_READY", last_rx_seq=5, tx_seq=6),
        rx(d.HEARTBEAT, b"", run_id=0, seq=9),
        expect(accepted=True, local_class=None, local_detail=None,
               wire_response={"type_name": "HEARTBEAT_ACK", "reply_to_seq": 9,
                              "payload_hex": d.pl_heartbeat_ack(
                                  d.RS_READY, 123456).hex()},
               next_run_state="RS_READY", session_action="none",
               counters={"accepted": 1, "sequence_gaps": 3}),
        notes="An observed gap counts missing frames. It is not proof of the "
              "physical cause of their absence.")

    scn("sequence/zero_is_illegal", "sequence", ["A7", "A8"],
        "sequence 0 is reserved for 'none' and never appears in a frame",
        device_state(run_state="RS_READY", last_rx_seq=5, tx_seq=6),
        rx(d.HEARTBEAT, b"", run_id=0, seq=0),
        expect(accepted=False, local_class="TE_SEQUENCE", local_detail="ZERO_SEQ",
               wire_response=None, next_run_state="RS_READY",
               session_action="none", counters={"rejected_TE_SEQUENCE": 1}))

    scn("sequence/tx_exhaustion_blocks_error_reply", "sequence",
        ["A7", "RQ04"],
        "a device with no transmit sequence left invalidates the session "
        "instead of wrapping to report the failure",
        device_state(run_state="RS_READY", last_rx_seq=5, tx_seq=65535),
        rx(d.ABORT, d.pl_abort(1), run_id=0, seq=6),
        expect(accepted=False, local_class="TE_RESOURCE",
               local_detail="TX_SEQUENCE_EXHAUSTED", wire_response=None,
               next_run_state="RS_READY", session_action="invalidate",
               counters={"rejected_TE_STATE": 1, "rejected_TE_RESOURCE": 1}),
        notes="Exhaustion is a local terminal condition. The peer sees only "
              "silence and uses its own timeout; it cannot infer the cause.")


# ======================================================================
# A8 - payload validation, referenced by the wire corpus
# ======================================================================
def build_payload() -> None:
    owner = dict(run_state="RS_READY", selftest_overall=d.ST_PASS,
                 last_rx_seq=3, tx_seq=4)

    def payload_case(sid: str, description: str, event: dict, detail: str,
                     offending_type: int, seq: int, notes: str = "",
                     wire_vector_id: str | None = None,
                     start: dict | None = None) -> None:
        scn(sid, "payload", ["A8"], description,
            start or device_state(**owner), event,
            expect(accepted=False, local_class="TE_PAYLOAD", local_detail=detail,
                   wire_response=wire_error(d.TE_PAYLOAD, detail,
                                            offending_type, seq),
                   next_run_state=(start or device_state(**owner))["run_state"],
                   session_action="none",
                   counters={"rejected_TE_PAYLOAD": 1}),
            notes=notes, wire_vector_id=wire_vector_id)

    payload_case("payload/profile_2_rejected",
                 "profile 2 is reserved until its own payload, schedule and "
                 "timing contracts are reviewed",
                 rx(d.RUN_START, d.pl_run_start(
                     d.RECIPE_A, profile_id=d.PROFILE_CONTROLLER_V1),
                    run_id=R, seq=4),
                 "PROFILE_UNSUPPORTED", d.RUN_START, 4,
                 notes="Rejecting it is not cancelling T10/T11; it defers the "
                       "serial extension only.",
                 wire_vector_id="payload/profile_2_reserved")

    payload_case("payload/profile_3_rejected",
                 "profile 3 needs a wired and reviewed ALERT/RDY line",
                 rx(d.RUN_START, d.pl_run_start(
                     d.RECIPE_A, profile_id=d.PROFILE_RATE_SWEEP_V1),
                    run_id=R, seq=4),
                 "PROFILE_UNSUPPORTED", d.RUN_START, 4,
                 notes="Polling must not silently stand in for the F6/F7 ALERT "
                       "scenarios (Q04).",
                 wire_vector_id="payload/profile_3_reserved")

    payload_case("payload/profile_0_rejected", "profile 0 is not a profile",
                 rx(d.RUN_START, d.pl_run_start(d.RECIPE_A, profile_id=0),
                    run_id=R, seq=4),
                 "PROFILE_UNSUPPORTED", d.RUN_START, 4,
                 wire_vector_id="payload/profile_zero")

    payload_case("payload/profile_field_mismatch_rate",
                 "profile 1 with rate_code 7 instead of 4",
                 rx(d.RUN_START, d.pl_run_start(d.RECIPE_A, rate_code=7),
                    run_id=R, seq=4),
                 "PROFILE_FIELD_MISMATCH", d.RUN_START, 4,
                 notes="rate_code 4 is DR = 100b, 128 SPS, read from "
                       "driver/include/ads1115.h citing SBAS444E Table 8-3. A "
                       "device never substitutes a default for a mismatch.",
                 wire_vector_id="payload/profile_1_wrong_rate")

    payload_case("payload/profile_field_mismatch_address",
                 "profile 1 with addr7 0x49",
                 rx(d.RUN_START, d.pl_run_start(d.RECIPE_A, addr7=0x49),
                    run_id=R, seq=4),
                 "PROFILE_FIELD_MISMATCH", d.RUN_START, 4,
                 notes="The driver supports 0x48..0x4B (D13); profile 1 is the "
                       "narrower configuration and requires 0x48. The actual "
                       "strap on the received boards is unknown until intake.",
                 wire_vector_id="payload/profile_1_wrong_address")

    payload_case("payload/reserved_nonzero_rejected",
                 "a reserved payload field carrying a non-zero byte",
                 rx(d.RUN_START, d.pl_run_start(d.RECIPE_A,
                                                reserved=b"\x00\x01\x00"),
                    run_id=R, seq=4),
                 "RESERVED_NONZERO", d.RUN_START, 4,
                 notes="Reserved bytes are validated exactly like reserved "
                       "header bits: rejected, never ignored.",
                 wire_vector_id="payload/run_start_reserved_nonzero")

    payload_case("payload/heartbeat_wrong_length",
                 "a HEARTBEAT carrying 192 payload bytes",
                 rx(d.HEARTBEAT, b"\x00" * 192, run_id=0, seq=4),
                 "LENGTH_WRONG_FOR_TYPE", d.HEARTBEAT, 4,
                 notes="Per-type payload lengths are exact, not maxima. The "
                       "frame is well formed at the framing layer and rejected "
                       "here.",
                 wire_vector_id="sizes/max_payload_all_zero")

    payload_case("payload/host_request_correlation_field_illegal",
                 "a host request correlating to an earlier sequence",
                 rx(d.HEARTBEAT, b"", run_id=R, seq=13, reply_to_seq=7),
                 "CORRELATION_FIELD_ILLEGAL", d.HEARTBEAT, 13,
                 notes="Host requests carry reply_to_seq 0. Only device "
                       "responses correlate.",
                 wire_vector_id="correlation/host_request_with_nonzero_reply_to_seq",
                 start=device_state(run_state="RS_RUNNING", active_run_id=R,
                                    admit_seq=4, highest_run_id=R,
                                    last_rx_seq=12, tx_seq=20,
                                    run_start_ms=9000, last_owner_hb_ms=9500))

    # Host-side payload rejections
    scn("payload/sample_non_ok_status_rejected", "payload", ["A8", "A9"],
        "a SAMPLE carrying a non-OK driver status is invalid and is not stored",
        host_state(samples=[]),
        rx(d.SAMPLE, d.pl_sample(0, 0, 4660, d.profile1_config_readback(0),
                                 1000, 17000, 18500, driver_status_wire=0x06),
           run_id=R, seq=76, reply_to_seq=4),
        expect(accepted=False, local_class="TE_PAYLOAD",
               local_detail="ENUM_OUT_OF_RANGE", next_phase="RUNNING",
               session_action="payload_rejected_not_recorded", run_outcome=None,
               counters={"rejected_TE_PAYLOAD": 1}),
        notes="A SAMPLE is emitted only for a successful conversion, so this "
              "field can only ever be DS_OK. The rejected sample cannot help "
              "satisfy the required channel set.",
        wire_vector_id="payload/sample_non_ok_status")

    identical = d.pl_sample(1, 0, 4660, d.profile1_config_readback(1),
                            1000, 17000, 18500)
    scn("payload/identical_duplicate_sample_stored_once", "payload", ["A6"],
        "a byte-identical repeat of an already stored sample is stored once "
        "and counted",
        host_state(samples=[{"channel_index": 1, "sample_index": 0,
                             "payload_hex": identical.hex()}]),
        rx(d.SAMPLE, identical, run_id=R, seq=77, reply_to_seq=4),
        expect(accepted=False, local_class=None, local_detail=None,
               next_phase="RUNNING",
               session_action="stored_once_duplicate_counted", run_outcome=None,
               counters={"duplicate": 1}))

    conflicting = d.pl_sample(1, 0, 9999, d.profile1_config_readback(1),
                              1000, 17000, 18500)
    scn("payload/conflicting_duplicate_invalidates_run", "payload", ["A6"],
        "two different results for the same (run, channel, sample_index) "
        "invalidate the run",
        host_state(samples=[{"channel_index": 1, "sample_index": 0,
                             "payload_hex": identical.hex()}]),
        rx(d.SAMPLE, conflicting, run_id=R, seq=78, reply_to_seq=4),
        expect(accepted=False, local_class="TE_PAYLOAD",
               local_detail="CHANNEL_SET_INVALID", next_phase="RUNNING",
               session_action="conflicting_duplicate_invalidates_run",
               run_outcome="ABORTED",
               counters={"rejected_TE_PAYLOAD": 1}),
        notes="Sample-count equality alone would miss this, which is why the "
              "key is the identity triple and not a tally.")

    scn("payload/completion_disagrees_with_collected_samples", "payload",
        ["A6"],
        "RUN_COMPLETE claiming four samples when the host holds three cannot "
        "produce a PASS",
        host_state(samples=[{"channel_index": c, "sample_index": 0,
                             "payload_hex": d.pl_sample(
                                 c, 0, 4660, d.profile1_config_readback(c),
                                 1000, 17000, 18500).hex()} for c in range(3)]),
        rx(d.RUN_COMPLETE,
           d.pl_run_complete(d.TO_COMPLETED, 4, 4, d.DS_OK, 74000, 0),
           run_id=R, seq=8, reply_to_seq=4),
        expect(accepted=True, local_class=None, local_detail=None,
               next_phase="TERMINATED",
               session_action="completion_disagrees_no_pass",
               run_outcome="FAILED", counters={"accepted": 1}),
        notes="Receiving a terminal frame is not a successful run. The host's "
              "independently collected set decides.")

    scn("payload/enum_out_of_range_rejected", "payload", ["A8"],
        "a SELFTEST_RESULT whose overall value is outside the enumeration is "
        "rejected before anything is recorded",
        host_state(phase="SELFTEST_PENDING",
                   pending=[pending(d.SELFTEST_REQ, 2, 9000)], now_ms=10000),
        rx(d.SELFTEST_RESULT, d.pl_selftest_result(9, 1, 1, 0), run_id=0,
           seq=78, reply_to_seq=2),
        expect(accepted=False, local_class="TE_PAYLOAD",
               local_detail="ENUM_OUT_OF_RANGE", next_phase="SELFTEST_PENDING",
               session_action="payload_rejected_not_recorded", run_outcome=None,
               counters={"rejected_TE_PAYLOAD": 1}),
        notes="The host validates a device frame with the same rules the "
              "device applies to a host frame. An unrecognised outcome is not "
              "quietly filed as 'not a PASS'; it is rejected, and the selftest "
              "request stays outstanding until its own budget expires.",
        wire_vector_id="payload/selftest_overall_out_of_range")

    scn("payload/capability_reserved_rejected", "payload", ["A8"],
        "HELLO_ACK with a reserved capability bit set binds no session",
        host_state(phase="CONNECTING", boot_id=0,
                   pending=[pending(d.HELLO, 1, 9500)], now_ms=10000),
        rx(d.HELLO_ACK,
           d.pl_hello_ack(1, d.NONCE_A, d.LABEL_A, 1 << 5, d.FW_BUILD_A,
                          d.DRV_SRC_A, 0, 0, b"\x00" * 8, d.MAX_PAYLOAD, 4),
           run_id=0, seq=79, reply_to_seq=1),
        expect(accepted=False, local_class="TE_PAYLOAD",
               local_detail="RESERVED_NONZERO", next_phase="CONNECTING",
               session_action="payload_rejected_not_recorded", run_outcome=None,
               counters={"rejected_TE_PAYLOAD": 1}),
        notes="A capability word the host does not fully understand could "
              "describe a device that switches DUT power or runs a fixture "
              "selftest. Refusing to bind is the safe failure.",
        wire_vector_id="payload/capability_reserved_bit")

    scn("payload/error_detail_unknown_rejected", "payload", ["A8"],
        "an ERROR carrying a detail value outside its class namespace",
        host_state(phase="RUN_PENDING",
                   pending=[pending(d.RUN_START, 73, 9500)], now_ms=10000),
        rx(d.ERROR, d.pl_error(d.TE_PAYLOAD, 0x7F, d.RUN_START, 73), run_id=0,
           seq=81, reply_to_seq=73),
        expect(accepted=False, local_class="TE_PAYLOAD",
               local_detail="ENUM_OUT_OF_RANGE", next_phase="RUN_PENDING",
               session_action="payload_rejected_not_recorded", run_outcome=None,
               counters={"rejected_TE_PAYLOAD": 1}),
        notes="error_detail is a class-local namespace. An unknown value is "
              "rejected rather than logged as a recognised cause, so a record "
              "never names a reason the contract does not define.",
        wire_vector_id="payload/error_detail_unknown")

    scn("payload/error_correlates_to_its_offending_request", "payload",
        ["A3", "A8"],
        "a well-formed ERROR naming an outstanding request is recorded",
        host_state(phase="RUN_PENDING",
                   pending=[pending(d.RUN_START, 4, 9500)], now_ms=10000),
        rx(d.ERROR, d.pl_error(d.TE_STATE,
                               d.DETAIL[d.TE_STATE]["SELFTEST_NOT_PASSED"],
                               d.RUN_START, 4), run_id=0, seq=81,
           reply_to_seq=4),
        expect(accepted=True, local_class=None, local_detail=None,
               next_phase="RUN_PENDING", session_action="record_device_error",
               run_outcome=None, counters={"accepted": 1}),
        notes="An ERROR correlates to an offending request of any type, not to "
              "the admitting RUN_START, so it is matched against everything "
              "still outstanding. An uncorrelated ERROR is ignored.")


# ======================================================================
# A9 - timing and diagnostics
# ======================================================================
def build_timing_and_stats() -> None:
    running = dict(run_state="RS_RUNNING", active_run_id=R, admit_seq=4,
                   highest_run_id=R, last_rx_seq=12, tx_seq=20,
                   run_start_ms=9000, last_owner_hb_ms=9800)

    deadline = d.PROFILE1["conversion_deadline_us"]
    scn("timing/result_at_deadline_rejected", "timing", ["A9"],
        "a result whose whole operation lands exactly on the conversion "
        "deadline is late",
        device_state(**running),
        {"kind": "conversion_done", "now_ms": 10000, "channel_index": 0,
         "raw_code": 4660, "t_start_us": 1000, "t_ready_us": 20000,
         "t_result_us": 1000 + deadline},
        expect(accepted=False, local_class="TE_DEADLINE",
               local_detail="RESPONSE_DEADLINE",
               wire_response={"type_name": "RUN_COMPLETE", "reply_to_seq": 4,
                              "payload_hex": d.pl_run_complete(
                                  d.TO_FAILED, 4, 0, d.DS_TIMEOUT,
                                  deadline, 0).hex()},
               next_run_state="RS_READY", session_action="run_failed",
               counters={}),
        notes="Equality is expiry, and no SAMPLE is fabricated for a result "
              "that arrived at or after its deadline. 25625 us is the K6 "
              "formula at 128 SPS, an engineering target, not a measurement.")

    scn("timing/result_just_inside_deadline_accepted", "timing", ["A9"],
        "one microsecond earlier and the same result is a valid sample",
        device_state(**running),
        {"kind": "conversion_done", "now_ms": 10000, "channel_index": 0,
         "raw_code": 4660, "t_start_us": 1000, "t_ready_us": 20000,
         "t_result_us": 1000 + deadline - 1},
        expect(accepted=True, local_class=None, local_detail=None,
               wire_response={"type_name": "SAMPLE", "reply_to_seq": 4,
                              "payload_hex": d.pl_sample(
                                  0, 0, 4660, d.profile1_config_readback(0),
                                  1000, 20000, 1000 + deadline - 1).hex()},
               next_run_state="RS_RUNNING", session_action="store_sample",
               counters={}),
        notes="t_ready_us is OBSERVED readiness, not the physical ADC edge. "
              "All three timestamps share one device clock and are never "
              "subtracted from a host clock.")

    scn("timing/zero_timestamp_is_a_value", "timing", ["A9"],
        "a device clock reading of zero is a legitimate counter value",
        device_state(**running),
        {"kind": "conversion_done", "now_ms": 10000, "channel_index": 2,
         "raw_code": -3, "t_start_us": 0, "t_ready_us": 15000,
         "t_result_us": 16000},
        expect(accepted=True, local_class=None, local_detail=None,
               wire_response={"type_name": "SAMPLE", "reply_to_seq": 4,
                              "payload_hex": d.pl_sample(
                                  2, 0, -3, d.profile1_config_readback(2),
                                  0, 15000, 16000).hex()},
               next_run_state="RS_RUNNING", session_action="store_sample",
               counters={}),
        notes="No timestamp field has an 'unknown' sentinel, so zero must "
              "never be read as missing data.",
        wire_vector_id="byte_order/timestamp_zero_and_max")

    scn("stats/served_when_bound_and_quiescent", "stats", ["A9", "RQ08"],
        "a STATS_REQ in a bound quiescent state is answered, and the snapshot "
        "counts its own acceptance",
        device_state(run_state="RS_READY", last_rx_seq=9, tx_seq=10,
                     counters={"accepted": 40, "rejected_TE_INTEGRITY": 2,
                               "duplicate": 1}),
        rx(d.STATS_REQ, b"", run_id=0, seq=10),
        expect(accepted=True, local_class=None, local_detail=None,
               wire_response={"type_name": "STATS_RESULT", "reply_to_seq": 10,
                              "payload_hex": d.pl_stats_result(
                                  {"accepted": 41, "rejected_TE_INTEGRITY": 2,
                                   "duplicate": 1}).hex()},
               next_run_state="RS_READY", session_action="none",
               counters={"accepted": 1}),
        notes="The snapshot cut is defined: accept this request, then copy "
              "atomically. Transmitting the result is not itself a received "
              "frame and is not counted.")

    scn("stats/refused_during_run", "stats", ["RQ08"],
        "STATS is refused while a run is active",
        device_state(run_state="RS_RUNNING", active_run_id=R, admit_seq=4,
                     highest_run_id=R, last_rx_seq=12, tx_seq=20,
                     run_start_ms=9000, last_owner_hb_ms=9800),
        rx(d.STATS_REQ, b"", run_id=0, seq=13),
        expect(accepted=False, local_class="TE_STATE",
               local_detail="NOT_QUIESCENT",
               wire_response=wire_error(d.TE_STATE, "NOT_QUIESCENT",
                                        d.STATS_REQ, 13),
               next_run_state="RS_RUNNING", session_action="none",
               counters={"rejected_TE_STATE": 1}),
        notes="STATS must never become a hidden run poll.",
        wire_vector_id="stats/request_during_run")

    scn("stats/refused_during_selftest", "stats", ["RQ08"],
        "STATS is refused during a selftest, which is explicitly not quiescent",
        device_state(run_state="RS_SELFTEST", work_active=True,
                     selftest_req_seq=3, selftest_start_ms=9000,
                     last_rx_seq=3, tx_seq=4),
        rx(d.STATS_REQ, b"", run_id=0, seq=4),
        expect(accepted=False, local_class="TE_STATE",
               local_detail="NOT_QUIESCENT",
               wire_response=wire_error(d.TE_STATE, "NOT_QUIESCENT",
                                        d.STATS_REQ, 4),
               next_run_state="RS_SELFTEST", session_action="none",
               counters={"rejected_TE_STATE": 1}),
        wire_vector_id="stats/request_during_selftest")

    scn("stats/refused_in_non_quiescent_fault", "stats", ["RQ08"],
        "a FAULT with work outstanding is not eligible either",
        device_state(run_state="RS_FAULT", work_active=True, last_rx_seq=9,
                     tx_seq=10),
        rx(d.STATS_REQ, b"", run_id=0, seq=10),
        expect(accepted=False, local_class="TE_STATE",
               local_detail="NOT_QUIESCENT",
               wire_response=wire_error(d.TE_STATE, "NOT_QUIESCENT",
                                        d.STATS_REQ, 10),
               next_run_state="RS_FAULT", session_action="none",
               counters={"rejected_TE_STATE": 1}))

    cached_snapshot = {"type_name": "STATS_RESULT", "reply_to_seq": 10,
                       "payload_hex": d.pl_stats_result({"accepted": 41}).hex()}
    stats_frame = rx(d.STATS_REQ, b"", run_id=0, seq=10)
    scn("stats/duplicate_reuses_cached_snapshot", "stats", ["RQ08", "A1"],
        "a retransmitted STATS_REQ replays the cached snapshot rather than "
        "sampling the counters again",
        device_state(run_state="RS_READY", last_rx_seq=10, tx_seq=11,
                     counters={"accepted": 55},
                     cache={"request_logical_hex": stats_frame["logical_hex"],
                            "response": cached_snapshot}),
        stats_frame,
        expect(accepted=False, local_class=None, local_detail=None,
               wire_response=dict(cached_snapshot, cached=True),
               next_run_state="RS_READY", session_action="none",
               counters={"duplicate": 1}),
        notes="The cached bytes still say accepted = 41 even though the live "
              "counter has moved to 55. A duplicate must not look like a "
              "second, newer measurement.")


# ======================================================================
# RQ03 - admission-timeout teardown and recovery
# ======================================================================
def build_recovery() -> None:
    scn("recovery/admission_timeout_tears_down_session", "recovery", ["RQ03"],
        "the admission deadline expiring aborts the run and invalidates the "
        "session",
        host_state(phase="RUN_PENDING",
                   pending=[pending(d.RUN_START, 4, 9000)], now_ms=9000),
        {"kind": "tick", "now_ms": 10000},
        expect(accepted=False, local_class="TE_DEADLINE",
               local_detail="RESPONSE_DEADLINE", next_phase="RECOVERING",
               session_action="teardown_stop_outbound", run_outcome="ABORTED",
               counters={"rejected_TE_DEADLINE": 1}),
        notes="Option B of RQ03. TE_STATE would not prove the run was never "
              "admitted, and an idempotent ABORTED would not prove it was, so "
              "no reply is used to infer acquisition history. No automatic "
              "RUN_START resend and no ABORT fast path.")

    scn("recovery/late_run_accepted_cannot_revive", "recovery", ["RQ03"],
        "a RUN_ACCEPTED arriving after the teardown cannot revive the run",
        host_state(phase="RECOVERING", run_outcome="ABORTED",
                   outbound_quiescent_ms=10000, now_ms=10200),
        rx(d.RUN_ACCEPTED, d.pl_run_accepted(d.RECIPE_A[:8], 4), run_id=R,
           seq=31, reply_to_seq=4),
        expect(accepted=False, local_class="TE_STATE",
               local_detail="NOT_LEGAL_IN_STATE", next_phase="RECOVERING",
               session_action="discard_old_session_traffic",
               run_outcome="ABORTED", counters={"rejected_TE_STATE": 1}))

    scn("recovery/late_completion_cannot_revive", "recovery", ["RQ03"],
        "even a genuine completion of the original run leaves the host's "
        "aborted outcome standing",
        host_state(phase="RECOVERING", run_outcome="ABORTED",
                   outbound_quiescent_ms=10000, now_ms=10500),
        rx(d.RUN_COMPLETE,
           d.pl_run_complete(d.TO_COMPLETED, 4, 4, d.DS_OK, 74000, 0),
           run_id=R, seq=8, reply_to_seq=4),
        expect(accepted=False, local_class="TE_STATE",
               local_detail="NOT_LEGAL_IN_STATE", next_phase="RECOVERING",
               session_action="discard_old_session_traffic",
               run_outcome="ABORTED", counters={"rejected_TE_STATE": 1}),
        notes="Even if the original run completed before the timeout, the "
              "host's aborted record stands. A transport timeout never "
              "becomes a successful late completion.")

    scn("recovery/quiet_interval_not_elapsed", "recovery", ["RQ03"],
        "a reconnection attempt before the 3000 ms local quiet interval is "
        "refused locally",
        host_state(phase="RECOVERING", run_outcome="ABORTED",
                   outbound_quiescent_ms=10000, now_ms=10000),
        {"kind": "connect_attempt", "now_ms": 12000},
        expect(accepted=False, local_class=None, local_detail=None,
               next_phase="RECOVERING",
               session_action="quiet_interval_not_elapsed",
               run_outcome="ABORTED", counters={}),
        notes="The interval reuses the supervision figure as a conservative "
              "design delay. It is NOT proof that the MCU has timed out; "
              "buffered old traffic can still arrive.")

    scn("recovery/blocked_when_transport_not_quiescent", "recovery", ["RQ03"],
        "if outbound quiescence was never established, reconnection stays "
        "blocked rather than guessed",
        host_state(phase="RECOVERING", run_outcome="ABORTED",
                   outbound_quiescent_ms=None, now_ms=20000),
        {"kind": "connect_attempt", "now_ms": 20000},
        expect(accepted=False, local_class="TE_RESOURCE",
               local_detail="NO_RESPONSE_CAPACITY", next_phase="RECOVERING",
               session_action="blocked_transport_not_quiescent",
               run_outcome="ABORTED", counters={}),
        notes="Finite recovery cannot be guaranteed against a stuck device or "
              "a perpetually delayed transport, and this contract does not "
              "claim it.")

    scn("recovery/fresh_hello_after_quiet_interval", "recovery", ["RQ03"],
        "after the quiet interval one fresh-session HELLO is sent, and only "
        "one",
        host_state(phase="RECOVERING", run_outcome="ABORTED",
                   outbound_quiescent_ms=10000, now_ms=10000),
        {"kind": "connect_attempt", "now_ms": 13000},
        expect(accepted=False, local_class=None, local_detail=None,
               next_phase="CONNECTING", session_action="send_fresh_hello",
               run_outcome="ABORTED", counters={}),
        notes="One request per connection attempt, with the existing 1000 ms "
              "budget. The new session carries no accepted selftest, so the "
              "selftest must be run again before any run.")

    scn("recovery/hello_timeout_leaves_disconnected", "recovery", ["RQ03"],
        "a HELLO that is not answered in time leaves the host disconnected "
        "with no automatic retry loop",
        host_state(phase="CONNECTING", boot_id=0, run_outcome="ABORTED",
                   pending=[pending(d.HELLO, 1, 13000)], now_ms=13000),
        {"kind": "tick", "now_ms": 14000},
        expect(accepted=False, local_class="TE_DEADLINE",
               local_detail="RESPONSE_DEADLINE", next_phase="RECOVERING",
               session_action="teardown_stop_outbound", run_outcome="ABORTED",
               counters={"rejected_TE_DEADLINE": 1}),
        notes="A later attempt is an explicit caller request, never an "
              "endless automatic retry.")

    scn("recovery/missed_heartbeats_reach_the_limit", "recovery",
        ["RQ03", "A6"],
        "the third consecutive missed heartbeat ACK tears the session down "
        "the same way",
        host_state(phase="RUNNING", missed_heartbeats=2,
                   pending=[pending(d.HEARTBEAT, 15, 9000)], now_ms=9000),
        {"kind": "tick", "now_ms": 10000},
        expect(accepted=False, local_class="TE_DEADLINE",
               local_detail="RESPONSE_DEADLINE", next_phase="RECOVERING",
               session_action="teardown_stop_outbound", run_outcome="ABORTED",
               counters={"rejected_TE_DEADLINE": 1, "missed_heartbeat": 1}),
        notes="Host missing-ACK accounting is per correlated request, and it "
              "is separate from the device's own host-loss supervision.")

    scn("recovery/first_missed_heartbeat_is_counted_only", "recovery", ["A6"],
        "one missed ACK is counted, and the session continues",
        host_state(phase="RUNNING", missed_heartbeats=0,
                   pending=[pending(d.HEARTBEAT, 15, 9000)], now_ms=9000),
        {"kind": "tick", "now_ms": 10000},
        expect(accepted=False, local_class="TE_DEADLINE",
               local_detail="RESPONSE_DEADLINE", next_phase="RUNNING",
               session_action="count_missed_heartbeat", run_outcome=None,
               counters={"rejected_TE_DEADLINE": 1, "missed_heartbeat": 1}))


# ======================================================================
# RQ02 - response eligibility: which rejections ever reach the wire
# ======================================================================
def build_response_eligibility() -> None:
    quiet = dict(run_state="RS_READY", last_rx_seq=9, tx_seq=10)

    cases = [
        ("response/corrupt_identity_is_silent", "TE_INTEGRITY", "CRC_MISMATCH",
         "a frame whose session_id was corrupted in transit",
         "The CRC fails before any field is compared, so the frame is reported "
         "as TE_INTEGRITY and never as TE_IDENTITY. Contract revision 2 also "
         "sends no ERROR: its type and sequence cannot be trusted either, so "
         "there is nothing to correlate an answer to.",
         "reject/corrupted_session_byte"),
        ("response/framing_failure_is_silent", "TE_FRAMING", "COBS_STRUCTURE",
         "a malformed encoded block", "", "framing/cobs_group_overrun"),
        ("response/unknown_version_is_silent", "TE_VERSION", "UNKNOWN_VERSION",
         "a frame announcing protocol version 2",
         "A version-1 receiver cannot know what a version-2 frame means, "
         "including whether its header fields still sit where it expects.",
         "reject/unknown_version"),
        ("response/reserved_bit_is_silent", "TE_RESERVED_BITS", "HEADER_FLAGS",
         "a frame with a reserved header flag set", "",
         "reject/reserved_flag_bit"),
        ("response/unknown_type_is_silent", "TE_UNKNOWN_TYPE",
         "UNASSIGNED_TYPE", "a frame carrying an unassigned message type", "",
         "reject/unknown_type"),
    ]
    for sid, klass, detail, description, notes, vector in cases:
        scn(sid, "response", ["RQ02", "A2"],
            f"{description}: counted locally, never answered",
            device_state(**quiet),
            {"kind": "rx_rejected_block", "now_ms": 10000,
             "local_class": klass, "local_detail": detail},
            expect(accepted=False, local_class=klass, local_detail=detail,
                   wire_response=None, next_run_state="RS_READY",
                   session_action="none", tx_seq_after=10,
                   counters={f"rejected_{klass}": 1}),
            notes=notes, wire_vector_id=vector)

    scn("response/repeated_corruption_leaves_tx_sequence_unchanged", "response",
        ["RQ02", "A7"],
        "500 corrupt blocks in a row consume no transmit sequence at all",
        device_state(**quiet),
        {"kind": "rx_rejected_block", "now_ms": 10000,
         "local_class": "TE_INTEGRITY", "local_detail": "CRC_MISMATCH",
         "repeat": 500},
        expect(accepted=False, local_class="TE_INTEGRITY",
               local_detail="CRC_MISMATCH", wire_response=None,
               next_run_state="RS_READY", session_action="none",
               tx_seq_after=10, counters={"rejected_TE_INTEGRITY": 500}),
        notes="This is why silence is the rule rather than a rate limit. With "
              "finite non-wrapping sequences, one ERROR per corrupt frame "
              "would let a noisy line exhaust the device's 65535-frame space "
              "and end the session. It does NOT claim protection against "
              "deliberate well-formed traffic.")

    scn("response/oversize_run_is_counted_and_silent", "response",
        ["RQ02", "A2"],
        "an oversize run without a delimiter is counted twice over, as a "
        "framing rejection and as an oversize event",
        device_state(**quiet),
        {"kind": "rx_rejected_block", "now_ms": 10000,
         "local_class": "TE_FRAMING", "local_detail": "BLOCK_OVERSIZE",
         "oversize": True},
        expect(accepted=False, local_class="TE_FRAMING",
               local_detail="BLOCK_OVERSIZE", wire_response=None,
               next_run_state="RS_READY", session_action="none",
               tx_seq_after=10,
               counters={"rejected_TE_FRAMING": 1, "oversize": 1}),
        notes="The rejection and oversize counters DELIBERATELY overlap on the "
              "same event. They must never be summed as independent faults.",
        wire_vector_id="framing/oversize_no_delimiter")

    scn("response/owner_payload_fault_is_answered", "response", ["RQ02"],
        "the one shape that does reach the wire: a trusted owner request "
        "failing a semantic check",
        device_state(run_state="RS_READY", selftest_overall=d.ST_PASS,
                     last_rx_seq=3, tx_seq=10),
        rx(d.RUN_START, d.pl_run_start(d.RECIPE_A, profile_id=2), run_id=R,
           seq=4),
        expect(accepted=False, local_class="TE_PAYLOAD",
               local_detail="PROFILE_UNSUPPORTED",
               wire_response=wire_error(d.TE_PAYLOAD, "PROFILE_UNSUPPORTED",
                                        d.RUN_START, 4),
               next_run_state="RS_READY", session_action="none",
               tx_seq_after=11,
               counters={"rejected_TE_PAYLOAD": 1}),
        notes="Eligibility needs all four: a fully valid header, the currently "
              "bound owner and epoch, a fresh strictly increasing sequence, "
              "and transmit capacity. This frame has all four.")

    abort_frame = rx(d.ABORT, d.pl_abort(1), run_id=R, seq=50)
    scn("response/cached_reply_consumes_no_sequence", "response",
        ["RQ02", "A1", "A7"],
        "re-sending a cached response replays its original bytes and consumes "
        "no new transmit sequence",
        device_state(run_state="RS_READY", last_rx_seq=50, tx_seq=9,
                     highest_run_id=R,
                     cache={"request_logical_hex": abort_frame["logical_hex"],
                            "response": {"type_name": "ABORTED",
                                         "reply_to_seq": 50,
                                         "payload_hex": d.pl_aborted(
                                             1, d.TO_ABORTED, d.DS_OK).hex()}}),
        abort_frame,
        expect(accepted=False, local_class=None, local_detail=None,
               wire_response={"type_name": "ABORTED", "reply_to_seq": 50,
                              "payload_hex": d.pl_aborted(
                                  1, d.TO_ABORTED, d.DS_OK).hex(),
                              "cached": True},
               next_run_state="RS_READY", session_action="none",
               tx_seq_after=9, counters={"duplicate": 1}),
        notes="So a retransmitting host cannot exhaust the device's sequence "
              "space either, and the host sees byte-identical bytes rather "
              "than a second, differently numbered answer.")


def build() -> dict:
    build_duplicates()
    build_framing()
    build_correlation()
    build_epoch()
    build_identity()
    build_lifecycle()
    build_sequences()
    build_payload()
    build_timing_and_stats()
    build_recovery()
    build_response_eligibility()

    return {
        "schema_version": 1,
        "protocol_version": d.PROTOCOL_VERSION,
        "contract_revision": d.CONTRACT_REVISION,
        "generated_date": "2026-09-07",
        "task": "T03A-R",
        "purpose": ("Typed session-state scenarios for the ModuleATE wire "
                    "protocol, contract revision 2. Each carries a complete "
                    "starting state, one event and the expected local class, "
                    "wire response, next state, session action and counter "
                    "deltas."),
        "execution": ("Executed by tests/protocol/reference/evaluate_state.py "
                      "against tests/protocol/reference/state_model.py, which "
                      "is a reference reading of docs/protocol-v1.md and NOT "
                      "production code. T03B must execute this same corpus in "
                      "both C and Python. A passing run is evidence about the "
                      "corpus and this reading of the contract; it is not "
                      "evidence that any parser, firmware or device works."),
        "evidence_origin": ("synthetic only. Every clock value, identity, raw "
                            "code and selftest outcome is injected test data. "
                            "No device, serial port, fixture or measurement is "
                            "involved anywhere in this file."),
        "state_field_note": ("Starting states are complete: every field a rule "
                             "reads is present explicitly, including the cache "
                             "contents as literal bytes. No scenario says "
                             "'same as this frame' or names a state in prose."),
        "scenarios": SCENARIOS,
    }


def main(argv: list[str]) -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--out", default=str(
        pathlib.Path(__file__).resolve().parents[1] / "state-vectors-v1.json"))
    args = parser.parse_args(argv[1:])
    corpus = build()
    ids = [s["id"] for s in corpus["scenarios"]]
    if len(ids) != len(set(ids)):
        print("duplicate scenario ids", file=sys.stderr)
        return 1
    pathlib.Path(args.out).write_text(json.dumps(corpus, indent=2) + "\n",
                                      encoding="utf-8")
    print(f"wrote {args.out}: {len(ids)} scenarios")
    return 0


if __name__ == "__main__":
    raise SystemExit(main(sys.argv))
