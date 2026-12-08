#!/usr/bin/env python3
"""Reference state model for the ModuleATE host/MCU session rules.

WHAT THIS IS
    An executable reading of the state, identity, sequence, correlation,
    lifecycle, timing and diagnostics rules in docs/protocol-v1.md, so that the
    scenarios in tests/protocol/state-vectors-v1.json are *evaluated* rather
    than merely annotated.  Review finding A10 exists because the previous
    corpus annotated them.

WHAT THIS IS NOT
    Not production code.  T03B must implement these rules independently in C
    and in Python and execute every scenario in both languages; importing or
    adapting this file into production would defeat the point of the corpus.
    It does no framing (tests/protocol/verify_vectors.py owns that), no I/O,
    and no hardware anything.  Every clock value is injected by the scenario.

    Passing this model is evidence about the corpus and this reading of the
    contract.  It is not evidence that any parser, firmware or device works.
"""

from __future__ import annotations

import pathlib
import sys

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))
import derive as d  # noqa: E402


class ModelError(Exception):
    """Raised when a scenario's starting state is not one the contract allows."""


# ----------------------------------------------------------------------
# Outcome helper
# ----------------------------------------------------------------------
def outcome(**kw) -> dict:
    base = {
        "accepted": False,
        "local_class": None,
        "local_detail": None,
        "wire_response": None,
        "session_action": "none",
        "counters": {},
    }
    base.update(kw)
    return base


def response(type_name: str, reply_to_seq: int, payload_hex: str = "") -> dict:
    return {"type_name": type_name, "reply_to_seq": reply_to_seq,
            "payload_hex": payload_hex}


def bump(counters: dict, name: str, amount: int = 1) -> dict:
    # Diagnostics are u32 saturating counters (Ã‚Â§12.2).  A saturated value is
    # deliberately retained, never wrapped into a plausible small count.
    counters[name] = min(0xFFFFFFFF, counters.get(name, 0) + amount)
    return counters


# ======================================================================
# Device
# ======================================================================
QUIESCENT = {"RS_IDLE", "RS_SESSION", "RS_READY", "RS_FAULT"}


def device_is_quiescent(state: dict) -> bool:
    """Section 10.1.  RS_FAULT is quiescent only with no work outstanding."""
    return state["run_state"] in QUIESCENT and not state["work_active"]


def _reject(state: dict, klass: int, detail: str, *, eligible: bool,
            offending_type: int = 0, offending_seq: int = 0,
            counters: dict | None = None, next_state: str | None = None,
            session_action: str = "none") -> dict:
    """Build a rejection outcome, applying the response-eligibility rule of
    section 9.5: a wire ERROR requires a trusted, currently bound owner
    request, and the class itself must be wire-eligible."""
    counters = counters or {}
    bump(counters, f"rejected_{d.ERROR_CLASS_NAME[klass]}")
    wire = None
    if eligible and klass in d.WIRE_ELIGIBLE_CLASSES:
        # An R2 transition state is recognised by its explicit finite transmit
        # generation.  There tx_seq is the NEXT sequence to issue, so 65535 is
        # still legal and the reservation decision belongs to the R2 runner
        # (D43); counting RESOURCE here as well would double-count one failed
        # reservation.  Legacy single-event states keep their established
        # >= 0xFFFF reading and their invalidating outcome unchanged.
        if "tx_generation" not in state and state["tx_seq"] >= 0xFFFF:
            # No sequence space left: the failure is local, never a wrapped frame.
            bump(counters, "rejected_TE_RESOURCE")
            return outcome(local_class="TE_RESOURCE",
                           local_detail="TX_SEQUENCE_EXHAUSTED",
                           counters=counters,
                           next_run_state=next_state or state["run_state"],
                           session_action="invalidate")
        payload = d.pl_error(klass, d.DETAIL[klass][detail], offending_type,
                             offending_seq)
        wire = response("ERROR", offending_seq, payload.hex())
    return outcome(local_class=d.ERROR_CLASS_NAME[klass], local_detail=detail,
                   wire_response=wire, counters=counters,
                   next_run_state=next_state or state["run_state"],
                   session_action=session_action)


def _profile_check(payload: bytes) -> tuple[str | None, str | None]:
    """Validate a RUN_START payload.  Returns (detail, None) on rejection."""
    if any(payload[53:56]):
        return "RESERVED_NONZERO", None
    profile_id = payload[52]
    if profile_id != d.PROFILE_BENCH_DC_V1:
        return "PROFILE_UNSUPPORTED", None
    expected = (
        ("channel_count", payload[32], d.PROFILE1["channel_count"]),
        ("rate_code", payload[33], d.PROFILE1["rate_code"]),
        ("pga_code", payload[34], d.PROFILE1["pga_code"]),
        ("mode_code", payload[35], d.PROFILE1["mode_code"]),
        ("addr7", payload[36], d.PROFILE1["addr7"]),
        ("conversion_deadline_us", int.from_bytes(payload[37:41], "big"),
         d.PROFILE1["conversion_deadline_us"]),
        ("transaction_deadline_us", int.from_bytes(payload[41:45], "big"),
         d.PROFILE1["transaction_deadline_us"]),
        ("run_deadline_ms", int.from_bytes(payload[45:49], "big"),
         d.PROFILE1["run_deadline_ms"]),
        ("heartbeat_period_ms", int.from_bytes(payload[49:51], "big"),
         d.PROFILE1["heartbeat_period_ms"]),
        ("missed_heartbeat_limit", payload[51],
         d.PROFILE1["missed_heartbeat_limit"]),
    )
    for name, actual, want in expected:
        if actual != want:
            return "PROFILE_FIELD_MISMATCH", name
    return None, None


def _payload_check(mtype: int, payload: bytes) -> tuple[str, str] | None:
    """Per-type payload content validation (section 6).  Returns
    (class_name, detail) on rejection."""
    if len(payload) != d.EXACT_PAYLOAD_LEN.get(mtype, -1):
        return ("TE_PAYLOAD", "LENGTH_WRONG_FOR_TYPE")
    if mtype == d.HELLO:
        if payload[:4] != b'\x00\x01\x00\x01' or not any(payload[4:8]):
            return ("TE_PAYLOAD", "ENUM_OUT_OF_RANGE")
    elif mtype == d.RUN_START:
        detail, _ = _profile_check(payload)
        if detail:
            return ("TE_PAYLOAD", detail)
    elif mtype == d.SAMPLE:
        if payload[15] != 0:
            return ("TE_PAYLOAD", "RESERVED_NONZERO")
        if payload[14] != d.DS_OK:
            return ("TE_PAYLOAD", "ENUM_OUT_OF_RANGE")
        if payload[0] > 3 or payload[1] != 0:
            return ("TE_PAYLOAD", "CHANNEL_SET_INVALID")
        observed = int.from_bytes(payload[4:6], "big")
        if (observed & d.CONFIG_STABLE_MASK) != (d.profile1_config_readback(payload[0]) & d.CONFIG_STABLE_MASK):
            return ("TE_PAYLOAD", "PROFILE_FIELD_MISMATCH")
        # Device timestamps are one wrapping u32 clock.  Ordering is a modulo
        # relationship, not a signed host/device comparison: each adjacent
        # interval must lie inside the contract's <2^31-us horizon (Ã‚Â§11.5).
        start = int.from_bytes(payload[6:10], "big")
        ready = int.from_bytes(payload[10:14], "big")
        result = int.from_bytes(payload[16:20], "big")
        if (((ready - start) & 0xFFFFFFFF) >= 0x80000000
                or ((result - ready) & 0xFFFFFFFF) >= 0x80000000
                or ((result - start) & 0xFFFFFFFF) >= d.PROFILE1['conversion_deadline_us']):
            return ("TE_PAYLOAD", "ENUM_OUT_OF_RANGE")
    elif mtype == d.SELFTEST_RESULT:
        if payload[0] > d.ST_NOT_PERFORMED:
            return ("TE_PAYLOAD", "ENUM_OUT_OF_RANGE")
        if int.from_bytes(payload[3:5], 'big') > int.from_bytes(payload[1:3], 'big'):
            return ("TE_PAYLOAD", "ENUM_OUT_OF_RANGE")
    elif mtype == d.HELLO_ACK:
        caps = int.from_bytes(payload[22:26], "big")
        if caps & d.CAP_RESERVED_MASK:
            return ("TE_PAYLOAD", "RESERVED_NONZERO")
        if payload[44] > 1:
            return ("TE_PAYLOAD", "ENUM_OUT_OF_RANGE")
        label = payload[6:22]
        text = label.split(b'\0', 1)[0]
        if (payload[:2] != b'\x00\x01' or not any(payload[2:6])
                or int.from_bytes(payload[53:55], 'big') != d.MAX_PAYLOAD
                or not 1 <= payload[55] <= 4
                or (payload[44] == 0 and any(payload[45:53]))
                or not text or any(x < 32 or x > 126 for x in text)
                or any(label[len(text):])):
            return ("TE_PAYLOAD", "ENUM_OUT_OF_RANGE")
    elif mtype == d.RUN_COMPLETE:
        if payload[0] not in d.TERMINAL_NAME or payload[0] == d.TO_INVALID:
            return ("TE_PAYLOAD", "ENUM_OUT_OF_RANGE")
        if int.from_bytes(payload[10:12], "big") != 0:
            return ("TE_PAYLOAD", "RESERVED_NONZERO")
        if not 1 <= payload[1] <= 4 or payload[2] > payload[1] or payload[3] not in (*range(11), 255):
            return ("TE_PAYLOAD", "ENUM_OUT_OF_RANGE")
    elif mtype == d.ABORTED:
        if payload[3] != 0:
            return ("TE_PAYLOAD", "RESERVED_NONZERO")
        if payload[1] != d.TO_ABORTED or payload[2] not in (*range(11), 255):
            return ("TE_PAYLOAD", "ENUM_OUT_OF_RANGE")
    elif mtype == d.HEARTBEAT_ACK:
        if payload[0] not in d.RUN_STATE_VALUE.values():
            return ("TE_PAYLOAD", "ENUM_OUT_OF_RANGE")
    elif mtype == d.ERROR:
        klass = payload[0]
        if klass not in d.WIRE_ELIGIBLE_CLASSES:
            return ("TE_PAYLOAD", "ENUM_OUT_OF_RANGE")
        if payload[1] not in d.DETAIL[klass].values():
            return ("TE_PAYLOAD", "ENUM_OUT_OF_RANGE")
        if payload[3] != 0:
            return ("TE_PAYLOAD", "RESERVED_NONZERO")
        if (payload[2] not in d.HOST_TO_DEVICE or not any(payload[4:6])
                or (klass == d.TE_RESOURCE and payload[1] in (1, 3))):
            return ("TE_PAYLOAD", "ENUM_OUT_OF_RANGE")
    elif mtype == d.RUN_ACCEPTED:
        if int.from_bytes(payload[9:11], "big") != 0:
            return ("TE_PAYLOAD", "RESERVED_NONZERO")
    return None


def device_rx(state: dict, frame: dict, logical: bytes) -> dict:
    """Apply one decoded frame to the device, in the frozen precedence order of
    section 7.1.  Framing, integrity and header validity are already settled by
    verify_vectors.py; this begins at sequence and identity."""
    mtype = frame["type"]
    seq = frame["seq"]
    bound = state["bound_session_id"] != 0
    fresh_binding = (mtype == d.HELLO and device_is_quiescent(state)
                     and frame["session_id"] != state["bound_session_id"])

    # 1. Direction: a device never accepts a device-to-host type.
    if mtype in d.DEVICE_TO_HOST:
        return _reject(state, d.TE_UNKNOWN_TYPE, "WRONG_DIRECTION", eligible=False)

    # 2. Sequence must be non-zero.
    if seq == 0:
        return _reject(state, d.TE_SEQUENCE, "ZERO_SEQ", eligible=False)

    # 3. Identity: session before boot, then command-specific run identity.
    if not bound or fresh_binding:
        if mtype != d.HELLO:
            # Unbound non-HELLO is counted locally and never answered (RQ02).
            return _reject(state, d.TE_STATE, "NOT_LEGAL_IN_STATE", eligible=False)
        if frame["boot_id"] != 0:
            return _reject(state, d.TE_IDENTITY, "NONZERO_BOOT_IN_HELLO",
                           eligible=False)
        if frame["session_id"] == 0:
            return _reject(state, d.TE_IDENTITY, "ZERO_IDENTITY_ILLEGAL",
                           eligible=False)
    else:
        if frame["session_id"] != state["bound_session_id"]:
            return _reject(state, d.TE_IDENTITY, "SESSION_MISMATCH", eligible=False)
        expected_boot = 0 if mtype == d.HELLO else state["boot_id"]
        if frame["boot_id"] != expected_boot:
            return _reject(state, d.TE_IDENTITY, "BOOT_MISMATCH", eligible=False)

    # From here the frame is attributable to the bound owner (or is a HELLO
    # opening a session), so a rejection may be answered on the wire.
    owner = bound and not fresh_binding
    if mtype != d.HELLO and not state["epoch_valid"]:
        return _reject(state, d.TE_RESOURCE, "EPOCH_UNAVAILABLE", eligible=False,
                       next_state="RS_FAULT", session_action="invalidate")

    # 4. Sequence ordering, duplicate cache and gap accounting.
    counters: dict = {}
    last = 0 if fresh_binding else state["last_rx_seq"]
    if seq == last and last != 0:
        cache = state.get("cache")
        if cache and bytes.fromhex(cache["request_logical_hex"]) == logical:
            bump(counters, "duplicate")
            cached = cache.get("response")
            return outcome(accepted=False, counters=counters,
                           wire_response=dict(cached, cached=True) if cached else None,
                           next_run_state=state["run_state"],
                           session_action="none")
        bump(counters, "replay")
        return _reject(state, d.TE_SEQUENCE, "DUPLICATE_DIFFERENT_BYTES",
                       eligible=False, counters=counters)
    if seq < last:
        bump(counters, "replay")
        return _reject(state, d.TE_SEQUENCE, "NOT_INCREASING", eligible=False,
                       counters=counters)
    if last and seq > last + 1:
        bump(counters, "sequence_gaps", seq - last - 1)

    # 5. Host requests must not correlate to anything.
    if frame["reply_to_seq"] != 0:
        return _reject(state, d.TE_PAYLOAD, "CORRELATION_FIELD_ILLEGAL",
                       eligible=owner, offending_type=mtype, offending_seq=seq,
                       counters=counters)

    # 6. Payload length and content.
    payload = frame["payload"]
    fault = _payload_check(mtype, payload)
    if fault:
        return _reject(state, d.TE_PAYLOAD, fault[1], eligible=owner,
                       offending_type=mtype, offending_seq=seq, counters=counters)

    # 7. Run identity for run-scoped traffic.
    if mtype in (d.HEARTBEAT, d.ABORT) and state["run_state"] == "RS_RUNNING":
        if frame["run_id"] != state["active_run_id"]:
            return _reject(state, d.TE_IDENTITY, "RUN_MISMATCH", eligible=owner,
                           offending_type=mtype, offending_seq=seq,
                           counters=counters)
    if mtype in (d.SELFTEST_REQ, d.STATS_REQ, d.HELLO) and frame["run_id"] != 0:
        return _reject(state, d.TE_IDENTITY, "RUN_MISMATCH", eligible=owner,
                       offending_type=mtype, offending_seq=seq, counters=counters)

    # 8. State legality and the action itself.
    return _device_dispatch(state, frame, counters, owner)


def _accept(state: dict, frame: dict, counters: dict, **kw) -> dict:
    bump(counters, "accepted")
    return outcome(accepted=True, counters=counters, **kw)


def _device_dispatch(state: dict, frame: dict, counters: dict,
                     owner: bool) -> dict:
    mtype = frame["type"]
    seq = frame["seq"]
    run_state = state["run_state"]
    quiescent = device_is_quiescent(state)

    if mtype == d.HELLO:
        if not quiescent:
            # A live task is never reset by a handshake, the owner's included.
            return _reject(state, d.TE_STATE, "NOT_QUIESCENT",
                           eligible=state["bound_session_id"] == frame["session_id"],
                           offending_type=mtype, offending_seq=seq,
                           counters=counters)
        if not state["epoch_valid"]:
            # No boot identity exists, so no session may be opened and no frame
            # may be sent under an identity that does not exist (RQ04).
            bump(counters, "rejected_TE_RESOURCE")
            return outcome(local_class="TE_RESOURCE",
                           local_detail="EPOCH_UNAVAILABLE", counters=counters,
                           next_run_state=run_state, session_action="none")
        payload = d.pl_hello_ack(
            proto_selected=1, host_nonce=int.from_bytes(frame["payload"][4:8], "big"),
            device_label=d.LABEL_A, capability_flags=d.CAP_SINGLE_SHOT,
            firmware_build_id=d.FW_BUILD_A, driver_source_id=d.DRV_SRC_A,
            fixture_revision=0, hw_uid_kind=0, hw_uid=b"\x00" * 8,
            max_payload=d.MAX_PAYLOAD, max_channels=4)
        return _accept(state, frame, counters,
                       wire_response=response("HELLO_ACK", seq, payload.hex()),
                       next_run_state="RS_SESSION", session_action="bind")

    if mtype == d.SELFTEST_REQ:
        if run_state not in ("RS_SESSION", "RS_READY") or not quiescent:
            return _reject(state, d.TE_STATE,
                           "NOT_QUIESCENT" if not quiescent else "NOT_LEGAL_IN_STATE",
                           eligible=owner, offending_type=mtype,
                           offending_seq=seq, counters=counters)
        # Starting a selftest invalidates any previous PASS (D30).
        return _accept(state, frame, counters, wire_response=None,
                       next_run_state="RS_SELFTEST",
                       session_action="clear_selftest")

    if mtype == d.RUN_START:
        if not quiescent:
            return _reject(state, d.TE_STATE, "NOT_QUIESCENT", eligible=owner,
                           offending_type=mtype, offending_seq=seq,
                           counters=counters)
        if run_state == "RS_RUNNING":
            return _reject(state, d.TE_RESOURCE, "RUN_ALREADY_ACTIVE",
                           eligible=owner, offending_type=mtype,
                           offending_seq=seq, counters=counters)
        if run_state != "RS_READY":
            return _reject(state, d.TE_STATE, "NOT_LEGAL_IN_STATE",
                           eligible=owner, offending_type=mtype,
                           offending_seq=seq, counters=counters)
        if state["selftest_overall"] != d.ST_PASS:
            return _reject(state, d.TE_STATE, "SELFTEST_NOT_PASSED",
                           eligible=owner, offending_type=mtype,
                           offending_seq=seq, counters=counters)
        if frame["run_id"] == 0:
            return _reject(state, d.TE_IDENTITY, "ZERO_IDENTITY_ILLEGAL",
                           eligible=owner, offending_type=mtype,
                           offending_seq=seq, counters=counters)
        if frame["run_id"] <= state["highest_run_id"]:
            return _reject(state, d.TE_IDENTITY, "RUN_MISMATCH", eligible=owner,
                           offending_type=mtype, offending_seq=seq,
                           counters=counters)
        payload = d.pl_run_accepted(frame["payload"][:8], frame["payload"][32])
        return _accept(state, frame, counters,
                       wire_response=response("RUN_ACCEPTED", seq, payload.hex()),
                       next_run_state="RS_RUNNING", session_action="start_run")

    if mtype == d.HEARTBEAT:
        if run_state in ("RS_IDLE",) or not state["bound_session_id"]:
            return _reject(state, d.TE_STATE, "NOT_LEGAL_IN_STATE",
                           eligible=False, counters=counters)
        payload = d.pl_heartbeat_ack(d.RUN_STATE_VALUE[run_state],
                                     state["uptime_us"])
        return _accept(state, frame, counters,
                       wire_response=response("HEARTBEAT_ACK", seq, payload.hex()),
                       next_run_state=run_state,
                       session_action="renew_liveness"
                       if run_state == "RS_RUNNING" else "none")

    if mtype == d.ABORT:
        if run_state == "RS_RUNNING":
            payload = d.pl_aborted(frame["payload"][0], d.TO_ABORTED, d.DS_OK)
            return _accept(state, frame, counters,
                           wire_response=response("ABORTED", seq, payload.hex()),
                           next_run_state="RS_READY",
                           session_action="abort_run")
        if run_state == "RS_SELFTEST":
            if frame["run_id"] != 0:
                return _reject(state, d.TE_IDENTITY, "RUN_MISMATCH",
                               eligible=owner, offending_type=mtype,
                               offending_seq=seq, counters=counters)
            if not state["cancellation_completes"]:
                # ABORTED is sent only when cancellation is complete (D30).
                return _accept(state, frame, counters, wire_response=None,
                               next_run_state="RS_FAULT",
                               session_action="fault_non_quiescent")
            payload = d.pl_aborted(frame["payload"][0], d.TO_ABORTED, d.DS_OK)
            return _accept(state, frame, counters,
                           wire_response=response("ABORTED", seq, payload.hex()),
                           next_run_state="RS_SESSION",
                           session_action="cancel_selftest")
        return _reject(state, d.TE_STATE, "NO_ACTIVE_RUN", eligible=owner,
                       offending_type=mtype, offending_seq=seq, counters=counters)

    if mtype == d.STATS_REQ:
        if run_state not in ("RS_SESSION", "RS_READY", "RS_FAULT") or not quiescent:
            return _reject(state, d.TE_STATE, "NOT_QUIESCENT" if not quiescent
                           else "NOT_LEGAL_IN_STATE", eligible=owner,
                           offending_type=mtype, offending_seq=seq,
                           counters=counters)
        # The snapshot cut includes acceptance of this very request (RQ08).
        bump(counters, "accepted")
        snapshot = dict(state["counters"])
        for name, value in snapshot.items():
            if type(value) is not int or not 0 <= value <= 0xFFFFFFFF:
                raise ModelError(f"counter {name} is not a u32 value")
        # D46: each counter merges with the same saturation as its live
        # counter (section 12.2).  A saturated value stays UINT32_MAX; it is
        # neither wrapped nor a reason to refuse an otherwise legal snapshot.
        for name, delta in counters.items():
            bump(snapshot, name, delta)
        payload = d.pl_stats_result(snapshot)
        return outcome(accepted=True, counters=counters,
                       wire_response=response("STATS_RESULT", seq, payload.hex()),
                       next_run_state=run_state, session_action="none")

    raise ModelError(f"no device rule for type 0x{mtype:02X}")


def device_tick(state: dict, event: dict) -> dict:
    """Timer and internal-completion events.  Expiry is evaluated before any
    arrival in the same tick (section 11.4)."""
    now = event["now_ms"]
    counters: dict = {}
    kind = event["kind"]

    if kind != "tick":
        # Completion events cannot bypass expiry or revive stopped work.
        expired = device_tick(state, {"kind": "tick", "now_ms": now})
        if expired["local_class"] is not None:
            return expired
        required = "RS_SELFTEST" if kind == "selftest_done" else "RS_RUNNING"
        if state["run_state"] != required:
            return _reject(state, d.TE_STATE, "NOT_LEGAL_IN_STATE", eligible=False)

    if kind == "tick":
        partial = state.get("partial_frame")
        if partial and now - partial["age_start_ms"] >= d.PARTIAL_FRAME_EXPIRY_MS:
            bump(counters, "partial_expiry")
            bump(counters, "rejected_TE_DEADLINE")
            return outcome(local_class="TE_DEADLINE",
                           local_detail="PARTIAL_FRAME_EXPIRY", counters=counters,
                           next_run_state=state["run_state"],
                           session_action="drop_partial_frame")
        if state["run_state"] == "RS_RUNNING":
            since = now - (state["last_owner_hb_ms"]
                           if state["last_owner_hb_ms"] is not None
                           else state["run_start_ms"])
            if since >= d.DEVICE_HOST_LOSS_MS:
                bump(counters, "missed_heartbeat")
                return outcome(local_class="TE_DEADLINE", local_detail="HOST_LOSS",
                               counters=counters, next_run_state="RS_FAULT",
                               session_action="abort_run_host_loss")
            if now - state["run_start_ms"] >= d.RUN_WALL_MS:
                payload = d.pl_run_complete(d.TO_FAILED, 4,
                                            len(state["samples"]), state["first_driver_status"],
                                            (now - state["run_start_ms"]) * 1000, 0)
                return outcome(local_class="TE_DEADLINE",
                               local_detail="RUN_DEADLINE", counters=counters,
                               wire_response=response("RUN_COMPLETE",
                                                      state["admit_seq"],
                                                      payload.hex()),
                               next_run_state="RS_READY",
                               session_action="run_failed")
        if state["run_state"] == "RS_SELFTEST":
            if now - state["selftest_start_ms"] >= d.DEVICE_SELFTEST_LOCAL_MS:
                return outcome(local_class="TE_DEADLINE",
                               local_detail="SELFTEST_EXPIRY", counters=counters,
                               next_run_state="RS_FAULT",
                               session_action="selftest_expired_not_passing")
        if not state["epoch_valid"] and state["bound_session_id"]:
            bump(counters, "rejected_TE_RESOURCE")
            return outcome(local_class="TE_RESOURCE",
                           local_detail="EPOCH_UNAVAILABLE", counters=counters,
                           next_run_state="RS_FAULT", session_action="invalidate")
        return outcome(counters=counters, next_run_state=state["run_state"])

    if kind == "selftest_done":
        payload = d.pl_selftest_result(event["overall"], event["attempted"],
                                       event["passed"], event["detail_flags"])
        return outcome(accepted=True, counters=counters,
                       wire_response=response("SELFTEST_RESULT",
                                              state["selftest_req_seq"],
                                              payload.hex()),
                       next_run_state="RS_READY",
                       session_action="record_selftest")

    if kind == "conversion_done":
        elapsed = (event["t_result_us"] - event["t_start_us"]) & 0xFFFFFFFF
        if elapsed >= d.PROFILE1["conversion_deadline_us"]:
            # Equality is expiry (D16). No SAMPLE is fabricated for a result
            # that arrived at or after its deadline.
            payload = d.pl_run_complete(d.TO_FAILED, 4, len(state["samples"]),
                                        d.DS_TIMEOUT, elapsed, 0)
            return outcome(local_class="TE_DEADLINE", local_detail="RESPONSE_DEADLINE",
                           counters=counters,
                           wire_response=response("RUN_COMPLETE",
                                                  state["admit_seq"], payload.hex()),
                           next_run_state="RS_READY", session_action="run_failed")
        payload = d.pl_sample(event["channel_index"], 0, event["raw_code"],
                              d.profile1_config_readback(event["channel_index"]),
                              event["t_start_us"], event["t_ready_us"],
                              event["t_result_us"])
        return outcome(accepted=True, counters=counters,
                       wire_response=response("SAMPLE", state["admit_seq"],
                                              payload.hex()),
                       next_run_state="RS_RUNNING", session_action="store_sample")

    if kind == "conversion_failed":
        payload = d.pl_run_complete(d.TO_FAILED, 4, len(state["samples"]),
                                    event["driver_status_wire"], event["elapsed_us"], 0)
        return outcome(counters=counters,
                       wire_response=response("RUN_COMPLETE", state["admit_seq"],
                                              payload.hex()),
                       next_run_state="RS_READY", session_action="run_failed")

    if kind == "run_finished":
        got = {(s["channel_index"], s["sample_index"]) for s in state["samples"]}
        complete = got == {(c, 0) for c in range(4)}
        status = d.DS_OK if complete else d.DS_UNMAPPED
        payload = d.pl_run_complete(
            d.TO_COMPLETED if complete else d.TO_FAILED, 4, len(state["samples"]),
            status, event["run_elapsed_us"], event.get("missed_heartbeats", 0))
        return outcome(counters=counters,
                       wire_response=response("RUN_COMPLETE", state["admit_seq"],
                                              payload.hex()),
                       next_run_state="RS_READY",
                       session_action="run_completed" if complete else "run_failed")

    raise ModelError(f"no device rule for event {kind!r}")


def device_rejected_block(state: dict, event: dict) -> dict:
    """A block the framing layer already discarded (section 9.5).

    TE_FRAMING, TE_INTEGRITY, TE_VERSION, TE_RESERVED_BITS and
    TE_UNKNOWN_TYPE frames have no trustworthy type, sequence or identity, so
    they update local diagnostics and are never answered.  This is what stops
    corrupt noise from consuming the device's finite transmit sequence space.
    """
    counters: dict = {}
    repeat = event.get("repeat", 1)
    bump(counters, f"rejected_{event['local_class']}", repeat)
    if event["local_class"] == "TE_FRAMING" and event.get("oversize"):
        bump(counters, "oversize", repeat)
    return outcome(local_class=event["local_class"],
                   local_detail=event["local_detail"], wire_response=None,
                   counters=counters, next_run_state=state["run_state"],
                   session_action="none")


def apply_device(start: dict, event: dict) -> dict:
    if event["kind"] == "rx_frame":
        frame = dict(event["decoded"])
        frame["payload"] = bytes.fromhex(frame["payload_hex"])
        result = device_rx(start, frame, bytes.fromhex(event["logical_hex"]))
    elif event["kind"] == "rx_rejected_block":
        result = device_rejected_block(start, event)
    else:
        result = device_tick(start, event)
    # A fresh transmission consumes one sequence number; a cached response is
    # re-sent verbatim, including its original sequence, and consumes none.
    wire = result.get("wire_response")
    fresh = bool(wire) and not wire.get("cached")
    if fresh and result["session_action"] == "bind":
        result["tx_seq_after"] = 1
    elif fresh and start["tx_seq"] >= 65535:
        result = _reject(start, d.TE_RESOURCE, "TX_SEQUENCE_EXHAUSTED",
                         eligible=False, next_state="RS_FAULT", session_action="invalidate")
        result["tx_seq_after"] = start["tx_seq"]
    else:
        result["tx_seq_after"] = start["tx_seq"] + 1 if fresh else start["tx_seq"]
    return result


# ======================================================================
# Host
# ======================================================================
HOST_BUDGET = {
    d.HELLO: d.BUDGET_HELLO_MS, d.SELFTEST_REQ: d.BUDGET_SELFTEST_MS,
    d.RUN_START: d.BUDGET_RUN_ADMIT_MS, d.HEARTBEAT: d.BUDGET_HEARTBEAT_MS,
    d.ABORT: d.BUDGET_ABORT_MS, d.STATS_REQ: d.BUDGET_STATS_MS,
}

DIRECT_REPLY = {
    d.HELLO_ACK: d.HELLO, d.SELFTEST_RESULT: d.SELFTEST_REQ,
    d.RUN_ACCEPTED: d.RUN_START, d.HEARTBEAT_ACK: d.HEARTBEAT,
    d.ABORTED: d.ABORT, d.STATS_RESULT: d.STATS_REQ,
}


def host_outcome(**kw) -> dict:
    base = {
        "accepted": False,
        "local_class": None,
        "local_detail": None,
        "session_action": "none",
        "run_outcome": None,
        "counters": {},
    }
    base.update(kw)
    return base


def host_rx(state: dict, frame: dict, logical: bytes) -> dict:
    mtype = frame["type"]
    counters: dict = {}
    phase = state["phase"]
    seq = frame["seq"]

    if mtype in d.HOST_TO_DEVICE:
        bump(counters, "rejected_TE_UNKNOWN_TYPE")
        return host_outcome(local_class="TE_UNKNOWN_TYPE",
                            local_detail="WRONG_DIRECTION", counters=counters,
                            next_phase=phase, run_outcome=state["run_outcome"])

    if phase in ("DISCONNECTED", "RECOVERING"):
        bump(counters, "rejected_TE_STATE")
        return host_outcome(local_class="TE_STATE", local_detail="NOT_LEGAL_IN_STATE",
                            counters=counters, next_phase=phase,
                            run_outcome=state["run_outcome"],
                            session_action="discard_old_session_traffic")

    if frame["session_id"] != state["session_id"]:
        bump(counters, "rejected_TE_IDENTITY")
        return host_outcome(local_class="TE_IDENTITY", local_detail="SESSION_MISMATCH",
                            counters=counters, next_phase=phase,
                            run_outcome=state["run_outcome"])

    if mtype == d.HELLO_ACK and frame["boot_id"] == 0:
        bump(counters, "rejected_TE_IDENTITY")
        return host_outcome(local_class="TE_IDENTITY", local_detail="ZERO_IDENTITY_ILLEGAL",
                            counters=counters, next_phase=phase, run_outcome=state["run_outcome"])

    if mtype in (d.SAMPLE, d.RUN_COMPLETE, d.RUN_ACCEPTED) and state["run_outcome"] is not None:
        bump(counters, "rejected_TE_STATE")
        return host_outcome(local_class="TE_STATE", local_detail="NOT_LEGAL_IN_STATE",
                            counters=counters, next_phase=phase, run_outcome=state["run_outcome"],
                            session_action="discard_terminal_run_traffic")

    if state["boot_id"] and frame["boot_id"] != state["boot_id"]:
        # An observed epoch change invalidates the run for good (A4).
        bump(counters, "rejected_TE_IDENTITY")
        return host_outcome(local_class="TE_IDENTITY", local_detail="BOOT_MISMATCH",
                            counters=counters, next_phase="RECOVERING",
                            run_outcome="ABORTED", session_action="invalidate")

    # Sequence ordering and exact-duplicate handling for the device-to-host
    # direction.  Defined separately from the device's command cache (A3): the
    # host never answers a device reply, so a duplicate is counted and dropped
    # rather than served from a cache.
    last = state["last_rx_seq"]
    if seq == 0:
        bump(counters, "rejected_TE_SEQUENCE")
        return host_outcome(local_class="TE_SEQUENCE", local_detail="ZERO_SEQ",
                            counters=counters, next_phase=phase,
                            run_outcome=state["run_outcome"])
    if last and seq == last:
        if state["last_rx_logical_hex"] == logical.hex():
            bump(counters, "duplicate")
            return host_outcome(accepted=False, counters=counters,
                                next_phase=phase,
                                run_outcome=state["run_outcome"],
                                session_action="duplicate_reply_dropped")
        bump(counters, "replay")
        bump(counters, "rejected_TE_SEQUENCE")
        return host_outcome(local_class="TE_SEQUENCE",
                            local_detail="DUPLICATE_DIFFERENT_BYTES",
                            counters=counters, next_phase=phase,
                            run_outcome=state["run_outcome"])
    if last and seq < last:
        bump(counters, "replay")
        bump(counters, "rejected_TE_SEQUENCE")
        return host_outcome(local_class="TE_SEQUENCE",
                            local_detail="NOT_INCREASING", counters=counters,
                            next_phase=phase, run_outcome=state["run_outcome"])
    if last and seq > last + 1:
        bump(counters, "sequence_gaps", seq - last - 1)

    if frame["reply_to_seq"] == 0:
        bump(counters, "rejected_TE_SEQUENCE")
        return host_outcome(local_class="TE_SEQUENCE",
                            local_detail="CORRELATION_MISMATCH", counters=counters,
                            next_phase=phase, run_outcome=state["run_outcome"])

    if mtype == d.ERROR:
        # An ERROR names an offending request of any type, not the admitting
        # RUN_START, so it correlates against everything still outstanding.
        if not [p for p in state["pending"] if p["seq"] == frame["reply_to_seq"]]:
            bump(counters, "rejected_TE_SEQUENCE")
            return host_outcome(local_class="TE_SEQUENCE",
                                local_detail="CORRELATION_MISMATCH",
                                counters=counters, next_phase=phase,
                                run_outcome=state["run_outcome"])
        request = next(p for p in state["pending"] if p["seq"] == frame["reply_to_seq"])
        if state["now_ms"] - request["sent_ms"] >= HOST_BUDGET[request["type"]]:
            bump(counters, "rejected_TE_DEADLINE")
            return host_outcome(local_class="TE_DEADLINE", local_detail="RESPONSE_DEADLINE",
                                counters=counters, next_phase=phase, run_outcome=state["run_outcome"])
    elif mtype in DIRECT_REPLY:
        pending = [p for p in state["pending"]
                   if p["seq"] == frame["reply_to_seq"]
                   and p["type"] == DIRECT_REPLY[mtype]]
        if not pending:
            bump(counters, "rejected_TE_SEQUENCE")
            return host_outcome(local_class="TE_SEQUENCE",
                                local_detail="CORRELATION_MISMATCH",
                                counters=counters, next_phase=phase,
                                run_outcome=state["run_outcome"])
        request = pending[0]
        if state["now_ms"] - request["sent_ms"] >= HOST_BUDGET[request["type"]]:
            bump(counters, "rejected_TE_DEADLINE")
            return host_outcome(local_class="TE_DEADLINE",
                                local_detail="RESPONSE_DEADLINE",
                                counters=counters, next_phase=phase,
                                run_outcome=state["run_outcome"],
                                session_action="late_reply_never_accepted")
    else:
        if frame["reply_to_seq"] != state["admit_seq"]:
            bump(counters, "rejected_TE_SEQUENCE")
            return host_outcome(local_class="TE_SEQUENCE",
                                local_detail="CORRELATION_MISMATCH",
                                counters=counters, next_phase=phase,
                                run_outcome=state["run_outcome"])
        if frame["run_id"] != state["run_id"]:
            bump(counters, "rejected_TE_IDENTITY")
            return host_outcome(local_class="TE_IDENTITY", local_detail="RUN_MISMATCH",
                                counters=counters, next_phase=phase,
                                run_outcome=state["run_outcome"])

    payload = frame["payload"]

    # The host validates every field of a device frame with the same rules the
    # device applies to a host frame; nothing is recorded before it is checked.
    fault = _payload_check(mtype, payload)
    if fault:
        bump(counters, f"rejected_{fault[0]}")
        return host_outcome(local_class=fault[0], local_detail=fault[1],
                            counters=counters, next_phase=phase,
                            run_outcome=state["run_outcome"],
                            session_action="payload_rejected_not_recorded")

    if mtype == d.HELLO_ACK:
        nonce = int.from_bytes(payload[2:6], "big")
        if nonce != state["host_nonce"]:
            bump(counters, "rejected_TE_IDENTITY")
            return host_outcome(local_class="TE_IDENTITY",
                                local_detail="SESSION_MISMATCH", counters=counters,
                                next_phase=phase, run_outcome=state["run_outcome"])
        bump(counters, "accepted")
        return host_outcome(accepted=True, counters=counters, next_phase="SESSION",
                            run_outcome=state["run_outcome"],
                            session_action="bind_boot_epoch")

    if mtype == d.SELFTEST_RESULT:
        bump(counters, "accepted")
        return host_outcome(accepted=True, counters=counters, next_phase="READY",
                            run_outcome=state["run_outcome"],
                            session_action="record_selftest_pass"
                            if payload[0] == d.ST_PASS else "record_selftest_blocking")

    if mtype == d.RUN_ACCEPTED:
        recipe = request.get("recipe_sha256")
        if recipe is None or payload[:8].hex() != recipe[:16] or payload[8] != 4:
            bump(counters, "rejected_TE_PAYLOAD")
            return host_outcome(local_class="TE_PAYLOAD", local_detail="PROFILE_FIELD_MISMATCH",
                                counters=counters, next_phase=phase, run_outcome=state["run_outcome"],
                                session_action="recipe_echo_not_verified")
        bump(counters, "accepted")
        return host_outcome(accepted=True, counters=counters, next_phase="RUNNING",
                            run_outcome=state["run_outcome"],
                            session_action="run_admitted")

    if mtype == d.SAMPLE:
        # A non-OK driver status was already rejected by _payload_check above:
        # a SAMPLE exists only for a successful conversion.
        key = (payload[0], payload[1])
        existing = [s for s in state["samples"]
                    if (s["channel_index"], s["sample_index"]) == key]
        if existing:
            if existing[0]["payload_hex"] == payload.hex():
                bump(counters, "duplicate")
                return host_outcome(accepted=False, counters=counters,
                                    next_phase=phase,
                                    run_outcome=state["run_outcome"],
                                    session_action="stored_once_duplicate_counted")
            bump(counters, "rejected_TE_PAYLOAD")
            return host_outcome(local_class="TE_PAYLOAD",
                                local_detail="CHANNEL_SET_INVALID",
                                counters=counters, next_phase=phase,
                                run_outcome="ABORTED",
                                session_action="conflicting_duplicate_invalidates_run")
        bump(counters, "accepted")
        return host_outcome(accepted=True, counters=counters, next_phase=phase,
                            run_outcome=state["run_outcome"],
                            session_action="store_sample")

    if mtype == d.RUN_COMPLETE:
        stored = {(s["channel_index"], s["sample_index"]) for s in state["samples"]}
        agrees = (payload[2] == len(stored) == payload[1]
                  and stored == {(c, 0) for c in range(4)})
        if payload[0] == d.TO_COMPLETED and payload[3] == d.DS_OK and agrees:
            bump(counters, "accepted")
            return host_outcome(accepted=True, counters=counters,
                                next_phase="TERMINATED", run_outcome="COMPLETED",
                                session_action="commit_complete_run")
        bump(counters, "accepted")
        return host_outcome(accepted=True, counters=counters, next_phase="TERMINATED",
                            run_outcome="FAILED",
                            session_action="completion_disagrees_no_pass")

    if mtype == d.HEARTBEAT_ACK:
        bump(counters, "accepted")
        return host_outcome(accepted=True, counters=counters, next_phase=phase,
                            run_outcome=state["run_outcome"],
                            session_action="liveness_confirmed")

    if mtype == d.ABORTED:
        bump(counters, "accepted")
        if frame["run_id"] == 0 and state["run_id"] == 0:
            return host_outcome(accepted=True, counters=counters, next_phase="SESSION",
                                run_outcome=state["run_outcome"],
                                session_action="selftest_cancelled")
        return host_outcome(accepted=True, counters=counters, next_phase="TERMINATED",
                            run_outcome="ABORTED", session_action="run_aborted")

    if mtype == d.STATS_RESULT:
        bump(counters, "accepted")
        return host_outcome(accepted=True, counters=counters, next_phase=phase,
                            run_outcome=state["run_outcome"],
                            session_action="store_device_snapshot")

    if mtype == d.ERROR:
        if payload[2] != request["type"] or int.from_bytes(payload[4:6], "big") != request["seq"]:
            bump(counters, "rejected_TE_SEQUENCE")
            return host_outcome(local_class="TE_SEQUENCE", local_detail="CORRELATION_MISMATCH",
                                counters=counters, next_phase=phase, run_outcome=state["run_outcome"])
        bump(counters, "accepted")
        return host_outcome(accepted=True, counters=counters, next_phase=phase,
                            run_outcome=state["run_outcome"],
                            session_action="record_device_error")

    raise ModelError(f"no host rule for type 0x{mtype:02X}")


def host_tick(state: dict, event: dict) -> dict:
    now = event["now_ms"]
    counters: dict = {}
    kind = event["kind"]

    if kind == "tick":
        for request in state["pending"]:
            if now - request["sent_ms"] >= HOST_BUDGET[request["type"]]:
                bump(counters, "rejected_TE_DEADLINE")
                if request["type"] == d.RUN_START:
                    # RQ03/D29: abort the run AND invalidate the session.
                    return host_outcome(local_class="TE_DEADLINE",
                                        local_detail="RESPONSE_DEADLINE",
                                        counters=counters, next_phase="RECOVERING",
                                        run_outcome="ABORTED",
                                        session_action="teardown_stop_outbound")
                if request["type"] == d.HEARTBEAT:
                    bump(counters, "missed_heartbeat")
                    missed = state["missed_heartbeats"] + 1
                    if missed >= d.MISSED_HEARTBEAT_LIMIT:
                        return host_outcome(local_class="TE_DEADLINE",
                                            local_detail="RESPONSE_DEADLINE",
                                            counters=counters,
                                            next_phase="RECOVERING",
                                            run_outcome="ABORTED",
                                            session_action="teardown_stop_outbound")
                    return host_outcome(local_class="TE_DEADLINE",
                                        local_detail="RESPONSE_DEADLINE",
                                        counters=counters, next_phase=state["phase"],
                                        run_outcome=state["run_outcome"],
                                        session_action="count_missed_heartbeat")
                return host_outcome(local_class="TE_DEADLINE",
                                    local_detail="RESPONSE_DEADLINE",
                                    counters=counters, next_phase="RECOVERING",
                                    run_outcome=state["run_outcome"],
                                    session_action="teardown_stop_outbound")
        return host_outcome(counters=counters, next_phase=state["phase"],
                            run_outcome=state["run_outcome"])

    if kind == "connect_attempt":
        if state["phase"] != "RECOVERING":
            return host_outcome(counters=counters, next_phase="CONNECTING",
                                run_outcome=state["run_outcome"],
                                session_action="send_fresh_hello")
        quiet_from = state.get("outbound_quiescent_ms")
        if quiet_from is None:
            return host_outcome(local_class="TE_RESOURCE",
                                local_detail="NO_RESPONSE_CAPACITY",
                                counters=counters, next_phase="RECOVERING",
                                run_outcome=state["run_outcome"],
                                session_action="blocked_transport_not_quiescent")
        if now - quiet_from < d.HOST_QUIET_INTERVAL_MS:
            return host_outcome(counters=counters, next_phase="RECOVERING",
                                run_outcome=state["run_outcome"],
                                session_action="quiet_interval_not_elapsed")
        return host_outcome(counters=counters, next_phase="CONNECTING",
                            run_outcome=state["run_outcome"],
                            session_action="send_fresh_hello")

    if kind == "transport_quiescent":
        return host_outcome(counters=counters, next_phase=state["phase"],
                            run_outcome=state["run_outcome"],
                            session_action="start_quiet_interval")

    raise ModelError(f"no host rule for event {kind!r}")


def apply_host(start: dict, event: dict) -> dict:
    if event["kind"] == "rx_frame":
        frame = dict(event["decoded"])
        frame["payload"] = bytes.fromhex(frame["payload_hex"])
        return host_rx(start, frame, bytes.fromhex(event["logical_hex"]))
    return host_tick(start, event)


def apply_scenario(scenario: dict) -> dict:
    start = scenario["start"]
    if scenario["endpoint"] == "device":
        return apply_device(start, scenario["event"])
    return apply_host(start, scenario["event"])


# ======================================================================
# R2 transition runner
# ======================================================================
# The original functions above deliberately evaluate one event.  They remain
# the compatibility evaluator for the historical R1/R corpus. The full protocol
# has never been accepted; old single-event checks do not establish R2. The functions
# below are the R2 reference transition contract: their state carries every
# outstanding local operation and every prepared transmit buffer.  It is still
# reference code, not a parser, transport, firmware, or hardware adapter.

def r2_device_state(state: dict) -> dict:
    import copy
    required = {'endpoint','run_state','work_active','epoch_valid','boot_id',
                'bound_session_id','selftest_overall','last_rx_seq','tx_seq',
                'highest_run_id','active_run_id','admit_seq','selftest_req_seq',
                'cache','now_ms','run_start_ms','last_owner_hb_ms','selftest_start_ms',
                'uptime_us','samples','first_driver_status','partial_frame',
                'cancellation_completes','counters','operation','operation_token',
                'tx_pending','cancellation','tx_generation','expired_conditions'}
    if set(state) != required:
        raise ModelError(f'device state keys differ: {set(state) ^ required}')
    out = copy.deepcopy(state)
    if out['operation'] not in (None,'run','selftest'):
        raise ModelError('invalid operation owner')
    if (out['operation'] is None) != (out['operation_token'] is None):
        raise ModelError('operation token and ownership disagree')
    if out['work_active'] is not bool(out['operation'] or out['cancellation'] or out['tx_pending']):
        raise ModelError('work_active does not match explicit owners')
    if (type(out['tx_seq']) is not int or type(out['tx_generation']) is not int
            or not 1 <= out['tx_seq'] <= 65536 or not 0 <= out['tx_generation'] <= 0xFFFFFFFF):
        raise ModelError('invalid finite transmit identity')
    if len(out['samples']) > 4 or len(set(out['expired_conditions'])) != len(out['expired_conditions']):
        raise ModelError('invalid bounded sample/expiry state')
    if not set(out['expired_conditions']) <= {'EPOCH_UNAVAILABLE','HOST_LOSS','RUN_DEADLINE','SELFTEST_EXPIRY','ABORT_DEADLINE','TX_DEADLINE'}:
        raise ModelError('unknown lifecycle expiry')
    if out['run_state'] in ('RS_IDLE','RS_SESSION','RS_READY') and out['operation']:
        raise ModelError('quiescent phase cannot own acquisition')
    if out['run_state'] == 'RS_COMPLETING' and out['tx_pending'] is None:
        raise ModelError('COMPLETING must own its terminal TX')
    if out['run_state'] == 'RS_ABORTING' and out['cancellation'] is None:
        raise ModelError('ABORTING must own cancellation')
    # Batch22/R1: owned cancellation always places the device in ABORTING or
    # FAULT (_r2_cancel); an executing phase beside it is a revived run.
    if out['run_state'] in ('RS_RUNNING','RS_SELFTEST') and out['cancellation'] is not None:
        raise ModelError('active RUNNING/SELFTEST cannot coexist with cancellation')
    if out['cancellation'] is not None:
        c = out['cancellation']
        if c['target'] != out['operation'] or c['operation_token'] != out['operation_token']:
            raise ModelError('cancellation must name the outstanding operation')
    return out


def _r2_work(state: dict) -> None:
    state['work_active'] = bool(state['operation'] or state['cancellation'] or state['tx_pending'])


def _r2_cancel(state: dict, request_seq=None, reason_code=None) -> None:
    if state['operation'] is None or state['cancellation'] is not None:
        return
    state['cancellation'] = {'target':state['operation'], 'request_seq':request_seq,
        'reason_code':reason_code,'operation_token':state['operation_token'],
        'session_id':state['bound_session_id'],'boot_id':state['boot_id'],
        'start_ms':state['now_ms'],'budget_ms':d.BUDGET_ABORT_MS,'expired':False,
        'failure_diagnostic':request_seq is None and state['operation']=='run'}
    if state['run_state'] != 'RS_FAULT': state['run_state'] = 'RS_ABORTING'
    _r2_work(state)


def _r2_prepare_tx(state: dict, wire: dict, terminal: str, release_to: str,
                   *, deadline_from=None, budget=None, cached_seq=None,
                   count_resource: bool = True) -> bool:
    # Reserving the single outgoing buffer is the commit boundary for every
    # response (D43).  A retained cache entry is an invalid audit tombstone once
    # the finite transmit identity is spent, so a cached reply may not be
    # re-emitted after sequence or generation exhaustion either: the exhaustion
    # test deliberately applies to cached_seq as well.  count_resource is False
    # when the caller's own semantic rejection was already TE_RESOURCE, so one
    # failed reservation is never counted twice.
    if (state['tx_pending'] is not None or state['tx_generation'] == 0xFFFFFFFF or
            state['tx_seq'] > 65535 or not state['epoch_valid']):
        if count_resource:
            bump(state['counters'], 'rejected_TE_RESOURCE')
        state['run_state'] = 'RS_FAULT'; _r2_cancel(state); _r2_work(state)
        return False
    if deadline_from is None:
        deadline_from = state['run_start_ms'] if terminal in ('RUN_COMPLETE','SAMPLE') else state['now_ms']
    if budget is None:
        budget = d.RUN_WALL_MS if terminal in ('RUN_COMPLETE','SAMPLE') else d.BUDGET_ABORT_MS
    seq = state['tx_seq'] if cached_seq is None else cached_seq
    state['tx_generation'] += 1
    state['tx_pending'] = {'response':wire,'terminal':terminal,'release_to':release_to,
        'seq':seq,'start_ms':state['now_ms'],'deadline_from_ms':deadline_from,
        'budget_ms':budget,'token':state['tx_generation'],
        'session_id':state['bound_session_id'],'boot_id':state['boot_id'],'expired':False}
    if cached_seq is None: state['tx_seq'] += 1
    if terminal in ('RUN_COMPLETE','ABORTED','SELFTEST_RESULT'):
        state['run_state'] = 'RS_COMPLETING'
    cache = state['cache']
    if (cache and wire['type_name'] not in ('SAMPLE','RUN_COMPLETE')
            and d.decode_fields(bytes.fromhex(cache['request_logical_hex']))['seq'] == wire['reply_to_seq']):
        cache['response'] = dict(wire, seq=seq)
    _r2_work(state)
    return True


def _r2_expire(state: dict, now: int) -> list[str]:
    due = []
    partial = state['partial_frame']
    if partial and _r2_elapsed(now, partial['age_start_ms']) >= d.PARTIAL_FRAME_EXPIRY_MS:
        state['partial_frame'] = None
        bump(state['counters'],'partial_expiry'); bump(state['counters'],'rejected_TE_DEADLINE')
        due.append('PARTIAL_FRAME_EXPIRY')
    expired = state['expired_conditions']
    checks = []
    if not state['epoch_valid'] and state['bound_session_id']:
        checks.append('EPOCH_UNAVAILABLE')
    if state['operation'] == 'run':
        if _r2_elapsed(now,state['last_owner_hb_ms']) >= d.DEVICE_HOST_LOSS_MS: checks.append('HOST_LOSS')
        if _r2_elapsed(now,state['run_start_ms']) >= d.RUN_WALL_MS: checks.append('RUN_DEADLINE')
    if state['operation'] == 'selftest' and _r2_elapsed(now,state['selftest_start_ms']) >= d.DEVICE_SELFTEST_LOCAL_MS:
        checks.append('SELFTEST_EXPIRY')
    c, tx = state['cancellation'], state['tx_pending']
    if c and not c['expired'] and _r2_elapsed(now,c['start_ms']) >= c['budget_ms']:
        checks.append('ABORT_DEADLINE'); c['expired'] = True
    if tx and not tx['expired'] and _r2_elapsed(now,tx['deadline_from_ms']) >= tx['budget_ms']:
        checks.append('TX_DEADLINE'); tx['expired'] = True
    # Compute all expiries before taking a state action; count every condition.
    for name in checks:
        if name in expired: continue
        expired.append(name); due.append(name)
        bump(state['counters'],'rejected_TE_RESOURCE' if name == 'EPOCH_UNAVAILABLE' else 'rejected_TE_DEADLINE')
        if name == 'HOST_LOSS': bump(state['counters'],'missed_heartbeat')
    life = [x for x in due if x != 'PARTIAL_FRAME_EXPIRY']
    if life:
        if 'EPOCH_UNAVAILABLE' in life:
            # Cancellation scope retains the old owner before invalidating binding.
            state['run_state'] = 'RS_FAULT'; _r2_cancel(state)
            state['bound_session_id'] = 0
        elif any(x in life for x in ('HOST_LOSS','RUN_DEADLINE','SELFTEST_EXPIRY')):
            _r2_cancel(state)
        if 'SELFTEST_EXPIRY' in life:
            # D45: an unfinished selftest at its local deadline is FAULT at once,
            # not ABORTING; a pending explicit ABORT cancellation keeps its
            # descriptor but can no longer earn ABORTED on its matching callback.
            state['run_state'] = 'RS_FAULT'; state['selftest_overall'] = None
            _r2_cancel(state)
        if 'ABORT_DEADLINE' in life or 'TX_DEADLINE' in life:
            state['run_state'] = 'RS_FAULT'; _r2_cancel(state)
        _r2_work(state)
    return due


def _r2_op_matches(state: dict, event: dict) -> bool:
    request = state['admit_seq'] if state['operation'] == 'run' else state['selftest_req_seq']
    return (state['operation'] is not None and
            event.get('operation_token') == state['operation_token'] and
            event.get('session_id') == state['bound_session_id'] and
            event.get('boot_id') == state['boot_id'] and event.get('request_seq') == request)


def r2_apply_device(start: dict, event: dict) -> tuple[dict, dict]:
    state = r2_device_state(start)
    now = event['now_ms']; _r2_elapsed(now,state['now_ms']); state['now_ms'] = now
    kind = event['kind']
    if kind == 'epoch_lost':
        # D45 synthetic platform notification, not a wire message or physical
        # proof.  It carries only its clock: no restored epoch or new boot ID.
        if set(event) != {'kind','now_ms'}:
            raise ModelError('epoch_lost carries only kind and now_ms')
        state['epoch_valid'] = False
    due = _r2_expire(state,now)
    life = [x for x in due if x != 'PARTIAL_FRAME_EXPIRY']
    if kind in ('tick','epoch_lost'):
        return state, {'accepted':False,'action':'expiry' if kind == 'tick' else 'epoch_lost','due':due}
    # Ownership acknowledgments can retire expired work locally, never revive it.
    if kind == 'tx_done':
        tx = state['tx_pending']
        if not tx or any(event.get(k) != tx[k] for k in ('seq','token','session_id','boot_id')):
            return state, {'accepted':False,'action':'late_or_wrong_tx'}
        if type(event.get('ok')) is not bool: raise ModelError('TX completion requires explicit outcome')
        state['tx_pending'] = None
        if tx['expired'] or state['run_state'] == 'RS_FAULT' or life or event['ok'] is False:
            state['run_state'] = 'RS_FAULT'; _r2_cancel(state); _r2_work(state)
            return state, {'accepted':False,'action':'tx_failed' if not event['ok'] else 'expired_tx_released'}
        # Batch22/R1: only a terminal response ends its lifecycle and names the
        # released phase.  An ordinary, non-terminal TX frees just the buffer: its
        # captured release_to cannot supersede a later cancellation, so current
        # phase, operation and cancellation ownership govern (sections 10.1, 11.4.1).
        if tx['terminal'] in ('RUN_COMPLETE','ABORTED','SELFTEST_RESULT'):
            state['run_state'] = tx['release_to']
        if tx['terminal'] in ('RUN_COMPLETE','ABORTED'):
            state.update(active_run_id=0,admit_seq=0,run_start_ms=None,last_owner_hb_ms=None,samples=[])
        if tx['terminal'] in ('SELFTEST_RESULT','ABORTED'):
            state.update(selftest_req_seq=0,selftest_start_ms=None)
        # Sending 65535 exhausts the session; completion cannot authorize a next run.
        if tx['seq'] == 65535:
            state['run_state'] = 'RS_FAULT'; _r2_cancel(state)
        _r2_work(state)
        return state, {'accepted':True,'action':'tx_released'}
    if kind == 'cancel_done':
        c = state['cancellation']
        if not c or any(k not in event or event[k] != c[k] for k in ('target','request_seq','operation_token','session_id','boot_id')):
            return state, {'accepted':False,'action':'late_or_wrong_cancel'}
        state.update(operation=None,operation_token=None,cancellation=None)
        if c['expired'] or state['run_state'] == 'RS_FAULT' or life:
            state['run_state'] = 'RS_FAULT'; _r2_work(state)
            return state, {'accepted':False,'action':'cancelled_without_response'}
        if c['failure_diagnostic']:
            # Diagnostic timing must come from the caller's actual/injected
            # measurement, never from nominal tick conversion or a guessed zero.
            elapsed_us, missed = event['run_elapsed_us'], event['missed_heartbeats']
            if (type(elapsed_us) is not int or not 0 <= elapsed_us <= 0xFFFFFFFF or
                    type(missed) is not int or not 0 <= missed <= 65535):
                raise ModelError('invalid failure-diagnostic measurement fields')
            wire=response('RUN_COMPLETE',state['admit_seq'],
                d.pl_run_complete(d.TO_FAILED,4,len(state['samples']),
                                  state['first_driver_status'],elapsed_us,missed).hex())
            ok=_r2_prepare_tx(state,wire,'RUN_COMPLETE',
                'RS_FAULT' if 'HOST_LOSS' in state['expired_conditions'] else 'RS_READY',
                deadline_from=c['start_ms'],budget=c['budget_ms'])
            return state, {'accepted':ok,'action':'prepare_failed_terminal' if ok else 'tx_capacity_exhausted'}
        if c['request_seq'] is None:
            state['run_state']='RS_FAULT'; _r2_work(state)
            return state, {'accepted':False,'action':'cancelled_without_response'}
        wire = response('ABORTED',c['request_seq'],d.pl_aborted(c['reason_code'],d.TO_ABORTED,state['first_driver_status']).hex())
        ok = _r2_prepare_tx(state,wire,'ABORTED','RS_SESSION' if c['target']=='selftest' else 'RS_READY',
                            deadline_from=c['start_ms'],budget=c['budget_ms'])
        return state, {'accepted':ok,'action':'prepare_aborted' if ok else 'tx_capacity_exhausted'}
    if life:
        return state, {'accepted':False,'action':'expiry_first','due':due}
    if kind == 'rx_frame':
        frame = dict(event['decoded']); logical = bytes.fromhex(event['logical_hex'])
        if d.decode_fields(logical) != event['decoded']: raise ModelError('typed/logical frame mismatch')
        frame['payload'] = bytes.fromhex(frame['payload_hex'])
        observed = device_rx(state,frame,logical)
        fresh = observed.get('accepted') and observed['session_action']=='bind'
        attributable = (frame['type'] in d.HOST_TO_DEVICE and frame['session_id']==state['bound_session_id'] and
                        frame['boot_id']==(0 if frame['type']==d.HELLO else state['boot_id']) and
                        1 <= frame['seq'] <=65535 and frame['seq']>state['last_rx_seq'])
        # D48: the receive high-water mark and its observed gap are one
        # accounting event.  Later semantic or response-reservation rejection
        # may withhold acceptance, but cannot undo this attributable RX.
        gap = observed.get('counters', {}).pop('sequence_gaps', 0)
        if attributable:
            state['last_rx_seq'] = frame['seq']
            if gap: bump(state['counters'], 'sequence_gaps', gap)
        wire = observed.get('wire_response')
        needs_tx = wire is not None
        if fresh and frame['session_id'] == state['bound_session_id']:
            bump(state['counters'],'rejected_TE_IDENTITY')
            return state, {'accepted':False,'action':'session_reuse_rejected','local_class':'TE_IDENTITY'}
        # D43: an otherwise legal command that cannot reserve its mandatory
        # response is not accepted.  It replaces no cache entry, renews no
        # liveness deadline and starts no work; only the attributable receive
        # high-water mark and observed gap above have advanced.  A merely occupied buffer
        # is counted and changes nothing else (section 9.6 NO_RESPONSE_CAPACITY),
        # while terminal sequence/generation exhaustion invalidates the device
        # into FAULT and asks its owned work to stop.  A fresh HELLO may still
        # reserve after sequence exhaustion, because binding restarts the session
        # sequence; the finite TX generation is never reset, so it may not.
        exhausted = (state['tx_generation'] == 0xFFFFFFFF or
                     (not fresh and state['tx_seq'] > 65535))
        if observed.get('accepted') and (exhausted or state['tx_pending'] is not None):
            bump(state['counters'],'rejected_TE_RESOURCE')
            if exhausted:
                state['run_state']='RS_FAULT'; _r2_cancel(state); _r2_work(state)
            return state, {'accepted':False,'local_class':'TE_RESOURCE',
                           'action':'response_capacity_exhausted' if exhausted
                           else 'no_response_capacity'}
        for k,v in observed.get('counters',{}).items(): bump(state['counters'],k,v)
        action = observed.get('session_action','none')
        if observed.get('accepted'):
            if fresh:
                state.update(bound_session_id=frame['session_id'],run_state='RS_SESSION',
                    selftest_overall=None,last_rx_seq=frame['seq'],tx_seq=1,highest_run_id=0,
                    active_run_id=0,admit_seq=0,selftest_req_seq=0,run_start_ms=None,
                    last_owner_hb_ms=None,selftest_start_ms=None,samples=[],expired_conditions=[],first_driver_status=d.DS_OK)
            state['cache']={'request_logical_hex':logical.hex(),'response':None}
            if action in ('clear_selftest','start_run'):
                token=event['operation_token']
                if token is None: raise ModelError('explicit operation token required')
                state.update(operation='selftest' if action=='clear_selftest' else 'run',
                             operation_token=token,expired_conditions=[])
                if action=='clear_selftest':
                    state.update(run_state='RS_SELFTEST',selftest_overall=None,first_driver_status=d.DS_OK,
                                 selftest_req_seq=frame['seq'],selftest_start_ms=now)
                else:
                    state.update(run_state='RS_RUNNING',active_run_id=frame['run_id'],
                        highest_run_id=frame['run_id'],admit_seq=frame['seq'],run_start_ms=now,
                        last_owner_hb_ms=now,samples=[],first_driver_status=d.DS_OK)
            elif action in ('abort_run','cancel_selftest','fault_non_quiescent'):
                _r2_cancel(state,frame['seq'],frame['payload'][0]); wire=None; action='request_cancel'
            elif action=='renew_liveness': state['last_owner_hb_ms']=now
        if wire is not None:
            cached_seq=wire.get('seq') if wire.get('cached') else None
            clean={k:v for k,v in wire.items() if k not in ('cached','seq')}
            semantic = observed.get('local_class')
            if exhausted or (state['tx_pending'] is None and state['epoch_valid']):
                # The semantic rejection has already been counted once above; a
                # failed reservation adds RESOURCE once, never twice (D43).
                if not _r2_prepare_tx(state,clean,clean['type_name'],state['run_state'],
                                      cached_seq=cached_seq,
                                      count_resource=semantic != 'TE_RESOURCE'):
                    return state, {'accepted':False,'action':'response_capacity_exhausted',
                                   'local_class':'TE_RESOURCE','semantic_class':semantic}
            elif semantic != 'TE_RESOURCE':
                bump(state['counters'],'rejected_TE_RESOURCE')
        _r2_work(state)
        return state, {'accepted':observed.get('accepted',False),'action':action,'local_class':observed.get('local_class')}
    if kind == 'abort_request':
        # Abstract test event is not an alternate admission path: all identity,
        # sequence and payload checks still run through the typed ABORT command.
        if event.get('operation_token') != state['operation_token'] or event.get('target') != state['operation']:
            return state, {'accepted':False,'action':'abort_wrong_owner'}
        logical=d.logical_frame(d.ABORT,d.pl_abort(event['reason_code']),
            session_id=event['session_id'],boot_id=event['boot_id'],
            run_id=state['active_run_id'] if event['target']=='run' else 0,
            seq=event['request_seq'],reply_to_seq=0)
        return r2_apply_device(state,{'kind':'rx_frame','now_ms':now,'logical_hex':logical.hex(),
            'decoded':d.decode_fields(logical)})
    if kind in ('selftest_done','conversion_done','terminal_response'):
        expected_op='selftest' if kind=='selftest_done' else 'run'
        if state['operation']!=expected_op or not _r2_op_matches(state,event) or state['run_state'] not in ('RS_RUNNING','RS_SELFTEST'):
            return state, {'accepted':False,'action':'late_or_wrong_'+('selftest' if kind=='selftest_done' else 'conversion')}
        if kind=='selftest_done':
            payload=d.pl_selftest_result(event['overall'],event['attempted'],event['passed'],event['detail_flags'])
            if _payload_check(d.SELFTEST_RESULT,payload) or (event['overall']==d.ST_PASS and
                    (event['attempted']==0 or event['attempted']!=event['passed'])):
                return state, {'accepted':False,'action':'selftest_counts_rejected'}
            state.update(selftest_overall=event['overall'],operation=None,operation_token=None)
            ok=_r2_prepare_tx(state,response('SELFTEST_RESULT',state['selftest_req_seq'],payload.hex()),
                'SELFTEST_RESULT','RS_READY',deadline_from=state['selftest_start_ms'],budget=d.DEVICE_SELFTEST_LOCAL_MS)
            return state, {'accepted':ok,'action':'prepare_selftest_result' if ok else 'tx_capacity_exhausted'}
        if kind=='conversion_done':
            if event['driver_status'] != d.DS_OK:
                if event['driver_status'] not in (*range(11),255):
                    raise ModelError('unknown driver status in completion event')
                if state['first_driver_status']==d.DS_OK:
                    state['first_driver_status']=event['driver_status']
                _r2_cancel(state)
                return state, {'accepted':False,'action':'driver_failure_cancel'}
            payload=d.pl_sample(event['channel_index'],0,event['raw_code'],event['config_readback'],
                                event['t_start_us'],event['t_ready_us'],event['t_result_us'])
            if (_payload_check(d.SAMPLE,payload) or
                    _r2_elapsed(event['t_result_us'],event['t_start_us']) >= d.PROFILE1['conversion_deadline_us']):
                bump(state['counters'],'rejected_TE_PAYLOAD'); _r2_cancel(state)
                return state, {'accepted':False,'action':'invalid_conversion_cancel'}
            if any(x['channel_index']==event['channel_index'] for x in state['samples']):
                bump(state['counters'],'rejected_TE_PAYLOAD'); _r2_cancel(state)
                return state, {'accepted':False,'action':'duplicate_sample_cancel'}
            if state['tx_pending'] is not None:
                bump(state['counters'],'rejected_TE_RESOURCE')
                if state['tx_seq'] > 65535 or state['tx_generation'] == 0xFFFFFFFF:
                    state['run_state'] = 'RS_FAULT'
                _r2_cancel(state)
                return state, {'accepted':False,'action':'sample_capacity_cancel'}
            # D43 orders this: validate, reserve the SAMPLE transmission, and
            # only then append to the sample ledger.  A failed reservation
            # leaves the ledger unchanged, so no unsent sample is recorded; a
            # later TX failure retains an already reserved sample as diagnostic
            # evidence, which is not a claim that the host received it.
            ok=_r2_prepare_tx(state,response('SAMPLE',state['admit_seq'],payload.hex()),'SAMPLE','RS_RUNNING')
            if not ok:
                return state, {'accepted':False,'action':'tx_capacity_exhausted'}
            state['samples'].append({'channel_index':event['channel_index'],'sample_index':0,'payload_hex':payload.hex()})
            return state, {'accepted':True,'action':'prepare_sample'}
        wire=event['wire_response']; payload=bytes.fromhex(wire['payload_hex'])
        valid=(wire['type_name']=='RUN_COMPLETE' and wire['reply_to_seq']==state['admit_seq'] and
               not _payload_check(d.RUN_COMPLETE,payload))
        if valid:
            valid=payload[3]==state['first_driver_status']
        if valid and payload[0]==d.TO_COMPLETED:
            valid=(payload[1]==payload[2]==4 and payload[3]==d.DS_OK and
                   {x['channel_index'] for x in state['samples']}==set(range(4)) and state['first_driver_status']==d.DS_OK)
        if not valid:
            return state, {'accepted':False,'action':'terminal_content_rejected'}
        state.update(operation=None,operation_token=None)
        ok=_r2_prepare_tx(state,wire,'RUN_COMPLETE','RS_READY')
        return state, {'accepted':ok,'action':'prepare_terminal' if ok else 'tx_capacity_exhausted'}
    raise ModelError(f'unknown R2 device event {kind}')


def _r2_elapsed(now: int, since: int) -> int:
    if any(type(x) is not int or not 0 <= x <= 0xFFFFFFFF for x in (now, since)):
        raise ModelError("timestamps must be explicit u32 values")
    value = (now - since) & 0xFFFFFFFF
    if value >= 0x80000000:
        raise ModelError("ambiguous/backward u32 time interval")
    return value


def r2_host_state(state: dict) -> dict:
    import copy
    required = {'endpoint', 'phase', 'session_id', 'boot_id', 'run_id',
                'host_nonce', 'admit_seq', 'pending', 'samples', 'run_outcome',
                'missed_heartbeats', 'now_ms', 'outbound_quiescent_ms',
                'selftest_overall', 'tx_seq', 'last_rx_seq',
                'last_rx_logical_hex', 'counters'}
    if set(state) != required:
        raise ModelError(f"host state keys differ: {set(state) ^ required}")
    out = copy.deepcopy(state)
    if len(out['pending']) > 6:
        raise ModelError('host active request capacity exceeded')
    kinds, sequences = set(), set()
    for req in out['pending']:
        if (req['type'] not in HOST_BUDGET or req['type'] in kinds or
                req['seq'] in sequences or not 1 <= req['seq'] <= 65535 or
                req.get('consumed') is not False):
            raise ModelError('invalid or already consumed active request')
        kinds.add(req['type']); sequences.add(req['seq'])
        _r2_elapsed(out['now_ms'], req['sent_ms'])
    if type(out['tx_seq']) is not int or not 1 <= out['tx_seq'] <= 65536:
        raise ModelError('invalid host TX sequence')
    return out


def _r2_host_teardown(state: dict) -> None:
    if state['phase'] in ('RUN_PENDING', 'RUNNING') and state['run_outcome'] is None:
        state['run_outcome'] = 'ABORTED'
    state['phase'] = 'RECOVERING'
    state['pending'] = []
    state['samples'] = []
    state['selftest_overall'] = None
    state['outbound_quiescent_ms'] = None
    # Retain old IDs as invalid audit tombstones; RECOVERING cannot receive them.


def r2_apply_host(start: dict, event: dict) -> tuple[dict, dict]:
    state = r2_host_state(start)
    now = event['now_ms']
    _r2_elapsed(now, state['now_ms'])
    state['now_ms'] = now
    expired = [p for p in state['pending']
               if _r2_elapsed(now, p['sent_ms']) >= HOST_BUDGET[p['type']]]
    state['pending'] = [p for p in state['pending'] if p not in expired]
    for req in expired:
        bump(state['counters'], 'rejected_TE_DEADLINE')
        if req['type'] == d.HEARTBEAT:
            bump(state['counters'], 'missed_heartbeat')
            state['missed_heartbeats'] = min(0xFFFFFFFF, state['missed_heartbeats'] + 1)
    action = 'no_expiry'
    if expired:
        kinds = {p['type'] for p in expired}
        if d.RUN_START in kinds:
            action = 'run_timeout_teardown'
        elif any(t != d.HEARTBEAT for t in kinds):
            action = 'request_timeout_teardown'
        elif state['missed_heartbeats'] >= d.MISSED_HEARTBEAT_LIMIT:
            action = 'heartbeat_loss_teardown'
        else:
            action = 'heartbeat_timeout'
        if action.endswith('teardown'):
            _r2_host_teardown(state)
        # An event at an expired deadline cannot consume a late reply or send
        # more work in the same step; a later explicit event is required.
        return state, {'accepted': False, 'action': action,
                       'expired': [p['type_name'] for p in expired]}
    kind = event['kind']
    if kind == 'tick':
        return state, {'accepted': False, 'action': action, 'expired': []}
    if kind == 'transport_quiescent':
        if state['phase'] != 'RECOVERING':
            raise ModelError('transport quiescence only belongs to recovery')
        if state['outbound_quiescent_ms'] is None:
            state['outbound_quiescent_ms'] = now
        return state, {'accepted': True, 'action': 'start_quiet_interval'}
    if kind == 'connect_attempt':
        if state['phase'] not in ('DISCONNECTED', 'RECOVERING'):
            return state, {'accepted': False, 'action': 'connection_already_active'}
        quiet = state['outbound_quiescent_ms']
        if state['phase'] == 'RECOVERING' and quiet is None:
            return state, {'accepted': False, 'action': 'blocked_transport_not_quiescent'}
        if quiet is not None and _r2_elapsed(now, quiet) < d.HOST_QUIET_INTERVAL_MS:
            return state, {'accepted': False, 'action': 'quiet_interval_not_elapsed'}
        sid, nonce = event['new_session_id'], event['new_host_nonce']
        if (type(sid) is not int or type(nonce) is not int or
                not 1 <= sid <= 0xFFFFFFFF or not 1 <= nonce <= 0xFFFFFFFF or
                sid == state['session_id'] or nonce == state['host_nonce']):
            raise ModelError('fresh connection needs explicit fresh session and nonce')
        state.update(phase='CONNECTING', session_id=sid, host_nonce=nonce,
                     boot_id=0, run_id=0, admit_seq=0, selftest_overall=None,
                     samples=[], missed_heartbeats=0, tx_seq=2, last_rx_seq=0,
                     outbound_quiescent_ms=None,
                     last_rx_logical_hex=None,
                     pending=[{'type': d.HELLO, 'type_name':'HELLO', 'seq':1,
                               'sent_ms':now, 'consumed':False}])
        return state, {'accepted': True, 'action': 'send_fresh_hello'}
    if kind in ('send_heartbeat', 'send_request'):
        mtype = d.HEARTBEAT if kind == 'send_heartbeat' else event['type']
        legal = {d.HEARTBEAT: {'SESSION','READY','RUN_PENDING','RUNNING','SELFTEST_PENDING'},
                 d.SELFTEST_REQ: {'SESSION','READY'}, d.RUN_START: {'READY','TERMINATED'},
                 d.ABORT: {'SELFTEST_PENDING','RUNNING'}, d.STATS_REQ: {'SESSION','READY'}}
        if mtype not in legal or state['phase'] not in legal[mtype]:
            return state, {'accepted':False, 'action':'request_illegal'}
        if (state['tx_seq'] > 65535 or len(state['pending']) >= 6 or
                any(p['type'] == mtype for p in state['pending'])):
            bump(state['counters'], 'rejected_TE_RESOURCE')
            if state['tx_seq'] > 65535:
                _r2_host_teardown(state)
            return state, {'accepted':False,'action':'request_capacity_exhausted'}
        seq = state['tx_seq']
        if 'seq' in event and event['seq'] != seq:
            raise ModelError('outbound sequence is not the next TX sequence')
        req = {'type':mtype,'type_name':d.TYPE_NAME[mtype],'seq':seq,
               'sent_ms':now,'consumed':False}
        if mtype == d.ABORT:
            req.update(target_run_id=state['run_id'], reason_code=event['reason_code'])
        elif mtype == d.RUN_START:
            if state['selftest_overall'] != d.ST_PASS or event.get('record_committed') is not True:
                return state, {'accepted':False,'action':'run_precondition_missing'}
            if not state['run_id'] < event['run_id'] <= 0xFFFFFFFF:
                raise ModelError('run identity must increase without wrap')
            recipe = event['recipe_sha256']
            if len(recipe) != 64 or len(bytes.fromhex(recipe)) != 32:
                raise ModelError('full recipe hash required')
            req.update(recipe_sha256=recipe, target_run_id=event['run_id'])
            state.update(run_id=event['run_id'], run_outcome=None, samples=[],
                         admit_seq=0, phase='RUN_PENDING')
        elif mtype == d.SELFTEST_REQ:
            state.update(phase='SELFTEST_PENDING', selftest_overall=None, run_id=0)
        state['pending'].append(req)
        state['tx_seq'] += 1
        if seq == 65535:
            _r2_host_teardown(state)
            return state, {'accepted':True,'action':'last_sequence_sent_teardown'}
        return state, {'accepted':True,'action':'heartbeat_sent' if mtype == d.HEARTBEAT else 'send_request'}
    if kind != 'rx_frame':
        raise ModelError(f'unknown host event {kind}')
    frame = dict(event['decoded'])
    frame['payload'] = bytes.fromhex(frame['payload_hex'])
    logical = bytes.fromhex(event['logical_hex'])
    if d.decode_fields(logical) != event['decoded']:
        raise ModelError('typed frame disagrees with logical bytes')
    # Pure legacy validation still supplies independently tested payload checks;
    # R2 adds persistent phase/correlation and completion semantics.
    observed = host_rx(state, frame, logical)
    attributable = (state['phase'] not in ('DISCONNECTED','RECOVERING') and
                    frame['type'] in d.DEVICE_TO_HOST and
                    frame['session_id'] == state['session_id'] and
                    ((frame['type'] == d.HELLO_ACK and state['boot_id'] == 0 and frame['boot_id'] != 0)
                     or frame['boot_id'] == state['boot_id']) and
                    1 <= frame['seq'] <= 65535 and frame['seq'] > state['last_rx_seq'])
    if attributable:
        state['last_rx_seq'] = frame['seq']; state['last_rx_logical_hex'] = logical.hex()
    def reject(klass: str, name: str) -> tuple[dict, dict]:
        # Replace a legacy acceptance with the R2 stricter rejection; retain
        # sequence-gap counters but never the acceptance count.
        for key, amount in observed.get('counters', {}).items():
            if key != 'accepted': bump(state['counters'], key, amount)
        bump(state['counters'], 'rejected_' + klass)
        return state, {'accepted':False, 'action':name}
    if observed.get('accepted'):
        mtype = frame['type']
        phases = {d.HELLO_ACK:{'CONNECTING'}, d.SELFTEST_RESULT:{'SELFTEST_PENDING'},
                  d.RUN_ACCEPTED:{'RUN_PENDING'}, d.SAMPLE:{'RUNNING'},
                  d.RUN_COMPLETE:{'RUNNING'}, d.ABORTED:{'RUNNING','SELFTEST_PENDING'}}
        if mtype in phases and state['phase'] not in phases[mtype]:
            return reject('TE_STATE','reply_phase_rejected')
        req = next((p for p in state['pending'] if p['seq'] == frame['reply_to_seq']), None)
        if mtype in DIRECT_REPLY:
            expected_run = (req['target_run_id'] if mtype == d.ABORTED else
                            state['run_id'] if mtype in (d.RUN_ACCEPTED,d.HEARTBEAT_ACK) else 0)
            if frame['run_id'] != expected_run:
                return reject('TE_IDENTITY','run_identity_rejected')
        if mtype == d.ABORTED and frame['payload'][0] != req['reason_code']:
            return reject('TE_PAYLOAD','abort_reason_rejected')
        if mtype == d.SELFTEST_RESULT:
            pl = frame['payload']
            attempted, passed = int.from_bytes(pl[1:3],'big'), int.from_bytes(pl[3:5],'big')
            if pl[0] == d.ST_PASS and (attempted == 0 or passed != attempted):
                return reject('TE_PAYLOAD','selftest_counts_rejected')
        if req is not None and mtype in (*DIRECT_REPLY, d.ERROR):
            state['pending'].remove(req)
        if (mtype == d.ABORTED and state['phase'] == 'SELFTEST_PENDING'
                and observed['session_action'] == 'selftest_cancelled'):
            # Batch23/R2 (section 10.4): only after every response, identity,
            # correlation, reason, phase and expiry check above has accepted the
            # selftest ABORTED does the confirmation retire the cancelled
            # SELFTEST_REQ, so a fresh selftest may own a new request.  Other
            # pending requests (heartbeat) keep their own ownership and deadlines.
            state['pending'] = [p for p in state['pending']
                                if p['type'] != d.SELFTEST_REQ]
        state['phase'] = observed['next_phase']
        state['run_outcome'] = observed['run_outcome']
        if mtype == d.HELLO_ACK: state['boot_id'] = frame['boot_id']
        elif mtype == d.SELFTEST_RESULT: state['selftest_overall'] = frame['payload'][0]
        elif mtype == d.RUN_ACCEPTED: state['admit_seq'] = frame['reply_to_seq']
        elif mtype == d.SAMPLE:
            pl = frame['payload']
            state['samples'].append({'channel_index':pl[0], 'sample_index':pl[1], 'payload_hex':pl.hex()})
        elif mtype == d.HEARTBEAT_ACK: state['missed_heartbeats'] = 0
        if state['phase'] == 'TERMINATED': state['pending'] = []
    elif observed['next_phase'] == 'RECOVERING' and state['phase'] != 'RECOVERING':
        state['run_outcome'] = observed['run_outcome']; _r2_host_teardown(state)
    else:
        state['run_outcome'] = observed['run_outcome']
    for key, amount in observed.get('counters', {}).items(): bump(state['counters'], key, amount)
    action = observed.get('session_action', 'none')
    action = {'bind_boot_epoch':'bind_fresh_session'}.get(action, action)
    if not observed.get('accepted') and observed.get('local_detail') == 'CORRELATION_MISMATCH':
        action = 'correlation_rejected'
    return state, {'accepted':observed.get('accepted',False), 'action':action}
