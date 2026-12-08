#!/usr/bin/env python3
"""Reference derivation primitives for the ModuleATE wire protocol, revision 2.

WHAT THIS IS
    Reproducibility tooling for T03A-R.  It turns the field tables written in
    docs/protocol-v1.md into literal bytes so that the corpora can be
    re-derived and audited instead of being hand-typed once and trusted.

WHAT THIS IS NOT
    It is **not** the T03B production encoder, it is not a parser, and it must
    never be imported by production code.  It performs no I/O beyond what its
    callers do, opens no serial port, and touches no hardware.  Every value it
    emits is a design choice or an arithmetic result, never a measurement.

    The independent checker (tests/protocol/verify_vectors.py) is deliberately
    written with different constructions -- table-driven CRC, byte-at-a-time
    decoder -- so that no single implementation both produces a byte and
    declares it correct.  Both are written by the same author from the same
    contract; that is cross-checking, not independent implementation, and the
    handoff says so.

REFERENCES
    COBS: Stuart Cheshire and Mary Baker, "Consistent Overhead Byte Stuffing",
    IEEE/ACM Transactions on Networking 7(2), April 1999, section III.
    CRC-16/IBM-3740 (alias CRC-16/CCITT-FALSE): CRC RevEng catalogue,
    width=16 poly=0x1021 init=0xFFFF refin=false refout=false xorout=0x0000
    check=0x29B1.
    ADS1115 field encodings: SBAS444E Table 8-3, read through the accepted
    driver header driver/include/ads1115.h (C11/D18 pinned source S01).
"""

from __future__ import annotations

# ----------------------------------------------------------------------
# Frozen frame geometry (docs/protocol-v1.md section 2.3 and 4.1)
# ----------------------------------------------------------------------
PROTOCOL_VERSION = 1
CONTRACT_REVISION = 2            # document/corpus revision; wire ver stays 1
HEADER_BYTES = 20
CRC_BYTES = 2
MAX_PAYLOAD = 192
MIN_LOGICAL = HEADER_BYTES + CRC_BYTES          # 22
MAX_LOGICAL = HEADER_BYTES + MAX_PAYLOAD + CRC_BYTES   # 214
MAX_ENCODED = MAX_LOGICAL + 1                   # 215
MAX_WIRE = MAX_ENCODED + 1                      # 216
DELIMITER = 0x00

# ----------------------------------------------------------------------
# Message catalogue (section 5).  Exact payload length per type.
# ----------------------------------------------------------------------
HELLO = 0x01
HELLO_ACK = 0x02
SELFTEST_REQ = 0x03
SELFTEST_RESULT = 0x04
RUN_START = 0x05
RUN_ACCEPTED = 0x06
SAMPLE = 0x07
RUN_COMPLETE = 0x08
HEARTBEAT = 0x09
HEARTBEAT_ACK = 0x0A
ABORT = 0x0B
ABORTED = 0x0C
ERROR = 0x0D
STATS_REQ = 0x0E
STATS_RESULT = 0x0F

TYPE_NAME = {
    HELLO: "HELLO", HELLO_ACK: "HELLO_ACK",
    SELFTEST_REQ: "SELFTEST_REQ", SELFTEST_RESULT: "SELFTEST_RESULT",
    RUN_START: "RUN_START", RUN_ACCEPTED: "RUN_ACCEPTED",
    SAMPLE: "SAMPLE", RUN_COMPLETE: "RUN_COMPLETE",
    HEARTBEAT: "HEARTBEAT", HEARTBEAT_ACK: "HEARTBEAT_ACK",
    ABORT: "ABORT", ABORTED: "ABORTED", ERROR: "ERROR",
    STATS_REQ: "STATS_REQ", STATS_RESULT: "STATS_RESULT",
}

EXACT_PAYLOAD_LEN = {
    HELLO: 8, HELLO_ACK: 56, SELFTEST_REQ: 0, SELFTEST_RESULT: 9,
    RUN_START: 56, RUN_ACCEPTED: 11, SAMPLE: 20, RUN_COMPLETE: 12,
    HEARTBEAT: 0, HEARTBEAT_ACK: 5, ABORT: 1, ABORTED: 4, ERROR: 6,
    STATS_REQ: 0, STATS_RESULT: 72,
}

HOST_TO_DEVICE = {HELLO, SELFTEST_REQ, RUN_START, HEARTBEAT, ABORT, STATS_REQ}
DEVICE_TO_HOST = {HELLO_ACK, SELFTEST_RESULT, RUN_ACCEPTED, SAMPLE,
                  RUN_COMPLETE, HEARTBEAT_ACK, ABORTED, ERROR, STATS_RESULT}

# ----------------------------------------------------------------------
# Error classes (section 9.2) and their detail namespaces (section 9.4)
# ----------------------------------------------------------------------
TE_FRAMING = 0x01
TE_INTEGRITY = 0x02
TE_VERSION = 0x03
TE_RESERVED_BITS = 0x04
TE_UNKNOWN_TYPE = 0x05
TE_IDENTITY = 0x06
TE_SEQUENCE = 0x07
TE_STATE = 0x08
TE_PAYLOAD = 0x09
TE_RESOURCE = 0x0A
TE_DEADLINE = 0x0B

ERROR_CLASS_NAME = {
    TE_FRAMING: "TE_FRAMING", TE_INTEGRITY: "TE_INTEGRITY",
    TE_VERSION: "TE_VERSION", TE_RESERVED_BITS: "TE_RESERVED_BITS",
    TE_UNKNOWN_TYPE: "TE_UNKNOWN_TYPE", TE_IDENTITY: "TE_IDENTITY",
    TE_SEQUENCE: "TE_SEQUENCE", TE_STATE: "TE_STATE",
    TE_PAYLOAD: "TE_PAYLOAD", TE_RESOURCE: "TE_RESOURCE",
    TE_DEADLINE: "TE_DEADLINE",
}
# Frozen counter order for STATS_RESULT (section 12.2).
ERROR_CLASS_ORDER = [TE_FRAMING, TE_INTEGRITY, TE_VERSION, TE_RESERVED_BITS,
                     TE_UNKNOWN_TYPE, TE_IDENTITY, TE_SEQUENCE, TE_STATE,
                     TE_PAYLOAD, TE_RESOURCE, TE_DEADLINE]

# error_detail is a class-local namespace.  0x00 is DETAIL_NONE for every
# class.  Unknown values in a received ERROR are rejected (section 9.4).
DETAIL = {
    TE_FRAMING: {"NONE": 0, "COBS_STRUCTURE": 1, "BLOCK_OVERSIZE": 2,
                 "LEN_ABOVE_MAX": 3, "LEN_MISMATCH": 4, "SHORT_FRAME": 5},
    TE_INTEGRITY: {"NONE": 0, "CRC_MISMATCH": 1},
    TE_VERSION: {"NONE": 0, "UNKNOWN_VERSION": 1},
    TE_RESERVED_BITS: {"NONE": 0, "HEADER_FLAGS": 1, "PAYLOAD_RESERVED": 2},
    TE_UNKNOWN_TYPE: {"NONE": 0, "UNASSIGNED_TYPE": 1, "WRONG_DIRECTION": 2},
    TE_IDENTITY: {"NONE": 0, "SESSION_MISMATCH": 1, "BOOT_MISMATCH": 2,
                  "RUN_MISMATCH": 3, "ZERO_IDENTITY_ILLEGAL": 4,
                  "NONZERO_BOOT_IN_HELLO": 5},
    TE_SEQUENCE: {"NONE": 0, "NOT_INCREASING": 1,
                  "DUPLICATE_DIFFERENT_BYTES": 2, "ZERO_SEQ": 3,
                  "CORRELATION_MISMATCH": 4, "TX_EXHAUSTED": 5},
    TE_STATE: {"NONE": 0, "NOT_LEGAL_IN_STATE": 1, "NOT_QUIESCENT": 2,
               "NO_ACTIVE_RUN": 3, "SELFTEST_NOT_PASSED": 4},
    TE_PAYLOAD: {"NONE": 0, "LENGTH_WRONG_FOR_TYPE": 1, "RESERVED_NONZERO": 2,
                 "ENUM_OUT_OF_RANGE": 3, "PROFILE_UNSUPPORTED": 4,
                 "PROFILE_FIELD_MISMATCH": 5, "CHANNEL_SET_INVALID": 6,
                 "CORRELATION_FIELD_ILLEGAL": 7},
    TE_RESOURCE: {"NONE": 0, "EPOCH_UNAVAILABLE": 1, "RUN_ALREADY_ACTIVE": 2,
                  "TX_SEQUENCE_EXHAUSTED": 3, "NO_RESPONSE_CAPACITY": 4},
    TE_DEADLINE: {"NONE": 0, "PARTIAL_FRAME_EXPIRY": 1,
                  "RESPONSE_DEADLINE": 2, "RUN_DEADLINE": 3,
                  "HOST_LOSS": 4, "SELFTEST_EXPIRY": 5},
}

# Classes that may ever leave the device as a wire ERROR (section 9.5).
WIRE_ELIGIBLE_CLASSES = {TE_IDENTITY, TE_STATE, TE_PAYLOAD, TE_RESOURCE}

# ----------------------------------------------------------------------
# Device run states (section 9.3) and terminal outcomes (section 9.6)
# ----------------------------------------------------------------------
RS_IDLE = 0x00
RS_SESSION = 0x01
RS_READY = 0x02
RS_RUNNING = 0x03
RS_COMPLETING = 0x04
RS_ABORTING = 0x05
RS_FAULT = 0x06
RS_SELFTEST = 0x07

RUN_STATE_NAME = {
    RS_IDLE: "RS_IDLE", RS_SESSION: "RS_SESSION", RS_READY: "RS_READY",
    RS_RUNNING: "RS_RUNNING", RS_COMPLETING: "RS_COMPLETING",
    RS_ABORTING: "RS_ABORTING", RS_FAULT: "RS_FAULT",
    RS_SELFTEST: "RS_SELFTEST",
}
RUN_STATE_VALUE = {name: value for value, name in RUN_STATE_NAME.items()}

# Quiescent states are those in which no device work is outstanding.
# RS_FAULT is quiescent only when the model's work_active flag is false.
QUIESCENT_STATES = {RS_IDLE, RS_SESSION, RS_READY, RS_FAULT}

TO_INVALID = 0
TO_COMPLETED = 1
TO_ABORTED = 2
TO_FAILED = 3
TERMINAL_NAME = {TO_INVALID: "TO_INVALID", TO_COMPLETED: "TO_COMPLETED",
                 TO_ABORTED: "TO_ABORTED", TO_FAILED: "TO_FAILED"}

# Selftest overall values (section 5.4)
ST_NOT_SUPPORTED = 0
ST_PASS = 1
ST_FAIL = 2
ST_NOT_PERFORMED = 3

# driver_status_wire (section 9.1)
DS_OK = 0x00
DS_TIMEOUT = 0x06
DS_UNMAPPED = 0xFF

# ----------------------------------------------------------------------
# Transport limits (section 11), all milliseconds
# ----------------------------------------------------------------------
PARTIAL_FRAME_EXPIRY_MS = 2000
BUDGET_HELLO_MS = 1000
BUDGET_SELFTEST_MS = 5000
BUDGET_RUN_ADMIT_MS = 1000
BUDGET_HEARTBEAT_MS = 1000
BUDGET_ABORT_MS = 1000
BUDGET_STATS_MS = 1000
DEVICE_HOST_LOSS_MS = 3000
DEVICE_SELFTEST_LOCAL_MS = 5000
HOST_QUIET_INTERVAL_MS = 3000
RUN_WALL_MS = 30000
MISSED_HEARTBEAT_LIMIT = 3

# ----------------------------------------------------------------------
# Profile 1 (section 8).  Values frozen by review finding A8.
# rate_code/pga_code/mode_code are ADS1115 field encodings taken from
# driver/include/ads1115.h, which cites SBAS444E Table 8-3:
#   ADS1115_DR_128SPS = 4, ADS1115_PGA_4_096V = 1, ADS1115_MODE_SINGLE_SHOT = 1
# ----------------------------------------------------------------------
PROFILE_BENCH_DC_V1 = 0x01
PROFILE_CONTROLLER_V1 = 0x02
PROFILE_RATE_SWEEP_V1 = 0x03

PROFILE1 = {
    "profile_id": PROFILE_BENCH_DC_V1,
    "channel_count": 4,
    "rate_code": 4,               # DR[2:0] = 100b, 128 SPS
    "pga_code": 1,                # PGA[2:0] = 001b, +/-4.096 V
    "mode_code": 1,               # MODE = 1, single-shot
    "addr7": 0x48,                # ADDR -> GND
    "conversion_deadline_us": 25625,   # ceil(2e6/128) + 10000, K6 formula
    "transaction_deadline_us": 20000,  # K6 20 ms
    "run_deadline_ms": 30000,
    "heartbeat_period_ms": 1000,
    "missed_heartbeat_limit": 3,
}

CONFIG_STABLE_MASK = 0x7FFF


def profile1_config_readback(channel: int, os_bit: int = 1) -> int:
    """Config register value a profile-1 conversion on `channel` reads back.

    Derived field by field from SBAS444E Table 8-3 as exposed by the accepted
    driver header: MUX single-ended AIN{n}/GND = 100b + n, PGA = 001b,
    MODE = 1, DR = 100b, COMP_MODE/POL/LAT = 0, COMP_QUE = 11b (disabled).
    Bit 15 (OS) is device status, excluded from comparison by
    ADS1115_CONFIG_STABLE_MASK.  This is arithmetic on a published register
    map, not a readback observed from any device.
    """
    if not 0 <= channel <= 3:
        raise ValueError("profile 1 defines channels 0..3 only")
    mux = 0b100 | channel
    return ((os_bit & 1) << 15) | (mux << 12) | (PROFILE1["pga_code"] << 9) \
        | (PROFILE1["mode_code"] << 8) | (PROFILE1["rate_code"] << 5) | 0b11


# ----------------------------------------------------------------------
# CRC-16/CCITT-FALSE, bitwise shift-register form written from the
# polynomial definition (not a table, and not the checker's construction).
# ----------------------------------------------------------------------
def crc16(data: bytes) -> int:
    reg = 0xFFFF
    for byte in data:
        reg ^= byte << 8
        for _ in range(8):
            if reg & 0x8000:
                reg = ((reg << 1) ^ 0x1021) & 0xFFFF
            else:
                reg = (reg << 1) & 0xFFFF
    return reg


CRC_CHECK_VALUE = 0x29B1     # catalogue check over ASCII "123456789"


# ----------------------------------------------------------------------
# COBS encoder, group-accumulating form per Cheshire and Baker section III.
# ----------------------------------------------------------------------
def cobs_encode(data: bytes) -> bytes:
    out = bytearray([0])
    code_index = 0
    code = 1
    for byte in data:
        if byte != 0:
            out.append(byte)
            code += 1
            if code == 0xFF:
                out[code_index] = code
                code_index = len(out)
                out.append(0)
                code = 1
        else:
            out[code_index] = code
            code_index = len(out)
            out.append(0)
            code = 1
    out[code_index] = code
    return bytes(out)


# ----------------------------------------------------------------------
# Field packing helpers.  Explicit shifts and slices; no struct module and
# no packed C struct, per section 4.4.
# ----------------------------------------------------------------------
def u8(value: int) -> bytes:
    if not 0 <= value <= 0xFF:
        raise ValueError(f"u8 out of range: {value}")
    return bytes([value])


def u16(value: int) -> bytes:
    if not 0 <= value <= 0xFFFF:
        raise ValueError(f"u16 out of range: {value}")
    return bytes([(value >> 8) & 0xFF, value & 0xFF])


def u32(value: int) -> bytes:
    if not 0 <= value <= 0xFFFFFFFF:
        raise ValueError(f"u32 out of range: {value}")
    return bytes([(value >> 24) & 0xFF, (value >> 16) & 0xFF,
                  (value >> 8) & 0xFF, value & 0xFF])


def i16(value: int) -> bytes:
    if not -0x8000 <= value <= 0x7FFF:
        raise ValueError(f"i16 out of range: {value}")
    return u16(value & 0xFFFF)


def ascii_pad(text: str, width: int) -> bytes:
    raw = text.encode("ascii")
    if len(raw) > width:
        raise ValueError(f"{text!r} does not fit in {width} bytes")
    return raw + b"\x00" * (width - len(raw))


# ----------------------------------------------------------------------
# Frame construction
# ----------------------------------------------------------------------
def header(mtype: int, session_id: int, boot_id: int, run_id: int, seq: int,
           reply_to_seq: int, payload_len: int, ver: int = PROTOCOL_VERSION,
           flags: int = 0x00) -> bytes:
    """Twenty header bytes.  Offsets 0..17 are unchanged from revision 1;
    reply_to_seq occupies offsets 18..19 (review finding A3)."""
    return (u8(ver) + u8(mtype) + u8(flags) + u8(payload_len)
            + u32(session_id) + u32(boot_id) + u32(run_id)
            + u16(seq) + u16(reply_to_seq))


def logical_frame(mtype: int, payload: bytes, *, session_id: int, boot_id: int,
                  run_id: int, seq: int, reply_to_seq: int = 0,
                  ver: int = PROTOCOL_VERSION, flags: int = 0x00,
                  declared_len: int | None = None,
                  crc_override: int | None = None) -> bytes:
    """Complete logical frame: header, payload, CRC over everything before it.

    declared_len and crc_override exist only so that deliberately malformed
    reference vectors can be produced; a conforming frame passes neither.
    """
    length = len(payload) if declared_len is None else declared_len
    body = header(mtype, session_id, boot_id, run_id, seq, reply_to_seq,
                  length, ver=ver, flags=flags) + payload
    crc = crc16(body) if crc_override is None else crc_override
    return body + u16(crc)


def wire(logical: bytes) -> bytes:
    """COBS-encode one logical frame and append the delimiter."""
    return cobs_encode(logical) + bytes([DELIMITER])


def frame(mtype: int, payload: bytes, **kwargs) -> bytes:
    return wire(logical_frame(mtype, payload, **kwargs))


def decode_fields(logical: bytes) -> dict:
    """Reference decode of a logical frame, for the corpus 'decoded' block."""
    return {
        "ver": logical[0],
        "type": logical[1],
        "type_name": TYPE_NAME.get(logical[1], "UNASSIGNED"),
        "flags": logical[2],
        "len": logical[3],
        "session_id": int.from_bytes(logical[4:8], "big"),
        "boot_id": int.from_bytes(logical[8:12], "big"),
        "run_id": int.from_bytes(logical[12:16], "big"),
        "seq": int.from_bytes(logical[16:18], "big"),
        "reply_to_seq": int.from_bytes(logical[18:20], "big"),
        "payload_hex": logical[HEADER_BYTES:len(logical) - CRC_BYTES].hex(),
        "crc16": int.from_bytes(logical[-2:], "big"),
    }


# ----------------------------------------------------------------------
# Payload builders (section 5).  Each returns exactly EXACT_PAYLOAD_LEN.
# ----------------------------------------------------------------------
def pl_hello(proto_min: int, proto_max: int, host_nonce: int) -> bytes:
    return u16(proto_min) + u16(proto_max) + u32(host_nonce)


def pl_hello_ack(proto_selected: int, host_nonce: int, device_label: str,
                 capability_flags: int, firmware_build_id: bytes,
                 driver_source_id: bytes, fixture_revision: int,
                 hw_uid_kind: int, hw_uid: bytes, max_payload: int,
                 max_channels: int) -> bytes:
    assert len(firmware_build_id) == 8 and len(driver_source_id) == 8
    assert len(hw_uid) == 8
    return (u16(proto_selected) + u32(host_nonce) + ascii_pad(device_label, 16)
            + u32(capability_flags) + firmware_build_id + driver_source_id
            + u16(fixture_revision) + u8(hw_uid_kind) + hw_uid
            + u16(max_payload) + u8(max_channels))


def pl_selftest_result(overall: int, attempted: int, passed: int,
                       detail_flags: int) -> bytes:
    return u8(overall) + u16(attempted) + u16(passed) + u32(detail_flags)


def pl_run_start(recipe_sha256: bytes, profile: dict | None = None,
                 **override) -> bytes:
    assert len(recipe_sha256) == 32
    field = dict(PROFILE1 if profile is None else profile)
    field.update(override)
    reserved = field.get("reserved", b"\x00\x00\x00")
    return (recipe_sha256 + u8(field["channel_count"]) + u8(field["rate_code"])
            + u8(field["pga_code"]) + u8(field["mode_code"]) + u8(field["addr7"])
            + u32(field["conversion_deadline_us"])
            + u32(field["transaction_deadline_us"])
            + u32(field["run_deadline_ms"]) + u16(field["heartbeat_period_ms"])
            + u8(field["missed_heartbeat_limit"]) + u8(field["profile_id"])
            + reserved)


def pl_run_accepted(recipe_prefix: bytes, channel_count: int,
                    reserved: bytes = b"\x00\x00") -> bytes:
    assert len(recipe_prefix) == 8
    return recipe_prefix + u8(channel_count) + reserved


def pl_sample(channel_index: int, sample_index: int, raw_code: int,
              config_readback: int, t_start_us: int, t_ready_us: int,
              t_result_us: int, driver_status_wire: int = DS_OK,
              reserved: int = 0) -> bytes:
    """SAMPLE payload, 20 bytes.  Offsets 0..15 are unchanged from revision 1;
    t_result_us is appended at offset 16 (review finding A9)."""
    return (u8(channel_index) + u8(sample_index) + i16(raw_code)
            + u16(config_readback) + u32(t_start_us) + u32(t_ready_us)
            + u8(driver_status_wire) + u8(reserved) + u32(t_result_us))


def pl_run_complete(terminal_outcome: int, samples_expected: int,
                    samples_sent: int, driver_status_wire: int,
                    run_elapsed_us: int, missed_heartbeats: int,
                    reserved: int = 0) -> bytes:
    return (u8(terminal_outcome) + u8(samples_expected) + u8(samples_sent)
            + u8(driver_status_wire) + u32(run_elapsed_us)
            + u16(missed_heartbeats) + u16(reserved))


def pl_heartbeat_ack(device_run_state: int, device_uptime_us: int) -> bytes:
    return u8(device_run_state) + u32(device_uptime_us)


def pl_abort(reason_code: int) -> bytes:
    return u8(reason_code)


def pl_aborted(reason_code: int, terminal_outcome: int,
               driver_status_wire: int, reserved: int = 0) -> bytes:
    return (u8(reason_code) + u8(terminal_outcome) + u8(driver_status_wire)
            + u8(reserved))


def pl_error(error_class: int, error_detail: int, offending_type: int,
             offending_seq: int, reserved: int = 0) -> bytes:
    return (u8(error_class) + u8(error_detail) + u8(offending_type)
            + u8(reserved) + u16(offending_seq))


# STATS_RESULT counter order, frozen (section 12.2).
STATS_COUNTER_ORDER = (
    ["accepted"]
    + [f"rejected_{ERROR_CLASS_NAME[c]}" for c in ERROR_CLASS_ORDER]
    + ["duplicate", "replay", "oversize", "partial_expiry",
       "missed_heartbeat", "sequence_gaps"]
)
assert len(STATS_COUNTER_ORDER) == 18


def pl_stats_result(counters: dict) -> bytes:
    """72 bytes: 18 big-endian u32 counters in the frozen order."""
    out = bytearray()
    for name in STATS_COUNTER_ORDER:
        out += u32(counters.get(name, 0))
    assert len(out) == 72
    return bytes(out)


# ----------------------------------------------------------------------
# Shared synthetic identities used across both corpora.  Every value is
# invented test data; none is a device serial, a measurement or a hash of
# anything real.  Kept here so that scenarios and vectors agree by
# construction rather than by transcription.
# ----------------------------------------------------------------------
SESSION_A = 0x5A5A0001
SESSION_B = 0x5A5A0002
BOOT_A = 0x00C0FFEE
BOOT_B = 0x00C0FFEF
RUN_A = 0x11223344
RUN_B = 0x11223345
NONCE_A = 0xDEADBEEF
NONCE_B = 0xDEADBEF0
RECIPE_A = bytes(range(0x20, 0x40))         # 32 synthetic bytes
FW_BUILD_A = bytes.fromhex("0102030405060708")
DRV_SRC_A = bytes.fromhex("a1b2c3d4e5f60718")
LABEL_A = "BENCH-MSPM0-A"

def search_crc_collision(mtype: int, make_payload, *, span: int = 1 << 20,
                         **frame_kw) -> tuple[bytes, bytes, int]:
    """Find two payloads giving frames with identical sequence and CRC.

    Searched, never assumed.  CRC-16 has only 65536 values, so equal-length
    frames collide readily; this reproduces for the 20-byte header the property
    the orchestrator review demonstrated for the 18-byte draft, namely that CRC
    equality does not establish identical content.  Deterministic, so the wire
    corpus and the state corpus obtain the same pair.
    """
    seen: dict[int, bytes] = {}
    for i in range(span):
        payload = make_payload(i)
        frame = logical_frame(mtype, payload, **frame_kw)
        crc = int.from_bytes(frame[-2:], "big")
        if crc in seen and seen[crc] != payload:
            return seen[crc], payload, crc
        seen[crc] = payload
    raise RuntimeError("no CRC collision found in the searched space")


CAP_SINGLE_SHOT = 1 << 0
CAP_CONTINUOUS = 1 << 1
CAP_ALERT_RDY = 1 << 2
CAP_AUTOMATED_POWER = 1 << 3
CAP_FIXTURE_SELFTEST = 1 << 4
CAP_RESERVED_MASK = ~0x1F & 0xFFFFFFFF
