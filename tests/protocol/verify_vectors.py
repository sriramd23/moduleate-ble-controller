#!/usr/bin/env python3
"""Independent reference checker for tests/protocol/vectors-v1.json.

WHAT THIS IS
    A cross-check of the T03A-R wire corpus (contract revision 2) against the
    rules written in docs/protocol-v1.md.  It exists so that no single piece of
    code both produces a value and declares it correct.

WHAT THIS IS NOT
    It is **not** the T03B production parser and must never be used as one, nor
    counted as evidence that a production parser works.  It is deliberately
    written differently from the generator: the generator uses a bit-wise
    shift-register CRC and a group-accumulating COBS encoder; this file uses a
    table-driven CRC and a byte-at-a-time decoder driven by an explicit
    COLLECT / DROP_UNTIL_DELIMITER state machine.  Both files are written by
    one author from one contract, so this is cross-checking, not independent
    implementation, and the handoff says so.

    It checks framing, integrity, header validity and corpus structure only.
    Semantic expectations -- identity, sequence, correlation, payload content,
    state, resources -- are executed separately by
    tests/protocol/reference/evaluate_state.py against
    tests/protocol/state-vectors-v1.json.  This file verifies that every vector
    needing such an expectation names an existing scenario, so that no
    expectation is left as an unexecuted annotation.

    It performs no I/O beyond reading the corpora.  It opens no serial port,
    touches no hardware and produces no hardware evidence.

USAGE
    python tests/protocol/verify_vectors.py [path-to-vectors.json]
    exit code 0 = every check passed, 1 = at least one mismatch.
"""

from __future__ import annotations

import json
import pathlib
import sys

# --------------------------------------------------------------------------
# Frozen constants - asserted against the corpus, not read from it, so a
# corpus edited to disagree with docs/protocol-v1.md fails here.
# --------------------------------------------------------------------------
PROTOCOL_VERSION = 1
CONTRACT_REVISION = 2
HEADER_BYTES = 20
CRC_BYTES = 2
REPLY_TO_SEQ_OFFSET = 18
MAX_PAYLOAD = 192
MIN_LOGICAL = HEADER_BYTES + CRC_BYTES                  # 22
MAX_LOGICAL = HEADER_BYTES + MAX_PAYLOAD + CRC_BYTES    # 214
MAX_ENCODED = MAX_LOGICAL + 1                           # 215
MAX_WIRE = MAX_ENCODED + 1                              # 216
DELIMITER = 0x00

KNOWN_TYPES = {
    0x01: "HELLO", 0x02: "HELLO_ACK",
    0x03: "SELFTEST_REQ", 0x04: "SELFTEST_RESULT",
    0x05: "RUN_START", 0x06: "RUN_ACCEPTED",
    0x07: "SAMPLE", 0x08: "RUN_COMPLETE",
    0x09: "HEARTBEAT", 0x0A: "HEARTBEAT_ACK",
    0x0B: "ABORT", 0x0C: "ABORTED",
    0x0D: "ERROR", 0x0E: "STATS_REQ", 0x0F: "STATS_RESULT",
}

# Exact payload length per type (docs/protocol-v1.md section 5).
EXACT_PAYLOAD_LEN = {
    0x01: 8, 0x02: 56, 0x03: 0, 0x04: 9, 0x05: 56, 0x06: 11,
    0x07: 20, 0x08: 12, 0x09: 0, 0x0A: 5, 0x0B: 1, 0x0C: 4, 0x0D: 6,
    0x0E: 0, 0x0F: 72,
}

HOST_TO_DEVICE = {0x01, 0x03, 0x05, 0x09, 0x0B, 0x0E}
DEVICE_TO_HOST = {0x02, 0x04, 0x06, 0x07, 0x08, 0x0A, 0x0C, 0x0D, 0x0F}

# The STATS payload order is part of the wire contract. Keep this literal in
# the checker so a corpus cannot redefine the layout it is meant to verify.
STATS_COUNTER_ORDER = (
    "accepted", "rejected_TE_FRAMING", "rejected_TE_INTEGRITY",
    "rejected_TE_VERSION", "rejected_TE_RESERVED_BITS",
    "rejected_TE_UNKNOWN_TYPE", "rejected_TE_IDENTITY",
    "rejected_TE_SEQUENCE", "rejected_TE_STATE", "rejected_TE_PAYLOAD",
    "rejected_TE_RESOURCE", "rejected_TE_DEADLINE", "duplicate", "replay",
    "oversize", "partial_expiry", "missed_heartbeat", "sequence_gaps",
)


# --------------------------------------------------------------------------
# CRC-16/CCITT-FALSE - table-driven construction.
# width=16 poly=0x1021 init=0xFFFF refin=false refout=false xorout=0x0000
# --------------------------------------------------------------------------
def _build_table() -> list[int]:
    table = []
    for value in range(256):
        reg = value << 8
        for _ in range(8):
            reg = ((reg << 1) ^ 0x1021) & 0xFFFF if reg & 0x8000 else (reg << 1) & 0xFFFF
        table.append(reg)
    return table


_TABLE = _build_table()


def crc16(data: bytes) -> int:
    crc = 0xFFFF
    for byte in data:
        crc = ((crc << 8) & 0xFFFF) ^ _TABLE[((crc >> 8) ^ byte) & 0xFF]
    return crc


# --------------------------------------------------------------------------
# COBS decode - byte-at-a-time state machine, structurally unlike the
# generator's encoder.
# --------------------------------------------------------------------------
class CobsError(Exception):
    pass


def cobs_decode(encoded: bytes) -> bytes:
    """Decode one COBS block (delimiter already stripped)."""
    if not encoded:
        raise CobsError("empty encoded block")
    out = bytearray()
    remaining = 0
    code = 0
    expecting_code = True
    for byte in encoded:
        if expecting_code:
            if byte == 0:
                raise CobsError("zero code byte inside an encoded frame")
            code = byte
            remaining = byte - 1
            expecting_code = False
            if remaining == 0:
                if code != 0xFF:
                    out.append(0)
                expecting_code = True
            continue
        if byte == 0:
            raise CobsError("zero data byte inside an encoded frame")
        out.append(byte)
        remaining -= 1
        if remaining == 0:
            if code != 0xFF:
                out.append(0)
            expecting_code = True
    if not expecting_code:
        raise CobsError("group runs past the end of the encoded frame")
    # A completed non-0xFF group appended a trailing zero belonging to the
    # next group, not to the message.
    if code != 0xFF and out and out[-1] == 0:
        out.pop()
    return bytes(out)


# --------------------------------------------------------------------------
# Frame checking, in the frozen order of docs/protocol-v1.md section 3.4:
# framing -> integrity -> length/version/reserved/type.
# --------------------------------------------------------------------------
class FrameError(Exception):
    def __init__(self, klass: str, detail: str, message: str | None = None):
        super().__init__(f"{klass}: {message or detail}")
        self.klass = klass
        self.detail = detail


def check_logical_frame(frame: bytes) -> dict:
    if len(frame) < MIN_LOGICAL:
        raise FrameError("TE_FRAMING", "SHORT_FRAME",
                         f"frame shorter than the minimum {MIN_LOGICAL}")
    if len(frame) > MAX_LOGICAL:
        raise FrameError("TE_FRAMING", "BLOCK_OVERSIZE",
                         f"frame longer than the maximum {MAX_LOGICAL}")

    stated = int.from_bytes(frame[-2:], "big")
    computed = crc16(frame[:-2])
    if stated != computed:
        raise FrameError("TE_INTEGRITY", "CRC_MISMATCH",
                         f"CRC 0x{stated:04X} != computed 0x{computed:04X}")

    ver, mtype, flags, declared = frame[0], frame[1], frame[2], frame[3]
    actual_payload = len(frame) - HEADER_BYTES - CRC_BYTES
    if declared > MAX_PAYLOAD:
        raise FrameError("TE_FRAMING", "LEN_ABOVE_MAX",
                         f"len {declared} exceeds MAX_PAYLOAD {MAX_PAYLOAD}")
    if declared != actual_payload:
        raise FrameError("TE_FRAMING", "LEN_MISMATCH",
                         f"len {declared} != carried payload {actual_payload}")
    if ver != PROTOCOL_VERSION:
        raise FrameError("TE_VERSION", "UNKNOWN_VERSION", f"ver 0x{ver:02X}")
    if flags != 0x00:
        raise FrameError("TE_RESERVED_BITS", "HEADER_FLAGS", f"flags 0x{flags:02X}")
    if mtype not in KNOWN_TYPES:
        raise FrameError("TE_UNKNOWN_TYPE", "UNASSIGNED_TYPE", f"type 0x{mtype:02X}")

    return {
        "ver": ver, "type": mtype, "type_name": KNOWN_TYPES[mtype],
        "flags": flags, "len": declared,
        "session_id": int.from_bytes(frame[4:8], "big"),
        "boot_id": int.from_bytes(frame[8:12], "big"),
        "run_id": int.from_bytes(frame[12:16], "big"),
        "seq": int.from_bytes(frame[16:18], "big"),
        "reply_to_seq": int.from_bytes(frame[REPLY_TO_SEQ_OFFSET:HEADER_BYTES], "big"),
        "payload": frame[HEADER_BYTES:HEADER_BYTES + declared],
        "crc16": stated,
        "logical": frame,
    }


# --------------------------------------------------------------------------
# Incremental receiver model: COLLECT / DROP_UNTIL_DELIMITER (section 3.5).
# --------------------------------------------------------------------------
COLLECT = "COLLECT"
DROP = "DROP_UNTIL_DELIMITER"


def evaluate(stream: bytes) -> dict:
    """Feed a wire stream one byte at a time and report what a conforming
    receiver does with it."""
    state = COLLECT
    buffer = bytearray()
    accepted: list[dict] = []
    rejected: list[str] = []          # complete blocks discarded, with class
    dropped: list[str] = []           # oversize runs discarded without a block
    events: list[dict] = []            # ordered complete-block outcomes
    ignored = 0
    oversize_events = 0

    for byte in stream:
        if byte == DELIMITER:
            if state == DROP:
                # The delimiter that closes a dropped run is consumed by the
                # drop; the parser returns to COLLECT for the NEXT frame.
                state = COLLECT
                buffer.clear()
                continue
            if not buffer:
                ignored += 1          # empty block: idle or freshly opened line
                continue
            block = bytes(buffer)
            buffer.clear()
            try:
                accepted.append(check_logical_frame(cobs_decode(block)))
                events.append({"kind": "accepted"})
            except CobsError:
                rejected.append("TE_FRAMING")
                events.append({"kind": "rejected", "class": "TE_FRAMING",
                               "detail": "COBS_STRUCTURE"})
            except FrameError as exc:
                rejected.append(exc.klass)
                events.append({"kind": "rejected", "class": exc.klass,
                               "detail": exc.detail})
            continue

        if state == DROP:
            continue
        # Check before append so a fixed 215-byte buffer never occupies byte
        # 216 of a hostile block.
        if len(buffer) >= MAX_ENCODED:
            # Bounded storage: stop buffering, count, and drop to the next
            # delimiter.  One event per overflow, not one per discarded byte.
            oversize_events += 1
            dropped.append("TE_FRAMING")
            events.append({"kind": "dropped", "class": "TE_FRAMING",
                           "detail": "BLOCK_OVERSIZE"})
            buffer.clear()
            state = DROP
            continue
        buffer.append(byte)

    return {
        "accepted": accepted, "rejected": rejected, "dropped": dropped,
        "events": events,
        "ignored": ignored, "oversize_events": oversize_events,
        "incomplete_tail": len(buffer) > 0, "final_state": state,
    }


# --------------------------------------------------------------------------
FAILURES: list[str] = []
CHECKS = 0


def check(condition: bool, message: str) -> bool:
    global CHECKS
    CHECKS += 1
    if not condition:
        FAILURES.append(message)
    return condition


def load_scenario_ids(base: pathlib.Path) -> set[str] | None:
    path = base.with_name("state-vectors-v1.json")
    if not path.is_file():
        return None
    corpus = json.loads(path.read_text(encoding="utf-8"))
    return {s["id"] for s in corpus["scenarios"]}


def main(argv: list[str]) -> int:
    path = pathlib.Path(argv[1]) if len(argv) > 1 else \
        pathlib.Path(__file__).with_name("vectors-v1.json")
    corpus = json.loads(path.read_text(encoding="utf-8"))

    print(f"Independent reference check of {path.name}")
    print("Reference checker only - NOT the T03B parser, NOT hardware evidence.\n")

    # 0. The algorithm reproduces its published check value.
    check(crc16(b"123456789") == 0x29B1,
          f"CRC-16/CCITT-FALSE check value is 0x{crc16(b'123456789'):04X}, expected 0x29B1")
    print(f"CRC-16/CCITT-FALSE check('123456789') = 0x{crc16(b'123456789'):04X} (expected 0x29B1)")

    # 1. Corpus constants must equal the frozen contract.
    const = corpus["constants"]
    check(corpus["protocol_version"] == PROTOCOL_VERSION, "protocol_version mismatch")
    check(corpus.get("contract_revision") == CONTRACT_REVISION,
          f"contract_revision {corpus.get('contract_revision')} != {CONTRACT_REVISION}")
    check(const["header_bytes"] == HEADER_BYTES, "header_bytes mismatch")
    check(const["reply_to_seq_offset"] == REPLY_TO_SEQ_OFFSET, "reply_to_seq_offset mismatch")
    check(const["payload_offset"] == HEADER_BYTES, "payload_offset mismatch")
    check(const["max_payload_bytes"] == MAX_PAYLOAD, "max_payload_bytes mismatch")
    check(const["min_logical_frame_bytes"] == MIN_LOGICAL, "min_logical mismatch")
    check(const["max_logical_frame_bytes"] == MAX_LOGICAL, "max_logical mismatch")
    check(const["max_encoded_frame_bytes"] == MAX_ENCODED, "max_encoded mismatch")
    check(const["max_wire_bytes_including_delimiter"] == MAX_WIRE, "max_wire mismatch")
    check(const["crc_bytes"] == CRC_BYTES, "crc_bytes mismatch")
    check(const["delimiter"] == "0x00", "delimiter mismatch")
    check(tuple(corpus.get("stats_counter_order", ())) == STATS_COUNTER_ORDER,
          "stats_counter_order mismatch")
    check("supersedes" in corpus,
          "the corpus must record what revision it replaces and why")

    scenario_ids = load_scenario_ids(path)
    if scenario_ids is None:
        print("NOTE: state-vectors-v1.json not found; scenario links unchecked.")

    seen_types: set[int] = set()
    counts: dict[str, int] = {}
    collisions: dict[str, dict] = {}

    for vec in corpus["vectors"]:
        vid = vec["id"]
        stream = bytes.fromhex(vec["wire_hex"])
        expected = vec["expected_syntax"]
        counts[expected] = counts.get(expected, 0) + 1

        check(len(stream) == vec["wire_len"], f"{vid}: wire_len disagrees with wire_hex")
        check(vec["origin"] in ("native_test", "synthetic"),
              f"{vid}: origin must be native_test or synthetic")

        result = evaluate(stream)
        accepted, rejected = result["accepted"], result["rejected"]
        dec = vec.get("decoded") or {}

        # Every named local diagnostic class must be one the receiver produced.
        stated_class = vec.get("expected_local_class")
        if stated_class:
            produced = rejected + result["dropped"]
            check(stated_class in produced,
                  f"{vid}: expected local class {stated_class}, receiver produced {produced}")

        if "expected_oversize_events" in vec:
            check(result["oversize_events"] == vec["expected_oversize_events"],
                  f"{vid}: {result['oversize_events']} oversize events, stated "
                  f"{vec['expected_oversize_events']}")
        if "expected_parser_state_after" in vec:
            check(result["final_state"] == vec["expected_parser_state_after"],
                  f"{vid}: parser ended in {result['final_state']}, stated "
                  f"{vec['expected_parser_state_after']}")
        if "expected_accepted_frames" in vec:
            check(len(accepted) == vec["expected_accepted_frames"],
                  f"{vid}: {len(accepted)} frames accepted, stated "
                  f"{vec['expected_accepted_frames']}")
        if "expected_discard_events" in vec:
            actual_discard = [event for event in result["events"]
                              if event["kind"] in ("rejected", "dropped")]
            check(actual_discard == vec["expected_discard_events"],
                  f"{vid}: discard events {actual_discard} != stated "
                  f"{vec['expected_discard_events']}")

        if expected == "accept":
            if not check(len(accepted) >= 1 and not rejected,
                         f"{vid}: expected acceptance, got {len(accepted)} accepted / "
                         f"{rejected} rejected"):
                continue
            if "expected_accepted_frames" not in vec:
                check(len(accepted) == 1,
                      f"{vid}: accept vector must contain exactly one frame; "
                      f"got {len(accepted)}")
            frame = accepted[0]
            seen_types.add(frame["type"])
            for encoded_len in (len(b) for b in stream.split(bytes([DELIMITER])) if b):
                check(encoded_len <= MAX_ENCODED,
                      f"{vid}: an encoded block is {encoded_len} bytes, over {MAX_ENCODED}")

            # Every accepted block must satisfy the syntax-layer type length
            # and correlation rules. The first frame gets the detailed decode
            # checks below; additional frames must not be unchecked.
            for index, accepted_frame in enumerate(accepted):
                if index == 0 and (vec.get("payload_length_intentionally_invalid")
                                   or vec.get("semantic_scenario")):
                    continue
                check(EXACT_PAYLOAD_LEN[accepted_frame["type"]]
                      == accepted_frame["len"],
                      f"{vid}: accepted frame {index} has payload length "
                      f"{accepted_frame['len']} for {accepted_frame['type_name']}")
                if accepted_frame["type"] in HOST_TO_DEVICE:
                    check(accepted_frame["reply_to_seq"] == 0,
                          f"{vid}: accepted host request {index} has a non-zero "
                          "reply_to_seq")
                elif accepted_frame["type"] in DEVICE_TO_HOST:
                    check(accepted_frame["reply_to_seq"] != 0,
                          f"{vid}: accepted device response {index} has no "
                          "reply_to_seq")

            if vec.get("payload_length_intentionally_invalid"):
                check(EXACT_PAYLOAD_LEN[frame["type"]] != frame["len"],
                      f"{vid}: claims a deliberately invalid per-type payload length "
                      f"but {frame['len']} is in fact correct")
                check(bool(vec.get("semantic_scenario")),
                      f"{vid}: a deliberately invalid payload length must name the "
                      f"scenario that executes its rejection")
            else:
                check(EXACT_PAYLOAD_LEN[frame["type"]] == frame["len"],
                      f"{vid}: payload length {frame['len']} is not the exact length "
                      f"{EXACT_PAYLOAD_LEN[frame['type']]} for {frame['type_name']}")

            # Correlation discipline is structural, so it is checked here and
            # its rejection is executed as a scenario.
            if frame["type"] in HOST_TO_DEVICE and frame["reply_to_seq"] != 0:
                check(bool(vec.get("semantic_scenario")),
                      f"{vid}: a host request with reply_to_seq "
                      f"{frame['reply_to_seq']} must name the scenario rejecting it")
            if frame["type"] in DEVICE_TO_HOST and frame["reply_to_seq"] == 0:
                check(bool(vec.get("semantic_scenario")),
                      f"{vid}: a device response with no correlation must name the "
                      f"scenario rejecting it")

            if "session_id" in dec:
                for field in ("ver", "type", "flags", "len", "session_id",
                              "boot_id", "run_id", "seq", "reply_to_seq", "crc16"):
                    check(frame[field] == dec[field],
                          f"{vid}: field {field} decoded {frame[field]} != stated {dec[field]}")
                check(frame["payload"].hex() == dec["payload_hex"],
                      f"{vid}: payload bytes disagree with the stated decode")

            if "decoded_raw_code_signed" in vec:
                raw = int.from_bytes(frame["payload"][2:4], "big")
                signed = raw - 0x10000 if raw & 0x8000 else raw
                check(signed == vec["decoded_raw_code_signed"],
                      f"{vid}: raw_code decoded {signed} != stated "
                      f"{vec['decoded_raw_code_signed']}")
            if "decoded_t_result_us" in vec:
                check(int.from_bytes(frame["payload"][16:20], "big")
                      == vec["decoded_t_result_us"],
                      f"{vid}: t_result_us disagrees with the stated decode")
            if "decoded_counters" in vec:
                order = corpus.get("stats_counter_order")
                if order:
                    for index, name in enumerate(order):
                        value = int.from_bytes(
                            frame["payload"][index * 4:index * 4 + 4], "big")
                        check(value == vec["decoded_counters"].get(name, 0),
                              f"{vid}: counter {name} decoded {value} != stated")
            if "collision_partner" in vec:
                collisions[vid] = {"frame": frame, "vec": vec}

        elif expected == "reject":
            check(not accepted and (rejected or result["dropped"]),
                  f"{vid}: expected rejection, got {len(accepted)} accepted")

        elif expected == "incomplete":
            check(not accepted and not rejected
                  and (result["incomplete_tail"] or result["final_state"] == DROP),
                  f"{vid}: expected an incomplete or dropping tail, got "
                  f"{len(accepted)} accepted, rejected={rejected}, "
                  f"tail={result['incomplete_tail']}, state={result['final_state']}")

        elif expected == "mixed":
            check(accepted and (rejected or result["dropped"] or result["ignored"]),
                  f"{vid}: expected accepted and discarded segments, got "
                  f"{len(accepted)} accepted / {rejected} rejected / "
                  f"{result['dropped']} dropped / {result['ignored']} ignored")
            for frame in accepted:
                seen_types.add(frame["type"])
                check(EXACT_PAYLOAD_LEN[frame["type"]] == frame["len"],
                      f"{vid}: accepted {frame['type_name']} has payload length "
                      f"{frame['len']}, expected "
                      f"{EXACT_PAYLOAD_LEN[frame['type']]}")

        elif expected == "ignore":
            check(not accepted and not rejected and not result["incomplete_tail"]
                  and result["ignored"] >= 1,
                  f"{vid}: expected the block to be consumed silently, got "
                  f"{len(accepted)} accepted / {rejected} rejected / "
                  f"ignored={result['ignored']}")
        else:
            check(False, f"{vid}: unknown expected_syntax {expected!r}")

        # Every semantic expectation must be executed somewhere, not annotated.
        scenario = vec.get("semantic_scenario")
        if scenario and scenario_ids is not None:
            check(scenario in scenario_ids,
                  f"{vid}: names scenario {scenario!r}, which does not exist in "
                  f"state-vectors-v1.json")

    # 2. The CRC collision pair must really collide.
    for vid, entry in collisions.items():
        partner_id = entry["vec"]["collision_partner"]
        partner = collisions.get(partner_id)
        if not check(partner is not None,
                     f"{vid}: collision partner {partner_id} missing or not accepted"):
            continue
        a, b = entry["frame"], partner["frame"]
        check(a["crc16"] == b["crc16"],
              f"{vid}: collision partners must share a CRC")
        check(a["seq"] == b["seq"],
              f"{vid}: collision partners must share a sequence number")
        check(a["logical"] != b["logical"],
              f"{vid}: collision partners must differ in their logical bytes")
        check(entry["vec"]["shared_crc16"] == a["crc16"],
              f"{vid}: stated shared_crc16 disagrees with the frame")

    # 3. Every defined message type must appear at least once.
    missing = sorted(set(KNOWN_TYPES) - seen_types)
    check(not missing,
          "message types never exercised: " +
          ", ".join(f"0x{t:02X} {KNOWN_TYPES[t]}" for t in missing))

    total = len(corpus["vectors"])
    print(f"\n{total} vectors: " +
          ", ".join(f"{k}={v}" for k, v in sorted(counts.items()) if v))
    print(f"{len(seen_types)}/{len(KNOWN_TYPES)} message types exercised")
    if scenario_ids is not None:
        linked = sum(1 for v in corpus["vectors"] if v.get("semantic_scenario"))
        print(f"{linked} vectors link to executed state scenarios")
    print(f"{CHECKS} checks performed")

    if FAILURES:
        print(f"\n{len(FAILURES)} FAILED:")
        for failure in FAILURES:
            print(f"  - {failure}")
        return 1
    print("\nAll checks passed. Software cross-check only; no hardware involved.")
    return 0


if __name__ == "__main__":
    raise SystemExit(main(sys.argv))
