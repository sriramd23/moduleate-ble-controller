# ModuleATE host/MCU wire protocol, version 1 — contract revision 2

**Task T03A-R. Status: CHANGES_REQUIRED after delivery review.**
Parent reference fixes and Luna wire-checker corrections are applied; the full
contract is not accepted. Historical review identifiers are
`orchestrator-review-T03A-R-delivery-2026-09-07.md` and
`dispatch-T03A-R2-state.md` (retained in the private engineering archive).
See [current public status](progress.md). Original revision-2 delivery
is archived in docs/archive/T03A-R-delivery-2026-09-07; dated input hashes identify
the reviewed changes. Header layout and all 82 delivered wire byte sequences remain
unchanged. Asynchronous state/clock completion requirements in R2 govern remaining
work; the tables below are not a released protocol.

This revision answers the 7 September orchestrator review
(`docs/orchestrator-review-T03A-2026-09-07.md`, findings A1–A10) and the intake
decisions (`docs/orchestrator-answers-T03A-R-2026-09-07.md`, RQ01–RQ08, recorded
as D27–D30). Contract K5 requires orchestrator acceptance of this document
*before* T03B implements any parser and before T04/T06 consume it.

**Revision 1 is superseded, not amended.** Its 18-byte header, its 58-frame
corpus and its CRC-equality duplicate rule are archived unchanged at
`docs/archive/T03A-initial-2026-09-07/` and are **not** current conformance
vectors. The wire version stays `ver = 1` because no version-1 implementation
was ever released; what changed is this contract's own revision number. The
old→new change log is `docs/T03A-R-coverage.md` section 4.

Companion artefacts:

| Path | What it is |
|---|---|
| `tests/protocol/vectors-v1.json` | literal wire corpus, contract revision 2 |
| `tests/protocol/state-vectors-v1.json` | typed session-state scenarios |
| `tests/protocol/verify_vectors.py` | independent framing/header checker |
| `tests/protocol/reference/` | derivation generator, state model, evaluator |
| `docs/T03A-R-coverage.md` | coverage matrix and change log |

## 0. What this document is, and is not

It freezes the byte format, identities, state rules, diagnostics and limits for
the link between the Python host and the MSPM0 bench firmware.

It is **not** any of the following, and no statement here should be read as one:

- Not evidence that any of this works. **No parser exists** (that is T03B), no
  firmware exists (T06), no serial port has been opened and no byte has ever
  crossed a real link. Every number below is a design choice or an arithmetic
  result, never a measurement.
- Not a security mechanism. The integrity check detects accidental corruption on
  a short local cable. It provides **no** authentication, no confidentiality and
  no protection against a deliberate attacker. A valid CRC establishes
  accidental-integrity consistency and nothing else; it never establishes
  session ownership.
- Not a baud rate, port name or electrical specification. Those depend on the
  actual board and backchannel (**Q08**) and are deliberately absent — see §14.
- Not a hardware profile approval. A frame that parses is not a qualified
  measurement, and this protocol cannot admit any qualifying run until a real
  fixture selftest exists and passes (§10.3, D27).

## 1. Design choices to be reviewed

Recorded as decisions with reasons, per AGENTS.md. None is presented as a
user-confirmed fact or a measured property.

| ID | Choice | Alternative rejected |
|---|---|---|
| **P1** | COBS framing with a `0x00` delimiter | Length-prefixed frame with a sync word (§2) |
| **P2** | CRC-16/CCITT-FALSE over the whole logical frame | CRC-32; a simple checksum (§3) |
| **P3** | Fixed 20-byte header carrying session, boot, run and reply identity in **every** frame | Identity only in session-setup frames (§4, §7) |
| **P4** | Big-endian for all multi-byte fields | Little-endian (§4) |
| **P5** | Strict rejection of reserved bits, unknown versions and unknown enum values | Ignore-and-continue forward compatibility (§4.3, §6) |
| **P6** | Maximum payload 192 bytes; maximum wire frame 216 bytes | Larger frames with fragmentation (§2.3) |
| **P7** | Wire status namespaces distinct from the C enums, mapped by an explicit table | Serialising the C enum value directly (§9) |
| **P8** | Rejections that cannot be attributed to a trusted request are **counted, never answered** | Answering every rejection, with or without a rate limit (§9.6) |
| **P9** | Finite non-wrapping sequences, 1..65535 per session per direction | A wrapping counter with half-range freshness comparison (§7.3) |

P8 and P9 are new in revision 2 and are load-bearing together: with no wrap, one
ERROR per corrupt frame would let a noisy line exhaust the device's transmit
sequence space and end the session. Scenario
`response/repeated_corruption_leaves_tx_sequence_unchanged` pins this.

### 1.1 Effort note

This is a local, single-link bench protocol. It deliberately has no
fragmentation, no flow-control window, no compression, no encryption, no
discovery and no multi-device addressing. Each would cost implementation and
test time in T03B for no bench benefit. If a later requirement needs one, it is a
new reviewed revision, not a silent extension.

## 2. Framing

### 2.1 The two candidates

**Option A — length-prefixed with a sync word.** The sync pattern is ordinary
data, so it can occur inside a payload by chance. After a corrupted length field
the parser consumes an arbitrary number of bytes before the CRC reports trouble,
and recovery means hunting for the next apparent sync — which may itself be
payload data. The bound on garbage consumed before recovery is statistical.

**Option B — COBS with a `0x00` delimiter.** Consistent Overhead Byte Stuffing
removes every zero byte from the encoded frame, so `0x00` does not occur inside
an encoded block.

### 2.2 Chosen: Option B, COBS

**Reason: the delimiter is a structural candidate boundary rather than a
probabilistic guess.** Because a `0x00` byte cannot occur inside a *correctly
encoded* frame, a receiver that discards to the next `0x00` is aligned to a block
boundary in bounded storage and bounded work.

**Corrected claim (finding A2).** Revision 1 said the next `0x00` is "always a
genuine frame boundary". That is false on a corrupted stream: corruption can
insert a zero inside a frame or delete the zero between two frames. A delimiter
is a **candidate** boundary, not proof of authenticity. What COBS actually
guarantees is:

- bounded buffer occupancy and bounded per-byte work under any input;
- that every discarded run is counted rather than silently absorbed;
- that after a discard the receiver resumes at a block boundary **if** the next
  delimiter it sees is a genuine one.

It does **not** guarantee recovery within any finite time: a stream that never
contains another delimiter is never recovered from, only bounded and counted.
Vectors `framing/inserted_delimiter`, `framing/deleted_delimiter` and
`framing/endless_noise_bounded_sample` pin all three points.

Cost, stated honestly: an encode and decode pass in both languages, which T03B
must implement and test.

Reference: Stuart Cheshire and Mary Baker, *Consistent Overhead Byte Stuffing*,
IEEE/ACM Transactions on Networking 7(2), April 1999, **§III**. The
implementation used to build the corpus is checked against the paper's worked
examples (`00` → `01 01`; `11 22 00 33` → `03 11 22 02 33`;
`11 22 33 44` → `05 11 22 33 44`) before any vector is generated.

### 2.3 Sizes

| Quantity | Bytes | Derivation |
|---|---:|---|
| Header | **20** | §4.1 |
| Maximum payload | **192** | Chosen. The largest defined payload is 72 bytes (§5), leaving over 2.6× headroom without a second buffer size to justify. |
| CRC | 2 | §3 |
| **Minimum logical frame** | **22** | 20 + 0 + 2 |
| **Maximum logical frame** | **214** | 20 + 192 + 2 |
| **Maximum encoded frame** | **215** | see below |
| **Maximum wire frame** | **216** | 215 + one delimiter |

COBS overhead for an *n*-byte input is exactly **+1 byte** whenever *n* < 254,
independent of how many zero bytes the input contains: each zero is consumed and
replaced by a group code byte rather than added to, and a second overhead byte
appears only when a run of 254 non-zero bytes forces a group split, which 214
bytes cannot reach. Both maximum-payload vectors —
`sizes/max_payload_nonzero_pattern` and `sizes/max_payload_all_zero` — are
exactly **216** wire bytes, demonstrating the bound at both extremes.

**A receiver needs one 215-byte encoded-block buffer**, plus the decode
destination (§13). No dynamic allocation, no growth, no fragmentation reassembly.

### 2.4 Encoding and decoding rules

Encoding: apply COBS to the complete logical frame (header + payload + CRC), then
append one `0x00`.

A decoder must reject an encoded block when:

- it contains a code byte of `0x00` (impossible in valid COBS);
- a group's code byte claims more bytes than the block holds;
- the block is longer than 215 bytes.

An **empty block** (two adjacent delimiters, or a delimiter on a freshly opened
link) is **consumed silently**. It is not an error and must not produce any
reply. An idle or just-opened line can legitimately carry a run of delimiters,
and answering each one would create an error storm. Vector
`framing/empty_block_delimiter_only`.

### 2.5 Receiver states: COLLECT and DROP_UNTIL_DELIMITER (finding A2)

The receiver is always in exactly one of two states.

| State | On a non-delimiter byte | On a delimiter |
|---|---|---|
| `COLLECT` | append to the block buffer; if occupancy would exceed 215, count one **oversize** event, discard the buffer and enter `DROP_UNTIL_DELIMITER` | if the buffer is empty, consume silently (empty block); otherwise decode and validate the block, then stay in `COLLECT` |
| `DROP_UNTIL_DELIMITER` | discard | **consume the delimiter** and return to `COLLECT` |

Two consequences are deliberate and pinned by vectors:

1. **A rejection decided at an already-consumed delimiter does not drop the next
   frame.** When a block fails CRC or structure, its terminating delimiter has
   already been consumed, so the receiver is in `COLLECT` for the next frame and
   must not discard it. Revision 1's "discard until the next delimiter" rule
   would have swallowed the following good frame. Vectors
   `framing/bad_crc_then_two_good` and `framing/bad_cobs_then_two_good` each
   require **two** successive good frames afterwards.
2. **An oversize run counts one event, not one per byte**, and the delimiter that
   ends it is consumed by the drop. Vectors `framing/oversize_no_delimiter`,
   `framing/oversize_then_delimiter_then_good` and
   `framing/endless_noise_bounded_sample` state the expected event count
   explicitly.

## 3. Integrity

### 3.1 Frozen parameters

**Algorithm: CRC-16/CCITT-FALSE**, catalogued as CRC-16/IBM-3740. All parameters
frozen, in standard catalogue form:

| Parameter | Value |
|---|---|
| width | 16 |
| polynomial | `0x1021` |
| initial value | `0xFFFF` |
| reflect input | false |
| reflect output | false |
| xor out | `0x0000` |
| **check** (over ASCII `"123456789"`) | **`0x29B1`** |

Several distinct CRC-16 variants share the `0x1021` polynomial and differ in
initial value and reflection, producing different results. **The parameter table
above, not the name, is the contract.** Both the generator and the independent
checker print the check value before doing anything else, and both refuse to run
if it does not reproduce. Source: CRC RevEng catalogue, 16-bit section.

### 3.2 Coverage and placement

The CRC covers **every byte of the logical frame except the CRC itself** — header
bytes 0..19 followed by the payload, in transmission order. It is appended as 2
bytes, **most significant byte first**, and is then COBS-encoded with everything
else. Computing it before encoding means the check protects the data the
application actually uses, independently of the framing layer.

### 3.3 What it is for, and what it is not (finding A1)

Detection of accidental corruption — line noise, a dropped byte, a marginal
cable. It is **not** authentication: any party that can write to the link can
compute a valid CRC.

**It is also not content identity.** A 16-bit CRC has 65536 values, so distinct
frames of equal length collide readily. The corpus carries two searched
collision pairs for this contract revision:

- `duplicate/run_start_crc_collision_a` / `_b`: two `RUN_START` frames with the
  same sequence and the same CRC that name **different recipes**. Under a
  CRC-equality duplicate rule the device would answer the cached `RUN_ACCEPTED`
  echoing the *first* recipe while the host believed the second was admitted.
- `duplicate/sample_crc_collision_a` / `_b`: the same defect device-to-host, with
  differing timestamp bytes.

Neither pair is asserted; both are found by search
(`derive.search_crc_collision`). No probability or Hamming-distance claim is made
anywhere in this contract, and none should be quoted from it.

### 3.4 Order of checks

Fixed, and load-bearing:

1. framing (COBS structure, block length)
2. **integrity (CRC)**
3. length consistency, version, reserved bits, known type
4. everything semantic (§7.1)

Integrity precedes every field check, so no corrupted field is ever acted on or
reported as a semantic error. Vector `reject/corrupted_session_byte` pins this: a
frame whose `session_id` was corrupted in transit is reported as `TE_INTEGRITY`,
**not** `TE_IDENTITY`, because the CRC fails first and the corrupted identity is
never trusted enough to compare — and, in this revision, no ERROR is sent for it
at all (§9.6).

The order also decides one non-obvious case. When corruption deletes the
delimiter between two frames, the merged block still decodes as COBS and its
length still lands inside 22..214, so the CRC is reached first and the local
class is `TE_INTEGRITY` rather than `TE_FRAMING`. Vector
`framing/deleted_delimiter`.

## 4. Frame layout

All multi-byte fields are **big-endian** (**P4**), matching the ADS1115's own
MSB-first register transfers (SBAS444E §7.5.2.1 write, §7.5.2.2 read) so that one
byte-order rule covers the whole firmware.

### 4.1 Header — 20 bytes, fixed

| Offset | Size | Field | Type | Rule |
|---:|---:|---|---|---|
| 0 | 1 | `ver` | u8 | Must be `0x01`. Any other value is `TE_VERSION`. |
| 1 | 1 | `type` | u8 | §5. Unassigned values are `TE_UNKNOWN_TYPE`. |
| 2 | 1 | `flags` | u8 | **All 8 bits reserved. Must be `0x00`.** §4.3 |
| 3 | 1 | `len` | u8 | Payload bytes only, `0..192`. §4.2 |
| 4 | 4 | `session_id` | u32 | Host-issued, non-zero. §7.1 |
| 8 | 4 | `boot_id` | u32 | Device boot epoch. `0` only in `HELLO`. §7.2 |
| 12 | 4 | `run_id` | u32 | Non-zero during a run, `0` outside one. §7.2 |
| 16 | 2 | `seq` | u16 | Per-direction counter, non-zero. §7.3 |
| **18** | **2** | **`reply_to_seq`** | **u16** | **New in revision 2.** §7.5 |
| 20 | `len` | payload | bytes | §5 |
| 20+`len` | 2 | `crc16` | u16 | §3 |

Offsets 0..17 are unchanged from revision 1; `reply_to_seq` is appended at offset
18 and the payload moves from offset 18 to offset 20 (finding A3, D22). Every
frame body and every CRC therefore changed, which is why the corpus was
regenerated rather than edited.

### 4.2 What `len` means, and rejecting impossible values

`len` counts **payload bytes only** — it excludes the header and the CRC. The
total logical frame is `20 + len + 2`.

A receiver must reject before copying anything:

1. `len > 192` → `TE_FRAMING`, decided on the length field alone.
2. `len != decoded_frame_length - 22` → `TE_FRAMING`.

Check 2 is possible because COBS yields the exact decoded length independently of
any field inside the frame. A corrupted or forged length is caught
**structurally**, and `len` is never used to size a copy from a buffer that may
not hold that many bytes. Vectors `reject/length_above_maximum`,
`reject/length_mismatch_too_long`, `reject/length_mismatch_too_short`,
`reject/frame_shorter_than_minimum`.

Additionally, each message type has an **exact** payload length (§5). A frame
whose `len` is internally consistent but wrong for its type passes the framing
layer and is rejected semantically with `TE_PAYLOAD`
(`LENGTH_WRONG_FOR_TYPE`). Scenario `payload/heartbeat_wrong_length`.

### 4.3 Reserved bits and unknown versions (P5)

`flags` bits 0–7 are all reserved and must be transmitted as zero. A receiver
seeing any non-zero bit discards the frame with local class `TE_RESERVED_BITS`
and makes no state change. Unknown `ver` is discarded with `TE_VERSION`.

Both are **strict**: reject, do not ignore-and-continue. Cost, stated: version-1
receivers cannot tolerate a future version-2 extension; a mixed-version pair
refuses to interoperate rather than partially interoperating.

That is the intended behaviour for a *measurement instrument*. A receiver that
ignored a flag it did not understand could silently discard a modifier that
changed the meaning of a result, and a record produced that way would be wrong
while looking correct. Forward compatibility, if ever needed, comes from a new
`ver` and an explicit capability exchange, not from lenient parsing.

### 4.4 No packed struct as a wire format

The layout above is the contract. Implementations must serialise field by field
with explicit shifts and masks. Casting a C `struct` over a receive buffer is
**forbidden**: it depends on the compiler's padding, alignment and endianness,
none of which is part of this contract, and it would silently differ between the
MSPM0 and ESP32 builds that are required to share behaviour.

## 5. Message catalogue

Direction: **H→D** host to device, **D→H** device to host. Payload lengths are
**exact**, not maxima. A receiver rejects a frame whose type belongs to the other
direction with `TE_UNKNOWN_TYPE` (`WRONG_DIRECTION`).

| `type` | Name | Dir | Payload | Meaning |
|---:|---|---|---:|---|
| `0x01` | `HELLO` | H→D | 8 | Open a session, propose protocol range |
| `0x02` | `HELLO_ACK` | D→H | 56 | Device identity and capabilities |
| `0x03` | `SELFTEST_REQ` | H→D | 0 | Request fixture selftest |
| `0x04` | `SELFTEST_RESULT` | D→H | 9 | Fixture selftest outcome |
| `0x05` | `RUN_START` | H→D | 56 | Begin one run under a named profile |
| `0x06` | `RUN_ACCEPTED` | D→H | 11 | Run admitted |
| `0x07` | `SAMPLE` | D→H | **20** | One successful channel result |
| `0x08` | `RUN_COMPLETE` | D→H | 12 | Terminal run report |
| `0x09` | `HEARTBEAT` | H→D | 0 | Liveness probe |
| `0x0A` | `HEARTBEAT_ACK` | D→H | 5 | Liveness answer |
| `0x0B` | `ABORT` | H→D | 1 | Host-requested termination or selftest cancellation |
| `0x0C` | `ABORTED` | D→H | 4 | Termination confirmed |
| `0x0D` | `ERROR` | D→H | 6 | Rejection report, only when response-eligible (§9.6) |
| `0x0E` | `STATS_REQ` | H→D | 0 | Diagnostic snapshot request |
| `0x0F` | `STATS_RESULT` | D→H | **72** | 18 boot-local counters |

`0x0E`/`0x0F` are new in revision 2 (finding A9, V8 promoted). `SAMPLE` grew from
16 to 20 bytes. Every type appears at least once in the corpus and
`verify_vectors.py` asserts that all 15 are exercised.

### 5.1 `HELLO` (8)

| Off | Size | Field | Valid values |
|---:|---:|---|---|
| 0 | 2 | `proto_min` | must be 1 |
| 2 | 2 | `proto_max` | must be 1, and `>= proto_min` |
| 4 | 4 | `host_nonce` | non-zero, fresh per HELLO |

`boot_id` in the header is `0` here and **only** here, because the host does not
yet know it (§7.2). A `HELLO` with a non-zero `boot_id` is `TE_IDENTITY`
(`NONZERO_BOOT_IN_HELLO`); scenario `identity/hello_nonzero_boot_rejected`.

### 5.2 `HELLO_ACK` (56)

| Off | Size | Field | Valid values |
|---:|---:|---|---|
| 0 | 2 | `proto_selected` | must be 1 |
| 2 | 4 | `host_nonce` echo | must equal the HELLO's nonce |
| 6 | 16 | `device_label` | printable ASCII, NUL-padded, locally assigned (§7.6) |
| 22 | 4 | `capability_flags` | §5.2.1; bits 5..31 reserved, must be 0 |
| 26 | 8 | `firmware_build_id` | opaque lookup prefix (§6.2) |
| 34 | 8 | `driver_source_id` | opaque lookup prefix (§6.2) |
| 42 | 2 | `fixture_revision` | `0x0000` = none declared |
| 44 | 1 | `hw_uid_kind` | `0` none, `1` vendor unique ID; other values rejected |
| 45 | 8 | `hw_uid` | all zero when `hw_uid_kind = 0` |
| 53 | 2 | `max_payload` | must be 192 |
| 55 | 1 | `max_channels` | 1..4 |

#### 5.2.1 `capability_flags`

| Bit | Name | Meaning |
|---:|---|---|
| 0 | `CAP_SINGLE_SHOT` | single-shot acquisition implemented |
| 1 | `CAP_CONTINUOUS` | continuous mode implemented |
| 2 | `CAP_ALERT_RDY` | ALERT/RDY line wired and usable |
| 3 | `CAP_AUTOMATED_POWER` | firmware can switch DUT power |
| 4 | `CAP_FIXTURE_SELFTEST` | a real fixture selftest exists |
| 5–31 | reserved | must be 0 |

**`CAP_AUTOMATED_POWER` must be 0 on manual-power hardware.** moduleate.md §3
makes power-off a *circuit* property for v1.1, and AGENTS.md forbids a stubbed
power-control method on manual-power hardware. Setting this bit is a claim about
a built and measured circuit (T09), not a firmware feature flag.

Likewise **`CAP_FIXTURE_SELFTEST` must be 0 until T07 delivers a real fixture.**
A host that sees a reserved capability bit set refuses to bind the session
(scenario `payload/capability_reserved_rejected`): a capability word it does not
fully understand could describe a device that switches DUT power.

### 5.3 `SELFTEST_REQ` (0) and `SELFTEST_RESULT` (9)

| Off | Size | Field | Valid values |
|---:|---:|---|---|
| 0 | 1 | `overall` | `0` NOT_SUPPORTED, `1` PASS, `2` FAIL, `3` NOT_PERFORMED; others rejected |
| 1 | 2 | `checks_attempted` | 0..65535 |
| 3 | 2 | `checks_passed` | `<= checks_attempted` |
| 5 | 4 | `detail_flags` | opaque bitfield, no reserved bits defined |

**No command may simulate a fixture selftest.** Until T07 exists, the only honest
value is `0` NOT_SUPPORTED. Values `0`, `2` and `3` all block a normal
`RUN_START` (§10.3). An absent selftest is never treated as a passed one, and an
`overall` value outside the enumeration is rejected rather than filed as "not a
PASS" (scenario `payload/enum_out_of_range_rejected`).

### 5.4 `RUN_START` (56)

| Off | Size | Field | Valid values |
|---:|---:|---|---|
| 0 | 32 | `recipe_sha256` | full SHA-256 of the canonical host recipe |
| 32 | 1 | `channel_count` | must match the named profile |
| 33 | 1 | `rate_code` | ADS1115 `DR[2:0]`, must match the profile |
| 34 | 1 | `pga_code` | ADS1115 `PGA[2:0]`, must match the profile |
| 35 | 1 | `mode_code` | `0` continuous, `1` single-shot; must match the profile |
| 36 | 1 | `addr7` | expected 7-bit ADC address; must match the profile |
| 37 | 4 | `conversion_deadline_us` | must match the profile |
| 41 | 4 | `transaction_deadline_us` | must match the profile |
| 45 | 4 | `run_deadline_ms` | must match the profile |
| 49 | 2 | `heartbeat_period_ms` | must match the profile |
| 51 | 1 | `missed_heartbeat_limit` | must match the profile |
| 52 | 1 | `profile_id` | §8; only `0x01` is enabled |
| 53 | 3 | reserved | must be `00 00 00` |

The device validates the **complete named profile**, field by field, before
admitting a run, and never substitutes a default for a mismatch. The driver's
`ads1115_project_gain_check()` checks gain only and is explicitly insufficient
(D17); profile validation belongs here and in T04/T06.

### 5.5 `RUN_ACCEPTED` (11)

| Off | Size | Field | Valid values |
|---:|---:|---|---|
| 0 | 8 | first 8 bytes of `recipe_sha256`, echoed | must equal the request's prefix |
| 8 | 1 | `channel_count` accepted | must equal the request's value |
| 9 | 2 | reserved | must be `00 00` |

The echo is a **bounded consistency check**, not proof of collision-free
identity: 8 bytes cannot identify a recipe. The host retains the full recipe hash
(§15).

### 5.6 `SAMPLE` (20)

| Off | Size | Field | Valid values |
|---:|---:|---|---|
| 0 | 1 | `channel_index` | `0..3` for profile 1 |
| 1 | 1 | `sample_index` | `0` for profile 1 |
| 2 | 2 | `raw_code` | **signed** two's complement, big-endian; full range |
| 4 | 2 | `config_readback` | Config register as read back |
| 6 | 4 | `t_start_us` | device monotonic, before the checked start |
| 10 | 4 | `t_ready_us` | device monotonic, **observed** readiness |
| 14 | 1 | `driver_status_wire` | **must be `0x00` `DS_OK`** |
| 15 | 1 | reserved | must be `0x00` |
| **16** | **4** | **`t_result_us`** | **New in revision 2**: after the result read |

Offsets 0..15 are unchanged from revision 1; `t_result_us` is appended at offset
16 (finding A9).

**A `SAMPLE` exists only for a successful conversion** (finding A6), so
`driver_status_wire` can only ever be `DS_OK`. The field is retained for layout
stability and validated as exactly `0x00`; any other value makes the frame
`TE_PAYLOAD` and the sample is not stored and cannot help satisfy the required
channel set. Failures terminate the run and report through `RUN_COMPLETE`
instead, with no fabricated sample data. Scenarios
`payload/sample_non_ok_status_rejected`, `lifecycle/failure_emits_no_sample`.

`raw_code` is the **raw ADC code**, never a voltage. Conversion to volts is the
host's job with its own references and bounds (K2); a device-side voltage would
imply a calibration that does not exist. Negative codes are legitimate: SBAS444E
§7.5.4 gives binary two's complement with +FS -> 7FFFh, and single-ended
readings can be slightly negative near 0 V because of device offset, so a
receiver must not treat a negative code as an error. Corpus
group `byte_order` pins `0x7FFF`, `0x8000`, `0xFFFF`, `0x0001`, `0x0000` and the
swap discriminator `0x1234`.

`config_readback` lets the host verify the device configured the channel it
reported, which is what makes a wrong-channel firmware defect visible. For
profile 1 the expected values, derived field by field from SBAS444E Table 8-3 as
exposed by `driver/include/ads1115.h`, are `0xC383`, `0xD383`, `0xE383`, `0xF383`
for channels 0..3, compared under the driver's `ADS1115_CONFIG_STABLE_MASK`
(`0x7FFF`) because bit 15 is device status. These are arithmetic on a published
register map, **not** a readback observed from any device.

**No timestamp field has an "unknown" sentinel.** Zero is a legitimate
free-running counter value and must never be read as missing data (scenario
`timing/zero_timestamp_is_a_value`).

### 5.7 `RUN_COMPLETE` (12)

| Off | Size | Field | Valid values |
|---:|---:|---|---|
| 0 | 1 | `terminal_outcome` | §9.5; `0` is invalid and rejected |
| 1 | 1 | `samples_expected` | 1..4 for profile 1 |
| 2 | 1 | `samples_sent` | `<= samples_expected` |
| 3 | 1 | `driver_status_wire` | **first observed non-OK** status, or `DS_OK` |
| 4 | 4 | `run_elapsed_us` | device monotonic difference |
| 8 | 2 | `missed_heartbeats` | 0..65535 |
| 10 | 2 | reserved | must be `00 00` |

Offset 0 carried a lifecycle state in revision 1; it now carries a **terminal
outcome**, a separate enumeration (finding A6, §9.5), so a device state name can
never double as a run result.

Offset 3 carried a "worst status" in revision 1. There is no defined order over
the driver statuses, so it now carries the **first observed non-OK** status.

**Receiving this frame is not a successful run.** The host must independently
hold the complete set of valid samples, keyed as in §10.5, and the counts and
outcome and DS_OK driver status must agree with that set. An already terminal
run cannot revive. Run wall-time supervision produces TO_FAILED with the first
actual driver failure, or DS_OK if none occurred; it never invents a driver timeout. Scenarios
`payload/completion_disagrees_with_collected_samples`,
`lifecycle/incomplete_channel_set_is_not_completed`.

Per D37, a driver failure or run-supervisor expiry first requests cancellation,
then has a 1000 ms failure-diagnostic budget beginning at that trigger. Only an
actual matching cancellation callback carrying explicit injected
`run_elapsed_us` and `missed_heartbeats` may prepare this `RUN_COMPLETE
TO_FAILED`. Its TX completion is inside the same budget. Driver failure and
run-wall expiry release to `RS_READY` only after that TX completion; host-loss
releases locally in `RS_FAULT`. Epoch loss, exhausted capacity, cancellation
expiry or TX expiry sends no frame and never creates a success outcome.

### 5.8 `HEARTBEAT` (0) and `HEARTBEAT_ACK` (5)

| Off | Size | Field | Valid values |
|---:|---:|---|---|
| 0 | 1 | `device_run_state` | §9.4 |
| 1 | 4 | `device_uptime_us` | device monotonic |

### 5.9 `ABORT` (1) and `ABORTED` (4)

`ABORT`: `reason_code` u8 (opaque, host-defined). `ABORTED`: `reason_code` echo
u8, `terminal_outcome` u8, `driver_status_wire` u8, reserved u8 (must be 0).

`ABORT` requests an orderly stop. It is **not** a fault-injection command, a
power command or a reset command. No message in this protocol triggers an
unreviewed fault; the F1–F10 scenarios of moduleate.md §6 are physical procedures
performed by a human. A manual-power abort stops acquisition; it cannot claim
that any rail was shut down.

`ABORT` has exactly two legal uses, distinguished by `run_id` (§10.4):

- `run_id` = the active run → stop that run;
- `run_id` = 0 **while the device is in `RS_SELFTEST`** → cancel the selftest.

`run_id` = 0 in any other state is `TE_STATE` (`NO_ACTIVE_RUN`), never an
invented cancellation. Scenario `lifecycle/abort_run_id_zero_when_quiescent`.

### 5.10 `ERROR` (6)

| Off | Size | Field | Valid values |
|---:|---:|---|---|
| 0 | 1 | `error_class` | §9.2; only wire-eligible classes appear here |
| 1 | 1 | `error_detail` | §9.3, class-local namespace; unknown values rejected |
| 2 | 1 | `offending_type` | the rejected request's type |
| 3 | 1 | reserved | must be `0x00` |
| 4 | 2 | `offending_seq` | the rejected request's sequence, equal to `reply_to_seq` |

`ERROR` never changes run state by itself, is never sent in reply to an empty
block, to another `ERROR` or to any device-to-host type, and is sent **only** for
a response-eligible frame (§9.6). `offending_type` and `offending_seq` are
therefore always trusted values taken from a frame that passed every structural
and identity check. An `ERROR` correlates to an offending request of any type,
not to the admitting `RUN_START`; an `ERROR` the host cannot correlate to an
outstanding request is ignored and counted.

### 5.11 `STATS_REQ` (0) and `STATS_RESULT` (72)

Specified in §12.

## 6. Payload identity fields

### 6.1 Labels versus serial numbers

`device_label` is a **locally assigned** identifier such as `BENCH-MSPM0-A`, applied by a
human during intake (T05). It identifies the **fixture controller**, not the
replaceable ADS1115 DUT. T04 separately binds a human-assigned DUT label and a
fixture/reference worksheet to each recipe and run.

`hw_uid` is the separate field for a real vendor unique ID, and it is absent
(`hw_uid_kind = 0`, all zero) until a human confirms the received silicon exposes
one (**Q02**). A random value must never be generated to fill it — K0 forbids
exactly that. **The ADS1115 is not claimed to expose a UID**: the vendor register
map (SBAS444E §8.1, Table 8-1) provides exactly four registers -- Conversion,
Config, Lo_thresh and Hi_thresh -- and no UID register.

### 6.2 Build identifiers are lookup prefixes, not identities

`firmware_build_id` and `driver_source_id` are the **first 8 bytes** of full
SHA-256 values recorded in a build manifest that the host holds. Eight bytes
cannot identify a build; they are a lookup key.

- An **unknown** prefix — no manifest entry matches — cannot support a PASS.
- An **ambiguous** prefix — more than one manifest entry matches — cannot support
  a PASS either.

The same applies to the 8-byte recipe echo in `RUN_ACCEPTED` (§5.5). The host
retains the full recipe, build and driver-source hashes in the run record (§15).
The accepted T03-ID lookup/schema is documented in docs/build-identity.md;
T06 populates actual build pairs and T04 stores resolved identities; this
contract fixes only what travels on the wire and what the absence of a match
means.

## 7. Identity, sequence and correlation

Each identity answers a different question.

| Identity | Width | Source | Bounds and validation |
|---|---|---|---|
| `session_id` | u32 | Host, fresh per connection | Non-zero; device binds it at `HELLO` and rejects every other value |
| `boot_id` | u32 | Device, fresh per boot | Non-zero after boot; host echoes it in every frame after `HELLO_ACK` |
| `run_id` | u32 | Host, fresh per run | Non-zero and strictly increasing within a session; `0` outside a run |
| `seq` | u16 | Both, per direction | Non-zero; strictly increasing 1..65535, **no wrap** |
| `reply_to_seq` | u16 | Both, per frame | `0` in host requests; the correlated sequence in device responses |
| `host_nonce` | u32 | Host, per HELLO | Non-zero; echoed in `HELLO_ACK` |

### 7.1 Validation and dispatch precedence (finding A5)

One order, applied to every received frame, and pinned by discriminating
vectors and scenarios. Steps 1–4 are the framing and header layer of §3.4;
everything below it is semantic.

| # | Check | Failure class | Wire answer? |
|---:|---|---|---|
| 1 | COBS structure, block length, decoded length | `TE_FRAMING` | never |
| 2 | CRC | `TE_INTEGRITY` | never |
| 3 | `len` consistency, `ver`, `flags` | `TE_FRAMING` / `TE_VERSION` / `TE_RESERVED_BITS` | never |
| 4 | known type, correct direction | `TE_UNKNOWN_TYPE` | never |
| 5 | `seq != 0` | `TE_SEQUENCE` | never |
| 6 | **session**: unbound ⇒ only `HELLO`; bound ⇒ `session_id` must match, except fresh HELLO to a quiescent device | `TE_STATE` / `TE_IDENTITY` | never |
| 7 | **boot**: `HELLO` must carry 0, everything else the current epoch | `TE_IDENTITY` | never |
| 8 | sequence ordering, exact-duplicate cache, gap accounting | `TE_SEQUENCE` | never |
| 9 | `reply_to_seq` must be 0 in a host request | `TE_PAYLOAD` | yes |
| 10 | exact payload length for the type | `TE_PAYLOAD` | yes |
| 11 | payload field validation (enums, reserved, profile) | `TE_PAYLOAD` | yes |
| 12 | **run identity** for run-scoped commands | `TE_IDENTITY` | yes |
| 13 | state legality and quiescence | `TE_STATE` | yes |
| 14 | resources | `TE_RESOURCE` | yes |

A fresh HELLO with a different nonzero session ID may bind only when quiescent
and with a valid epoch; its sequence is scoped to the new session, never compared
to the old session high-water mark. The new HELLO_ACK starts TX sequence 1. During
live work the existing foreign-session rejection remains unchanged.

Session is compared **before** boot, so stale foreign traffic can never overwrite
the host binding or abort another owner's run (scenario
`identity/different_session_old_boot`). Payload validation precedes state
legality, so a malformed frame is never reported as a state error — a frame whose
payload is malformed may not be the message it appears to be.

The consequence of steps 6–7 versus 12 is deliberate: a **session or boot**
mismatch is foreign traffic and is never answered, while a **run** mismatch from
the bound owner is answered, because the legitimate owner named the wrong run.

### 7.2 Boot epoch: what a reset does and does not prove (finding A4)

The device generates a fresh non-zero `boot_id` at every boot, **before** it
accepts any frame. `HELLO` is the only message permitted to carry `boot_id = 0`,
because the host cannot know the epoch yet; every other host frame carries the
value learned from `HELLO_ACK`.

**Guaranteed.** Once an epoch change is *observed* — the host receives any frame
carrying a different `boot_id`, or completes a fresh handshake reporting one —
the run bound to the old epoch is ABORTED and can never be recorded as PASS. No
frame arriving afterwards can revive it, including a genuine completion of the
original run. Completing a run requires an unbroken
(`session_id`, `boot_id`, `run_id`) triple across `RUN_START`, every `SAMPLE` and
`RUN_COMPLETE`.

**Not guaranteed, and revision 1 claimed it.** Revision 1 step 5 said a reply
buffered from before a reset "carries the old `boot_id`, so the host rejects it
as belonging to a dead epoch". That is false: until the host has *learned* a new
epoch, a buffered pre-reset reply still matches the epoch the host has bound, and
is accepted. Therefore:

- receipt of a completion does **not** prove the device is currently alive;
- receipt of a completion does **not** prove no reset happened after acquisition
  finished;
- only an **observed** epoch change establishes a reset, and an unobserved reset
  cannot be inferred from buffered bytes.

Scenarios `epoch/observed_change_aborts_run`,
`epoch/buffered_old_reply_after_change` and
`epoch/completion_received_before_unobserved_reset` state all three, the last of
them existing specifically to record the limitation rather than hide it.

**Platform precondition.** The device platform must supply a boot-epoch provider
that yields a fresh non-zero value before any frame is accepted. If none is
available, the protocol session stays disabled: **no `HELLO_ACK`, and no `ERROR`
carrying `boot_id = 0` or an invented boot identity.** The resource failure is
surfaced through the device's local diagnostic interface; the host observes a
handshake timeout and must not infer its cause from silence. If epoch validity is
lost during a session, the session is invalidated rather than continuing to issue
frames under a known-invalid identity. Scenarios
`epoch/absent_provider_blocks_session`, `epoch/lost_mid_session_invalidates`.

Whether the actual MSPM0 can supply such a value, and over what retention and
replay horizon, is **Q18** and is unresolved. A stable UID is not fresh, retained
RAM may not survive power loss, a sampled timer is not demonstrated unique, and a
host echo alone cannot prove an unobserved reset. Native tests inject opaque
epochs; that is software evidence and does not discharge Q18.

### 7.3 Sequences are finite and do not wrap (finding A7, P9)

Each direction of each session numbers its transmissions **1, 2, 3, … 65535,
strictly increasing, with no wrap**. Zero is reserved for "none".

| Relation to the last accepted sequence | Meaning | Action |
|---|---|---|
| greater | new | accept; count `seq - last - 1` sequence gaps |
| equal, **complete logical bytes identical** | exact retransmission | serve from the cache (§7.4); count `duplicate` |
| equal, bytes differ | replay or forgery | reject `TE_SEQUENCE`; count `replay` |
| less | stale | reject `TE_SEQUENCE`; count `replay` |
| zero | illegal | reject `TE_SEQUENCE` |

Revision 1 used a wrapping counter with a half-range "newer" comparison. A
half-range comparison cannot prove indefinite freshness; a finite session can.
Vector-level consequence: the revision-1 vector asserting that `0x0001` after
`0xFFFF` is newer is **replaced** by scenario `sequence/no_wrap_after_65535`,
which requires rejection.

Gaps are permitted because corruption can lose a frame. **An observed gap counts
missing frames; it is not proof of the physical cause of their absence.**

**R2 accounting clarification (D48):** for an attributable fresh device RX,
"last accepted sequence" in the historical table above means the D36 receive
high-water mark. Record its gap count when that mark advances, even if later
semantic validation rejects the request or D43 cannot reserve its mandatory
response. The gap is a receive observation, not command acceptance. A retry at
or below the new high-water mark cannot count the same gap again. Wrong-direction,
foreign-session, wrong-epoch and recovery-discarded traffic does not advance
either value. The table's "accept" action for a greater sequence does not waive
later semantic or response-reservation gates.

**Exhaustion.** An endpoint that has sent sequence 65535 has sent its last frame
of the session. It performs a local terminal invalidation: it does **not** wrap,
and it cannot transmit an error about the exhaustion, because that would need a
sequence. The peer observes silence and uses its own supervision timeout; it
cannot infer the cause. Hosts should reconnect in a quiescent state well before
exhaustion; exhaustion during a run aborts the run. Scenario
`sequence/tx_exhaustion_blocks_error_reply`.

### 7.4 The bounded duplicate cache (finding A1)

**Owner:** the device's receive path. **Capacity:** exactly one entry.
**Contents:** the complete validated logical bytes of the last accepted host
command, together with the exact response bytes emitted for it (or a marker that
none was). **Lifetime:** the session. Binding a session clears it, along with the
recorded selftest outcome, the correlation state and the run/sequence state; it
does **not** clear boot-local diagnostic counters.

Rules:

- A duplicate is established by **exact equality of the complete validated
  logical bytes**, never by CRC or hash equality (§3.3).
- Serving a duplicate re-sends the stored response **verbatim, including its
  original sequence number**, so it consumes no transmit sequence, starts no
  acquisition and renews no deadline. Scenario
  `response/cached_reply_consumes_no_sequence`.
- A command older than the single cached entry is **rejected, not re-executed**.
  Scenario `duplicate/stale_outside_cache_rejected`.
- This holds after a run terminates: an exact duplicate `RUN_START` replays the
  cached `RUN_ACCEPTED` and starts no second acquisition. Scenario
  `duplicate/run_start_after_terminal_no_reexecution`.

**The host's duplicate rule is different and defined separately** (finding A3).
The host never answers a device reply, so it has no response cache: an exact
duplicate is counted and dropped, a same-sequence differing frame is rejected as
a replay, and an older sequence is rejected as stale. Scenario
`duplicate/host_same_crc_different_bytes_rejected`.

### 7.5 Correlation (finding A3)

Independent per-direction sequence numbers cannot say which request a reply
answers, and the `HELLO` nonce helps only the handshake. `reply_to_seq` closes
this.

| Frame | `reply_to_seq` carries |
|---|---|
| every host request | `0` |
| `HELLO_ACK`, `SELFTEST_RESULT`, `RUN_ACCEPTED`, `HEARTBEAT_ACK`, `ABORTED`, `STATS_RESULT` | the exact sequence of the request it answers |
| `SAMPLE`, `RUN_COMPLETE` | the sequence of the **admitting `RUN_START`** |
| `ERROR` | the sequence of the offending request, equal to `offending_seq` |

Rules that follow:

- A response whose correlation matches no outstanding request is ignored and
  counted. A response correlated to request *n* **cannot** satisfy request *n+1*
  — the case that motivated this field. Scenario
  `correlation/delayed_ack_cannot_satisfy_next`.
- A response arriving at or after its request's deadline is rejected as late and
  is never accepted retroactively (§11.2). Scenario
  `correlation/late_reply_never_accepted`.
- A device response carrying `reply_to_seq = 0` is unsolicited and is ignored.
  Scenario `correlation/unsolicited_reply_ignored`.
- A host request carrying a non-zero `reply_to_seq` is `TE_PAYLOAD`
  (`CORRELATION_FIELD_ILLEGAL`). Scenario
  `payload/host_request_correlation_field_illegal`.
- The host processes replies locally. It never answers a device reply with a
  cached response of its own.

## 8. Profiles

`profile_id` in `RUN_START` names the complete configuration. A device rejects a
profile it does not implement with `TE_PAYLOAD`; it never substitutes a default.

| ID | Name | Status in this revision |
|---:|---|---|
| `0x01` | `PROFILE_BENCH_DC_V1` | **the only enabled profile** |
| `0x02` | `PROFILE_CONTROLLER_V1` | reserved; rejected `PROFILE_UNSUPPORTED` |
| `0x03` | `PROFILE_RATE_SWEEP_V1` | reserved; rejected `PROFILE_UNSUPPORTED` |
| `0x00`, `0x04`–`0xFF` | unassigned | rejected `PROFILE_UNSUPPORTED` |

### 8.1 `PROFILE_BENCH_DC_V1`, field by field

Every field is exact. Any mismatch is `TE_PAYLOAD`
(`PROFILE_FIELD_MISMATCH`).

| Field | Required value | Source of the value |
|---|---:|---|
| `channel_count` | 4 | four single-ended channels, moduleate.md §4 |
| `rate_code` | **4** | `ADS1115_DR_128SPS`, DR = `100b`, 128 SPS — SBAS444E Table 8-3 via `driver/include/ads1115.h` |
| `pga_code` | **1** | `ADS1115_PGA_4_096V`, PGA = `001b`, ±4.096 V — same source |
| `mode_code` | **1** | `ADS1115_MODE_SINGLE_SHOT`, MODE = 1 — same source |
| `addr7` | **0x48** | ADDR→GND, SBAS444E §7.5.1.1, Table 7-2 |
| `conversion_deadline_us` | **25625** | K6 formula `ceil(2 000 000 / rate) + 10 000` at 128 SPS |
| `transaction_deadline_us` | **20000** | K6 I²C transaction target, 20 ms |
| `run_deadline_ms` | **30000** | K6 normal-run target |
| `heartbeat_period_ms` | **1000** | K6 heartbeat target |
| `missed_heartbeat_limit` | **3** | K6 |

Every one of these is a **provisional engineering target to verify on hardware**,
not a measured figure. None was derived from a baud rate, and none implies one.

**On the address.** D13 has the driver accept all four ADDR-strap addresses
`0x48`–`0x4B`, deliberately refusing to hard-code one, because the strap on the
received breakouts is an unopened hardware question. Profile 1 is the narrower
*configuration* and requires `0x48`. There is no factual conflict: `0x48` is
required by this profile, not claimed to have been observed on any board. If
intake (Q02/Q04) finds a different strap, profile 1 is unusable until a reviewed
configuration or profile revision — never a silent widening or an address scan.
Scenario `payload/profile_field_mismatch_address`.

### 8.2 Why profiles 2 and 3 are reserved rather than defined

Listing a profile ID does not define its payload, schedule or timing contract.
`PROFILE_RATE_SWEEP_V1` would require `CAP_ALERT_RDY`, which requires a
physically wired and reviewed ALERT line (**Q04**); moduleate.md §6 states that
polling-only operation must not silently bypass the F6/F7 ALERT scenarios, so a
device without the capability must reject the profile rather than approximate it
by polling. The single-shot driver helper cannot satisfy that timing, and
counting polls is not a ready-edge measurement (D16).

Reserving them **defers their serial extension; it does not cancel T10 or T11**,
and the BLE controller work does not require pretending to use this bench
protocol.

## 9. Status namespaces

Five namespaces, deliberately separate. A value from one must never be printed or
stored as another.

### 9.1 `driver_status_wire` — what the ADS1115 driver returned

**Never serialise the C enum.** The mapping below is the contract; an
implementation uses an explicit table, not a cast. The values happen to coincide
with today's C values, which is precisely why a cast is dangerous: it would keep
working until someone renumbered the enum, and then silently corrupt every stored
record.

| Wire | Name | C constant (informative) |
|---:|---|---|
| `0x00` | `DS_OK` | `ADS1115_OK` |
| `0x01` | `DS_ARG` | `ADS1115_ERR_ARG` |
| `0x02` | `DS_UNSUPPORTED` | `ADS1115_ERR_UNSUPPORTED` |
| `0x03` | `DS_NACK` | `ADS1115_ERR_NACK` |
| `0x04` | `DS_SHORT_TRANSFER` | `ADS1115_ERR_SHORT_TRANSFER` |
| `0x05` | `DS_BUS` | `ADS1115_ERR_BUS` |
| `0x06` | `DS_TIMEOUT` | `ADS1115_ERR_TIMEOUT` |
| `0x07` | `DS_CONFIG_MISMATCH` | `ADS1115_ERR_CONFIG_MISMATCH` |
| `0x08` | `DS_CLOCK` | `ADS1115_ERR_CLOCK` |
| `0x09` | `DS_POLL_LIMIT` | `ADS1115_ERR_POLL_LIMIT` |
| `0x0A` | `DS_BUSY` | `ADS1115_ERR_BUSY` |
| `0xFF` | `DS_UNMAPPED` | any value the table does not cover |

`DS_UNMAPPED` is the fail-closed catch-all: an unrecognised driver status is
transmitted as `0xFF` and **must never be recorded as success**.

`DS_CLOCK`, `DS_POLL_LIMIT` and `DS_BUSY` carry the meanings fixed by D16:
`DS_CLOCK` means the poll guard was exhausted with **zero** observed elapsed
time; `DS_POLL_LIMIT` means it was exhausted with non-zero elapsed time below the
deadline; `DS_BUSY` means a checked start found the device already converting or
in continuous mode and **no configuration was written**.

### 9.2 `error_class` — transport and protocol rejection

Exactly eleven classes. The list is closed: the STATS payload (§12) reserves one
u32 counter per class, so adding a class is a payload revision, not a tweak.

| Value | Name | Raised when |
|---:|---|---|
| `0x01` | `TE_FRAMING` | COBS structure, block size, or `len` inconsistency |
| `0x02` | `TE_INTEGRITY` | CRC mismatch |
| `0x03` | `TE_VERSION` | unknown `ver` |
| `0x04` | `TE_RESERVED_BITS` | non-zero reserved bit |
| `0x05` | `TE_UNKNOWN_TYPE` | unassigned `type`, or a type from the wrong direction |
| `0x06` | `TE_IDENTITY` | wrong session, boot or run |
| `0x07` | `TE_SEQUENCE` | replay, stale, zero or mis-correlated sequence |
| `0x08` | `TE_STATE` | message not legal in the current state, or the endpoint is not quiescent |
| `0x09` | `TE_PAYLOAD` | wrong payload length or content for the type |
| `0x0A` | `TE_RESOURCE` | already running, no capacity, **or no boot epoch available** |
| `0x0B` | `TE_DEADLINE` | partial-frame expiry, response deadline, run or selftest expiry |

### 9.3 `error_detail` — a class-local namespace

`error_detail` is scoped to its class: the same numeric value means different
things under different classes. `0x00` is `DETAIL_NONE` for every class. **A
received value outside its class's namespace is rejected**, not logged as a
recognised cause (scenario `payload/error_detail_unknown_rejected`).

| Class | Details |
|---|---|
| `TE_FRAMING` | 1 `COBS_STRUCTURE`, 2 `BLOCK_OVERSIZE`, 3 `LEN_ABOVE_MAX`, 4 `LEN_MISMATCH`, 5 `SHORT_FRAME` |
| `TE_INTEGRITY` | 1 `CRC_MISMATCH` |
| `TE_VERSION` | 1 `UNKNOWN_VERSION` |
| `TE_RESERVED_BITS` | 1 `HEADER_FLAGS`, 2 `PAYLOAD_RESERVED` |
| `TE_UNKNOWN_TYPE` | 1 `UNASSIGNED_TYPE`, 2 `WRONG_DIRECTION` |
| `TE_IDENTITY` | 1 `SESSION_MISMATCH`, 2 `BOOT_MISMATCH`, 3 `RUN_MISMATCH`, 4 `ZERO_IDENTITY_ILLEGAL`, 5 `NONZERO_BOOT_IN_HELLO` |
| `TE_SEQUENCE` | 1 `NOT_INCREASING`, 2 `DUPLICATE_DIFFERENT_BYTES`, 3 `ZERO_SEQ`, 4 `CORRELATION_MISMATCH`, 5 `TX_EXHAUSTED` |
| `TE_STATE` | 1 `NOT_LEGAL_IN_STATE`, 2 `NOT_QUIESCENT`, 3 `NO_ACTIVE_RUN`, 4 `SELFTEST_NOT_PASSED` |
| `TE_PAYLOAD` | 1 `LENGTH_WRONG_FOR_TYPE`, 2 `RESERVED_NONZERO`, 3 `ENUM_OUT_OF_RANGE`, 4 `PROFILE_UNSUPPORTED`, 5 `PROFILE_FIELD_MISMATCH`, 6 `CHANNEL_SET_INVALID`, 7 `CORRELATION_FIELD_ILLEGAL` |
| `TE_RESOURCE` | **1 `EPOCH_UNAVAILABLE`**, 2 `RUN_ALREADY_ACTIVE`, 3 `TX_SEQUENCE_EXHAUSTED`, 4 `NO_RESPONSE_CAPACITY` |
| `TE_DEADLINE` | 1 `PARTIAL_FRAME_EXPIRY`, 2 `RESPONSE_DEADLINE`, 3 `RUN_DEADLINE`, 4 `HOST_LOSS`, 5 `SELFTEST_EXPIRY` |

`TE_RESOURCE` / `EPOCH_UNAVAILABLE` is an **explicit namespace choice**, not a
value read from any hardware error register, and it is a **local** diagnosis
only: with no epoch there is no identity under which to transmit it (§7.2).

### 9.4 Run state — where the device is

| Value | Name | Quiescent? |
|---:|---|---|
| `0x00` | `RS_IDLE` | yes (unbound) |
| `0x01` | `RS_SESSION` | yes |
| `0x02` | `RS_READY` | yes |
| `0x03` | `RS_RUNNING` | **no** |
| `0x04` | `RS_COMPLETING` | **no** |
| `0x05` | `RS_ABORTING` | **no** |
| `0x06` | `RS_FAULT` | only with no outstanding work |
| `0x07` | **`RS_SELFTEST`** | **no** |

`RS_SELFTEST` is new in revision 2 (RQ06, D30). **Quiescence** is the precondition
for binding a session, admitting a run, starting a selftest and serving a
diagnostic snapshot. `RS_FAULT` is the only state whose quiescence depends on
something other than its name: a fault with a callback still outstanding is not
quiescent and refuses all of the above (scenarios
`identity/fault_non_quiescent_refuses_hello`,
`stats/refused_in_non_quiescent_fault`).

### 9.5 Terminal outcome — how a run ended

| Value | Name |
|---:|---|
| `0x00` | `TO_INVALID` (never transmitted; a received `0` is `TE_PAYLOAD`) |
| `0x01` | `TO_COMPLETED` |
| `0x02` | `TO_ABORTED` |
| `0x03` | `TO_FAILED` |

Separate from the lifecycle state (finding A6), so a device state name can never
double as a run result. `TO_COMPLETED` is a statement about acquisition, **not** a
DUT verdict and not a qualification outcome.

### 9.6 Response eligibility — which rejections reach the wire (RQ02, P8)

Every rejection produces a **local diagnostic class** and a **counter update**.
Only some produce a **wire `ERROR`**. A wire `ERROR` requires **all four** of:

1. the frame decoded with a valid CRC and a fully valid header — supported
   version, zero reserved flags, known type in the right direction, consistent
   length;
2. it is attributable to the **currently bound owner and current epoch** (or is
   the `HELLO` that binds the session);
3. its sequence is **fresh and strictly increasing** — not a duplicate, replay or
   stale frame;
4. the receiver has transmit sequence space and response capacity.

| Local class | Wire response | Session action |
|---|---|---|
| `TE_FRAMING` | **none** | none; count, and count `oversize` too when the run overflowed the buffer |
| `TE_INTEGRITY` | **none** | none; count |
| `TE_VERSION` | **none** | none; count |
| `TE_RESERVED_BITS` | **none** | none; count |
| `TE_UNKNOWN_TYPE` | **none** | none; count |
| `TE_IDENTITY`, session or boot mismatch | **none** | none; count. A live run is untouched |
| `TE_IDENTITY`, run mismatch from the bound owner | `ERROR` | none; count |
| `TE_SEQUENCE` | **none** | none; count `replay`, or serve the cache and count `duplicate` |
| `TE_STATE` from the bound owner | `ERROR` | none; count |
| `TE_STATE`, unbound non-`HELLO` | **none** | none; count |
| `TE_PAYLOAD` | `ERROR` | none; count |
| `TE_RESOURCE`, `RUN_ALREADY_ACTIVE` / `NO_RESPONSE_CAPACITY` | `ERROR` | none; count |
| `TE_RESOURCE`, `EPOCH_UNAVAILABLE` / `TX_SEQUENCE_EXHAUSTED` | **none** | session disabled or invalidated; count |
| `TE_DEADLINE` | **none** | per §11; count |

Rationale, stated because it is a change from revision 1: a frame that fails the
structural or identity checks has no trustworthy type, sequence or identity, so
there is nothing to correlate an answer to — and answering anyway would let
corrupt noise consume the device's finite transmit sequence space and end the
session. Scenario `response/repeated_corruption_leaves_tx_sequence_unchanged`
sends 500 corrupt blocks and requires the transmit sequence to be unchanged.

**This closes noise-driven sequence consumption. It does not claim protection
against deliberate well-formed traffic, and it does not promise recovery from an
endlessly hostile stream** — only bounded storage, bounded work and counted
drops.

### 9.7 DUT verdict and qualification outcome — host-side only

Neither ever travels in any frame. The device reports raw codes and driver
statuses; **verdicts are the host's conclusion** from its own references and
bounds (K2).

| Verdict | | | Qualification-case outcome | |
|---:|---|---|---:|---|
| `0x00` | `V_UNKNOWN` | | `0x00` | `QC_NOT_RUN` |
| `0x01` | `V_PASS` | | `0x01` | `QC_DETECTED` |
| `0x02` | `V_FAIL` | | `0x02` | `QC_MISSED` |
| `0x03` | `V_RETEST` | | `0x03` | `QC_INVALID` |

`QC_DETECTED` means a forced fault was correctly detected. **It is not a DUT
pass** — moduleate.md §4 requires the two to stay separate, and a faulted DUT
correctly identified as faulty has not passed anything.

## 10. Lifecycle

### 10.1 Device event table

`*` = any value. All rejections leave state unchanged unless stated. Every row is
executed as a scenario; the coverage matrix maps rows to scenario IDs.

| State | Event | Condition | Action | Next |
|---|---|---|---|---|
| any | frame failing steps 1–8 of §7.1 | * | count locally, **no reply** | unchanged |
| `RS_IDLE` unbound | `HELLO` | epoch valid, `boot_id = 0`, quiescent | bind session, clear caches, reply `HELLO_ACK` | `RS_SESSION` |
| `RS_IDLE` unbound | `HELLO` | **no valid epoch** | count `TE_RESOURCE`/`EPOCH_UNAVAILABLE`, **send nothing** | `RS_IDLE` |
| `RS_IDLE` unbound | `HELLO` | `boot_id ≠ 0` | `TE_IDENTITY`, no reply | `RS_IDLE` |
| `RS_IDLE` unbound | any other | * | `TE_STATE`, **no reply** | `RS_IDLE` |
| `RS_SESSION`, `RS_READY` | `SELFTEST_REQ` | quiescent | clear any previous PASS, begin selftest, **no immediate reply** | `RS_SELFTEST` |
| `RS_SELFTEST` | selftest finishes | * | prepare `SELFTEST_RESULT`, retain TX-buffer ownership | `RS_COMPLETING` → `RS_READY` after exact TX completion |
| `RS_SELFTEST` | local 5000 ms budget reached | * | non-passing; no result may be sent later | `RS_FAULT` |
| `RS_SELFTEST` | `ABORT`, `run_id = 0` | accepted request | retain target and request correlation; request cancellation | `RS_ABORTING` |
| `RS_ABORTING` | cancellation-complete for exact target/correlation | prepare `ABORTED`, retain TX-buffer ownership | `RS_COMPLETING` |
| `RS_ABORTING` | cancellation failure or 1000 ms expiry | **send no `ABORTED`**; outstanding work remains explicit | `RS_FAULT` non-quiescent |
| `RS_SELFTEST` | `RUN_START`, `HELLO`, `STATS_REQ` | * | `TE_STATE`/`NOT_QUIESCENT`, `ERROR` | unchanged |
| `RS_READY` | `RUN_START` | selftest `PASS`, profile 1 exact, `run_id >` every previous | reply `RUN_ACCEPTED`, begin acquisition | `RS_RUNNING` |
| `RS_READY` | `RUN_START` | selftest not `PASS` | `TE_STATE`/`SELFTEST_NOT_PASSED`, `ERROR` | `RS_READY` |
| `RS_READY` | `RUN_START` | profile unsupported or a field mismatched | `TE_PAYLOAD`, `ERROR` | `RS_READY` |
| `RS_READY` | `RUN_START` | `run_id` not greater than a previous one | `TE_IDENTITY`/`RUN_MISMATCH`, `ERROR` | `RS_READY` |
| `RS_SESSION` | `RUN_START` | * | `TE_STATE` — no selftest reported | `RS_SESSION` |
| `RS_RUNNING` | conversion succeeds within its deadline | * | emit `SAMPLE` | `RS_RUNNING` |
| `RS_RUNNING` | terminal acquisition outcome | * | stop acquisition; prepare terminal response and retain TX-buffer ownership | `RS_COMPLETING` |
| `RS_COMPLETING` | TX-complete for exact pending buffer | success | release old run/selftest state | `RS_READY` (run) or `RS_SESSION` (selftest cancellation) |
| `RS_COMPLETING` | TX failure or expiry | * | no receipt is claimed | `RS_FAULT` |
| `RS_RUNNING` | `HEARTBEAT` | identities ok, fresh sequence | reply `HEARTBEAT_ACK`, **renew host-loss timer** | `RS_RUNNING` |
| `RS_RUNNING` | `ABORT`, matching `run_id` | * | retain target and request correlation; request cancellation | `RS_ABORTING` |
| `RS_RUNNING` | `RUN_START`, `HELLO`, `SELFTEST_REQ`, `STATS_REQ` | * | `TE_STATE`/`NOT_QUIESCENT`, `ERROR` | `RS_RUNNING` |
| `RS_RUNNING` | driver failure or 30000 ms run wall time | equality expires | request cancellation; after matched callback prepare `RUN_COMPLETE TO_FAILED` under D37's 1000 ms diagnostic budget | `RS_ABORTING` → `RS_COMPLETING` → `RS_READY` |
| `RS_RUNNING` | 3000 ms since admission or last valid owner heartbeat | equality expires | request cancellation; after matched callback prepare failed terminal only within D37 budget; local release remains FAULT | `RS_ABORTING` → `RS_COMPLETING` → `RS_FAULT` |
| `RS_FAULT` quiescent | `HELLO` | epoch valid | bind, clear caches, reply `HELLO_ACK` | `RS_SESSION` |
| `RS_FAULT` non-quiescent | `HELLO`, `STATS_REQ` | from the owner | `TE_STATE`/`NOT_QUIESCENT`, `ERROR` | `RS_FAULT` |
| `RS_SESSION`, `RS_READY`, `RS_FAULT` quiescent | `STATS_REQ` | * | reply `STATS_RESULT` (§12) | unchanged |
| any bound | `ABORT`, `run_id = 0`, not in `RS_SELFTEST` | * | `TE_STATE`/`NO_ACTIVE_RUN`, `ERROR` | unchanged |
| any | epoch validity lost | * | invalidate the session, stop issuing frames | `RS_FAULT` |
| any | empty block | * | **consume silently, no reply** | unchanged |

**No live-session takeover.** A `HELLO` never resets live work, the current
owner's included: a valid existing owner must abort, or the device's own
host-loss timer must expire, before a fresh session can bind. A `HELLO` from a
*different* session is foreign traffic and is not even answered; a `HELLO` from
the bound owner while work is live is answered with `TE_STATE`/`NOT_QUIESCENT`.
Scenarios `identity/foreign_hello_during_run`,
`identity/owner_hello_while_live_refused`.

### 10.2 Host event table

| Phase | Event | Action | Next phase |
|---|---|---|---|
| `DISCONNECTED` | caller requests a connection | send one fresh-session, fresh-nonce `HELLO` | `CONNECTING` |
| `CONNECTING` | `HELLO_ACK`, nonce echo matches, in time | bind the reported boot epoch | `SESSION` |
| `CONNECTING` | `HELLO_ACK`, wrong nonce echo | discard; it answers a different `HELLO` | `CONNECTING` |
| `CONNECTING` | 1000 ms with no `HELLO_ACK` | no automatic retry; a later attempt is explicit | `RECOVERING` |
| `SESSION` | caller requests a selftest | send `SELFTEST_REQ` | `SELFTEST_PENDING` |
| `SELFTEST_PENDING` | `SELFTEST_RESULT` `PASS` | record; runs are now admissible | `READY` |
| `SELFTEST_PENDING` | `SELFTEST_RESULT` not `PASS` | record as blocking for the session | `READY` |
| `SELFTEST_PENDING` | 5000 ms with no result | **does not prove the device is ready for another attempt**; may send scoped `ABORT`; only a timely correlated `ABORTED` permits a fresh selftest, otherwise §10.6 | `RECOVERING` |
| `READY` | caller starts a run | commit a durable `RUNNING` record **before** transmitting, then send `RUN_START` | `RUN_PENDING` |
| `RUN_PENDING` | `RUN_ACCEPTED`, correlated, in time | record admission | `RUNNING` |
| `RUN_PENDING` | 1000 ms with no `RUN_ACCEPTED` | **§10.6 teardown** | `RECOVERING` |
| `RUNNING` | `SAMPLE`, valid, new key | store | `RUNNING` |
| `RUNNING` | `SAMPLE`, identical repeat of a stored key | store once, count the duplicate | `RUNNING` |
| `RUNNING` | `SAMPLE`, same key different content | **invalidate the run** | `RUNNING` |
| `RUNNING` | `SAMPLE` with a non-OK status or a bad field | reject `TE_PAYLOAD`, do not store | `RUNNING` |
| `RUNNING` | `HEARTBEAT_ACK`, correlated, in time | confirm liveness, reset the missed count | `RUNNING` |
| `RUNNING` | a heartbeat's 1000 ms deadline expires | count one missed heartbeat | `RUNNING` |
| `RUNNING` | the third consecutive missed heartbeat | **§10.6 teardown** | `RECOVERING` |
| `RUNNING` | `RUN_COMPLETE` agreeing with the collected set | commit the completed run | `TERMINATED` |
| `RUNNING` | `RUN_COMPLETE` disagreeing | record the mismatch; **no PASS** | `TERMINATED` |
| any | any frame carrying a different `boot_id` | mark the run `ABORTED`; never PASS | `RECOVERING` |
| any | a reply after its deadline | reject as late; never accept retroactively | unchanged |
| `RECOVERING` | any frame of the old session | discard and count | `RECOVERING` |
| `TERMINATED`, restart | an unfinished run owned by a **proven-dead** prior session | abort it; **never abort a live parallel owner** | — |

### 10.3 Admission requires a real selftest PASS (RQ01, D27)

A normal `RUN_START` is admitted only when the session holds a recorded
`SELFTEST_RESULT` with `overall = PASS`. `NOT_SUPPORTED`, `FAIL`,
`NOT_PERFORMED` and "no result yet" all block it.

**Consequence, stated plainly.** `CAP_FIXTURE_SELFTEST` must be 0 and the only
honest selftest answer is `NOT_SUPPORTED` until T07 delivers a real fixture
(§5.3). **Therefore this protocol admits no qualifying run on real hardware until
T07 exists.** That is intended, not an oversight.

It does not deadlock the programme, because the first ADC transactions are not
protocol runs. Per D27, T06 uses a **separate diagnostic firmware build and entry
point**, deliberately initiated by a human through the reviewed debugger
procedure, to drive the accepted driver through the real bounded adapter. Its
records are real hardware evidence when actually performed, labelled unqualified
diagnostic, never synthetic — and **a diagnostic record can never be promoted
into a qualifying record by relabelling its origin**. T07 then builds the fixture
and reference worksheet from that bring-up, and T08 demonstrates a normal
end-to-end protocol run.

**No diagnostic wire type, profile ID or reserved flag is authorised in this
contract or in T03B.** The diagnostic and normal entries are separate build
targets precisely so that the normal protocol cannot reach a bypass. A selftest
`PASS` injected by a test is `synthetic`/`native_test` data and is never a
stand-in for real fixture evidence.

### 10.4 Selftest, cancellation and retry (RQ06, D30)

- Starting any selftest **invalidates any previous PASS**.
- The device runs a strict **local 5000 ms budget beginning at admission**,
  independent of the host's 5000 ms request budget; the two can expire at
  different moments. An unfinished selftest at expiry is non-passing, and if
  quiescence cannot be established the device enters `RS_FAULT`.
- `ABORT` with `run_id = 0` cancels the selftest and correlates `ABORTED` to that
  `ABORT` request. Its terminal outcome is `TO_ABORTED` and it creates **no run,
  no `RUN_COMPLETE` and no sample record**.
- `ABORTED` is sent **only when cancellation is complete**, within the 1000 ms
  response budget. An unresolved cancellation goes to a non-quiescent `RS_FAULT`
  and cannot advertise completion. No late `SELFTEST_RESULT` may follow a
  successful cancellation.
- A host selftest timeout alone **does not prove the device is ready for another
  attempt**. The host may send the scoped `ABORT`; only a timely correlated
  `ABORTED` permits a fresh selftest on that session. Without confirmation the
  host invalidates the session and uses §10.6. **No blind immediate retry.**
- A same-tick expiry is serialised **before** any arrival or completion,
  consistent with §11.4.

### 10.5 Sample identity and what completion requires (finding A6)

For `PROFILE_BENCH_DC_V1`, a run requires channels **0, 1, 2 and 3 exactly once**,
each with `sample_index = 0`. Samples are keyed by
**(`run_id`, `channel_index`, `sample_index`)**.

- A repeat of a stored key with **identical** content is stored once and counted
  as a duplicate.
- A repeat with **different** content is a conflict and **invalidates the run**.
- `RUN_COMPLETE`'s counts and outcome must agree with the set the host
  independently collected. **Sample-count equality alone is not enough** — it
  would miss duplicate channel identities — and there is no success by count.

### 10.6 Admission-timeout teardown and recovery (RQ03, D29)

When the 1000 ms admission budget expires, the host cannot know whether the
device admitted the run and began acquiring. Neither reply would settle it:
`TE_STATE` does not prove the run was never admitted, since it may already have
completed or been terminated, and an `ABORTED` need not prove historical
admission if cancellation is idempotent. **No reply is used to infer acquisition
history.** The same procedure applies to the third consecutive missed heartbeat
and to any other expired request.

In this order:

1. Mark the pending run **`ABORTED` with an admission-timeout cause**. Invalidate
   the session, its pending correlations and its sample accumulator. A late
   acceptance, `SAMPLE`, completion or `ABORTED` can never revive it. Retain the
   old run's audit record.
2. Stop scheduling old-session heartbeats and commands, and cancel or discard
   unsent outbound work through the bounded transport interface. **No automatic
   `RUN_START` resend and no `ABORT` fast path in this transition.**
3. Enter disconnected recovery. A fresh connection attempt is permitted only
   after a **3000 ms local quiet interval that starts once outbound work is
   quiescent**. This reuses the supervision figure as a conservative design
   delay; it is **not** proof that the MCU has timed out, and buffered old
   traffic can still arrive. If transport quiescence cannot be established,
   reconnection stays **blocked** rather than guessed.
4. A connection attempt sends **one** fresh-session, fresh-nonce `HELLO` under
   the existing 1000 ms budget. Only a timely matching `HELLO_ACK` binds it.
   Failure leaves the host disconnected; there is **no endless automatic retry
   loop**, and a later attempt is an explicit caller request. The new session
   holds no accepted selftest, so the selftest must be run again.

Note the interaction that makes step 2 mandatory: the device's host-loss timer is
renewed by **any valid new owner heartbeat**, so a host that kept heartbeating
while waiting out the interval would renew the very run it is trying to clear.

**Finite recovery is not guaranteed** against a stuck device or a perpetually
delayed transport, and this contract does not claim it. Even if the original run
completed before the timeout, the host's aborted outcome stands.

## 11. Time and work limits

### 11.1 Three different budget families — do not conflate them

| Family | Budget | Owner | Nature |
|---|---|---|---|
| I²C transaction | 20 ms | device, inside the driver adapter | engineering target to verify (K6) |
| ADC conversion | `ceil(2 000 000 / rate) + 10 000` µs | device, driver deadline | project formula (K6, D16) |
| **Transport** | §11.2 | **both ends, this protocol** | **frozen here** |

The first two are *inside* the device and are not transport deadlines. A
conversion taking its full budget is normal and must not trip a transport
timeout; the transport budgets sit well above it.

### 11.2 Transport limits, frozen

| Limit | Value | Notes |
|---|---:|---|
| Encoded-block buffer | **215 B** | exactly the maximum encoded frame (§2.3) |
| Oversize discard threshold | **215 B** without a delimiter | bounds memory under a hostile stream |
| Per-byte parser work | **O(1)** | COBS decode step and CRC update are constant time |
| Per-delimiter work | **O(frame length)**, ≤ 214 | see §13 |
| Partial-frame expiry | **2000 ms** | §11.3 |
| `HELLO` → `HELLO_ACK` | **1000 ms** | |
| `SELFTEST_REQ` → `SELFTEST_RESULT` | **5000 ms** | host-side request budget |
| device-local selftest budget | **5000 ms** | from admission, independent of the above |
| `RUN_START` → `RUN_ACCEPTED` | **1000 ms** | failure triggers §10.6 |
| `HEARTBEAT` → `HEARTBEAT_ACK` | **1000 ms** | |
| `ABORT` → `ABORTED` | **1000 ms** | |
| failed-terminal diagnostic (D37) | **1000 ms from driver/supervisor failure trigger** | includes cancellation and `RUN_COMPLETE` TX |
| `STATS_REQ` → `STATS_RESULT` | **1000 ms** | |
| Host heartbeat send period | **1000 ms** | separate from the device's supervision |
| Missed heartbeats before host teardown | **3** | consecutive, per correlated request |
| Device host-loss threshold | **3000 ms** | since admission or the last valid owner heartbeat |
| Host local quiet interval | **3000 ms** | §10.6 step 3 |
| Whole run wall time | **30 000 ms** | K6 normal-run target |

These are **explicit choices**, not measurements. No baud rate was used to derive
them and none is implied (**Q08**). Once a real link exists they are the first
numbers to check against observed behaviour.

### 11.3 Where each clock starts

- **Partial-frame age** starts at the **first non-zero byte** of a block and does
  **not** restart per fragment; a slow trickle of bytes cannot hold the buffer
  open indefinitely. Idle delimiters leave no partial frame and start no timer. A
  caller can expire a partial frame **with no new bytes arriving**. Scenarios
  `framing/partial_expiry_without_new_bytes`,
  `framing/partial_age_not_reset_by_fragment`,
  `framing/idle_delimiters_start_no_timer`.
- **Request deadlines** start **before the first request byte is submitted to
  the transport**, and the budget includes bounded send completion. T03B supplies
  clock and transport events by injection; real I/O cancellation belongs to
  T04/T06 and is not assumed here.
- **Device host-loss supervision** runs on the device's own receipt times, from
  the accepted `RUN_START` or the last valid new-owner heartbeat. **Only a valid
  new owner heartbeat renews it** — duplicates, foreign frames and other traffic
  do not.
- **The device-local selftest budget** starts at admission of `SELFTEST_REQ`.

### 11.4 Expiry is strict, and ordering is fixed

A deadline expires when the elapsed time is **greater than or equal to** its
budget. Equality is expiry, matching D16 for the driver, so one rule holds across
the whole system. A late reply is **rejected, not accepted retroactively** — K5
states that transport timeouts must never turn into successful late completions.

When an expiry and an arrival fall in the same tick, **the expiry is serialised
first**. A completion that lands exactly on its deadline is therefore late.
Scenarios `timing/result_at_deadline_rejected` (rejected at exactly the deadline)
and `timing/result_just_inside_deadline_accepted` (accepted one microsecond
earlier) pin the boundary from both sides.

For the R2 reference transition contract, expiry precedence is epoch
invalidation, host-loss, whole-run expiry, selftest expiry, then abort expiry.
Partial-frame cleanup is independent: it is counted and cleared at the same tick
even when one higher-priority lifecycle expiry also changes state. Each pending
deadline is consumed once; a repeated tick cannot increment the same expiry
again. Every arrival and internal completion runs this check first. A pending
cancellation names its target (`run` or `selftest`), its exact ABORT request
sequence when it has one, and its deadline. A pending TX descriptor names the
buffer sequence, response and release state. Late, duplicate or wrong-owner
completion events leave both descriptors unchanged.

When multiple local deadlines are due, each increments the existing saturating
`rejected_TE_DEADLINE` counter; any separately defined diagnostic (for example
`partial_expiry` or `missed_heartbeat`) increments too. These counters overlap
and are not independent fault totals. The reference result exposes the due
reason list without changing the wire STATS schema. Lifecycle action still uses
the stated precedence.

### 11.4.1 Persistent reference ownership (D36)

The R2 reference state keeps at most six **active** host requests, with at most
one of each request type. Consumption removes an active request; an unbounded
history is not session state. Sending any new request, including a heartbeat,
is an explicit typed event that allocates the next sequence. A timeout never
creates a transmission. A fresh recovery attempt provides an explicit new
synthetic session and nonce, sends `HELLO` at sequence 1, and leaves the next
transmit sequence at 2.

After direction, current session/boot identity and increasing receive sequence
are valid, the receiver records the logical bytes and receive high-water mark
before later semantic validation. Foreign and recovery-discarded traffic cannot
advance it. The device duplicate cache remains only the last accepted command
and its exact correlated response.

The `sequence_gaps` diagnostic is committed with that high-water advance,
saturating once even if a later D43 response reservation fails (D48). This
does not commit request acceptance, cache replacement, work or liveness renewal.

An operation, cancellation and TX descriptor carry session, boot, request
correlation and opaque operation ownership token; the TX descriptor also has a
finite u32 generation. Expiry marks a descriptor expired but retains its owner
until the matching callback releases it locally. Such a release remains FAULT
and never sends or claims a success response. The ABORT response budget starts
at ABORT receipt. These are reference-scope design choices, not MCU API,
hardware, boot-provider or transport claims.

### 11.5 Device clocks

Device timestamps (`t_start_us`, `t_ready_us`, `t_result_us`,
`device_uptime_us`) are `uint32` **microseconds from one device-local monotonic
source**, free-running and wrapping modulo 2³². Only differences are meaningful,
computed as `(uint32_t)(later - earlier)`, and no measured interval may reach
2³¹ µs.

`t_start_us` is taken **before the checked start**, `t_ready_us` is **observed
readiness — not the physical ADC edge**, and `t_result_us` is taken **after the
result read**, so D16's strict whole-operation timing can be evaluated from the
frame alone. ALERT event timing remains a later T10 extension and an actual
measurement gate.

**Device and host timestamps are never subtracted from each other.** They are
unsynchronised clocks; a difference between them is not a latency. This mirrors
the rule already imposed on the controller work (ble-controller-plan.md §4) and
exists so that no plausible-looking end-to-end number is produced by arithmetic
with no physical meaning.

## 12. Diagnostics

### 12.1 What a receiver counts

`STATS_REQ` (`0x0E`, payload 0) requests a snapshot; `STATS_RESULT` (`0x0F`,
payload **72**) carries it as **18 big-endian u32 counters in this frozen
order**:

| # | Counter | # | Counter |
|---:|---|---:|---|
| 0 | `accepted` | 9 | `rejected_TE_PAYLOAD` |
| 1 | `rejected_TE_FRAMING` | 10 | `rejected_TE_RESOURCE` |
| 2 | `rejected_TE_INTEGRITY` | 11 | `rejected_TE_DEADLINE` |
| 3 | `rejected_TE_VERSION` | 12 | `duplicate` |
| 4 | `rejected_TE_RESERVED_BITS` | 13 | `replay` |
| 5 | `rejected_TE_UNKNOWN_TYPE` | 14 | `oversize` |
| 6 | `rejected_TE_IDENTITY` | 15 | `partial_expiry` |
| 7 | `rejected_TE_SEQUENCE` | 16 | `missed_heartbeat` |
| 8 | `rejected_TE_STATE` | 17 | `sequence_gaps` |

Indices 1..11 are the eleven error classes of §9.2 in their defined order,
`TE_FRAMING` through `TE_DEADLINE`. The authoritative machine-readable order is
`derive.STATS_COUNTER_ORDER`, and `verify_vectors.py` checks every STATS vector
against it field by field.

### 12.2 Rules

- **Boot-local.** Counters reset on a new boot and are never claimed to persist
  across a reset. Host counters are stored **separately** from device counters
  and are never merged.
- **Saturating.** Each counter stops at `UINT32_MAX` rather than wrapping. A
  saturated counter is an unknown-magnitude count, not a total, and it blocks any
  T10 claim needing complete diagnostics. Vector `stats/saturated_counters`.
- **Atomic snapshot with a defined cut.** The device accepts the `STATS_REQ`,
  **includes that acceptance in `accepted`**, then copies the whole set
  atomically. Transmitting the result is not itself a received frame and is not
  counted. Scenario `stats/served_when_bound_and_quiescent`.
- **Duplicates replay the cached snapshot**, not a freshly sampled set, so a
  retransmission cannot look like a second, newer measurement. Scenario
  `stats/duplicate_reuses_cached_snapshot`.
- **Overlapping accounting, stated.** One event can increment several counters:
  an oversize run increments `rejected_TE_FRAMING` **and** `oversize`; a
  same-sequence differing frame increments `rejected_TE_SEQUENCE` **and**
  `replay`; a partial expiry increments `rejected_TE_DEADLINE` **and**
  `partial_expiry`. **They must never be summed as independent faults.**
  Scenario `response/oversize_run_is_counted_and_silent`.
- **Zero is a known zero only after a valid snapshot.** A missing snapshot is
  unknown and must never be logged as zero.
- **A sequence gap is not a cause.** It counts frames that did not arrive; it
  says nothing about why.
- **Receive-gap cut (D48).** Count a fresh attributable sequence gap when the
  receive high-water mark advances, including when a mandatory response cannot
  be reserved. Do not count it again on a retry at or below that mark. The
  command's `accepted` counter and cache remain gated by response reservation.

### 12.3 When STATS may be served (RQ08)

Only in a **bound, quiescent** `RS_SESSION`, `RS_READY` or `RS_FAULT`. It is
`TE_STATE` in unbound `RS_IDLE`, in `RS_RUNNING`, `RS_COMPLETING`, `RS_ABORTING`
and `RS_SELFTEST`, and in a non-quiescent `RS_FAULT`. The header carries
`run_id = 0` and a non-zero `reply_to_seq`, under the 1000 ms budget with strict
equality expiry. **STATS must never become a hidden run or selftest poll.**

## 13. Memory and work bounds

The wire maximum is not the total RAM requirement. Every allocation below is
fixed-capacity with a stated owner and lifetime; there are no growing queues, no
result lists proportional to an incoming chunk, and no repeated rescanning.

| Allocation | Size | Owner | Lifetime |
|---|---:|---|---|
| Encoded-block buffer | 215 B | receive path | one block |
| Decoded frame scratch | 214 B | receive path | one frame |
| Transmit frame buffer | 216 B | transmit path | one frame |
| Duplicate cache: last command | 214 B + length | receive path | the session |
| Duplicate cache: stored response | 216 B + length | receive path | the session |
| Sample ledger, profile 1 | 4 × 20 B + presence bits | run scope | the run |
| Diagnostic counters | 18 × 4 B = 72 B | device, boot-local | the boot |
| Session/run/sequence/cancellation/TX state | **not yet measured or fully allocated** | session scope | the session |

No aggregate MCU-RAM guarantee is made yet: the reference transition state now
also needs pending-response, cancellation, clock, cache and sequence ownership
accounted for in a complete allocation ledger. Python reference-object size and
future native/MCU measurements are separate evidence; neither is a firmware RAM
claim.
adapter. This is an implementation bound derived from the contract, **not a
measured footprint**; the real figure is a T03B/T06 build output.

**Work bounds.** Per received byte the parser does O(1) work — one COBS decode
step and one CRC update. At a delimiter it performs O(frame length) validation,
bounded by 214 bytes; this per-delimiter cost is distinct from the amortised
per-byte cost and must be stated as such rather than averaged away. A parser step
yields **at most one frame event**, so a large receive chunk is drained by
repeated stepping and can never build an unbounded result list. Vector
`framing/two_frames_one_chunk`.

## 14. External inputs this contract does not invent

| ID | Unknown | Blocks | Resolved by |
|---|---|---|---|
| **Q08** | Baud rate, port name, UART framing, boot/reset line behaviour | opening a real link | enumerate with the board attached; verify the official backchannel example (T06) |
| **Q18** | The actual MSPM0 boot-epoch source, its initialisation and its non-reuse guarantee over the claimed retention and replay horizon | **real protocol sessions** and every reset/replay claim | T01-MCU/T06 against the real device's facilities; native tests inject opaque epochs |
| **Q02** | Actual fixture-controller UID capability, and the ADS1115 ADDR strap | `hw_uid`; confirming profile 1's `addr7` is usable | human intake (T05) |
| **Q04** | Whether ALERT/RDY is wired and reviewed | `CAP_ALERT_RDY`, profile 3 | pin review (T05) |
| **Q07** | Meter references and bounds | any `V_PASS` verdict | measurement worksheet (T07) |
| — | A real fixture selftest | `CAP_FIXTURE_SELFTEST`; any `SELFTEST_RESULT` other than `NOT_SUPPORTED`; **therefore every normal run** (§10.3) | T07 |

Q18 gates real protocol sessions. It does **not** gate the local, non-protocol
diagnostic ADC operation described in §10.3, which is why T06 is not blocked on
it. None of these blocks T03B: a parser and its session tests are fully specified
by §§2–13 with injected clocks, epochs and transport events.

## 15. Records — what T04 must be able to store

Minimum provenance for one run. This is a **requirement on T04's schema**, not an
adoption of the simulation schema (K3), which stays synthetic-only.

Per run: `session_id`, `boot_id`, `run_id`, `profile_id`, the **full**
`recipe_sha256`, `device_label`, `hw_uid_kind`/`hw_uid`, the **full** firmware
build and driver source hashes resolved from their 8-byte prefixes,
`fixture_revision`, protocol `ver` and contract revision, host start/end
timestamps, `terminal_outcome`, `missed_heartbeats`, every counter from §12.1 for
**both** endpoints separately, the selftest outcome, and the host-computed DUT
verdict with the references and bounds it used.

Per sample: `channel_index`, `sample_index`, `raw_code`, `config_readback`,
`t_start_us`, `t_ready_us`, `t_result_us`, `driver_status_wire`.

Rules that must survive into T04:

1. The host **commits `RUNNING` durably before `RUN_START` is transmitted** (K5).
2. PASS requires **all** of: a real fixture selftest reporting PASS; matching
   identities on every frame; a supported profile with every field exact; all
   required channels present, unique and fresh; a valid reference and bound; a
   `RUN_COMPLETE` agreeing with the independently collected set; and a durable
   commit of the result. Any missing element blocks PASS.
3. **Unknown references and bounds are stored as null.** They never become zero
   and never become a fabricated calibration value. An unknown bound yields
   RETEST under K2, not PASS.
4. A run whose `boot_id` change was **observed** is ABORTED and can never become
   PASS, no matter what arrives afterwards.
5. An unknown or ambiguous build-identifier prefix (§6.2) cannot support PASS.
6. A **diagnostic** record from the T06 bring-up path (§10.3) is never promoted
   into a qualifying record by relabelling its origin.

## 16. Worked example — hand-verifiable non-empty frame

An `ABORT`, the smallest frame with a payload, so the whole thing can be checked
by hand.

Fields: `ver=0x01`, `type=0x0B`, `flags=0x00`, `len=0x01`,
`session_id=0x5A5A0001`, `boot_id=0x00C0FFEE`, `run_id=0x11223344`, `seq=0x0007`,
`reply_to_seq=0x0000`, payload `reason_code=0x01`.

**Covered bytes (21):**

```
01 0B 00 01 5A 5A 00 01 00 C0 FF EE 11 22 33 44 00 07 00 00 01
```

**CRC register trace.** Start at `0xFFFF`; for each byte XOR it into the high
half, then shift left eight times, XOR-ing `0x1021` whenever the bit shifted out
was 1. Any single step can be re-derived independently.

| after byte | register | | after byte | register |
|---|---|---|---|---|
| `01` | `F1D1` | | `0B` | `9F55` |
| `00` | `2756` | | `01` | `12A4` |
| `5A` | `6DCC` | | `5A` | `8AB4` |
| `00` | `84C2` | | `01` | `032D` |
| `00` | `1D63` | | `C0` | `79D0` |
| `FF` | `214E` | | `EE` | `66A3` |
| `11` | `AD70` | | `22` | `1067` |
| `33` | `7301` | | `44` | `47B4` |
| `00` | `8C23` | | `07` | `03E3` |
| `00` | `D363` | | `00` | `981E` |
| `01` | **`0C90`** | | | |

**CRC = `0x0C90`**, transmitted most significant byte first.

**Logical frame (23 bytes):**

```
01 0B 00 01 5A 5A 00 01 00 C0 FF EE 11 22 33 44 00 07 00 00 01 0C 90
```

**COBS encoding.** Groups end at each zero byte; the code byte is the number of
bytes to the next zero, inclusive.

```
03 01 0B | 04 01 5A 5A | 02 01 | 08 C0 FF EE 11 22 33 44 | 02 07 | 01 | 04 01 0C 90
```

**Wire bytes (25), delimiter appended:**

```
03 01 0B 04 01 5A 5A 02 01 08 C0 FF EE 11 22 33 44 02 07 01 04 01 0C 90 00
```

This is byte-identical to corpus vector `catalogue/abort`. The trace was produced
by the bitwise implementation and re-derived by the table-driven checker; both
agree, and neither is the future production parser. The independent standard
check for the algorithm itself is the catalogue value `0x29B1` over
`"123456789"`, printed by both programs before they do anything else.

## 17. The corpora

`tests/protocol/vectors-v1.json` — literal wire frames. `expected_syntax` is the
**framing, integrity and header** verdict only. Anything semantic is a named
scenario, so no expectation is left as an unexecuted annotation; the checker
fails if a vector names a scenario that does not exist.

`tests/protocol/state-vectors-v1.json` — typed session-state scenarios, each with
a complete starting state, one event and the expected local class, detail, wire
response, next state, session action and counter deltas. No prose state names, no
"same as this frame", no unspecified cache.

`tests/protocol/reference/` — the derivation generator, the reference state model
and the evaluator, retained so the corpora can be re-derived and audited rather
than regenerated silently. **None of it is production code**, and T03B must not
import or adapt any of it.

Evidence origin is `synthetic` throughout. **No frame here came from a device.**
All field values are chosen test data; in particular the `raw_code`, timestamp,
identity and counter values are inputs invented for testing and must never be
quoted as measurements. Exact counts, commands and exit codes are in
`docs/handoffs/T03A-R.md`; the coverage matrix and the revision-1 → revision-2
change log are in `docs/T03A-R-coverage.md`.

**What passing the corpora means:** the frames are self-consistent with this
document, and this reference reading of the state rules produces the expected
outcomes, including for eleven deliberate mutations that must fail. **What it
does not mean:** anything about a parser, firmware, device or measurement. T03B
must execute every scenario in both C and Python before any of it is evidence
about an implementation.

## 18. Open items for the orchestrator

`docs/review-items-T03A-R.md` carries the batch, including the intake questions
RQ01–RQ08 as answered and any new conflicts found while implementing them.
Nothing in this document is self-accepted; P04 remains pending, and T03B stays
BLOCKED_INPUT until this contract, both corpora and the coverage matrix are
accepted together.

### R2 response-reservation clarification — D43, 21 September 2026

The normative pending-reference choices in docs/dispatch-T03A-R2-batch18.md refine sections 7.1, 7.3, 9.6 and 11.4.1. They preserve semantic validation order and define response reservation as the acceptance/sample commit boundary, with finite sequence exhaustion and retained invalid device tombstones. Wire fields and production release status are unchanged.


### R2 lifecycle clarification — D45, 24 September 2026

For §§10.1/10.4/11.4.1, an unfinished local selftest at5000ms immediately enters
RS_FAULT and requests cancellation; matching cleanup may establish quiescence but
never restore session readiness or emit SELFTEST_RESULT/ABORTED after expiry.
A synthetic typed epoch_lost event sets epoch_valid false before expiry handling,
following §7.2 and D36 retained descriptor ownership. It cannot establish a new
boot or restore validity. Full bounded rules: docs/dispatch-T03A-R2-batch19.md.
This reference-event addition changes no wire field or production release status.
