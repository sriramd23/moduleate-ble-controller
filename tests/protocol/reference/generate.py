#!/usr/bin/env python3
"""Re-derive tests/protocol/vectors-v1.json from the field tables in
docs/protocol-v1.md (contract revision 2).

Reproducibility tooling for T03A-R, not production code and not a parser.
Run:  python tests/protocol/reference/generate.py [--out PATH] [--stdout]

Nothing here is a measurement.  Every identity, timestamp and raw code is
invented test data.  The generator writes bytes; tests/protocol/verify_vectors.py
independently re-derives and checks them with different constructions, and
tests/protocol/reference/evaluate_state.py executes the semantic expectations
that live in tests/protocol/state-vectors-v1.json.
"""

from __future__ import annotations

import argparse
import json
import pathlib
import sys

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))
import derive as d  # noqa: E402

VECTORS: list[dict] = []

# Ordered local diagnostics for every vector that deliberately discards a
# block. These are derived from the constructed stream and pin the detail as
# well as the class; accepted blocks in mixed streams are intentionally not
# repeated here.
EXPECTED_DISCARD_EVENTS = {
    "reject/reserved_flag_bit": [("TE_RESERVED_BITS", "HEADER_FLAGS")],
    "reject/unknown_version": [("TE_VERSION", "UNKNOWN_VERSION")],
    "reject/unknown_type": [("TE_UNKNOWN_TYPE", "UNASSIGNED_TYPE")],
    "reject/length_above_maximum": [("TE_FRAMING", "LEN_ABOVE_MAX")],
    "reject/length_mismatch_too_long": [("TE_FRAMING", "LEN_MISMATCH")],
    "reject/length_mismatch_too_short": [("TE_FRAMING", "LEN_MISMATCH")],
    "reject/corrupted_payload_byte": [("TE_INTEGRITY", "CRC_MISMATCH")],
    "reject/corrupted_crc": [("TE_INTEGRITY", "CRC_MISMATCH")],
    "reject/corrupted_session_byte": [("TE_INTEGRITY", "CRC_MISMATCH")],
    "reject/frame_shorter_than_minimum": [("TE_FRAMING", "SHORT_FRAME")],
    "framing/truncated_with_delimiter": [("TE_FRAMING", "COBS_STRUCTURE")],
    "framing/cobs_group_overrun": [("TE_FRAMING", "COBS_STRUCTURE")],
    "framing/zero_inside_block": [
        ("TE_FRAMING", "COBS_STRUCTURE"),
        ("TE_FRAMING", "SHORT_FRAME"),
    ],
    "framing/oversize_no_delimiter": [("TE_FRAMING", "BLOCK_OVERSIZE")],
    "framing/oversize_then_delimiter_then_good": [
        ("TE_FRAMING", "BLOCK_OVERSIZE")
    ],
    "framing/bad_crc_then_two_good": [("TE_INTEGRITY", "CRC_MISMATCH")],
    "framing/bad_cobs_then_two_good": [("TE_FRAMING", "COBS_STRUCTURE")],
    "framing/noise_then_valid": [("TE_FRAMING", "COBS_STRUCTURE")],
    "framing/valid_noise_valid": [("TE_FRAMING", "COBS_STRUCTURE")],
    "framing/inserted_delimiter": [
        ("TE_FRAMING", "COBS_STRUCTURE"),
        ("TE_FRAMING", "SHORT_FRAME"),
    ],
    "framing/deleted_delimiter": [("TE_INTEGRITY", "CRC_MISMATCH")],
    "framing/endless_noise_bounded_sample": [("TE_FRAMING", "BLOCK_OVERSIZE")],
}


def add(vid: str, group: str, description: str, stream: bytes,
        expected_syntax: str, *, logical: bytes | None = None,
        semantic_scenario: str | None = None, notes: str = "",
        extra: dict | None = None) -> dict:
    vec = {
        "id": vid,
        "group": group,
        "description": description,
        "wire_hex": stream.hex(),
        "wire_len": len(stream),
        "expected_syntax": expected_syntax,
        "origin": "synthetic",
    }
    if logical is not None:
        vec["decoded"] = d.decode_fields(logical)
    if semantic_scenario:
        vec["semantic_scenario"] = semantic_scenario
    if extra:
        vec.update(extra)
    if vid in EXPECTED_DISCARD_EVENTS:
        vec["expected_discard_events"] = [
            {"kind": "rejected", "class": klass, "detail": detail}
            for klass, detail in EXPECTED_DISCARD_EVENTS[vid]
        ]
        # Oversize is detected before a delimiter closes the dropped run.
        for event in vec["expected_discard_events"]:
            if event["detail"] == "BLOCK_OVERSIZE":
                event["kind"] = "dropped"
    if notes:
        vec["notes"] = notes
    VECTORS.append(vec)
    return vec


def simple(mtype: int, payload: bytes, **kw) -> tuple[bytes, bytes]:
    """Return (logical, wire) for a conforming frame."""
    logical = d.logical_frame(mtype, payload, **kw)
    return logical, d.wire(logical)


# ----------------------------------------------------------------------
# Canonical field values reused across the corpus
# ----------------------------------------------------------------------
S, B, R = d.SESSION_A, d.BOOT_A, d.RUN_A
HELLO_SEQ = 1
RUN_START_SEQ = 4
CAPS_MANUAL_BENCH = d.CAP_SINGLE_SHOT          # no power, no fixture selftest

HELLO_ACK_PL = d.pl_hello_ack(
    proto_selected=1, host_nonce=d.NONCE_A, device_label=d.LABEL_A,
    capability_flags=CAPS_MANUAL_BENCH, firmware_build_id=d.FW_BUILD_A,
    driver_source_id=d.DRV_SRC_A, fixture_revision=0x0000, hw_uid_kind=0,
    hw_uid=b"\x00" * 8, max_payload=d.MAX_PAYLOAD, max_channels=4)


def sample_payload(channel: int, raw: int, t0: int, t1: int, t2: int) -> bytes:
    return d.pl_sample(channel, 0, raw, d.profile1_config_readback(channel),
                       t0, t1, t2)


# ----------------------------------------------------------------------
# 1. Message catalogue: one conforming frame per defined type
# ----------------------------------------------------------------------
def build_catalogue() -> None:
    note = ("One conforming frame per defined type. Every field value is "
            "chosen test data, never measured device output.")

    lg, w = simple(d.HELLO, d.pl_hello(1, 1, d.NONCE_A),
                   session_id=S, boot_id=0, run_id=0, seq=HELLO_SEQ)
    add("catalogue/hello", "message_catalogue",
        "host opens a session; boot_id is 0 because it is not yet known, and "
        "reply_to_seq is 0 because a host request answers nothing",
        w, "accept", logical=lg, notes=note)

    lg, w = simple(d.HELLO_ACK, HELLO_ACK_PL, session_id=S, boot_id=B,
                   run_id=0, seq=1, reply_to_seq=HELLO_SEQ)
    add("catalogue/hello_ack", "message_catalogue",
        "device answers with identity and capabilities, correlated to the HELLO",
        w, "accept", logical=lg, notes=note)

    lg, w = simple(d.SELFTEST_REQ, b"", session_id=S, boot_id=B, run_id=0, seq=2)
    add("catalogue/selftest_req", "message_catalogue",
        "host requests the fixture selftest", w, "accept", logical=lg, notes=note)

    lg, w = simple(d.SELFTEST_RESULT,
                   d.pl_selftest_result(d.ST_NOT_SUPPORTED, 0, 0, 0),
                   session_id=S, boot_id=B, run_id=0, seq=2, reply_to_seq=2)
    add("catalogue/selftest_result_not_supported", "message_catalogue",
        "the only honest selftest answer until T07 exists: NOT_SUPPORTED",
        w, "accept", logical=lg,
        notes=note + " NOT_SUPPORTED blocks every normal RUN_START (D27).")

    lg, w = simple(d.RUN_START, d.pl_run_start(d.RECIPE_A),
                   session_id=S, boot_id=B, run_id=R, seq=RUN_START_SEQ)
    add("catalogue/run_start", "message_catalogue",
        "host requests one profile-1 run", w, "accept", logical=lg, notes=note)

    lg, w = simple(d.RUN_ACCEPTED, d.pl_run_accepted(d.RECIPE_A[:8], 4),
                   session_id=S, boot_id=B, run_id=R, seq=3,
                   reply_to_seq=RUN_START_SEQ)
    add("catalogue/run_accepted", "message_catalogue",
        "device admits the run and echoes the recipe prefix", w, "accept",
        logical=lg, notes=note)

    lg, w = simple(d.SAMPLE, sample_payload(0, 4660, 1000, 17000, 18500),
                   session_id=S, boot_id=B, run_id=R, seq=4,
                   reply_to_seq=RUN_START_SEQ)
    add("catalogue/sample", "message_catalogue",
        "one channel result; correlation names the admitting RUN_START",
        w, "accept", logical=lg,
        extra={"decoded_raw_code_signed": 4660,
               "decoded_t_result_us": 18500},
        notes=note + " raw_code is invented, not an ADC reading.")

    lg, w = simple(d.RUN_COMPLETE,
                   d.pl_run_complete(d.TO_COMPLETED, 4, 4, d.DS_OK, 74000, 0),
                   session_id=S, boot_id=B, run_id=R, seq=8,
                   reply_to_seq=RUN_START_SEQ)
    add("catalogue/run_complete", "message_catalogue",
        "terminal run report; receiving it is not a successful run",
        w, "accept", logical=lg, notes=note)

    lg, w = simple(d.HEARTBEAT, b"", session_id=S, boot_id=B, run_id=R, seq=5)
    add("catalogue/heartbeat", "message_catalogue",
        "liveness probe; hand-traced byte by byte in protocol-v1.md section 15",
        w, "accept", logical=lg, notes=note)

    lg, w = simple(d.HEARTBEAT_ACK, d.pl_heartbeat_ack(d.RS_RUNNING, 123456),
                   session_id=S, boot_id=B, run_id=R, seq=6, reply_to_seq=5)
    add("catalogue/heartbeat_ack", "message_catalogue",
        "liveness answer correlated to heartbeat seq 5", w, "accept",
        logical=lg, notes=note)

    lg, w = simple(d.ABORT, d.pl_abort(1), session_id=S, boot_id=B, run_id=R,
                   seq=7)
    add("catalogue/abort", "message_catalogue",
        "host requests an orderly stop; not a fault, power or reset command",
        w, "accept", logical=lg, notes=note)

    lg, w = simple(d.ABORTED, d.pl_aborted(1, d.TO_ABORTED, d.DS_OK),
                   session_id=S, boot_id=B, run_id=R, seq=9, reply_to_seq=7)
    add("catalogue/aborted", "message_catalogue",
        "termination confirmed, correlated to the ABORT request", w, "accept",
        logical=lg, notes=note)

    lg, w = simple(d.ERROR,
                   d.pl_error(d.TE_PAYLOAD, d.DETAIL[d.TE_PAYLOAD]["PROFILE_UNSUPPORTED"],
                              d.RUN_START, RUN_START_SEQ),
                   session_id=S, boot_id=B, run_id=0, seq=3,
                   reply_to_seq=RUN_START_SEQ)
    add("catalogue/error", "message_catalogue",
        "rejection report for a trusted owner request that named profile 2",
        w, "accept", logical=lg,
        notes=note + " ERROR is only ever sent for a response-eligible frame "
                     "(section 9.5).")

    lg, w = simple(d.STATS_REQ, b"", session_id=S, boot_id=B, run_id=0, seq=10)
    add("catalogue/stats_req", "message_catalogue",
        "diagnostic snapshot request; legal only in a bound quiescent state",
        w, "accept", logical=lg, notes=note)

    counters = {"accepted": 41, "rejected_TE_FRAMING": 3,
                "rejected_TE_INTEGRITY": 2, "rejected_TE_IDENTITY": 1,
                "duplicate": 2, "replay": 1, "oversize": 1,
                "partial_expiry": 1, "missed_heartbeat": 0,
                "sequence_gaps": 4}
    lg, w = simple(d.STATS_RESULT, d.pl_stats_result(counters),
                   session_id=S, boot_id=B, run_id=0, seq=11, reply_to_seq=10)
    add("catalogue/stats_result", "message_catalogue",
        "18 boot-local u32 counters in the frozen order", w, "accept",
        logical=lg, extra={"decoded_counters": counters},
        notes=note + " Counter values are invented; a zero here is a known "
                     "zero only because this synthetic snapshot says so.")


# ----------------------------------------------------------------------
# 2. Sizes: the COBS bound at both extremes, and the minimum frame
# ----------------------------------------------------------------------
def build_sizes() -> None:
    lg, w = simple(d.HEARTBEAT, b"", session_id=S, boot_id=B, run_id=R, seq=5)
    add("sizes/minimum_frame_zero_payload", "sizes",
        "shortest legal frame: 20-byte header, no payload, CRC", w, "accept",
        logical=lg,
        notes=f"logical {d.MIN_LOGICAL}, encoded {len(w) - 1}, wire {len(w)}.")

    pattern = bytes((i * 7 + 3) & 0xFF or 0x5A for i in range(d.MAX_PAYLOAD))
    lg, w = simple(d.HEARTBEAT, pattern, session_id=S, boot_id=B, run_id=R,
                   seq=6)
    add("sizes/max_payload_nonzero_pattern", "sizes",
        "192-byte payload with no zero bytes: worst case for the encoder's "
        "group length", w, "accept", logical=lg,
        semantic_scenario="payload/heartbeat_wrong_length",
        extra={"payload_length_intentionally_invalid": True},
        notes="Framing-layer size demonstration. HEARTBEAT's exact payload "
              "length is 0, so the semantic layer rejects this with "
              "TE_PAYLOAD; that rejection is executed as a state scenario.")

    lg, w = simple(d.HEARTBEAT, b"\x00" * d.MAX_PAYLOAD, session_id=S,
                   boot_id=B, run_id=R, seq=7)
    add("sizes/max_payload_all_zero", "sizes",
        "192 zero bytes: worst case for COBS group splitting", w, "accept",
        logical=lg,
        semantic_scenario="payload/heartbeat_wrong_length",
        extra={"payload_length_intentionally_invalid": True},
        notes="Both maximum-payload vectors are exactly 216 wire bytes, which "
              "is the +1 COBS bound holding at both extremes.")

    lg, w = simple(d.STATS_RESULT, d.pl_stats_result({"accepted": 1}),
                   session_id=S, boot_id=B, run_id=0, seq=12, reply_to_seq=10)
    add("sizes/largest_defined_payload", "sizes",
        "STATS_RESULT is the largest defined payload at 72 bytes", w, "accept",
        logical=lg,
        notes="192 leaves more than 2.6x headroom over the largest defined "
              "payload without a second buffer size to justify.")


# ----------------------------------------------------------------------
# 3. Byte order and field placement
# ----------------------------------------------------------------------
def build_byte_order() -> None:
    note = ("Byte-order discriminators: each value differs from its own "
            "byte-swap, so a wrong-endian implementation cannot pass.")

    for name, raw in (("positive_full_scale", 0x7FFF),
                      ("negative_full_scale", -0x8000),
                      ("minus_one", -1),
                      ("plus_one", 1),
                      ("zero", 0),
                      ("swap_discriminator", 0x1234)):
        lg, w = simple(d.SAMPLE, sample_payload(1, raw, 0, 15625, 16000),
                       session_id=S, boot_id=B, run_id=R, seq=20,
                       reply_to_seq=RUN_START_SEQ)
        add(f"byte_order/raw_code_{name}", "byte_order",
            f"signed two's-complement raw_code {raw}", w, "accept", logical=lg,
            extra={"decoded_raw_code_signed": raw},
            notes=note + " SBAS444E section 8.3.3 makes slightly negative "
                         "single-ended codes legitimate, so a negative code "
                         "is not an error.")

    lg, w = simple(d.SAMPLE, sample_payload(2, 100, 0, 1, 0xFFFFFFFF),
                   session_id=S, boot_id=B, run_id=R, seq=21,
                   reply_to_seq=RUN_START_SEQ)
    add("byte_order/timestamp_zero_and_max", "byte_order",
        "t_start_us = 0 is a valid free-running counter value, not 'unknown'; "
        "t_result_us at the u32 maximum", w, "accept", logical=lg,
        notes="No timestamp field has a reserved sentinel. Only differences "
              "are meaningful, and never across host and device clocks.")

    lg, w = simple(d.HEARTBEAT_ACK, d.pl_heartbeat_ack(d.RS_SELFTEST, 0x01020304),
                   session_id=0x01020304, boot_id=0x05060708, run_id=0x090A0B0C,
                   seq=0x0D0E, reply_to_seq=0x0F10)
    add("byte_order/asymmetric_identities", "byte_order",
        "every identity field holds a distinct ascending pattern, pinning the "
        "offsets of session, boot, run, seq and reply_to_seq", w, "accept",
        logical=lg,
        notes=note + " seq 0x0D0E and reply_to_seq 0x0F10 differ, so header "
                     "offsets 16..17 and 18..19 cannot be confused.")


# ----------------------------------------------------------------------
# 4. Correlation (review finding A3)
# ----------------------------------------------------------------------
def build_correlation() -> None:
    lg, w = simple(d.HEARTBEAT_ACK, d.pl_heartbeat_ack(d.RS_RUNNING, 900000),
                   session_id=S, boot_id=B, run_id=R, seq=30, reply_to_seq=12)
    add("correlation/heartbeat_ack_for_seq_12", "correlation",
        "device ACK correlated to heartbeat 12; it cannot satisfy heartbeat 13",
        w, "accept", logical=lg,
        semantic_scenario="correlation/delayed_ack_cannot_satisfy_next",
        notes="Independent per-direction counters alone cannot say which "
              "request a reply answers; reply_to_seq does.")

    lg, w = simple(d.HEARTBEAT, b"", session_id=S, boot_id=B, run_id=R, seq=13,
                   reply_to_seq=7)
    add("correlation/host_request_with_nonzero_reply_to_seq", "correlation",
        "host request illegally correlating to something", w, "accept",
        logical=lg,
        semantic_scenario="payload/host_request_correlation_field_illegal",
        notes="Host requests must carry reply_to_seq = 0. This is a header "
              "field fault the semantic layer reports as TE_PAYLOAD.")

    lg, w = simple(d.RUN_ACCEPTED, d.pl_run_accepted(d.RECIPE_A[:8], 4),
                   session_id=S, boot_id=B, run_id=R, seq=31, reply_to_seq=0)
    add("correlation/device_reply_without_correlation", "correlation",
        "unsolicited device response carrying reply_to_seq = 0", w, "accept",
        logical=lg,
        semantic_scenario="correlation/unsolicited_reply_ignored",
        notes="Every device response must correlate. The host ignores and "
              "counts this rather than treating it as an admission.")

    lg, w = simple(d.SAMPLE, sample_payload(3, -7, 40000, 56000, 57200),
                   session_id=S, boot_id=B, run_id=R, seq=32,
                   reply_to_seq=RUN_START_SEQ)
    add("correlation/sample_names_admitting_run_start", "correlation",
        "SAMPLE correlates to the admitting RUN_START sequence, not to a "
        "request of its own", w, "accept", logical=lg,
        notes="RUN_COMPLETE uses the same rule, so a run's whole output is "
              "attributable to one admission.")

    lg, w = simple(d.ERROR,
                   d.pl_error(d.TE_STATE, d.DETAIL[d.TE_STATE]["SELFTEST_NOT_PASSED"],
                              d.RUN_START, 44),
                   session_id=S, boot_id=B, run_id=0, seq=33, reply_to_seq=44)
    add("correlation/error_echoes_offending_request", "correlation",
        "ERROR names the offending request in both the header correlation and "
        "the payload", w, "accept", logical=lg,
        notes="offending_seq and reply_to_seq agree by construction; an ERROR "
              "is only emitted for a trusted, response-eligible request.")


# ----------------------------------------------------------------------
# 5. Duplicates and replay (review finding A1)
# ----------------------------------------------------------------------
def sample_collision() -> tuple[bytes, bytes, int]:
    """Two SAMPLE payloads sharing sequence 40 and one CRC (device to host)."""
    return d.search_crc_collision(
        d.SAMPLE, lambda i: sample_payload(0, 4660, 1000 + i, 17000, 18500),
        session_id=S, boot_id=B, run_id=R, seq=40, reply_to_seq=RUN_START_SEQ)


def run_start_collision() -> tuple[bytes, bytes, int]:
    """Two RUN_START payloads naming DIFFERENT recipes, sharing sequence 4 and
    one CRC (host to device).  This is the sharper case: treating the second as
    a retransmission would answer a cached RUN_ACCEPTED echoing the first
    recipe while the host believes the second was admitted."""
    return d.search_crc_collision(
        d.RUN_START,
        lambda i: d.pl_run_start(d.RECIPE_A[:28] + i.to_bytes(4, "big")),
        session_id=S, boot_id=B, run_id=R, seq=4)


def build_duplicates() -> None:
    base_payload = d.pl_abort(1)
    lg, w = simple(d.ABORT, base_payload, session_id=S, boot_id=B, run_id=R,
                   seq=50)
    add("duplicate/exact_retransmission", "duplicates",
        "byte-identical retransmission of the last accepted command", w,
        "accept", logical=lg,
        semantic_scenario="duplicate/exact_retransmission_serves_cache",
        notes="The receiver compares the complete validated logical bytes, "
              "re-sends the cached response and starts nothing new.")

    first, second, crc = sample_collision()
    lg1 = d.logical_frame(d.SAMPLE, first, session_id=S, boot_id=B, run_id=R,
                          seq=40, reply_to_seq=RUN_START_SEQ)
    lg2 = d.logical_frame(d.SAMPLE, second, session_id=S, boot_id=B, run_id=R,
                          seq=40, reply_to_seq=RUN_START_SEQ)
    assert lg1 != lg2 and lg1[-2:] == lg2[-2:]
    add("duplicate/sample_crc_collision_a", "duplicates",
        f"first of two different SAMPLE frames sharing seq 40 and CRC 0x{crc:04X}",
        d.wire(lg1), "accept", logical=lg1,
        extra={"collision_partner": "duplicate/sample_crc_collision_b",
               "shared_crc16": crc},
        notes="Searched, not assumed. CRC equality is a transport integrity "
              "check, never content identity.")
    add("duplicate/sample_crc_collision_b", "duplicates",
        f"second frame with the same seq and the same CRC 0x{crc:04X} but "
        "different timestamp bytes",
        d.wire(lg2), "accept", logical=lg2,
        semantic_scenario="duplicate/host_same_crc_different_bytes_rejected",
        extra={"collision_partner": "duplicate/sample_crc_collision_a",
               "shared_crc16": crc},
        notes="Accepting this as a retransmission of the first would let a "
              "stale or forged frame pass as identical content. Rejected by "
              "the host, which compares complete logical bytes.")

    first, second, crc = run_start_collision()
    lg1 = d.logical_frame(d.RUN_START, first, session_id=S, boot_id=B,
                          run_id=R, seq=4)
    lg2 = d.logical_frame(d.RUN_START, second, session_id=S, boot_id=B,
                          run_id=R, seq=4)
    assert lg1 != lg2 and lg1[-2:] == lg2[-2:]
    assert first[:32] != second[:32]
    add("duplicate/run_start_crc_collision_a", "duplicates",
        f"first of two RUN_START frames naming different recipes but sharing "
        f"seq 4 and CRC 0x{crc:04X}",
        d.wire(lg1), "accept", logical=lg1,
        extra={"collision_partner": "duplicate/run_start_crc_collision_b",
               "shared_crc16": crc},
        notes="The sharpest form of the A1 defect: the two frames differ in "
              "recipe_sha256, the field that decides what is measured.")
    add("duplicate/run_start_crc_collision_b", "duplicates",
        f"second RUN_START, different recipe, same seq and same CRC 0x{crc:04X}",
        d.wire(lg2), "accept", logical=lg2,
        semantic_scenario="duplicate/same_crc_different_recipe_rejected",
        extra={"collision_partner": "duplicate/run_start_crc_collision_a",
               "shared_crc16": crc},
        notes="Under CRC-equality caching the device would answer the stored "
              "RUN_ACCEPTED echoing the FIRST recipe while the host believed "
              "the second was admitted. Exact logical-byte comparison closes "
              "this.")

    lg, w = simple(d.ABORT, d.pl_abort(2), session_id=S, boot_id=B, run_id=R,
                   seq=50)
    add("duplicate/same_seq_different_bytes", "duplicates",
        "same sequence, different reason code and a different CRC", w,
        "accept", logical=lg,
        semantic_scenario="duplicate/same_seq_different_bytes_rejected",
        notes="A stale ABORT reusing a sequence must never be mistaken for a "
              "retransmission of a different command.")

    lg, w = simple(d.HEARTBEAT, b"", session_id=S, boot_id=B, run_id=R, seq=48)
    add("duplicate/stale_outside_cache", "duplicates",
        "a correctly formed earlier command arriving after newer traffic",
        w, "accept", logical=lg,
        semantic_scenario="duplicate/stale_outside_cache_rejected",
        notes="The cache holds only the last accepted command, so an older "
              "command is rejected rather than re-executed.")


# ----------------------------------------------------------------------
# 6. Header and syntax rejection
# ----------------------------------------------------------------------
def build_syntax_rejection() -> None:
    lg, w = simple(d.HEARTBEAT, b"", session_id=S, boot_id=B, run_id=R, seq=5,
                   flags=0x01)
    add("reject/reserved_flag_bit", "syntax_rejection",
        "reserved flags bit 0 set", w, "reject", logical=lg,
        extra={"expected_local_class": "TE_RESERVED_BITS"},
        notes="Strict rejection: a receiver that ignored an unknown modifier "
              "could store a misinterpreted result.")

    lg, w = simple(d.HEARTBEAT, b"", session_id=S, boot_id=B, run_id=R, seq=5,
                   ver=0x02)
    add("reject/unknown_version", "syntax_rejection", "ver = 2", w, "reject",
        logical=lg, extra={"expected_local_class": "TE_VERSION"},
        notes="A version-1 receiver refuses rather than partially "
              "interoperating.")

    lg, w = simple(0x40, b"\x00" * 4, session_id=S, boot_id=B, run_id=R, seq=5)
    add("reject/unknown_type", "syntax_rejection", "type 0x40 is unassigned",
        w, "reject", logical=lg,
        extra={"expected_local_class": "TE_UNKNOWN_TYPE"})

    lg, w = simple(d.HEARTBEAT, b"\x11" * 8, session_id=S, boot_id=B, run_id=R,
                   seq=5, declared_len=200)
    add("reject/length_above_maximum", "syntax_rejection",
        "declared len 200 exceeds the 192 ceiling and is rejected on the "
        "length field alone", w, "reject", logical=lg,
        extra={"expected_local_class": "TE_FRAMING"})

    lg, w = simple(d.HEARTBEAT, b"\x11" * 8, session_id=S, boot_id=B, run_id=R,
                   seq=5, declared_len=9)
    add("reject/length_mismatch_too_long", "syntax_rejection",
        "declared len 9 with 8 carried payload bytes", w, "reject", logical=lg,
        extra={"expected_local_class": "TE_FRAMING"},
        notes="COBS yields the exact decoded length, so len is checked "
              "structurally and never used to size a copy.")

    lg, w = simple(d.HEARTBEAT, b"\x11" * 8, session_id=S, boot_id=B, run_id=R,
                   seq=5, declared_len=7)
    add("reject/length_mismatch_too_short", "syntax_rejection",
        "declared len 7 with 8 carried payload bytes", w, "reject", logical=lg,
        extra={"expected_local_class": "TE_FRAMING"})

    lg = d.logical_frame(d.SAMPLE, sample_payload(0, 4660, 1000, 17000, 18500),
                         session_id=S, boot_id=B, run_id=R, seq=5,
                         reply_to_seq=RUN_START_SEQ)
    corrupted = bytearray(lg)
    corrupted[d.HEADER_BYTES + 2] ^= 0x01        # a raw_code byte in transit
    add("reject/corrupted_payload_byte", "syntax_rejection",
        "one payload byte flipped in transit", d.wire(bytes(corrupted)),
        "reject", extra={"expected_local_class": "TE_INTEGRITY"})

    corrupted = bytearray(lg)
    corrupted[-1] ^= 0xFF
    add("reject/corrupted_crc", "syntax_rejection",
        "the CRC field itself corrupted", d.wire(bytes(corrupted)), "reject",
        extra={"expected_local_class": "TE_INTEGRITY"})

    corrupted = bytearray(lg)
    corrupted[4] ^= 0x40                          # a session_id byte
    add("reject/corrupted_session_byte", "syntax_rejection",
        "session_id corrupted in transit", d.wire(bytes(corrupted)), "reject",
        extra={"expected_local_class": "TE_INTEGRITY"},
        semantic_scenario="response/corrupt_identity_is_silent",
        notes="Reported as TE_INTEGRITY, never TE_IDENTITY: the CRC fails "
              "first and the corrupted identity is never trusted enough to "
              "compare. Contract revision 2 also sends no ERROR for it, "
              "because its type and sequence cannot be trusted either.")

    short = d.header(d.HEARTBEAT, S, B, R, 5, 0, 0)[:16] + d.u16(0x1234)
    add("reject/frame_shorter_than_minimum", "syntax_rejection",
        f"an 18-byte block cannot hold a {d.MIN_LOGICAL}-byte minimum frame",
        d.wire(short), "reject",
        extra={"expected_local_class": "TE_FRAMING"})


# ----------------------------------------------------------------------
# 7. Framing, recovery and hostile streams (review finding A2)
# ----------------------------------------------------------------------
def build_framing() -> None:
    good_a = d.frame(d.HEARTBEAT, b"", session_id=S, boot_id=B, run_id=R, seq=60)
    good_b = d.frame(d.HEARTBEAT, b"", session_id=S, boot_id=B, run_id=R, seq=61)
    good_c = d.frame(d.HEARTBEAT, b"", session_id=S, boot_id=B, run_id=R, seq=62)

    add("framing/truncated_no_delimiter", "framing",
        "a frame cut short with no delimiter: not a whole frame yet",
        good_a[:10], "incomplete",
        notes="The parser must not act on it. Its age starts at the first "
              "non-zero byte and expires after 2000 ms even if no further "
              "byte ever arrives.")

    add("framing/truncated_with_delimiter", "framing",
        "a frame cut short and then delimited", good_a[:10] + b"\x00",
        "reject", extra={"expected_local_class": "TE_FRAMING"})

    add("framing/cobs_group_overrun", "framing",
        "a code byte claiming more bytes than the block holds",
        bytes([0x08, 0x01, 0x02, 0x00]), "reject",
        extra={"expected_local_class": "TE_FRAMING"})

    add("framing/zero_inside_block", "framing",
        "an encoded block cannot be produced containing an interior zero; "
        "this stream therefore splits into two short blocks",
        bytes([0x05, 0x01, 0x00, 0x02, 0x03, 0x00]), "reject",
        extra={"expected_local_class": "TE_FRAMING"})

    add("framing/empty_block_delimiter_only", "framing",
        "a lone delimiter on an idle or freshly opened line", b"\x00",
        "ignore",
        notes="Consumed silently. Answering every stray delimiter would "
              "create an error storm, and an idle line legitimately carries "
              "delimiters.")

    add("framing/delimiter_run_then_valid", "framing",
        "four idle delimiters followed by a good frame",
        b"\x00\x00\x00\x00" + good_a, "mixed",
        notes="Idle delimiters neither start a partial-frame timer nor "
              "produce errors.")

    oversize = bytes([0x41] * (d.MAX_ENCODED + 4))
    add("framing/oversize_no_delimiter", "framing",
        f"{len(oversize)} non-zero bytes with no delimiter: the collector "
        "stops buffering and drops to the next delimiter", oversize,
        "incomplete",
        extra={"expected_local_class": "TE_FRAMING",
               "expected_oversize_events": 1,
               "expected_parser_state_after": "DROP_UNTIL_DELIMITER"},
        notes="Storage stays bounded and an oversize event is counted. No "
              "finite recovery time is claimed for a stream that never "
              "contains another delimiter.")

    add("framing/oversize_then_delimiter_then_good", "framing",
        "oversize garbage, its delimiter, then a good frame that must be "
        "accepted", oversize + b"\x00" + good_b, "mixed",
        extra={"expected_oversize_events": 1, "expected_accepted_frames": 1},
        notes="The delimiter that ends the dropped run is consumed by the "
              "drop, so the following frame is not swallowed with it.")

    add("framing/bad_crc_then_two_good", "framing",
        "a CRC failure followed by two successive good frames",
        d.wire(bytearray(d.logical_frame(
            d.HEARTBEAT, b"", session_id=S, boot_id=B, run_id=R, seq=59,
            crc_override=0x0000))) + good_b + good_c, "mixed",
        notes="The bad frame's delimiter was already consumed when the CRC "
              "was checked, so the parser returns immediately to COLLECT "
              "instead of discarding the next good frame.")

    add("framing/bad_cobs_then_two_good", "framing",
        "a malformed encoded block followed by two good frames",
        bytes([0x09, 0x01, 0x02, 0x00]) + good_b + good_c, "mixed")

    add("framing/noise_then_valid", "framing",
        "random non-zero noise, a delimiter, then a valid frame",
        bytes([0x77, 0x88, 0x99, 0xAA, 0x00]) + good_a, "mixed")

    add("framing/valid_noise_valid", "framing",
        "good frame, noise, good frame", good_a + bytes([0xDE, 0xAD, 0x00])
        + good_b, "mixed")

    add("framing/two_frames_one_chunk", "framing",
        "two complete frames delivered in a single receive chunk",
        good_a + good_b, "accept",
        extra={"expected_accepted_frames": 2},
        notes="A parser step must yield at most one frame event at a time, so "
              "a large chunk cannot build an unbounded result list.")

    add("framing/inserted_delimiter", "framing",
        "corruption inserts a zero inside a frame, splitting it into two "
        "invalid blocks", good_a[:8] + b"\x00" + good_a[8:], "reject",
        extra={"expected_local_class": "TE_FRAMING"},
        notes="An inserted delimiter is a corruption, not a genuine boundary. "
              "A delimiter is a candidate boundary; nothing more.")

    add("framing/deleted_delimiter", "framing",
        "corruption removes the delimiter between two good frames, merging "
        "them into one oversize-but-decodable block",
        good_a[:-1] + good_b, "reject",
        extra={"expected_local_class": "TE_INTEGRITY"},
        notes="Both frames are lost. The merged block still decodes as COBS "
              "and its length lands inside 22..214, so the frozen check order "
              "reaches the CRC and reports TE_INTEGRITY rather than "
              "TE_FRAMING. Deleting a delimiter cannot be repaired by the "
              "receiver, only detected.")

    endless = bytes([(0x31 + (i % 7)) for i in range(700)])
    add("framing/endless_noise_bounded_sample", "framing",
        "700 non-zero bytes standing in for an endless stream with no "
        "delimiter", endless, "incomplete",
        extra={"expected_oversize_events": 1,
               "expected_parser_state_after": "DROP_UNTIL_DELIMITER"},
        notes="Exactly one oversize event: the counter records one overflow, "
              "not one per discarded byte, and the receiver stays in "
              "DROP_UNTIL_DELIMITER for every remaining byte. Guaranteed: "
              "bounded storage, bounded per-byte work and counted drops. NOT "
              "guaranteed: recovery within any finite time.")


# ----------------------------------------------------------------------
# 8. Payload and identity validation (review finding A8)
# ----------------------------------------------------------------------
def build_payload_validation() -> None:
    def run_start_variant(vid: str, description: str, scenario: str,
                          seq: int, notes: str = "", **override) -> None:
        lg, w = simple(d.RUN_START, d.pl_run_start(d.RECIPE_A, **override),
                       session_id=S, boot_id=B, run_id=R, seq=seq)
        add(vid, "payload_validation", description, w, "accept", logical=lg,
            semantic_scenario=scenario, notes=notes)

    run_start_variant("payload/profile_2_reserved",
                      "profile 2 is reserved and rejected, not approximated",
                      "payload/profile_2_rejected", 70,
                      profile_id=d.PROFILE_CONTROLLER_V1,
                      notes="Listing a profile ID does not define its payload, "
                            "schedule or timing contract.")
    run_start_variant("payload/profile_3_reserved",
                      "profile 3 is reserved; polling must not stand in for "
                      "ALERT/RDY qualification",
                      "payload/profile_3_rejected", 71,
                      profile_id=d.PROFILE_RATE_SWEEP_V1)
    run_start_variant("payload/profile_zero",
                      "profile 0 is not a profile", "payload/profile_0_rejected",
                      72, profile_id=0)
    run_start_variant("payload/profile_1_wrong_rate",
                      "profile 1 with rate_code 7 (860 SPS) instead of 4",
                      "payload/profile_field_mismatch_rate", 73, rate_code=7,
                      notes="Every profile-1 field is exact. A device must "
                            "never substitute a default for a mismatch.")
    run_start_variant("payload/profile_1_wrong_address",
                      "profile 1 with addr7 0x49 instead of the required 0x48",
                      "payload/profile_field_mismatch_address", 74, addr7=0x49,
                      notes="D13 lets the driver address 0x48..0x4B; profile 1 "
                            "is the narrower configuration and requires 0x48. "
                            "The actual strap is unknown until intake (Q02).")
    run_start_variant("payload/run_start_reserved_nonzero",
                      "RUN_START reserved tail is not zero",
                      "payload/reserved_nonzero_rejected", 75,
                      reserved=b"\x00\x01\x00")

    lg, w = simple(d.SAMPLE,
                   d.pl_sample(0, 0, 4660, d.profile1_config_readback(0),
                               1000, 17000, 18500,
                               driver_status_wire=d.DS_TIMEOUT),
                   session_id=S, boot_id=B, run_id=R, seq=76,
                   reply_to_seq=RUN_START_SEQ)
    add("payload/sample_non_ok_status", "payload_validation",
        "SAMPLE carrying a non-OK driver status", w, "accept", logical=lg,
        semantic_scenario="payload/sample_non_ok_status_rejected",
        notes="A SAMPLE is emitted only for a successful conversion, so the "
              "field can only ever be DS_OK. A non-OK value makes the sample "
              "invalid; it is never stored and never counts toward completion.")

    lg, w = simple(d.SAMPLE,
                   d.pl_sample(0, 0, 4660, d.profile1_config_readback(0),
                               1000, 17000, 18500, reserved=0x01),
                   session_id=S, boot_id=B, run_id=R, seq=77,
                   reply_to_seq=RUN_START_SEQ)
    add("payload/sample_reserved_nonzero", "payload_validation",
        "SAMPLE reserved byte at offset 15 is not zero", w, "accept",
        logical=lg, semantic_scenario="payload/reserved_nonzero_rejected")

    lg, w = simple(d.SELFTEST_RESULT, d.pl_selftest_result(9, 1, 1, 0),
                   session_id=S, boot_id=B, run_id=0, seq=78, reply_to_seq=2)
    add("payload/selftest_overall_out_of_range", "payload_validation",
        "selftest overall = 9 is outside the defined enumeration", w,
        "accept", logical=lg,
        semantic_scenario="payload/enum_out_of_range_rejected")

    bad_caps = d.pl_hello_ack(1, d.NONCE_A, d.LABEL_A, 1 << 5, d.FW_BUILD_A,
                              d.DRV_SRC_A, 0, 0, b"\x00" * 8, d.MAX_PAYLOAD, 4)
    lg, w = simple(d.HELLO_ACK, bad_caps, session_id=S, boot_id=B, run_id=0,
                   seq=79, reply_to_seq=HELLO_SEQ)
    add("payload/capability_reserved_bit", "payload_validation",
        "capability_flags bit 5 is reserved and must be zero", w, "accept",
        logical=lg, semantic_scenario="payload/capability_reserved_rejected")

    lg, w = simple(d.HEARTBEAT, b"", session_id=S, boot_id=B, run_id=0, seq=80)
    add("payload/run_id_zero_during_run", "payload_validation",
        "run-scoped traffic carrying run_id 0 while a run is active", w,
        "accept", logical=lg,
        semantic_scenario="identity/run_id_zero_during_run",
        notes="run_id 0 means 'no run' and is legal only outside RS_RUNNING.")

    lg, w = simple(d.ERROR, d.pl_error(d.TE_PAYLOAD, 0x7F, d.RUN_START, 73),
                   session_id=S, boot_id=B, run_id=0, seq=81, reply_to_seq=73)
    add("payload/error_detail_unknown", "payload_validation",
        "ERROR carrying a detail value outside the TE_PAYLOAD namespace", w,
        "accept", logical=lg,
        semantic_scenario="payload/error_detail_unknown_rejected",
        notes="error_detail is a class-local namespace; unknown values are "
              "rejected rather than logged as a recognised cause.")

    lg, w = simple(d.HELLO, d.pl_hello(1, 1, d.NONCE_A), session_id=S,
                   boot_id=B, run_id=0, seq=82)
    add("payload/hello_with_nonzero_boot", "payload_validation",
        "HELLO is the only frame permitted to carry boot_id 0, and it must",
        w, "accept", logical=lg,
        semantic_scenario="identity/hello_nonzero_boot_rejected")


# ----------------------------------------------------------------------
# 9. Diagnostics transport
# ----------------------------------------------------------------------
def build_stats() -> None:
    saturated = {name: 0xFFFFFFFF for name in
                 ("rejected_TE_FRAMING", "rejected_TE_INTEGRITY")}
    saturated.update({"accepted": 12345, "sequence_gaps": 7})
    lg, w = simple(d.STATS_RESULT, d.pl_stats_result(saturated), session_id=S,
                   boot_id=B, run_id=0, seq=90, reply_to_seq=89)
    add("stats/saturated_counters", "stats",
        "two counters at UINT32_MAX", w, "accept", logical=lg,
        extra={"decoded_counters": saturated},
        notes="Counters saturate rather than wrap. A saturated counter is an "
              "unknown-magnitude count, not a measured total, and it blocks "
              "any T10 claim that needs complete diagnostics.")

    lg, w = simple(d.STATS_RESULT, d.pl_stats_result({}), session_id=S,
                   boot_id=B, run_id=0, seq=91, reply_to_seq=89)
    add("stats/all_zero_snapshot", "stats",
        "an all-zero snapshot from a device that has only just booted", w,
        "accept", logical=lg,
        notes="Zero is a known zero only because a valid snapshot said so. A "
              "missing snapshot stays unknown and is never logged as zero.")

    lg, w = simple(d.STATS_REQ, b"", session_id=S, boot_id=B, run_id=R, seq=92)
    add("stats/request_during_run", "stats",
        "STATS_REQ carrying a non-zero run_id while a run is active", w,
        "accept", logical=lg,
        semantic_scenario="stats/refused_during_run",
        notes="STATS must not become a hidden run or selftest poll. Its "
              "header run_id is always 0 and it is legal only in a bound "
              "quiescent state.")

    lg, w = simple(d.STATS_REQ, b"", session_id=S, boot_id=B, run_id=0, seq=93)
    add("stats/request_during_selftest", "stats",
        "STATS_REQ while the device is running its selftest", w, "accept",
        logical=lg, semantic_scenario="stats/refused_during_selftest")


# ----------------------------------------------------------------------
def build() -> dict:
    build_catalogue()
    build_sizes()
    build_byte_order()
    build_correlation()
    build_duplicates()
    build_syntax_rejection()
    build_framing()
    build_payload_validation()
    build_stats()

    return {
        "schema_version": 2,
        "protocol_version": d.PROTOCOL_VERSION,
        "contract_revision": d.CONTRACT_REVISION,
        "generated_date": "2026-09-07",
        "task": "T03A-R",
        "purpose": ("Independent literal reference corpus for the ModuleATE "
                    "host/MCU wire protocol, contract revision 2. Proposed "
                    "contract: docs/protocol-v1.md. NOT ACCEPTED; T03A-R stops "
                    "at READY_FOR_REVIEW."),
        "supersedes": {
            "corpus": "58 vectors of contract revision 1, archived at "
                      "docs/archive/T03A-initial-2026-09-07/tests/protocol/"
                      "vectors-v1.json",
            "reason": "Header grew to 20 bytes with reply_to_seq at offset 18 "
                      "(review finding A3), so every CRC and every frame body "
                      "changed. The revision-1 frames are not current "
                      "conformance vectors.",
            "change_log": "docs/T03A-R-coverage.md section 4",
        },
        "evidence_origin": ("synthetic only. No frame here was produced by, or "
                            "received from, any physical device, serial port "
                            "or MCU. No production parser exists (T03B); "
                            "nothing here was derived from one."),
        "derivation": {
            "generator": "tests/protocol/reference/generate.py with "
                         "tests/protocol/reference/derive.py",
            "crc": "CRC-16/CCITT-FALSE (alias CRC-16/IBM-3740), bitwise "
                   "shift-register implementation written from the polynomial "
                   "definition. Catalogue check value over ASCII '123456789' "
                   "is 0x29B1 and is reproduced before any vector is built.",
            "cobs": "Cheshire and Baker, IEEE/ACM ToN 7(2), April 1999, "
                    "section III; checked against the paper's worked examples.",
            "cross_check": "tests/protocol/verify_vectors.py re-derives every "
                           "frame with a table-driven CRC and a byte-at-a-time "
                           "decoder. Both are written by one author from one "
                           "contract: this is cross-checking, not independent "
                           "implementation.",
            "semantic": "Expectations beyond framing live in "
                        "tests/protocol/state-vectors-v1.json and are executed "
                        "by tests/protocol/reference/evaluate_state.py.",
        },
        "constants": {
            "header_bytes": d.HEADER_BYTES,
            "crc_bytes": d.CRC_BYTES,
            "reply_to_seq_offset": 18,
            "payload_offset": d.HEADER_BYTES,
            "max_payload_bytes": d.MAX_PAYLOAD,
            "min_logical_frame_bytes": d.MIN_LOGICAL,
            "max_logical_frame_bytes": d.MAX_LOGICAL,
            "max_encoded_frame_bytes": d.MAX_ENCODED,
            "max_wire_bytes_including_delimiter": d.MAX_WIRE,
            "delimiter": "0x00",
        },
        "stats_counter_order": d.STATS_COUNTER_ORDER,
        "layering_note": (
            "expected_syntax is the FRAMING, INTEGRITY and HEADER verdict "
            "only: COBS structure, block size, length consistency, CRC, "
            "version, reserved bits and known type. Anything further -- "
            "identity, sequence, correlation, payload content, state and "
            "resources -- is a semantic expectation and lives in a named "
            "scenario in state-vectors-v1.json, so that it is executed rather "
            "than merely annotated."),
        "expected_syntax_values": {
            "accept": "the block is well formed and passes integrity and "
                      "header validation",
            "reject": "the block must be discarded; expected_local_class names "
                      "the receiver's local diagnostic class",
            "incomplete": "not a whole block yet; the parser must not act",
            "mixed": "the stream contains both accepted and discarded segments",
            "ignore": "an empty block, consumed with no frame and no error",
        },
        "vectors": VECTORS,
    }


def main(argv: list[str]) -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--out", default=str(
        pathlib.Path(__file__).resolve().parents[1] / "vectors-v1.json"))
    parser.add_argument("--stdout", action="store_true")
    args = parser.parse_args(argv[1:])

    if d.crc16(b"123456789") != d.CRC_CHECK_VALUE:
        print("CRC check value does not reproduce; refusing to generate",
              file=sys.stderr)
        return 1

    corpus = build()
    text = json.dumps(corpus, indent=2) + "\n"
    if args.stdout:
        sys.stdout.write(text)
    else:
        pathlib.Path(args.out).write_text(text, encoding="utf-8")
        print(f"wrote {args.out}: {len(corpus['vectors'])} vectors")
    return 0


if __name__ == "__main__":
    raise SystemExit(main(sys.argv))
