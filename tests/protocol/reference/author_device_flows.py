#!/usr/bin/env python3
"""Author the synthetic R2 device-flow corpus without importing the state model.

This is deliberately a data authoring tool.  It constructs typed frame events and
literal expected snapshots from the contract constants written here; it never calls
``r2_apply_device`` or any other transition implementation.
"""
from __future__ import annotations

import argparse
import json
from pathlib import Path

S, B, R, R2 = 0x5A5A0001, 0x00C0FFEE, 0x11223344, 0x11223345
S2 = 0x5A5A0002

HELLO, SELFTEST_REQ, RUN_START, HEARTBEAT, ABORT = 1, 3, 5, 9, 11
STATS_REQ = 14


def u8(n: int) -> bytes: return bytes([n])
def u16(n: int) -> bytes: return n.to_bytes(2, "big")
def u32(n: int) -> bytes: return n.to_bytes(4, "big")
def i16(n: int) -> bytes: return (n & 0xffff).to_bytes(2, "big")
def crc16(data: bytes) -> int:
    reg = 0xffff
    for byte in data:
        reg ^= byte << 8
        for _ in range(8):
            reg = ((reg << 1) ^ (0x1021 if reg & 0x8000 else 0)) & 0xffff
    return reg


def rx(kind: int, payload: bytes, *, session=S, boot=B, run=0, seq=1,
       reply=0, token: str | None = None) -> dict:
    """Independently author one already-decoded typed arrival.

    CRC-16/CCITT-FALSE is computed locally.  The event includes the same fully
    decoded fields a verified frame parser would expose, while this authoring tool
    remains independent from the transition model.
    """
    body = (u8(1) + u8(kind) + b"\0" + u8(len(payload)) + u32(session)
            + u32(boot) + u32(run) + u16(seq) + u16(reply) + payload)
    logical = body + u16(crc16(body))
    event = {"kind": "rx_frame", "now_ms": None, "logical_hex": logical.hex(),
             "decoded": {"ver": 1, "type": kind, "type_name": {1:"HELLO",3:"SELFTEST_REQ",5:"RUN_START",9:"HEARTBEAT",11:"ABORT",14:"STATS_REQ"}[kind], "flags": 0, "len": len(payload),
                         "session_id": session, "boot_id": boot, "run_id": run,
                         "seq": seq, "reply_to_seq": reply, "payload_hex": payload.hex(), "crc16":crc16(body)}}
    if token is not None:
        event["operation_token"] = token
    return event


def at(event: dict, now: int) -> dict:
    event = dict(event); event["now_ms"] = now; return event


def hello_payload() -> bytes: return b"\0\1\0\1" + u32(0xDEADBEEF)
def run_payload() -> bytes:
    return (bytes(range(0x20, 0x40)) + bytes([4, 4, 1, 1, 0x48])
            + u32(25625) + u32(20000) + u32(30000) + u16(1000) + bytes([3, 1]) + b"\0\0\0")
def selftest_payload() -> str: return (bytes([1]) + u16(4) + u16(4) + u32(0)).hex()
def abort_payload(reason: int) -> str: return bytes([reason, 2, 0, 0]).hex()
def sample_payload(ch: int, raw: int, start: int, ready: int, result: int) -> str:
    config = 0x8000 | ((4 + ch) << 12) | 0x0200 | 0x0100 | 0x0080 | 0x0003
    return (u8(ch) + b"\0" + i16(raw) + u16(config) + u32(start) + u32(ready)
            + b"\0\0" + u32(result)).hex()
def complete_payload(sent: int = 4, elapsed: int = 1000) -> str:
    return bytes([1, 4, sent, 0]).hex() + u32(elapsed).hex() + "00000000"
def failed_complete_payload(sent: int, driver_status: int, elapsed: int, missed: int) -> str:
    return (bytes([3, 4, sent, driver_status]) + u32(elapsed) + u16(missed) + b"\0\0").hex()


def base(**over: object) -> dict:
    """A complete, authored device snapshot.  Result JSON never omits a field."""
    state = {"endpoint":"device", "run_state": "RS_IDLE", "work_active": False, "operation": None,
             "operation_token": None, "tx_pending": None, "cancellation": None,
             "now_ms": 0, "tx_seq": 1, "bound_session_id": 0, "epoch_valid": True,
             "boot_id": B, "counters": {}, "last_rx_seq": 0, "active_run_id": 0,
             "admit_seq": 0, "selftest_req_seq": 0, "selftest_overall": None,
             "run_start_ms": None, "last_owner_hb_ms": None, "selftest_start_ms": None,
             "partial_frame": None, "first_driver_status": 0, "samples": [], "cache": None,
             "highest_run_id": 0, "uptime_us": 0, "tx_generation": 0,
             "cancellation_completes": True, "expired_conditions": []}
    state.update(over)
    return state


def tx(type_name: str, reply: int, payload_hex: str, terminal: str, release: str,
       seq: int, start: int, deadline: int, budget: int, token: int = 1,
       session: int = S, boot: int = B) -> dict:
    return {"response": {"type_name": type_name, "reply_to_seq": reply,
                         "payload_hex": payload_hex}, "terminal": terminal,
            "release_to": release, "seq": seq, "start_ms": start,
            "deadline_from_ms": deadline, "budget_ms": budget, "token": token,
            "session_id": session, "boot_id": boot, "expired": False}


def step(event: dict, state: dict, *, accepted: bool, action: str,
         local_class: str | None = None, due: list[str] | None = None) -> dict:
    observed = {"accepted": accepted, "action": action}
    if local_class is not None: observed["local_class"] = local_class
    if due is not None: observed["due"] = due
    return {"event": event, "expect_observed": observed, "expect_state": state}


def full_lifecycle() -> dict:
    steps = []
    h = at(rx(HELLO, hello_payload(), boot=0, seq=1), 1)
    hello_response={"type_name":"HELLO_ACK", "reply_to_seq":1, "payload_hex":"0001deadbeef42454e43482d4d53504d302d41000000000000010102030405060708a1b2c3d4e5f60718000000000000000000000000c004"}
    s = base(run_state="RS_SESSION", work_active=True, now_ms=1, bound_session_id=S, last_rx_seq=1, tx_seq=2, tx_generation=1, counters={"accepted":1},
             tx_pending=tx("HELLO_ACK",1,hello_response["payload_hex"],"HELLO_ACK","RS_SESSION",1,1,1,1000,1),
             cache={"request_logical_hex": h["logical_hex"], "response": dict(hello_response,seq=1)})
    steps.append(step(h, s, accepted=True, action="bind"))
    e={"kind":"tx_done","now_ms":2,"seq":1,"token":1,"session_id":S,"boot_id":B,"ok":True}
    s=base(**{**s,"work_active":False,"now_ms":2,"tx_pending":None})
    steps.append(step(e,s,accepted=True,action="tx_released"))
    q = at(rx(SELFTEST_REQ, b"", seq=2, token="self-A"), 10)
    s = base(**{**s, "run_state":"RS_SELFTEST", "work_active":True, "operation":"selftest", "operation_token":"self-A", "now_ms":10, "last_rx_seq":2, "selftest_req_seq":2, "selftest_start_ms":10, "selftest_overall":None, "counters":{"accepted":2}, "cache":{"request_logical_hex":q["logical_hex"],"response":None}})
    steps.append(step(q, s, accepted=True, action="clear_selftest"))
    e = {"kind":"selftest_done","now_ms":20,"operation_token":"self-A","session_id":S,"boot_id":B,"request_seq":2,"overall":1,"attempted":4,"passed":4,"detail_flags":0}
    s = base(**{**s, "run_state":"RS_COMPLETING", "operation":None, "operation_token":None, "now_ms":20, "tx_seq":3, "tx_generation":2, "selftest_overall":1, "tx_pending":tx("SELFTEST_RESULT",2,selftest_payload(),"SELFTEST_RESULT","RS_READY",2,20,10,5000,2), "cache":{"request_logical_hex":q["logical_hex"],"response":{"type_name":"SELFTEST_RESULT","reply_to_seq":2,"payload_hex":selftest_payload(),"seq":2}}})
    steps.append(step(e, s, accepted=True, action="prepare_selftest_result"))
    e={"kind":"tx_done","now_ms":21,"seq":2,"token":2,"session_id":S,"boot_id":B,"ok":True}; s=base(**{**s,"run_state":"RS_READY","work_active":False,"now_ms":21,"tx_pending":None,"selftest_req_seq":0,"selftest_start_ms":None,"cache":{"request_logical_hex":q["logical_hex"],"response":{"type_name":"SELFTEST_RESULT","reply_to_seq":2,"payload_hex":selftest_payload(),"seq":2}}})
    steps.append(step(e,s,accepted=True,action="tx_released"))
    q=at(rx(RUN_START,run_payload(),run=R,seq=3,token="run-A"),30); s=base(**{**s,"run_state":"RS_RUNNING","work_active":True,"operation":"run","operation_token":"run-A","now_ms":30,"last_rx_seq":3,"active_run_id":R,"highest_run_id":R,"admit_seq":3,"run_start_ms":30,"last_owner_hb_ms":30,"counters":{"accepted":3},"tx_seq":4,"tx_generation":3,"tx_pending":tx("RUN_ACCEPTED",3,"2021222324252627040000","RUN_ACCEPTED","RS_RUNNING",3,30,30,1000,3),"cache":{"request_logical_hex":q["logical_hex"],"response":{"type_name":"RUN_ACCEPTED","reply_to_seq":3,"payload_hex":"2021222324252627040000","seq":3}}})
    steps.append(step(q,s,accepted=True,action="start_run"))
    e={"kind":"tx_done","now_ms":31,"seq":3,"token":3,"session_id":S,"boot_id":B,"ok":True}; s=base(**{**s,"now_ms":31,"tx_pending":None})
    steps.append(step(e,s,accepted=True,action="tx_released"))
    for ch in range(4):
        now=40+ch*2; st=1000+ch*100; rd=st+40; rs=st+80; seq=4+ch
        config=0x8000|((4+ch)<<12)|0x0200|0x0100|0x0080|3
        e={"kind":"conversion_done","now_ms":now,"operation_token":"run-A","session_id":S,"boot_id":B,"request_seq":3,"channel_index":ch,"raw_code":100+ch,"config_readback":config,"driver_status":0,"t_start_us":st,"t_ready_us":rd,"t_result_us":rs}
        samples=[{"channel_index":c,"sample_index":0,"payload_hex":sample_payload(c,100+c,1000+c*100,1040+c*100,1080+c*100)} for c in range(ch+1)]
        s=base(**{**s,"work_active":True,"now_ms":now,"tx_seq":seq+1,"tx_generation":seq,"samples":samples,"tx_pending":tx("SAMPLE",3,sample_payload(ch,100+ch,st,rd,rs),"SAMPLE","RS_RUNNING",seq,now,30,30000,seq)})
        steps.append(step(e,s,accepted=True,action="prepare_sample"))
        e={"kind":"tx_done","now_ms":now+1,"seq":seq,"token":seq,"session_id":S,"boot_id":B,"ok":True}; s=base(**{**s,"run_state":"RS_RUNNING","work_active":True,"now_ms":now+1,"tx_pending":None})
        steps.append(step(e,s,accepted=True,action="tx_released"))
    e={"kind":"terminal_response","now_ms":60,"operation_token":"run-A","session_id":S,"boot_id":B,"request_seq":3,"wire_response":{"type_name":"RUN_COMPLETE","reply_to_seq":3,"payload_hex":complete_payload()}}
    s=base(**{**s,"run_state":"RS_COMPLETING","work_active":True,"operation":None,"operation_token":None,"now_ms":60,"tx_seq":9,"tx_generation":8,"tx_pending":tx("RUN_COMPLETE",3,complete_payload(),"RUN_COMPLETE","RS_READY",8,60,30,30000,8)})
    steps.append(step(e,s,accepted=True,action="prepare_terminal"))
    e={"kind":"tx_done","now_ms":61,"seq":8,"token":8,"session_id":S,"boot_id":B,"ok":True}; s=base(**{**s,"run_state":"RS_READY","work_active":False,"now_ms":61,"tx_pending":None,"active_run_id":0,"admit_seq":0,"run_start_ms":None,"last_owner_hb_ms":None,"samples":[]})
    steps.append(step(e,s,accepted=True,action="tx_released"))
    q=at(rx(RUN_START,run_payload(),run=R2,seq=4,token="run-B"),70); s=base(**{**s,"run_state":"RS_RUNNING","work_active":True,"operation":"run","operation_token":"run-B","now_ms":70,"last_rx_seq":4,"active_run_id":R2,"highest_run_id":R2,"admit_seq":4,"run_start_ms":70,"last_owner_hb_ms":70,"counters":{"accepted":4},"tx_seq":10,"tx_generation":9,"tx_pending":tx("RUN_ACCEPTED",4,"2021222324252627040000","RUN_ACCEPTED","RS_RUNNING",9,70,70,1000,9),"cache":{"request_logical_hex":q["logical_hex"],"response":{"type_name":"RUN_ACCEPTED","reply_to_seq":4,"payload_hex":"2021222324252627040000","seq":9}}})
    steps.append(step(q,s,accepted=True,action="start_run"))
    return {"id":"device/full_hello_selftest_four_samples_terminal_next_run","requirements":["R2-2","R2-3","R2-5"],"start":base(),"steps":steps}


def ownership_failures() -> dict:
    start=base(run_state="RS_SELFTEST",work_active=True,operation="selftest",operation_token="self-X",now_ms=100,tx_seq=7,bound_session_id=S,last_rx_seq=5,selftest_req_seq=5,selftest_start_ms=100)
    q=at(rx(ABORT,b"\x02",run=0,seq=6),200)
    cancel={"target":"selftest","request_seq":6,"reason_code":2,"operation_token":"self-X","session_id":S,"boot_id":B,"start_ms":200,"budget_ms":1000,"expired":False,"failure_diagnostic":False}
    s=base(**{**start,"run_state":"RS_ABORTING","now_ms":200,"last_rx_seq":6,"counters":{"accepted":1},"cache":{"request_logical_hex":q["logical_hex"],"response":None},"cancellation":cancel})
    aborted={"type_name":"ABORTED","reply_to_seq":6,"payload_hex":abort_payload(2),"seq":7}
    done=base(**{**s,"run_state":"RS_COMPLETING","operation":None,"operation_token":None,"now_ms":202,"tx_seq":8,"tx_generation":1,"cancellation":None,"tx_pending":tx("ABORTED",6,abort_payload(2),"ABORTED","RS_SESSION",7,202,200,1000,1),"cache":{"request_logical_hex":q["logical_hex"],"response":aborted}})
    released=base(**{**done,"run_state":"RS_SESSION","work_active":False,"now_ms":203,"tx_pending":None,"selftest_req_seq":0,"selftest_start_ms":None})
    steps=[step(q,s,accepted=True,action="request_cancel"),
           step({"kind":"selftest_done","now_ms":201,"operation_token":"self-X","session_id":S,"boot_id":B,"request_seq":5,"overall":1,"attempted":4,"passed":4,"detail_flags":0},base(**{**s,"now_ms":201}),accepted=False,action="late_or_wrong_selftest"),
           step({"kind":"cancel_done","now_ms":202,"target":"selftest","request_seq":6,"operation_token":"self-X","session_id":S,"boot_id":B},done,accepted=True,action="prepare_aborted"),
           step({"kind":"tx_done","now_ms":203,"seq":7,"token":1,"session_id":S,"boot_id":B,"ok":True},released,accepted=True,action="tx_released")]
    return {"id":"device/selftest_abort_late_callback_and_tx","requirements":["R2-2","R2-3","R2-5"],"start":start,"steps":steps}


def deadline_and_capacity() -> dict:
    pending=tx("RUN_COMPLETE",4,complete_payload(),"RUN_COMPLETE","RS_READY",65535,0xffffff00,0xffffff00,30000)
    start=base(run_state="RS_COMPLETING",work_active=True,operation=None,operation_token=None,tx_pending=pending,now_ms=0xffffff00,tx_seq=65536,bound_session_id=S,run_start_ms=0xffffff00)
    at_deadline=(0xffffff00+30000)&0xffffffff
    s=base(**{**start,"run_state":"RS_FAULT","work_active":True,"now_ms":at_deadline,"tx_pending":dict(pending,expired=True),"expired_conditions":["TX_DEADLINE"],"counters":{"rejected_TE_DEADLINE":1}})
    released=base(**{**s,"work_active":False,"now_ms":(at_deadline+1)&0xffffffff,"tx_pending":None})
    steps=[step({"kind":"tick","now_ms":at_deadline},s,accepted=False,action="expiry",due=["TX_DEADLINE"]),step({"kind":"tx_done","now_ms":(at_deadline+1)&0xffffffff,"seq":65535,"token":1,"session_id":S,"boot_id":B,"ok":True},released,accepted=False,action="expired_tx_released")]
    return {"id":"device/terminal_deadline_equality_rollover_and_late_tx","requirements":["R2-3","R2-4","R2-5"],"start":start,"steps":steps}


def driver_failure_terminal() -> dict:
    """A non-OK driver callback cannot become a synthetic successful sample."""
    admission=at(rx(RUN_START,run_payload(),run=R,seq=7,token="run-D"),100)
    cached={"request_logical_hex":admission["logical_hex"],"response":{"type_name":"RUN_ACCEPTED","reply_to_seq":7,"payload_hex":"2021222324252627040000","seq":9}}
    start=base(run_state="RS_RUNNING",work_active=True,operation="run",operation_token="run-D",now_ms=100,bound_session_id=S,last_rx_seq=7,active_run_id=R,highest_run_id=R,admit_seq=7,run_start_ms=100,last_owner_hb_ms=100,tx_seq=10,tx_generation=9,cache=cached)
    cancel={"target":"run","request_seq":None,"reason_code":None,"operation_token":"run-D","session_id":S,"boot_id":B,"start_ms":110,"budget_ms":1000,"expired":False,"failure_diagnostic":True}
    cancelled=base(**{**start,"run_state":"RS_ABORTING","now_ms":110,"first_driver_status":6,"cancellation":cancel})
    payload=failed_complete_payload(0,6,1234,0)
    prepared=base(**{**cancelled,"run_state":"RS_COMPLETING","operation":None,"operation_token":None,"now_ms":111,"tx_seq":11,"tx_generation":10,"cancellation":None,"tx_pending":tx("RUN_COMPLETE",7,payload,"RUN_COMPLETE","RS_READY",10,111,110,1000,10)})
    released=base(**{**prepared,"run_state":"RS_READY","work_active":False,"now_ms":112,"tx_pending":None,"active_run_id":0,"admit_seq":0,"run_start_ms":None,"last_owner_hb_ms":None,"samples":[]})
    steps=[step({"kind":"conversion_done","now_ms":110,"operation_token":"run-D","session_id":S,"boot_id":B,"request_seq":7,"channel_index":0,"raw_code":0,"config_readback":0,"driver_status":6,"t_start_us":1000,"t_ready_us":1040,"t_result_us":1080},cancelled,accepted=False,action="driver_failure_cancel"),
           step({"kind":"cancel_done","now_ms":111,"target":"run","request_seq":None,"operation_token":"run-D","session_id":S,"boot_id":B,"run_elapsed_us":1234,"missed_heartbeats":0},prepared,accepted=True,action="prepare_failed_terminal"),
           step({"kind":"tx_done","now_ms":112,"seq":10,"token":10,"session_id":S,"boot_id":B,"ok":True},released,accepted=True,action="tx_released")]
    return {"id":"device/driver_failure_cancellation_failed_terminal","requirements":["R2-2","R2-3","D37"],"start":start,"steps":steps}


def run_wall_with_partial_expiry() -> dict:
    """Expiry is evaluated as a set: partial cleanup cannot hide run-wall expiry."""
    admission=at(rx(RUN_START,run_payload(),run=R,seq=8,token="run-W"),28000)
    cached={"request_logical_hex":admission["logical_hex"],"response":{"type_name":"RUN_ACCEPTED","reply_to_seq":8,"payload_hex":"2021222324252627040000","seq":4}}
    start=base(run_state="RS_RUNNING",work_active=True,operation="run",operation_token="run-W",now_ms=28000,bound_session_id=S,last_rx_seq=8,active_run_id=R,highest_run_id=R,admit_seq=8,run_start_ms=200,last_owner_hb_ms=28000,tx_seq=5,tx_generation=4,cache=cached,partial_frame={"age_start_ms":27950})
    now=30200
    cancel={"target":"run","request_seq":None,"reason_code":None,"operation_token":"run-W","session_id":S,"boot_id":B,"start_ms":now,"budget_ms":1000,"expired":False,"failure_diagnostic":True}
    expired=base(**{**start,"run_state":"RS_ABORTING","now_ms":now,"partial_frame":None,"cancellation":cancel,"expired_conditions":["RUN_DEADLINE"],"counters":{"partial_expiry":1,"rejected_TE_DEADLINE":2}})
    payload=failed_complete_payload(0,0,30000000,0)
    prepared=base(**{**expired,"run_state":"RS_COMPLETING","operation":None,"operation_token":None,"now_ms":30201,"tx_seq":6,"tx_generation":5,"cancellation":None,"tx_pending":tx("RUN_COMPLETE",8,payload,"RUN_COMPLETE","RS_READY",5,30201,now,1000,5)})
    released=base(**{**prepared,"run_state":"RS_READY","work_active":False,"now_ms":30202,"tx_pending":None,"active_run_id":0,"admit_seq":0,"run_start_ms":None,"last_owner_hb_ms":None,"samples":[]})
    steps=[step({"kind":"tick","now_ms":now},expired,accepted=False,action="expiry",due=["PARTIAL_FRAME_EXPIRY","RUN_DEADLINE"]),
           step({"kind":"cancel_done","now_ms":30201,"target":"run","request_seq":None,"operation_token":"run-W","session_id":S,"boot_id":B,"run_elapsed_us":30000000,"missed_heartbeats":0},prepared,accepted=True,action="prepare_failed_terminal"),
           step({"kind":"tx_done","now_ms":30202,"seq":5,"token":5,"session_id":S,"boot_id":B,"ok":True},released,accepted=True,action="tx_released")]
    return {"id":"device/run_wall_and_partial_expiry_failed_terminal","requirements":["R2-4","R2-5","D35","D37"],"start":start,"steps":steps}


def heartbeat_ack_payload(run_state_value: int, uptime_us: int) -> str:
    return (u8(run_state_value) + u32(uptime_us)).hex()


def error_payload(klass: int, detail: int, offending_type: int, offending_seq: int) -> str:
    return (bytes([klass, detail, offending_type, 0]) + u16(offending_seq)).hex()


RUN_ACCEPTED_ECHO = "2021222324252627040000"


def duplicate_after_heartbeat() -> dict:
    """Duplicate request after an intervening heartbeat (sections 7.3, 7.4, 11.3).

    The cache holds exactly one entry, so the heartbeat displaces the RUN_START.
    An exact heartbeat retransmission is served from that entry verbatim, consumes
    no transmit sequence and -- because only a *valid new* owner heartbeat renews
    supervision -- does not push the host-loss deadline out.  The now stale
    RUN_START duplicate is older than the single entry and is rejected rather than
    re-executed.  Host-loss then expires 3000 ms after the one renewing heartbeat.
    """
    uptime = 1_000_000
    admission = at(rx(RUN_START, run_payload(), run=R, seq=3, token="run-H"), 1000)
    admitted_cache = {"request_logical_hex": admission["logical_hex"],
                      "response": {"type_name": "RUN_ACCEPTED", "reply_to_seq": 3,
                                   "payload_hex": RUN_ACCEPTED_ECHO, "seq": 3}}
    start = base(run_state="RS_RUNNING", work_active=True, operation="run",
                 operation_token="run-H", now_ms=1000, bound_session_id=S,
                 last_rx_seq=3, active_run_id=R, highest_run_id=R, admit_seq=3,
                 run_start_ms=1000, last_owner_hb_ms=1000, tx_seq=4, tx_generation=3,
                 selftest_overall=1, uptime_us=uptime, counters={"accepted": 3},
                 cache=admitted_cache)

    hb = at(rx(HEARTBEAT, b"", run=R, seq=4), 1500)
    ack_hex = heartbeat_ack_payload(3, uptime)          # 3 = RS_RUNNING, section 9.4
    ack = {"type_name": "HEARTBEAT_ACK", "reply_to_seq": 4, "payload_hex": ack_hex}
    renewed = base(**{**start, "now_ms": 1500, "last_rx_seq": 4,
                      "last_owner_hb_ms": 1500, "tx_seq": 5, "tx_generation": 4,
                      "counters": {"accepted": 4},
                      "tx_pending": tx("HEARTBEAT_ACK", 4, ack_hex, "HEARTBEAT_ACK",
                                       "RS_RUNNING", 4, 1500, 1500, 1000, 4),
                      "cache": {"request_logical_hex": hb["logical_hex"],
                                "response": dict(ack, seq=4)}})
    released = base(**{**renewed, "now_ms": 1501, "tx_pending": None})

    # The exact retransmission is served from the retained entry verbatim,
    # including its original sequence 4: it consumes no transmit sequence and
    # renews no supervision deadline (section 7.4).  Emitting those stored bytes
    # is still an outgoing transmission, so the device takes fresh ownership of
    # the single outgoing buffer under a new TX generation token (D36), and that
    # ownership must be released by a matching tx_done inside the TX budget.
    dup = at(rx(HEARTBEAT, b"", run=R, seq=4), 2600)
    served = base(**{**released, "work_active": True, "now_ms": 2600,
                     "tx_generation": 5,
                     "tx_pending": tx("HEARTBEAT_ACK", 4, ack_hex, "HEARTBEAT_ACK",
                                      "RS_RUNNING", 4, 2600, 2600, 1000, 5),
                     "counters": {"accepted": 4, "duplicate": 1}})
    # D36: only the TX buffer is released; operation="run" still owns work.
    served_released = base(**{**served, "work_active": True, "now_ms": 2650,
                              "tx_pending": None})

    # Older than the single cached entry: rejected, never re-executed, never
    # answered on the wire (sections 7.3, 9.6).
    stale = at(rx(RUN_START, run_payload(), run=R, seq=3, token="run-H"), 2700)
    rejected = base(**{**served_released, "now_ms": 2700,
                       "counters": {"accepted": 4, "duplicate": 1, "replay": 1,
                                    "rejected_TE_SEQUENCE": 1}})

    # 3000 ms after the last *valid* owner heartbeat, not after the duplicate.
    loss_at = 1500 + 3000
    cancel = {"target": "run", "request_seq": None, "reason_code": None,
              "operation_token": "run-H", "session_id": S, "boot_id": B,
              "start_ms": loss_at, "budget_ms": 1000, "expired": False,
              "failure_diagnostic": True}
    expired = base(**{**rejected, "run_state": "RS_ABORTING", "now_ms": loss_at,
                      "cancellation": cancel, "expired_conditions": ["HOST_LOSS"],
                      "counters": {"accepted": 4, "duplicate": 1, "replay": 1,
                                   "rejected_TE_SEQUENCE": 1,
                                   "rejected_TE_DEADLINE": 1,
                                   "missed_heartbeat": 1}})
    failed = failed_complete_payload(0, 0, 3_501_000, 3)
    prepared = base(**{**expired, "run_state": "RS_COMPLETING", "operation": None,
                       "operation_token": None, "now_ms": loss_at + 1, "tx_seq": 6,
                       "tx_generation": 6, "cancellation": None,
                       "tx_pending": tx("RUN_COMPLETE", 3, failed, "RUN_COMPLETE",
                                        "RS_FAULT", 5, loss_at + 1, loss_at, 1000, 6)})
    # Host loss releases locally in RS_FAULT: no receipt by the host is claimed.
    final = base(**{**prepared, "run_state": "RS_FAULT", "work_active": False,
                    "now_ms": loss_at + 2, "tx_pending": None, "active_run_id": 0,
                    "admit_seq": 0, "run_start_ms": None, "last_owner_hb_ms": None,
                    "samples": []})

    steps = [step(hb, renewed, accepted=True, action="renew_liveness"),
             step({"kind": "tx_done", "now_ms": 1501, "seq": 4, "token": 4,
                   "session_id": S, "boot_id": B, "ok": True}, released,
                  accepted=True, action="tx_released"),
             step(dup, served, accepted=False, action="none"),
             step({"kind": "tx_done", "now_ms": 2650, "seq": 4, "token": 5,
                   "session_id": S, "boot_id": B, "ok": True}, served_released,
                  accepted=True, action="tx_released"),
             step(stale, rejected, accepted=False, action="none",
                  local_class="TE_SEQUENCE"),
             step({"kind": "tick", "now_ms": loss_at}, expired, accepted=False,
                  action="expiry", due=["HOST_LOSS"]),
             step({"kind": "cancel_done", "now_ms": loss_at + 1, "target": "run",
                   "request_seq": None, "operation_token": "run-H", "session_id": S,
                   "boot_id": B, "run_elapsed_us": 3_501_000,
                   "missed_heartbeats": 3}, prepared, accepted=True,
                  action="prepare_failed_terminal"),
             step({"kind": "tx_done", "now_ms": loss_at + 2, "seq": 5, "token": 6,
                   "session_id": S, "boot_id": B, "ok": True}, final,
                  accepted=True, action="tx_released")]
    return {"id": "device/duplicate_request_after_intervening_heartbeat",
            "requirements": ["R2-4", "R2-5", "D36", "D37"],
            "start": start, "steps": steps}


def busy_hello_then_quiescent_rebind() -> dict:
    """Busy HELLO refusal, ownership release, then a genuinely quiescent rebind.

    A HELLO never resets live work, the bound owner's included (section 10.1): the
    owner's HELLO during a run is answered TE_STATE/NOT_QUIESCENT and changes no
    lifecycle state.  Only after the ABORT cancellation completes *and* its TX
    ownership is released is the device quiescent, so the fresh session can bind.
    Binding clears the run, selftest and cache state and restarts TX sequence 1
    (section 7.1); the boot-local counters survive (section 7.4).
    """
    uptime = 5_000_000
    admission = at(rx(RUN_START, run_payload(), run=R, seq=5, token="run-Q"), 5000)
    admitted_cache = {"request_logical_hex": admission["logical_hex"],
                      "response": {"type_name": "RUN_ACCEPTED", "reply_to_seq": 5,
                                   "payload_hex": RUN_ACCEPTED_ECHO, "seq": 5}}
    start = base(run_state="RS_RUNNING", work_active=True, operation="run",
                 operation_token="run-Q", now_ms=5000, bound_session_id=S,
                 last_rx_seq=5, active_run_id=R, highest_run_id=R, admit_seq=5,
                 run_start_ms=5000, last_owner_hb_ms=5000, tx_seq=6, tx_generation=5,
                 selftest_overall=1, uptime_us=uptime, counters={"accepted": 5},
                 cache=admitted_cache)

    # TE_STATE = 0x08, NOT_QUIESCENT = 2, offending type HELLO = 0x01 (section 9.3).
    busy = at(rx(HELLO, hello_payload(), boot=0, seq=6), 5200)
    err_hex = error_payload(0x08, 2, HELLO, 6)
    err = {"type_name": "ERROR", "reply_to_seq": 6, "payload_hex": err_hex}
    refused = base(**{**start, "now_ms": 5200, "last_rx_seq": 6, "tx_seq": 7,
                      "tx_generation": 6,
                      "counters": {"accepted": 5, "rejected_TE_STATE": 1},
                      "tx_pending": tx("ERROR", 6, err_hex, "ERROR", "RS_RUNNING",
                                       6, 5200, 5200, 1000, 6),
                      # The cache holds the last *accepted* command and its
                      # correlated response only (section 7.4, D36).  A rejected
                      # HELLO and its ERROR never displace the accepted
                      # RUN_START entry, so a later exact RUN_START duplicate is
                      # still served rather than re-executed.
                      "cache": admitted_cache})
    err_released = base(**{**refused, "now_ms": 5201, "tx_pending": None})

    ab = at(rx(ABORT, b"\x05", run=R, seq=7), 5300)
    cancel = {"target": "run", "request_seq": 7, "reason_code": 5,
              "operation_token": "run-Q", "session_id": S, "boot_id": B,
              "start_ms": 5300, "budget_ms": 1000, "expired": False,
              "failure_diagnostic": False}
    aborting = base(**{**err_released, "run_state": "RS_ABORTING", "now_ms": 5300,
                       "last_rx_seq": 7, "cancellation": cancel,
                       "counters": {"accepted": 6, "rejected_TE_STATE": 1},
                       "cache": {"request_logical_hex": ab["logical_hex"],
                                 "response": None}})
    aborted = {"type_name": "ABORTED", "reply_to_seq": 7,
               "payload_hex": abort_payload(5), "seq": 7}
    completing = base(**{**aborting, "run_state": "RS_COMPLETING", "operation": None,
                         "operation_token": None, "now_ms": 5400, "tx_seq": 8,
                         "tx_generation": 7, "cancellation": None,
                         "tx_pending": tx("ABORTED", 7, abort_payload(5), "ABORTED",
                                          "RS_READY", 7, 5400, 5300, 1000, 7),
                         "cache": {"request_logical_hex": ab["logical_hex"],
                                   "response": aborted}})
    # Ownership of the outgoing buffer ends here; only now is the device quiescent.
    quiescent = base(**{**completing, "run_state": "RS_READY", "work_active": False,
                        "now_ms": 5401, "tx_pending": None, "active_run_id": 0,
                        "admit_seq": 0, "run_start_ms": None,
                        "last_owner_hb_ms": None, "samples": []})

    fresh = at(rx(HELLO, hello_payload(), session=S2, boot=0, seq=1), 6000)
    ack_hex = ("0001deadbeef42454e43482d4d53504d302d41000000000000010102030405060708"
               "a1b2c3d4e5f60718000000000000000000000000c004")
    ack = {"type_name": "HELLO_ACK", "reply_to_seq": 1, "payload_hex": ack_hex}
    bound = base(**{**quiescent, "run_state": "RS_SESSION", "work_active": True,
                    "now_ms": 6000, "bound_session_id": S2, "last_rx_seq": 1,
                    "tx_seq": 2, "tx_generation": 8, "highest_run_id": 0,
                    "selftest_overall": None, "selftest_req_seq": 0,
                    "counters": {"accepted": 7, "rejected_TE_STATE": 1},
                    "tx_pending": tx("HELLO_ACK", 1, ack_hex, "HELLO_ACK",
                                     "RS_SESSION", 1, 6000, 6000, 1000, 8,
                                     session=S2),
                    "cache": {"request_logical_hex": fresh["logical_hex"],
                              "response": dict(ack, seq=1)}})
    settled = base(**{**bound, "work_active": False, "now_ms": 6001,
                      "tx_pending": None})

    steps = [step(busy, refused, accepted=False, action="none",
                  local_class="TE_STATE"),
             step({"kind": "tx_done", "now_ms": 5201, "seq": 6, "token": 6,
                   "session_id": S, "boot_id": B, "ok": True}, err_released,
                  accepted=True, action="tx_released"),
             step(ab, aborting, accepted=True, action="request_cancel"),
             step({"kind": "cancel_done", "now_ms": 5400, "target": "run",
                   "request_seq": 7, "operation_token": "run-Q", "session_id": S,
                   "boot_id": B}, completing, accepted=True,
                  action="prepare_aborted"),
             step({"kind": "tx_done", "now_ms": 5401, "seq": 7, "token": 7,
                   "session_id": S, "boot_id": B, "ok": True}, quiescent,
                  accepted=True, action="tx_released"),
             step(fresh, bound, accepted=True, action="bind"),
             step({"kind": "tx_done", "now_ms": 6001, "seq": 1, "token": 8,
                   "session_id": S2, "boot_id": B, "ok": True}, settled,
                  accepted=True, action="tx_released")]
    return {"id": "device/busy_hello_refused_then_quiescent_rebind",
            "requirements": ["R2-2", "R2-3", "R2-5", "D36"],
            "start": start, "steps": steps}


def diagnostic_start(token: str, now: int, run_id: int, seq: int, tx_seq: int) -> tuple:
    """Common compact setup: one admitted, running, already-acknowledged run.

    D37 starts the 1000 ms failure-diagnostic budget at the failure trigger, so
    every case below only needs an owner that is running with no outstanding TX.
    """
    admission = at(rx(RUN_START, run_payload(), run=run_id, seq=seq, token=token), now)
    cached = {"request_logical_hex": admission["logical_hex"],
              "response": {"type_name": "RUN_ACCEPTED", "reply_to_seq": seq,
                           "payload_hex": RUN_ACCEPTED_ECHO, "seq": tx_seq - 1}}
    start = base(run_state="RS_RUNNING", work_active=True, operation="run",
                 operation_token=token, now_ms=now, bound_session_id=S,
                 last_rx_seq=seq, active_run_id=run_id, highest_run_id=run_id,
                 admit_seq=seq, run_start_ms=now, last_owner_hb_ms=now,
                 tx_seq=tx_seq, tx_generation=tx_seq - 1, selftest_overall=1,
                 counters={"accepted": seq}, cache=cached)
    return start, cached


def diagnostic_cancel(token: str, at_ms: int) -> dict:
    """The D37 failure-diagnostic cancellation record for a driver failure.

    It is unsolicited (no ABORT), so there is no request sequence or reason code;
    the budget is the existing bounded cancellation budget, not a new timer.
    """
    return {"target": "run", "request_seq": None, "reason_code": None,
            "operation_token": token, "session_id": S, "boot_id": B,
            "start_ms": at_ms, "budget_ms": 1000, "expired": False,
            "failure_diagnostic": True}


def diagnostic_cancel_before_deadline() -> dict:
    """Cancellation completing just *before* the 1000 ms diagnostic deadline.

    Trigger at 20050 sets the deadline at 21050 (D37).  A second driver failure
    at 20500 arrives while cancellation is already outstanding: the run is no
    longer in its executing phase, so it is not accepted and cannot overwrite the
    *first* observed driver status, which D37 requires the failed terminal to
    carry.  The matching callback at 21040 is inside the budget, so the failed
    RUN_COMPLETE may be prepared with the caller's explicit measured elapsed and
    missed-heartbeat fields, and its TX inherits the same 20050-based deadline.
    Release at 21049 is still inside that budget, so the device reaches genuinely
    quiescent RS_READY with the run record cleared.
    """
    token = "run-N"
    start, cached = diagnostic_start(token, 20000, R, 11, 12)
    trigger, deadline = 20050, 21050
    cancelled = base(**{**start, "run_state": "RS_ABORTING", "now_ms": trigger,
                        "first_driver_status": 6,
                        "cancellation": diagnostic_cancel(token, trigger)})
    # Repeated failure while cancellation is outstanding: retained, not replaced.
    repeated = base(**{**cancelled, "now_ms": 20500})
    payload = failed_complete_payload(0, 6, 1_040_000, 0)
    prepared = base(**{**repeated, "run_state": "RS_COMPLETING", "operation": None,
                       "operation_token": None, "now_ms": 21040, "tx_seq": 13,
                       "tx_generation": 12, "cancellation": None,
                       "tx_pending": tx("RUN_COMPLETE", 11, payload, "RUN_COMPLETE",
                                        "RS_READY", 12, 21040, trigger, 1000, 12)})
    released = base(**{**prepared, "run_state": "RS_READY", "work_active": False,
                       "now_ms": deadline - 1, "tx_pending": None,
                       "active_run_id": 0, "admit_seq": 0, "run_start_ms": None,
                       "last_owner_hb_ms": None, "samples": []})
    steps = [step({"kind": "conversion_done", "now_ms": trigger,
                   "operation_token": token, "session_id": S, "boot_id": B,
                   "request_seq": 11, "channel_index": 0, "raw_code": 0,
                   "config_readback": 0, "driver_status": 6, "t_start_us": 2000,
                   "t_ready_us": 2040, "t_result_us": 2080}, cancelled,
                  accepted=False, action="driver_failure_cancel"),
             step({"kind": "conversion_done", "now_ms": 20500,
                   "operation_token": token, "session_id": S, "boot_id": B,
                   "request_seq": 11, "channel_index": 1, "raw_code": 0,
                   "config_readback": 0, "driver_status": 9, "t_start_us": 3000,
                   "t_ready_us": 3040, "t_result_us": 3080}, repeated,
                  accepted=False, action="late_or_wrong_conversion"),
             step({"kind": "cancel_done", "now_ms": 21040, "target": "run",
                   "request_seq": None, "operation_token": token, "session_id": S,
                   "boot_id": B, "run_elapsed_us": 1_040_000,
                   "missed_heartbeats": 0}, prepared, accepted=True,
                  action="prepare_failed_terminal"),
             step({"kind": "tx_done", "now_ms": deadline - 1, "seq": 12,
                   "token": 12, "session_id": S, "boot_id": B, "ok": True},
                  released, accepted=True, action="tx_released")]
    return {"id": "device/diagnostic_cancel_before_deadline_first_status_retained",
            "requirements": ["R2-2", "R2-3", "R2-5", "D36", "D37"],
            "start": start, "steps": steps}


def diagnostic_cancel_at_deadline() -> dict:
    """Cancellation completing exactly *at* the diagnostic deadline.

    Same trigger at 20050, so the budget elapses at exactly 21050: D37's bound is
    reached, not merely approached, and an expired cancellation may not produce a
    frame or a success transition.  Expiry is evaluated before the event's own
    action, so the tick at 21050 counts ABORT_DEADLINE (D35) and faults the device
    while the operation and its cancellation remain owned -- there is no false
    quiescence, and no ABORTED or RUN_COMPLETE is ever prepared.  A callback for a
    different operation token does not release that ownership (D36); only the
    actual matching callback does, and it retires the work without a response.
    The run record stays, because no terminal TX was released to clear it.
    """
    token = "run-E"
    start, cached = diagnostic_start(token, 20000, R, 11, 12)
    trigger, deadline = 20050, 21050
    cancelled = base(**{**start, "run_state": "RS_ABORTING", "now_ms": trigger,
                        "first_driver_status": 6,
                        "cancellation": diagnostic_cancel(token, trigger)})
    expired_cancel = dict(diagnostic_cancel(token, trigger), expired=True)
    expired = base(**{**cancelled, "run_state": "RS_FAULT", "now_ms": deadline,
                      "cancellation": expired_cancel,
                      "expired_conditions": ["ABORT_DEADLINE"],
                      "counters": {"accepted": 11, "rejected_TE_DEADLINE": 1}})
    # Wrong owner: ownership of the expired cancellation is retained.
    retained = base(**{**expired, "now_ms": 21060})
    retired = base(**{**retained, "work_active": False, "now_ms": 21070,
                      "operation": None, "operation_token": None,
                      "cancellation": None})
    steps = [step({"kind": "conversion_done", "now_ms": trigger,
                   "operation_token": token, "session_id": S, "boot_id": B,
                   "request_seq": 11, "channel_index": 0, "raw_code": 0,
                   "config_readback": 0, "driver_status": 6, "t_start_us": 2000,
                   "t_ready_us": 2040, "t_result_us": 2080}, cancelled,
                  accepted=False, action="driver_failure_cancel"),
             step({"kind": "tick", "now_ms": deadline}, expired, accepted=False,
                  action="expiry", due=["ABORT_DEADLINE"]),
             step({"kind": "cancel_done", "now_ms": 21060, "target": "run",
                   "request_seq": None, "operation_token": "run-Z",
                   "session_id": S, "boot_id": B, "run_elapsed_us": 1_010_000,
                   "missed_heartbeats": 0}, retained, accepted=False,
                  action="late_or_wrong_cancel"),
             step({"kind": "cancel_done", "now_ms": 21070, "target": "run",
                   "request_seq": None, "operation_token": token, "session_id": S,
                   "boot_id": B, "run_elapsed_us": 1_020_000,
                   "missed_heartbeats": 0}, retired, accepted=False,
                  action="cancelled_without_response")]
    return {"id": "device/diagnostic_cancel_at_deadline_expiry_first_no_response",
            "requirements": ["R2-3", "R2-4", "R2-5", "D35", "D36", "D37"],
            "start": start, "steps": steps}


def diagnostic_terminal_tx_shared_deadline() -> dict:
    """The failed terminal TX keeps the original diagnostic deadline.

    The trigger at 40100 fixes one 1000 ms budget for cancellation *and* its TX
    (D37: "TX must finish within that same failure-diagnostic budget").  The
    callback arrives late at 41000, leaving only 100 ms: the prepared TX is dated
    from 40100, not from 41000, so the tick at 41100 is due.  Had completing the
    cancellation restarted the budget, that tick would have been silent and the
    device would have claimed 900 further milliseconds.  The expired descriptor
    keeps ownership until an actual matching tx_done arrives at 41150, and that
    late release stays RS_FAULT rather than reaching the RS_READY it named.
    """
    token = "run-T"
    start, cached = diagnostic_start(token, 40000, R2, 13, 20)
    trigger, deadline = 40100, 41100
    cancelled = base(**{**start, "run_state": "RS_ABORTING", "now_ms": trigger,
                        "first_driver_status": 4,
                        "cancellation": diagnostic_cancel(token, trigger)})
    payload = failed_complete_payload(0, 4, 1_000_000, 0)
    pending = tx("RUN_COMPLETE", 13, payload, "RUN_COMPLETE", "RS_READY", 20,
                 41000, trigger, 1000, 20)
    prepared = base(**{**cancelled, "run_state": "RS_COMPLETING", "operation": None,
                       "operation_token": None, "now_ms": 41000, "tx_seq": 21,
                       "tx_generation": 20, "cancellation": None,
                       "tx_pending": pending})
    expired = base(**{**prepared, "run_state": "RS_FAULT", "now_ms": deadline,
                      "tx_pending": dict(pending, expired=True),
                      "expired_conditions": ["TX_DEADLINE"],
                      "counters": {"accepted": 13, "rejected_TE_DEADLINE": 1}})
    released = base(**{**expired, "work_active": False, "now_ms": 41150,
                       "tx_pending": None})
    steps = [step({"kind": "conversion_done", "now_ms": trigger,
                   "operation_token": token, "session_id": S, "boot_id": B,
                   "request_seq": 13, "channel_index": 0, "raw_code": 0,
                   "config_readback": 0, "driver_status": 4, "t_start_us": 5000,
                   "t_ready_us": 5040, "t_result_us": 5080}, cancelled,
                  accepted=False, action="driver_failure_cancel"),
             step({"kind": "cancel_done", "now_ms": 41000, "target": "run",
                   "request_seq": None, "operation_token": token, "session_id": S,
                   "boot_id": B, "run_elapsed_us": 1_000_000,
                   "missed_heartbeats": 0}, prepared, accepted=True,
                  action="prepare_failed_terminal"),
             step({"kind": "tick", "now_ms": deadline}, expired, accepted=False,
                  action="expiry", due=["TX_DEADLINE"]),
             step({"kind": "tx_done", "now_ms": 41150, "seq": 20, "token": 20,
                   "session_id": S, "boot_id": B, "ok": True}, released,
                  accepted=False, action="expired_tx_released")]
    return {"id": "device/diagnostic_terminal_tx_shared_deadline_late_release",
            "requirements": ["R2-3", "R2-4", "R2-5", "D36", "D37"],
            "start": start, "steps": steps}


def diagnostic_cancel_arrival_equals_deadline() -> dict:
    """Matching cancel_done arriving exactly at the deadline, with no tick first.

    Batch 3 reached the same instant via an explicit tick, so expiry and the
    callback were separate events.  Here the callback itself is the only event at
    51100 = 50100 + 1000.  Expiry is evaluated for the event's own timestamp before
    the event is processed, so the D37 budget is already reached when the callback
    is examined: ABORT_DEADLINE is counted once (D35), the device faults, and the
    callback -- although it is the genuine matching one and does release ownership
    (D36) -- may not create a failed terminal response, because an expired
    cancellation cannot produce a frame or a success transition (D37).  The run
    record therefore survives: no terminal TX was released to clear it.
    """
    token = "run-K"
    start, cached = diagnostic_start(token, 50000, R, 15, 24)
    trigger, deadline = 50100, 51100
    cancelled = base(**{**start, "run_state": "RS_ABORTING", "now_ms": trigger,
                        "first_driver_status": 7,
                        "cancellation": diagnostic_cancel(token, trigger)})
    retired = base(**{**cancelled, "run_state": "RS_FAULT", "work_active": False,
                      "now_ms": deadline, "operation": None,
                      "operation_token": None, "cancellation": None,
                      "expired_conditions": ["ABORT_DEADLINE"],
                      "counters": {"accepted": 15, "rejected_TE_DEADLINE": 1}})
    steps = [step({"kind": "conversion_done", "now_ms": trigger,
                   "operation_token": token, "session_id": S, "boot_id": B,
                   "request_seq": 15, "channel_index": 0, "raw_code": 0,
                   "config_readback": 0, "driver_status": 7, "t_start_us": 7000,
                   "t_ready_us": 7040, "t_result_us": 7080}, cancelled,
                  accepted=False, action="driver_failure_cancel"),
             step({"kind": "cancel_done", "now_ms": deadline, "target": "run",
                   "request_seq": None, "operation_token": token, "session_id": S,
                   "boot_id": B, "run_elapsed_us": 1_100_000,
                   "missed_heartbeats": 0}, retired, accepted=False,
                  action="cancelled_without_response")]
    return {"id": "device/diagnostic_cancel_arrival_equals_deadline_no_tick",
            "requirements": ["R2-3", "R2-4", "D35", "D36", "D37"],
            "start": start, "steps": steps}


def diagnostic_tx_arrival_equals_deadline() -> dict:
    """Matching tx_done arriving exactly at the shared TX deadline, no tick first.

    The trigger at 60100 fixes one 1000 ms budget for the cancellation and its TX
    (D37).  The callback at 60600 is inside it, so the failed RUN_COMPLETE is
    prepared and dated from 60100; the descriptor names RS_READY as its release
    target.  The only later event is the genuine matching tx_done at exactly 61100.
    Expiry still wins over that arrival: the transmission did not finish within the
    failure-diagnostic budget, so the release is a late one and the device stays in
    RS_FAULT rather than reaching the RS_READY the descriptor named (D36).  No
    successful completion may be inferred from a completion callback that lands on
    the boundary.
    """
    token = "run-L"
    start, cached = diagnostic_start(token, 60000, R2, 17, 30)
    trigger, deadline = 60100, 61100
    cancelled = base(**{**start, "run_state": "RS_ABORTING", "now_ms": trigger,
                        "first_driver_status": 2,
                        "cancellation": diagnostic_cancel(token, trigger)})
    payload = failed_complete_payload(0, 2, 500_000, 0)
    pending = tx("RUN_COMPLETE", 17, payload, "RUN_COMPLETE", "RS_READY", 30,
                 60600, trigger, 1000, 30)
    prepared = base(**{**cancelled, "run_state": "RS_COMPLETING", "operation": None,
                       "operation_token": None, "now_ms": 60600, "tx_seq": 31,
                       "tx_generation": 30, "cancellation": None,
                       "tx_pending": pending})
    released = base(**{**prepared, "run_state": "RS_FAULT", "work_active": False,
                       "now_ms": deadline, "tx_pending": None,
                       "expired_conditions": ["TX_DEADLINE"],
                       "counters": {"accepted": 17, "rejected_TE_DEADLINE": 1}})
    steps = [step({"kind": "conversion_done", "now_ms": trigger,
                   "operation_token": token, "session_id": S, "boot_id": B,
                   "request_seq": 17, "channel_index": 0, "raw_code": 0,
                   "config_readback": 0, "driver_status": 2, "t_start_us": 9000,
                   "t_ready_us": 9040, "t_result_us": 9080}, cancelled,
                  accepted=False, action="driver_failure_cancel"),
             step({"kind": "cancel_done", "now_ms": 60600, "target": "run",
                   "request_seq": None, "operation_token": token, "session_id": S,
                   "boot_id": B, "run_elapsed_us": 500_000,
                   "missed_heartbeats": 0}, prepared, accepted=True,
                  action="prepare_failed_terminal"),
             step({"kind": "tx_done", "now_ms": deadline, "seq": 30, "token": 30,
                   "session_id": S, "boot_id": B, "ok": True}, released,
                  accepted=False, action="expired_tx_released")]
    return {"id": "device/diagnostic_tx_arrival_equals_deadline_no_tick",
            "requirements": ["R2-3", "R2-4", "D35", "D36", "D37"],
            "start": start, "steps": steps}






def simultaneous_expiry_saturation_repeated_ticks() -> dict:
    """Three deadlines due at one instant, then ticks that must add nothing.

    Every budget is reached by exact equality at 130000 (section 11.4: elapsed
    >= budget is expiry): the partial frame is 2000 ms old, the last valid owner
    heartbeat is 3000 ms old, and the run has used its whole 30000 ms wall time.
    D35 requires each condition to be counted, even though only one lifecycle
    action wins, so `rejected_TE_DEADLINE` moves by **three** -- once per due
    condition -- while `partial_expiry` and `missed_heartbeat` move once each.
    Partial-frame cleanup is independent and does not suppress the two lifecycle
    expiries (R2-4); the state action is the host-loss/run-wall cancellation,
    which leaves RS_ABORTING with the operation still owned.

    Counter magnitudes are deliberate.  `partial_expiry` starts saturated and
    must stay at UINT32_MAX rather than wrapping to a small plausible count;
    `missed_heartbeat` starts one below and reaches saturation here, after which
    it too is an unknown-magnitude count (section 12.2).  `rejected_TE_DEADLINE`
    starts far enough below the ceiling for the exact per-condition arithmetic to
    remain visible.

    The repeated ticks are the point of the rest of the flow.  A pending deadline
    is consumed exactly once, so the tick at 130500 must produce an empty due
    list and change nothing but the clock -- one missed heartbeat cannot become
    three by ticking.  The abort budget is a separate pending deadline and is
    consumed, once, at 131000; the tick at 131500 is silent again.  The genuine
    matching callback then retires the expired cancellation locally: it releases
    ownership but may not send a frame or claim a success transition (D37), so
    the run record survives in RS_FAULT.
    """
    token = "run-S"
    uptime = 130_000_000
    admission = at(rx(RUN_START, run_payload(), run=R, seq=31, token=token), 100000)
    cached = {"request_logical_hex": admission["logical_hex"],
              "response": {"type_name": "RUN_ACCEPTED", "reply_to_seq": 31,
                           "payload_hex": RUN_ACCEPTED_ECHO, "seq": 49}}
    start = base(run_state="RS_RUNNING", work_active=True, operation="run",
                 operation_token=token, now_ms=129000, bound_session_id=S,
                 last_rx_seq=31, active_run_id=R, highest_run_id=R, admit_seq=31,
                 run_start_ms=100000, last_owner_hb_ms=127000, tx_seq=50,
                 tx_generation=49, selftest_overall=1, uptime_us=uptime,
                 partial_frame={"age_start_ms": 128000},
                 counters={"accepted": 31, "sequence_gaps": 7,
                           "rejected_TE_DEADLINE": 0xFFFFFFF0,
                           "partial_expiry": 0xFFFFFFFF,
                           "missed_heartbeat": 0xFFFFFFFE},
                 cache=cached)

    due_at = 130000
    expired = base(**{**start, "run_state": "RS_ABORTING", "now_ms": due_at,
                      "partial_frame": None,
                      "cancellation": diagnostic_cancel(token, due_at),
                      "expired_conditions": ["HOST_LOSS", "RUN_DEADLINE"],
                      "counters": {"accepted": 31, "sequence_gaps": 7,
                                   "rejected_TE_DEADLINE": 0xFFFFFFF3,
                                   "partial_expiry": 0xFFFFFFFF,
                                   "missed_heartbeat": 0xFFFFFFFF}})
    # Nothing new is due: both lifecycle conditions are already consumed and the
    # 1000 ms cancellation budget has not been reached.
    unchanged = base(**{**expired, "now_ms": 130500})

    abort_due = base(**{**unchanged, "run_state": "RS_FAULT", "now_ms": 131000,
                        "cancellation": dict(diagnostic_cancel(token, due_at),
                                             expired=True),
                        "expired_conditions": ["HOST_LOSS", "RUN_DEADLINE",
                                               "ABORT_DEADLINE"],
                        "counters": {"accepted": 31, "sequence_gaps": 7,
                                     "rejected_TE_DEADLINE": 0xFFFFFFF4,
                                     "partial_expiry": 0xFFFFFFFF,
                                     "missed_heartbeat": 0xFFFFFFFF}})
    quiet = base(**{**abort_due, "now_ms": 131500})
    retired = base(**{**quiet, "work_active": False, "now_ms": 131600,
                      "operation": None, "operation_token": None,
                      "cancellation": None})

    steps = [step({"kind": "tick", "now_ms": due_at}, expired, accepted=False,
                  action="expiry",
                  due=["PARTIAL_FRAME_EXPIRY", "HOST_LOSS", "RUN_DEADLINE"]),
             step({"kind": "tick", "now_ms": 130500}, unchanged, accepted=False,
                  action="expiry", due=[]),
             step({"kind": "tick", "now_ms": 131000}, abort_due, accepted=False,
                  action="expiry", due=["ABORT_DEADLINE"]),
             step({"kind": "tick", "now_ms": 131500}, quiet, accepted=False,
                  action="expiry", due=[]),
             step({"kind": "cancel_done", "now_ms": 131600, "target": "run",
                   "request_seq": None, "operation_token": token,
                   "session_id": S, "boot_id": B, "run_elapsed_us": 31_600_000,
                   "missed_heartbeats": 3}, retired, accepted=False,
                  action="cancelled_without_response")]
    return {"id": "device/simultaneous_expiry_saturated_counters_repeated_ticks",
            "requirements": ["R2-4", "R2-5", "D35", "D36", "D37"],
            "start": start, "steps": steps}


def final_sequence_exhaustion_and_rebind() -> dict:
    """The last legal TX sequence, then exhaustion, then a quiescent rebind (D43).

    tx_seq is the NEXT sequence to issue, so 65535 is legal and 65536 is the exhausted next value.
    The final HEARTBEAT_ACK is reserved and delivered; its successful tx_done
    locally invalidates the device into FAULT and requests cancellation of the
    owned run.  The next legal heartbeat cannot reserve a response: it is not
    accepted, replaces no cache entry and renews no liveness deadline, while its
    attributable receive high-water mark still advances.  A different-session
    HELLO is foreign traffic while work is still owned; a wrong-owner callback
    retains ownership and only the matching one releases it.  Once genuinely
    quiescent the fresh HELLO binds, resetting the session sequence to 1 while
    the finite TX generation continues from 1001 and is never reset.
    """
    token, uptime = "run-F", 70_000_000
    admission = at(rx(RUN_START, run_payload(), run=R, seq=20, token=token), 70000)
    cached = {"request_logical_hex": admission["logical_hex"],
              "response": {"type_name": "RUN_ACCEPTED", "reply_to_seq": 20,
                           "payload_hex": RUN_ACCEPTED_ECHO, "seq": 65534}}
    start = base(run_state="RS_RUNNING", work_active=True, operation="run",
                 operation_token=token, now_ms=70000, bound_session_id=S,
                 last_rx_seq=20, active_run_id=R, highest_run_id=R, admit_seq=20,
                 run_start_ms=70000, last_owner_hb_ms=70000, tx_seq=65535,
                 tx_generation=1000, selftest_overall=1, uptime_us=uptime,
                 counters={"accepted": 20}, cache=cached)

    hb = at(rx(HEARTBEAT, b"", run=R, seq=21), 70100)
    ack_hex = heartbeat_ack_payload(3, uptime)          # 3 = RS_RUNNING
    ack = {"type_name": "HEARTBEAT_ACK", "reply_to_seq": 21, "payload_hex": ack_hex}
    reserved = base(**{**start, "now_ms": 70100, "last_rx_seq": 21,
                       "last_owner_hb_ms": 70100, "tx_seq": 65536,
                       "tx_generation": 1001, "counters": {"accepted": 21},
                       "tx_pending": tx("HEARTBEAT_ACK", 21, ack_hex,
                                        "HEARTBEAT_ACK", "RS_RUNNING", 65535,
                                        70100, 70100, 1000, 1001),
                       "cache": {"request_logical_hex": hb["logical_hex"],
                                 "response": dict(ack, seq=65535)}})
    spent_cancel = {"target": "run", "request_seq": None, "reason_code": None,
                    "operation_token": token, "session_id": S, "boot_id": B,
                    "start_ms": 70200, "budget_ms": 1000, "expired": False,
                    "failure_diagnostic": True}
    delivered = base(**{**reserved, "run_state": "RS_FAULT", "now_ms": 70200,
                        "tx_pending": None, "cancellation": spent_cancel})

    # Legal, attributable, and refused for capacity only: no acceptance, no cache
    # replacement, no liveness renewal, and the run/cancellation tombstones stay.
    late_hb = at(rx(HEARTBEAT, b"", run=R, seq=22), 70250)
    refused = base(**{**delivered, "now_ms": 70250, "last_rx_seq": 22,
                      "counters": {"accepted": 21, "rejected_TE_RESOURCE": 1}})
    foreign = at(rx(HELLO, hello_payload(), session=S2, boot=0, seq=1), 70260)
    ignored = base(**{**refused, "now_ms": 70260,
                      "counters": {"accepted": 21, "rejected_TE_RESOURCE": 1,
                                   "rejected_TE_IDENTITY": 1}})
    retained = base(**{**ignored, "now_ms": 70300})
    released = base(**{**retained, "work_active": False, "now_ms": 70400,
                       "operation": None, "operation_token": None,
                       "cancellation": None})

    fresh = at(rx(HELLO, hello_payload(), session=S2, boot=0, seq=1), 70500)
    ack_hex2 = ("0001deadbeef42454e43482d4d53504d302d41000000000000010102030405060708"
                "a1b2c3d4e5f60718000000000000000000000000c004")
    bound = base(**{**released, "run_state": "RS_SESSION", "work_active": True,
                    "now_ms": 70500, "bound_session_id": S2, "last_rx_seq": 1,
                    "tx_seq": 2, "tx_generation": 1002, "active_run_id": 0,
                    "highest_run_id": 0, "admit_seq": 0, "run_start_ms": None,
                    "last_owner_hb_ms": None, "selftest_overall": None,
                    "counters": {"accepted": 22, "rejected_TE_RESOURCE": 1,
                                 "rejected_TE_IDENTITY": 1},
                    "tx_pending": tx("HELLO_ACK", 1, ack_hex2, "HELLO_ACK",
                                     "RS_SESSION", 1, 70500, 70500, 1000, 1002,
                                     session=S2),
                    "cache": {"request_logical_hex": fresh["logical_hex"],
                              "response": {"type_name": "HELLO_ACK",
                                           "reply_to_seq": 1,
                                           "payload_hex": ack_hex2, "seq": 1}}})

    steps = [step(hb, reserved, accepted=True, action="renew_liveness"),
             step({"kind": "tx_done", "now_ms": 70200, "seq": 65535,
                   "token": 1001, "session_id": S, "boot_id": B, "ok": True},
                  delivered, accepted=True, action="tx_released"),
             step(late_hb, refused, accepted=False,
                  action="response_capacity_exhausted", local_class="TE_RESOURCE"),
             step(foreign, ignored, accepted=False, action="none",
                  local_class="TE_IDENTITY"),
             step({"kind": "cancel_done", "now_ms": 70300, "target": "run",
                   "request_seq": None, "operation_token": "run-Z",
                   "session_id": S, "boot_id": B, "run_elapsed_us": 300_000,
                   "missed_heartbeats": 0}, retained, accepted=False,
                  action="late_or_wrong_cancel"),
             step({"kind": "cancel_done", "now_ms": 70400, "target": "run",
                   "request_seq": None, "operation_token": token,
                   "session_id": S, "boot_id": B, "run_elapsed_us": 400_000,
                   "missed_heartbeats": 0}, released, accepted=False,
                  action="cancelled_without_response"),
             step(fresh, bound, accepted=True, action="bind")]
    return {"id": "device/final_sequence_delivered_then_exhausted_then_rebind",
            "requirements": ["R2-3", "R2-4", "R2-5", "D36", "D43"],
            "start": start, "steps": steps}


def generation_exhaustion_blocks_sample_and_cached_replay() -> dict:
    """Generation exhaustion: no sample append, no cached replay, no rebind (D43).

    The finite u32 TX generation is already spent, so nothing may be
    transmitted.  A valid conversion reserves before it appends, so the failed
    reservation leaves the sample ledger empty rather than recording a sample
    the host can never receive; the device faults and asks the run to stop.  The
    retained duplicate cache is an invalid audit tombstone: an exact
    retransmission is still recognised as a duplicate but is not replayed, and
    its blocked delivery counts RESOURCE.  Because the generation is never
    reset, a fresh different-session HELLO cannot recover it either, so the old
    binding stays as a tombstone rather than becoming a new session.
    """
    token = "run-G"
    hb = rx(HEARTBEAT, b"", run=R, seq=30)
    ack_hex = heartbeat_ack_payload(3, 80_000_000)
    cached = {"request_logical_hex": hb["logical_hex"],
              "response": {"type_name": "HEARTBEAT_ACK", "reply_to_seq": 30,
                           "payload_hex": ack_hex, "seq": 499}}
    start = base(run_state="RS_RUNNING", work_active=True, operation="run",
                 operation_token=token, now_ms=80000, bound_session_id=S,
                 last_rx_seq=30, active_run_id=R, highest_run_id=R, admit_seq=30,
                 run_start_ms=80000, last_owner_hb_ms=80000, tx_seq=500,
                 tx_generation=0xFFFFFFFF, selftest_overall=1,
                 uptime_us=80_000_000, counters={"accepted": 30}, cache=cached)

    cancel = {"target": "run", "request_seq": None, "reason_code": None,
              "operation_token": token, "session_id": S, "boot_id": B,
              "start_ms": 80100, "budget_ms": 1000, "expired": False,
              "failure_diagnostic": True}
    config = 0x8000 | (4 << 12) | 0x0200 | 0x0100 | 0x0080 | 3
    unsent = base(**{**start, "run_state": "RS_FAULT", "now_ms": 80100,
                     "cancellation": cancel, "samples": [],
                     "counters": {"accepted": 30, "rejected_TE_RESOURCE": 1}})
    replayed = base(**{**unsent, "now_ms": 80200,
                       "counters": {"accepted": 30, "duplicate": 1,
                                    "rejected_TE_RESOURCE": 2}})
    retired = base(**{**replayed, "work_active": False, "now_ms": 80300,
                      "operation": None, "operation_token": None,
                      "cancellation": None})
    refused = base(**{**retired, "now_ms": 80400,
                      "counters": {"accepted": 30, "duplicate": 1,
                                   "rejected_TE_RESOURCE": 3}})

    steps = [step({"kind": "conversion_done", "now_ms": 80100,
                   "operation_token": token, "session_id": S, "boot_id": B,
                   "request_seq": 30, "channel_index": 0, "raw_code": 100,
                   "config_readback": config, "driver_status": 0,
                   "t_start_us": 1000, "t_ready_us": 1040, "t_result_us": 1080},
                  unsent, accepted=False, action="tx_capacity_exhausted"),
             step(at(hb, 80200), replayed, accepted=False,
                  action="response_capacity_exhausted", local_class="TE_RESOURCE"),
             step({"kind": "cancel_done", "now_ms": 80300, "target": "run",
                   "request_seq": None, "operation_token": token,
                   "session_id": S, "boot_id": B, "run_elapsed_us": 300_000,
                   "missed_heartbeats": 0}, retired, accepted=False,
                  action="cancelled_without_response"),
             step(at(rx(HELLO, hello_payload(), session=S2, boot=0, seq=1), 80400),
                  refused, accepted=False, action="response_capacity_exhausted",
                  local_class="TE_RESOURCE")]
    return {"id": "device/generation_exhaustion_no_sample_no_cached_replay",
            "requirements": ["R2-3", "R2-5", "D36", "D43"],
            "start": start, "steps": steps}


def reserved_sample_survives_failed_tx() -> dict:
    """Reserve, then fail delivery: the sample is kept as evidence only (D43).

    The SAMPLE is reserved at the last legal sequence 65535 and appended, so the
    ledger records exactly what was committed for transmission.  The explicit
    failed tx_done faults the run and retains the sample as diagnostic evidence;
    that is not a claim the host received it, and no delayed success follows.  A
    later legal RUN_START from the bound owner is rejected semantically first
    (TE_STATE, work is still owned) and its mandatory ERROR then cannot be
    reserved: each class is counted exactly once, and there is no second
    RESOURCE for the same failed reservation.
    """
    token = "run-M"
    admission = at(rx(RUN_START, run_payload(), run=R, seq=40, token=token), 90000)
    cached = {"request_logical_hex": admission["logical_hex"],
              "response": {"type_name": "RUN_ACCEPTED", "reply_to_seq": 40,
                           "payload_hex": RUN_ACCEPTED_ECHO, "seq": 65534}}
    start = base(run_state="RS_RUNNING", work_active=True, operation="run",
                 operation_token=token, now_ms=90000, bound_session_id=S,
                 last_rx_seq=40, active_run_id=R, highest_run_id=R, admit_seq=40,
                 run_start_ms=90000, last_owner_hb_ms=90000, tx_seq=65535,
                 tx_generation=2000, selftest_overall=1, uptime_us=90_000_000,
                 counters={"accepted": 40}, cache=cached)
    config = 0x8000 | (4 << 12) | 0x0200 | 0x0100 | 0x0080 | 3
    sample_hex = sample_payload(0, 100, 1000, 1040, 1080)
    sample = [{"channel_index": 0, "sample_index": 0, "payload_hex": sample_hex}]
    reserved = base(**{**start, "now_ms": 90100, "tx_seq": 65536,
                       "tx_generation": 2001, "samples": sample,
                       "tx_pending": tx("SAMPLE", 40, sample_hex, "SAMPLE",
                                        "RS_RUNNING", 65535, 90100, 90000,
                                        30000, 2001)})
    cancel = {"target": "run", "request_seq": None, "reason_code": None,
              "operation_token": token, "session_id": S, "boot_id": B,
              "start_ms": 90200, "budget_ms": 1000, "expired": False,
              "failure_diagnostic": True}
    failed = base(**{**reserved, "run_state": "RS_FAULT", "now_ms": 90200,
                     "tx_pending": None, "cancellation": cancel})
    refused = base(**{**failed, "now_ms": 90300, "last_rx_seq": 41,
                      "counters": {"accepted": 40, "rejected_TE_STATE": 1,
                                   "rejected_TE_RESOURCE": 1}})
    retired = base(**{**refused, "work_active": False, "now_ms": 90400,
                      "operation": None, "operation_token": None,
                      "cancellation": None})
    steps = [step({"kind": "conversion_done", "now_ms": 90100,
                   "operation_token": token, "session_id": S, "boot_id": B,
                   "request_seq": 40, "channel_index": 0, "raw_code": 100,
                   "config_readback": config, "driver_status": 0,
                   "t_start_us": 1000, "t_ready_us": 1040, "t_result_us": 1080},
                  reserved, accepted=True, action="prepare_sample"),
             step({"kind": "tx_done", "now_ms": 90200, "seq": 65535,
                   "token": 2001, "session_id": S, "boot_id": B, "ok": False},
                  failed, accepted=False, action="tx_failed"),
             step(at(rx(RUN_START, run_payload(), run=R2, seq=41, token=token), 90300),
                  refused, accepted=False, action="response_capacity_exhausted",
                  local_class="TE_RESOURCE"),
             step({"kind": "cancel_done", "now_ms": 90400, "target": "run",
                   "request_seq": None, "operation_token": token,
                   "session_id": S, "boot_id": B, "run_elapsed_us": 400_000,
                   "missed_heartbeats": 0}, retired, accepted=False,
                  action="cancelled_without_response")]
    return {"id": "device/reserved_sample_retained_after_failed_tx",
            "requirements": ["R2-2", "R2-3", "R2-5", "D36", "D43"],
            "start": start, "steps": steps}


def selftest_cancel(token: str, at_ms: int, request_seq: int | None = None,
                    reason: int | None = None) -> dict:
    """A selftest cancellation record (D45).  Without an ABORT it is the
    device's own expiry cancellation: no request sequence, no reason code."""
    return {"target": "selftest", "request_seq": request_seq, "reason_code": reason,
            "operation_token": token, "session_id": S, "boot_id": B,
            "start_ms": at_ms, "budget_ms": 1000, "expired": False,
            "failure_diagnostic": False}


def selftest_start(token: str, now: int, seq: int, tx_seq: int, **over: object) -> dict:
    """One admitted selftest owned by the bound session, no outstanding TX."""
    request = rx(SELFTEST_REQ, b"", seq=seq, token=token)
    counters = over.pop("counters", {"accepted": seq})
    return base(**{"run_state": "RS_SELFTEST", "work_active": True,
                   "operation": "selftest", "operation_token": token, "now_ms": now,
                   "bound_session_id": S, "last_rx_seq": seq, "selftest_req_seq": seq,
                   "selftest_start_ms": now, "tx_seq": tx_seq,
                   "tx_generation": tx_seq - 1, "counters": counters,
                   "cache": {"request_logical_hex": request["logical_hex"],
                             "response": None}, **over})


def epoch_loss_mid_run_owners_released_independently() -> dict:
    """Mid-run epoch loss with an owned SAMPLE TX and a run operation (D45).

    `epoch_lost` is a synthetic platform notification, not a wire frame or a
    physical proof.  epoch_valid becomes False before the same event's expiry
    processing, so EPOCH_UNAVAILABLE is due in that event (bound session) and
    is counted once as RESOURCE; the partial frame due at the same instant is
    cleaned up and counted independently.  Epoch loss wins the state action:
    the cancellation is captured under the OLD session/boot first, then the
    binding is cleared to 0 and the device is in FAULT.  The reserved SAMPLE
    descriptor and its sample record are retained until exact release.

    Wrong owners (the callbacks naming the new binding value 0) and a late
    conversion from the old run change nothing.  A repeated loss and a tick do
    not recount.  The matching TX completion only releases locally: the
    compatibility name `expired_tx_released` is used even though the TX
    deadline did not expire (the descriptor stays expired=False).  The matching
    cancellation then releases without any response frame.  Only after that is
    the device quiescent, and an attempted HELLO under the invalid epoch gets
    its own local RESOURCE diagnosis, no binding and no frame; a second attempt
    saturates the counter.
    """
    token = "run-E"
    admission = at(rx(RUN_START, run_payload(), run=R, seq=50, token=token), 10000)
    cached = {"request_logical_hex": admission["logical_hex"],
              "response": {"type_name": "RUN_ACCEPTED", "reply_to_seq": 50,
                           "payload_hex": RUN_ACCEPTED_ECHO, "seq": 17}}
    config = 0x8000 | (4 << 12) | 0x0200 | 0x0100 | 0x0080 | 3
    sample_hex = sample_payload(0, 100, 1000, 1040, 1080)
    samples = [{"channel_index": 0, "sample_index": 0, "payload_hex": sample_hex}]
    owned_tx = tx("SAMPLE", 50, sample_hex, "SAMPLE", "RS_RUNNING", 18, 10100,
                  10000, 30000, 18)
    start = base(run_state="RS_RUNNING", work_active=True, operation="run",
                 operation_token=token, now_ms=10100, bound_session_id=S,
                 last_rx_seq=50, active_run_id=R, highest_run_id=R, admit_seq=50,
                 run_start_ms=10000, last_owner_hb_ms=10000, tx_seq=19,
                 tx_generation=18, selftest_overall=1, samples=samples,
                 partial_frame={"age_start_ms": 9000}, tx_pending=owned_tx,
                 counters={"accepted": 50, "rejected_TE_RESOURCE": 0xFFFFFFFD},
                 cache=cached)
    lost = base(**{**start, "run_state": "RS_FAULT", "now_ms": 11000,
                   "epoch_valid": False, "bound_session_id": 0,
                   "partial_frame": None,
                   "cancellation": diagnostic_cancel(token, 11000),
                   "expired_conditions": ["EPOCH_UNAVAILABLE"],
                   "counters": {"accepted": 50, "rejected_TE_RESOURCE": 0xFFFFFFFE,
                                "partial_expiry": 1, "rejected_TE_DEADLINE": 1}})
    wrong_tx = base(**{**lost, "now_ms": 11100})
    wrong_cancel = base(**{**lost, "now_ms": 11200})
    late_conversion = base(**{**lost, "now_ms": 11250})
    repeated = base(**{**lost, "now_ms": 11300})
    ticked = base(**{**lost, "now_ms": 11400})
    tx_released = base(**{**lost, "now_ms": 11500, "tx_pending": None})
    released = base(**{**tx_released, "work_active": False, "now_ms": 11600,
                       "operation": None, "operation_token": None,
                       "cancellation": None})
    hello_refused = base(**{**released, "now_ms": 11700,
                            "counters": {"accepted": 50,
                                         "rejected_TE_RESOURCE": 0xFFFFFFFF,
                                         "partial_expiry": 1,
                                         "rejected_TE_DEADLINE": 1}})
    hello_saturated = base(**{**hello_refused, "now_ms": 11800})
    hello = rx(HELLO, hello_payload(), session=S2, boot=0, seq=1)

    steps = [step({"kind": "epoch_lost", "now_ms": 11000}, lost, accepted=False,
                  action="epoch_lost", due=["PARTIAL_FRAME_EXPIRY", "EPOCH_UNAVAILABLE"]),
             step({"kind": "tx_done", "now_ms": 11100, "seq": 18, "token": 18,
                   "session_id": 0, "boot_id": B, "ok": True}, wrong_tx,
                  accepted=False, action="late_or_wrong_tx"),
             step({"kind": "cancel_done", "now_ms": 11200, "target": "run",
                   "request_seq": None, "operation_token": token, "session_id": 0,
                   "boot_id": B, "run_elapsed_us": 1_200_000, "missed_heartbeats": 0},
                  wrong_cancel, accepted=False, action="late_or_wrong_cancel"),
             step({"kind": "conversion_done", "now_ms": 11250, "operation_token": token,
                   "session_id": S, "boot_id": B, "request_seq": 50,
                   "channel_index": 1, "raw_code": 101,
                   "config_readback": config + (1 << 12), "driver_status": 0,
                   "t_start_us": 2000, "t_ready_us": 2040, "t_result_us": 2080},
                  late_conversion, accepted=False, action="late_or_wrong_conversion"),
             step({"kind": "epoch_lost", "now_ms": 11300}, repeated, accepted=False,
                  action="epoch_lost", due=[]),
             step({"kind": "tick", "now_ms": 11400}, ticked, accepted=False,
                  action="expiry", due=[]),
             step({"kind": "tx_done", "now_ms": 11500, "seq": 18, "token": 18,
                   "session_id": S, "boot_id": B, "ok": True}, tx_released,
                  accepted=False, action="expired_tx_released"),
             step({"kind": "cancel_done", "now_ms": 11600, "target": "run",
                   "request_seq": None, "operation_token": token, "session_id": S,
                   "boot_id": B, "run_elapsed_us": 1_600_000, "missed_heartbeats": 0},
                  released, accepted=False, action="cancelled_without_response"),
             step(at(hello, 11700), hello_refused, accepted=False, action="none",
                  local_class="TE_RESOURCE"),
             step(at(hello, 11800), hello_saturated, accepted=False, action="none",
                  local_class="TE_RESOURCE")]
    return {"id": "device/epoch_loss_mid_run_tx_and_cancel_owners_released_independently",
            "requirements": ["R2-3", "R2-4", "R2-5", "D36", "D45"],
            "start": start, "steps": steps}


def epoch_loss_unbound_provider_hello() -> dict:
    """An initially unbound provider loses its epoch and stays disabled (D45).

    No session is bound, so the loss changes validity only and counts nothing.
    Each attempted HELLO supplies its own local RESOURCE diagnosis, binds
    nothing, advances no receive mark and sends nothing.  Repeated loss/ticks
    add nothing.  No new boot or provider establishment exists in this packet.
    """
    start = base()
    invalid = base(**{**start, "now_ms": 10, "epoch_valid": False})
    hello = rx(HELLO, hello_payload(), boot=0, seq=1)
    once = base(**{**invalid, "now_ms": 20, "counters": {"rejected_TE_RESOURCE": 1}})
    steps = [step({"kind": "epoch_lost", "now_ms": 10}, invalid, accepted=False,
                  action="epoch_lost", due=[]),
             step(at(hello, 20), once, accepted=False, action="none",
                  local_class="TE_RESOURCE"),
             step({"kind": "tick", "now_ms": 30}, base(**{**once, "now_ms": 30}),
                  accepted=False, action="expiry", due=[]),
             step({"kind": "epoch_lost", "now_ms": 40}, base(**{**once, "now_ms": 40}),
                  accepted=False, action="epoch_lost", due=[]),
             step(at(hello, 50), base(**{**once, "now_ms": 50,
                                         "counters": {"rejected_TE_RESOURCE": 2}}),
                  accepted=False, action="none", local_class="TE_RESOURCE")]
    return {"id": "device/epoch_loss_unbound_provider_hello_local_resource",
            "requirements": ["R2-4", "R2-5", "D45"], "start": start, "steps": steps}


def selftest_equality_expiry_late_completion_release() -> dict:
    """Selftest local 5000 ms deadline reached by equality (D45).

    One millisecond earlier nothing is due.  A PASS completion landing exactly
    on the deadline is serialised after the expiry: the selftest is FAULT at
    once (not ABORTING), any PASS is invalid, cancellation is requested under
    the owner, and the completion is late.  The device's own cancellation never
    arrives before its 1000 ms budget, which is counted separately, once.  A
    wrong-correlation callback retains ownership; the matching late release
    stays FAULT with no SELFTEST_RESULT or ABORTED.  The owner's immediate
    selftest retry is refused (no same-session blind retry) with the existing
    TE_STATE ERROR; that ERROR's release after FAULT is reported under the
    compatibility name `expired_tx_released` without any TX deadline expiry.
    """
    token = "self-T"
    start = selftest_start(token, 1000, 5, 7)
    before = base(**{**start, "now_ms": 5999})
    expired = base(**{**start, "run_state": "RS_FAULT", "now_ms": 6000,
                      "cancellation": selftest_cancel(token, 6000),
                      "expired_conditions": ["SELFTEST_EXPIRY"],
                      "counters": {"accepted": 5, "rejected_TE_DEADLINE": 1}})
    quiet = base(**{**expired, "now_ms": 6500})
    wrong = base(**{**expired, "now_ms": 6600})
    abort_due = base(**{**expired, "now_ms": 7000,
                        "cancellation": dict(selftest_cancel(token, 6000), expired=True),
                        "expired_conditions": ["SELFTEST_EXPIRY", "ABORT_DEADLINE"],
                        "counters": {"accepted": 5, "rejected_TE_DEADLINE": 2}})
    quiet2 = base(**{**abort_due, "now_ms": 7500})
    released = base(**{**abort_due, "work_active": False, "now_ms": 7600,
                       "operation": None, "operation_token": None,
                       "cancellation": None})
    error_hex = error_payload(0x08, 1, SELFTEST_REQ, 6)
    retry = at(rx(SELFTEST_REQ, b"", seq=6, token="self-U"), 7700)
    refused = base(**{**released, "work_active": True, "now_ms": 7700,
                      "last_rx_seq": 6, "tx_seq": 8, "tx_generation": 7,
                      "counters": {"accepted": 5, "rejected_TE_DEADLINE": 2,
                                   "rejected_TE_STATE": 1},
                      "tx_pending": tx("ERROR", 6, error_hex, "ERROR", "RS_FAULT",
                                       7, 7700, 7700, 1000, 7)})
    error_released = base(**{**refused, "work_active": False, "now_ms": 7800,
                             "tx_pending": None})
    steps = [step({"kind": "tick", "now_ms": 5999}, before, accepted=False,
                  action="expiry", due=[]),
             step({"kind": "selftest_done", "now_ms": 6000, "operation_token": token,
                   "session_id": S, "boot_id": B, "request_seq": 5, "overall": 1,
                   "attempted": 4, "passed": 4, "detail_flags": 0}, expired,
                   accepted=False, action="expiry_first", due=["SELFTEST_EXPIRY"]),
             step({"kind": "tick", "now_ms": 6500}, quiet, accepted=False,
                  action="expiry", due=[]),
             step({"kind": "cancel_done", "now_ms": 6600, "target": "selftest",
                   "request_seq": 5, "operation_token": token, "session_id": S,
                   "boot_id": B}, wrong, accepted=False, action="late_or_wrong_cancel"),
             step({"kind": "tick", "now_ms": 7000}, abort_due, accepted=False,
                  action="expiry", due=["ABORT_DEADLINE"]),
             step({"kind": "tick", "now_ms": 7500}, quiet2, accepted=False,
                  action="expiry", due=[]),
             step({"kind": "cancel_done", "now_ms": 7600, "target": "selftest",
                   "request_seq": None, "operation_token": token, "session_id": S,
                   "boot_id": B}, released, accepted=False,
                  action="cancelled_without_response"),
             step(retry, refused, accepted=False, action="none", local_class="TE_STATE"),
             step({"kind": "tx_done", "now_ms": 7800, "seq": 7, "token": 7,
                   "session_id": S, "boot_id": B, "ok": True}, error_released,
                  accepted=False, action="expired_tx_released")]
    return {"id": "device/selftest_equality_expiry_late_completion_cancel_deadline_release",
            "requirements": ["R2-4", "R2-5", "D30", "D36", "D45"],
            "start": start, "steps": steps}


def selftest_expiry_during_explicit_abort() -> dict:
    """Selftest expiry while an explicit ABORT cancellation is pending (D45).

    The timely ABORT is accepted and correlated as before.  The selftest local
    deadline then arrives before cancellation completes: FAULT, counted once,
    the ABORT's own cancellation descriptor retained unchanged.  A wrong-token
    callback keeps it; the matching callback, although before the ABORT's own
    1000 ms budget, may only release locally and emits no ABORTED.  The later
    would-be ABORT deadline has nothing left to expire.
    """
    token = "self-A"
    start = selftest_start(token, 20000, 8, 10)
    abort = at(rx(ABORT, b"\x02", run=0, seq=9), 24500)
    cancelling = base(**{**start, "run_state": "RS_ABORTING", "now_ms": 24500,
                         "last_rx_seq": 9, "counters": {"accepted": 9},
                         "cancellation": selftest_cancel(token, 24500, 9, 2),
                         "cache": {"request_logical_hex": abort["logical_hex"],
                                   "response": None}})
    expired = base(**{**cancelling, "run_state": "RS_FAULT", "now_ms": 25000,
                      "expired_conditions": ["SELFTEST_EXPIRY"],
                      "counters": {"accepted": 9, "rejected_TE_DEADLINE": 1}})
    wrong = base(**{**expired, "now_ms": 25100})
    released = base(**{**expired, "work_active": False, "now_ms": 25200,
                       "operation": None, "operation_token": None,
                       "cancellation": None})
    steps = [step(abort, cancelling, accepted=True, action="request_cancel"),
             step({"kind": "tick", "now_ms": 25000}, expired, accepted=False,
                  action="expiry", due=["SELFTEST_EXPIRY"]),
             step({"kind": "cancel_done", "now_ms": 25100, "target": "selftest",
                   "request_seq": 9, "operation_token": "self-Z", "session_id": S,
                   "boot_id": B}, wrong, accepted=False, action="late_or_wrong_cancel"),
             step({"kind": "cancel_done", "now_ms": 25200, "target": "selftest",
                   "request_seq": 9, "operation_token": token, "session_id": S,
                   "boot_id": B}, released, accepted=False,
                  action="cancelled_without_response"),
             step({"kind": "tick", "now_ms": 25500}, base(**{**released, "now_ms": 25500}),
                  accepted=False, action="expiry", due=[])]
    return {"id": "device/selftest_expiry_during_explicit_abort_no_aborted",
            "requirements": ["R2-4", "R2-5", "D30", "D36", "D45"],
            "start": start, "steps": steps}


def selftest_simultaneous_expiry_never_arriving_cancel() -> dict:
    """Selftest expiry, explicit-ABORT deadline and partial cleanup at one tick.

    ABORT at 34000 puts its 1000 ms deadline exactly on the selftest's local
    deadline (30000 + 5000); the partial frame is also exactly 2000 ms old.
    Each independent condition is counted once -- rejected_TE_DEADLINE moves by
    three -- while partial_expiry stays saturated rather than wrapping.  The
    cancellation never arrives in time; repeated ticks add nothing; a late PASS
    completion is refused and the late matching release stays FAULT.
    """
    token = "self-B"
    start = selftest_start(token, 30000, 11, 12, now_ms=33500,
                           partial_frame={"age_start_ms": 33000},
                           counters={"accepted": 11, "rejected_TE_DEADLINE": 0xFFFFFFF0,
                                     "partial_expiry": 0xFFFFFFFF})
    abort = at(rx(ABORT, b"\x01", run=0, seq=12), 34000)
    cancelling = base(**{**start, "run_state": "RS_ABORTING", "now_ms": 34000,
                         "last_rx_seq": 12,
                         "counters": {"accepted": 12, "rejected_TE_DEADLINE": 0xFFFFFFF0,
                                      "partial_expiry": 0xFFFFFFFF},
                         "cancellation": selftest_cancel(token, 34000, 12, 1),
                         "cache": {"request_logical_hex": abort["logical_hex"],
                                   "response": None}})
    expired = base(**{**cancelling, "run_state": "RS_FAULT", "now_ms": 35000,
                      "partial_frame": None,
                      "cancellation": dict(selftest_cancel(token, 34000, 12, 1),
                                           expired=True),
                      "expired_conditions": ["SELFTEST_EXPIRY", "ABORT_DEADLINE"],
                      "counters": {"accepted": 12, "rejected_TE_DEADLINE": 0xFFFFFFF3,
                                   "partial_expiry": 0xFFFFFFFF}})
    released = base(**{**expired, "work_active": False, "now_ms": 40000,
                       "operation": None, "operation_token": None,
                       "cancellation": None})
    steps = [step(abort, cancelling, accepted=True, action="request_cancel"),
             step({"kind": "tick", "now_ms": 35000}, expired, accepted=False,
                  action="expiry",
                  due=["PARTIAL_FRAME_EXPIRY", "SELFTEST_EXPIRY", "ABORT_DEADLINE"]),
             step({"kind": "tick", "now_ms": 35500}, base(**{**expired, "now_ms": 35500}),
                  accepted=False, action="expiry", due=[]),
             step({"kind": "tick", "now_ms": 36000}, base(**{**expired, "now_ms": 36000}),
                  accepted=False, action="expiry", due=[]),
             step({"kind": "selftest_done", "now_ms": 39000, "operation_token": token,
                   "session_id": S, "boot_id": B, "request_seq": 11, "overall": 1,
                   "attempted": 4, "passed": 4, "detail_flags": 0},
                  base(**{**expired, "now_ms": 39000}), accepted=False,
                  action="late_or_wrong_selftest"),
             step({"kind": "cancel_done", "now_ms": 40000, "target": "selftest",
                   "request_seq": 12, "operation_token": token, "session_id": S,
                   "boot_id": B}, released, accepted=False,
                  action="cancelled_without_response")]
    return {"id": "device/selftest_simultaneous_expiry_never_arriving_cancel_late_release",
            "requirements": ["R2-4", "R2-5", "D35", "D36", "D45"],
            "start": start, "steps": steps}


# ----------------------------------------------------------------------
# Batch20 / D46: STATS snapshots (protocol sections 9.6, 10.1, 11.4.1, 12.1-12.3)
# ----------------------------------------------------------------------
U32_MAX = 0xFFFFFFFF

# Written from the protocol section 12.1 table, deliberately not imported.
STATS_ORDER = ("accepted", "rejected_TE_FRAMING", "rejected_TE_INTEGRITY",
               "rejected_TE_VERSION", "rejected_TE_RESERVED_BITS",
               "rejected_TE_UNKNOWN_TYPE", "rejected_TE_IDENTITY",
               "rejected_TE_SEQUENCE", "rejected_TE_STATE", "rejected_TE_PAYLOAD",
               "rejected_TE_RESOURCE", "rejected_TE_DEADLINE", "duplicate", "replay",
               "oversize", "partial_expiry", "missed_heartbeat", "sequence_gaps")


def stats_payload(counters: dict) -> str:
    """72-byte STATS_RESULT: 18 big-endian u32 counters, absent names are zero.
    Every value is an authored literal; one outside u32 is an authoring error."""
    assert set(counters) <= set(STATS_ORDER), set(counters) - set(STATS_ORDER)
    return b"".join(u32(counters.get(name, 0)) for name in STATS_ORDER).hex()


def stats(seq: int, now: int) -> dict:
    return at(rx(STATS_REQ, b"", seq=seq), now)


def stats_snapshot_cut_duplicate_replay() -> dict:
    """Snapshot cut, cached duplicate after counters change, TX equality deadline.

    The accepted request's own acceptance and its own sequence gap are in its
    snapshot (section 12.2).  A later exact duplicate replays the cached payload
    and original TX sequence under a new TX generation while the live duplicate
    counter advances; a wrong-owner release keeps ownership.  At equality the
    STATS TX deadline wins and a late release is not success; a quiescent FAULT
    still serves STATS, and its own release stays FAULT.
    """
    start = base(run_state="RS_SESSION", now_ms=1000, bound_session_id=S,
                 last_rx_seq=4, tx_seq=5, tx_generation=4,
                 counters={"accepted": 4, "rejected_TE_STATE": 2, "sequence_gaps": 1})
    q6 = stats(6, 1000)                       # seq 5 never arrived: gap 1
    c1 = {"accepted": 5, "rejected_TE_STATE": 2, "sequence_gaps": 2}
    p1 = stats_payload(c1)
    resp1 = {"type_name": "STATS_RESULT", "reply_to_seq": 6, "payload_hex": p1}
    served = base(**{**start, "work_active": True, "last_rx_seq": 6, "tx_seq": 6,
                     "tx_generation": 5, "counters": c1,
                     "tx_pending": tx("STATS_RESULT", 6, p1, "STATS_RESULT",
                                      "RS_SESSION", 5, 1000, 1000, 1000, 5),
                     "cache": {"request_logical_hex": q6["logical_hex"],
                               "response": dict(resp1, seq=5)}})
    released = base(**{**served, "now_ms": 1010, "work_active": False, "tx_pending": None})
    stale = stats(3, 1100)                    # below high-water: replay, silent
    c3 = dict(c1, replay=1, rejected_TE_SEQUENCE=1)
    stale_state = base(**{**released, "now_ms": 1100, "counters": c3})
    dup = stats(6, 1200)
    c4 = dict(c3, duplicate=1)
    dup_state = base(**{**stale_state, "now_ms": 1200, "work_active": True,
                        "tx_generation": 6, "counters": c4,
                        "tx_pending": tx("STATS_RESULT", 6, p1, "STATS_RESULT",
                                         "RS_SESSION", 5, 1200, 1200, 1000, 6)})
    wrong_state = base(**{**dup_state, "now_ms": 1300})
    released2 = base(**{**wrong_state, "now_ms": 1400, "work_active": False,
                        "tx_pending": None})
    q7 = stats(7, 1500)
    c7 = dict(c4, accepted=6)
    p2 = stats_payload(c7)
    fresh = base(**{**released2, "now_ms": 1500, "work_active": True, "last_rx_seq": 7,
                    "tx_seq": 7, "tx_generation": 7, "counters": c7,
                    "tx_pending": tx("STATS_RESULT", 7, p2, "STATS_RESULT",
                                     "RS_SESSION", 6, 1500, 1500, 1000, 7),
                    "cache": {"request_logical_hex": q7["logical_hex"],
                              "response": {"type_name": "STATS_RESULT", "reply_to_seq": 7,
                                           "payload_hex": p2, "seq": 6}}})
    before = base(**{**fresh, "now_ms": 2499})
    c9 = dict(c7, rejected_TE_DEADLINE=1)
    expired_tx = dict(fresh["tx_pending"], expired=True)
    deadline = base(**{**fresh, "now_ms": 2500, "run_state": "RS_FAULT",
                       "counters": c9, "tx_pending": expired_tx,
                       "expired_conditions": ["TX_DEADLINE"]})
    late = base(**{**deadline, "now_ms": 2600, "work_active": False, "tx_pending": None})
    q8 = stats(8, 2700)
    c11 = dict(c9, accepted=7)
    p3 = stats_payload(c11)
    fault_served = base(**{**late, "now_ms": 2700, "work_active": True, "last_rx_seq": 8,
                           "tx_seq": 8, "tx_generation": 8, "counters": c11,
                           "tx_pending": tx("STATS_RESULT", 8, p3, "STATS_RESULT",
                                            "RS_FAULT", 7, 2700, 2700, 1000, 8),
                           "cache": {"request_logical_hex": q8["logical_hex"],
                                     "response": {"type_name": "STATS_RESULT",
                                                  "reply_to_seq": 8, "payload_hex": p3,
                                                  "seq": 7}}})
    fault_released = base(**{**fault_served, "now_ms": 2750, "work_active": False,
                             "tx_pending": None})

    def done(now: int, seq: int, token: int) -> dict:
        return {"kind": "tx_done", "now_ms": now, "seq": seq, "token": token,
                "session_id": S, "boot_id": B, "ok": True}

    steps = [step(q6, served, accepted=True, action="none"),
             step(done(1010, 5, 5), released, accepted=True, action="tx_released"),
             step(stale, stale_state, accepted=False, action="none", local_class="TE_SEQUENCE"),
             step(dup, dup_state, accepted=False, action="none"),
             step(done(1300, 5, 5), wrong_state, accepted=False, action="late_or_wrong_tx"),
             step(done(1400, 5, 6), released2, accepted=True, action="tx_released"),
             step(q7, fresh, accepted=True, action="none"),
             step({"kind": "tick", "now_ms": 2499}, before, accepted=False, action="expiry", due=[]),
             step({"kind": "tick", "now_ms": 2500}, deadline, accepted=False, action="expiry",
                  due=["TX_DEADLINE"]),
             step(done(2600, 6, 7), late, accepted=False, action="expired_tx_released"),
             step(q8, fault_served, accepted=True, action="none"),
             # Existing label: any release in FAULT stays FAULT and is not a
             # success claim; it is not evidence that a deadline expired here.
             step(done(2750, 7, 8), fault_released, accepted=False,
                  action="expired_tx_released")]
    return {"id": "device/stats_snapshot_cut_duplicate_replay_tx_deadline_fault_serve",
            "requirements": ["RQ08", "D35", "D36", "D43", "D46"],
            "start": start, "steps": steps}


def stats_saturated_fresh_and_duplicate() -> dict:
    """accepted=UINT32_MAX fresh STATS and its duplicate (D46 reproduced defect).

    The own acceptance and a two-frame gap saturate per counter; unsaturated
    neighbours keep their exact values; the duplicate counter is already
    saturated and stays so while the cached payload is replayed.
    """
    sat = {"accepted": U32_MAX, "rejected_TE_RESOURCE": 7, "duplicate": U32_MAX,
           "sequence_gaps": U32_MAX - 1}
    start = base(run_state="RS_READY", now_ms=5000, bound_session_id=S,
                 selftest_overall=1, last_rx_seq=9, tx_seq=10, tx_generation=20,
                 counters=sat)
    q12 = stats(12, 5000)                     # seq 10 and 11 missing: gap 2
    after = {"accepted": U32_MAX, "rejected_TE_RESOURCE": 7, "duplicate": U32_MAX,
             "sequence_gaps": U32_MAX}
    p = stats_payload(after)
    served = base(**{**start, "work_active": True, "last_rx_seq": 12, "tx_seq": 11,
                     "tx_generation": 21, "counters": after,
                     "tx_pending": tx("STATS_RESULT", 12, p, "STATS_RESULT", "RS_READY",
                                      10, 5000, 5000, 1000, 21),
                     "cache": {"request_logical_hex": q12["logical_hex"],
                               "response": {"type_name": "STATS_RESULT", "reply_to_seq": 12,
                                            "payload_hex": p, "seq": 10}}})
    released = base(**{**served, "now_ms": 5010, "work_active": False, "tx_pending": None})
    replay = base(**{**released, "now_ms": 5100, "work_active": True, "tx_generation": 22,
                     "tx_pending": tx("STATS_RESULT", 12, p, "STATS_RESULT", "RS_READY",
                                      10, 5100, 5100, 1000, 22)})
    final = base(**{**replay, "now_ms": 5200, "work_active": False, "tx_pending": None})
    steps = [step(q12, served, accepted=True, action="none"),
             step({"kind": "tx_done", "now_ms": 5010, "seq": 10, "token": 21,
                   "session_id": S, "boot_id": B, "ok": True}, released,
                  accepted=True, action="tx_released"),
             step(stats(12, 5100), replay, accepted=False, action="none"),
             step({"kind": "tx_done", "now_ms": 5200, "seq": 10, "token": 22,
                   "session_id": S, "boot_id": B, "ok": True}, final,
                  accepted=True, action="tx_released")]
    return {"id": "device/stats_saturated_accepted_fresh_request_and_cached_duplicate",
            "requirements": ["RQ08", "D35", "D43", "D46"], "start": start, "steps": steps}


def stats_reservation_failure_keeps_acceptance_and_cache() -> dict:
    """Failed STATS response reservation (D43) under finite TX generation exhaustion.

    Only the attributable receive high-water advances and RESOURCE is counted;
    accepted, cache and TX identity are unchanged and the device is FAULT.  The
    same-sequence retry does not match the retained cache, so it is a replay, not
    a duplicate or a second acceptance.  A later quiescent-FAULT STATS fails alike.
    """
    q3 = stats(3, 0)
    cache = {"request_logical_hex": q3["logical_hex"],
             "response": {"type_name": "STATS_RESULT", "reply_to_seq": 3,
                          "payload_hex": stats_payload({"accepted": 3}), "seq": 3}}
    start = base(run_state="RS_SESSION", now_ms=100, bound_session_id=S, last_rx_seq=3,
                 tx_seq=4, tx_generation=U32_MAX, counters={"accepted": 3}, cache=cache)
    failed = base(**{**start, "run_state": "RS_FAULT", "last_rx_seq": 4,
                     "counters": {"accepted": 3, "rejected_TE_RESOURCE": 1}})
    retry = base(**{**failed, "now_ms": 200,
                    "counters": {"accepted": 3, "rejected_TE_RESOURCE": 1, "replay": 1,
                                 "rejected_TE_SEQUENCE": 1}})
    old = base(**{**retry, "now_ms": 300,
                  "counters": {"accepted": 3, "rejected_TE_RESOURCE": 1, "replay": 2,
                               "rejected_TE_SEQUENCE": 2}})
    again = base(**{**old, "now_ms": 400, "last_rx_seq": 5,
                    "counters": {"accepted": 3, "rejected_TE_RESOURCE": 2, "replay": 2,
                                 "rejected_TE_SEQUENCE": 2}})
    steps = [step(stats(4, 100), failed, accepted=False,
                  action="response_capacity_exhausted", local_class="TE_RESOURCE"),
             step(stats(4, 200), retry, accepted=False, action="none", local_class="TE_SEQUENCE"),
             step(stats(3, 300), old, accepted=False, action="none", local_class="TE_SEQUENCE"),
             step(stats(5, 400), again, accepted=False,
                  action="response_capacity_exhausted", local_class="TE_RESOURCE")]
    return {"id": "device/stats_reservation_failure_keeps_accepted_and_cache",
            "requirements": ["RQ08", "D43", "D46"], "start": start, "steps": steps}


def stats_refused_while_busy_no_liveness_renewal() -> dict:
    """STATS is TE_STATE while RUNNING/ABORTING and never renews supervision.

    The ERROR response is reserved like any eligible rejection; the host-loss
    deadline still counts from the last valid owner heartbeat (100 ms), so it
    expires at exactly 3100 ms.  No run state, operation or sample changes.
    """
    admission = at(rx(RUN_START, run_payload(), run=R, seq=4, token="run"), 100)
    start = base(run_state="RS_RUNNING", work_active=True, operation="run",
                 operation_token="run", now_ms=100, bound_session_id=S, last_rx_seq=4,
                 active_run_id=R, highest_run_id=R, admit_seq=4, run_start_ms=100,
                 last_owner_hb_ms=100, selftest_overall=1, tx_seq=10, tx_generation=9,
                 counters={"accepted": 4},
                 cache={"request_logical_hex": admission["logical_hex"],
                        "response": {"type_name": "RUN_ACCEPTED", "reply_to_seq": 4,
                                     "payload_hex": RUN_ACCEPTED_ECHO, "seq": 9}})
    e5 = error_payload(8, 2, STATS_REQ, 5)          # TE_STATE / NOT_QUIESCENT
    refused = base(**{**start, "now_ms": 2000, "last_rx_seq": 5, "tx_seq": 11,
                      "tx_generation": 10,
                      "counters": {"accepted": 4, "rejected_TE_STATE": 1},
                      "tx_pending": tx("ERROR", 5, e5, "ERROR", "RS_RUNNING",
                                       10, 2000, 2000, 1000, 10)})
    released = base(**{**refused, "now_ms": 2100, "tx_pending": None})
    before = base(**{**released, "now_ms": 3099})
    cancel = {"target": "run", "request_seq": None, "reason_code": None,
              "operation_token": "run", "session_id": S, "boot_id": B,
              "start_ms": 3100, "budget_ms": 1000, "expired": False,
              "failure_diagnostic": True}
    lost = base(**{**before, "now_ms": 3100, "run_state": "RS_ABORTING",
                   "cancellation": cancel, "expired_conditions": ["HOST_LOSS"],
                   "counters": {"accepted": 4, "rejected_TE_STATE": 1,
                                "rejected_TE_DEADLINE": 1, "missed_heartbeat": 1}})
    e6 = error_payload(8, 2, STATS_REQ, 6)
    aborting = base(**{**lost, "now_ms": 3200, "last_rx_seq": 6, "tx_seq": 12,
                       "tx_generation": 11,
                       "counters": {"accepted": 4, "rejected_TE_STATE": 2,
                                    "rejected_TE_DEADLINE": 1, "missed_heartbeat": 1},
                       "tx_pending": tx("ERROR", 6, e6, "ERROR", "RS_ABORTING",
                                        11, 3200, 3200, 1000, 11)})
    aborting_released = base(**{**aborting, "now_ms": 3300, "tx_pending": None})
    steps = [step(stats(5, 2000), refused, accepted=False, action="none", local_class="TE_STATE"),
             step({"kind": "tx_done", "now_ms": 2100, "seq": 10, "token": 10,
                   "session_id": S, "boot_id": B, "ok": True}, released,
                  accepted=True, action="tx_released"),
             step({"kind": "tick", "now_ms": 3099}, before, accepted=False, action="expiry", due=[]),
             step({"kind": "tick", "now_ms": 3100}, lost, accepted=False, action="expiry",
                  due=["HOST_LOSS"]),
             step(stats(6, 3200), aborting, accepted=False, action="none", local_class="TE_STATE"),
             step({"kind": "tx_done", "now_ms": 3300, "seq": 11, "token": 11,
                   "session_id": S, "boot_id": B, "ok": True}, aborting_released,
                  accepted=True, action="tx_released")]
    return {"id": "device/stats_refused_while_running_and_aborting_no_liveness_renewal",
            "requirements": ["RQ08", "D36", "D43", "D46"], "start": start, "steps": steps}


def old_flows() -> list[dict]:
    return [full_lifecycle(),ownership_failures(),deadline_and_capacity(),driver_failure_terminal(),run_wall_with_partial_expiry(),duplicate_after_heartbeat(),busy_hello_then_quiescent_rebind(),diagnostic_cancel_before_deadline(),diagnostic_cancel_at_deadline(),diagnostic_terminal_tx_shared_deadline(),diagnostic_cancel_arrival_equals_deadline(),diagnostic_tx_arrival_equals_deadline(),simultaneous_expiry_saturation_repeated_ticks(),final_sequence_exhaustion_and_rebind(),generation_exhaustion_blocks_sample_and_cached_replay(),reserved_sample_survives_failed_tx()]


def batch19_flows() -> list[dict]:
    return [epoch_loss_mid_run_owners_released_independently(),
            epoch_loss_unbound_provider_hello(),
            selftest_equality_expiry_late_completion_release(),
            selftest_expiry_during_explicit_abort(),
            selftest_simultaneous_expiry_never_arriving_cancel()]


def batch20_flows() -> list[dict]:
    return [stats_snapshot_cut_duplicate_replay(),
            stats_saturated_fresh_and_duplicate(),
            stats_reservation_failure_keeps_acceptance_and_cache(),
            stats_refused_while_busy_no_liveness_renewal()]


def batch21_generation_gap() -> dict:
    """D48: observed gap survives failed mandatory STATS reservation once."""
    start = base(run_state="RS_SESSION", now_ms=100, bound_session_id=S,
                 last_rx_seq=3, tx_seq=4, tx_generation=U32_MAX,
                 counters={"accepted": 3, "sequence_gaps": 7})
    failed = base(**{**start, "run_state": "RS_FAULT", "last_rx_seq": 6,
                     "counters": {"accepted": 3, "sequence_gaps": 9,
                                  "rejected_TE_RESOURCE": 1}})
    retry = base(**{**failed, "now_ms": 200,
                    "counters": {"accepted": 3, "sequence_gaps": 9,
                                 "rejected_TE_RESOURCE": 1, "replay": 1,
                                 "rejected_TE_SEQUENCE": 1}})
    return {"id": "device/d48_gap_generation_exhausted_then_retry",
            "requirements": ["D36", "D43", "D48"], "start": start,
            "steps": [step(stats(6, 100), failed, accepted=False,
                           action="response_capacity_exhausted", local_class="TE_RESOURCE"),
                      step(stats(6, 200), retry, accepted=False,
                           action="none", local_class="TE_SEQUENCE")]}


def batch21_sequence_gap() -> dict:
    """D48: finite TX sequence exhaustion still records the RX observation."""
    start = base(run_state="RS_READY", now_ms=100, bound_session_id=S,
                 selftest_overall=1, last_rx_seq=3, tx_seq=65536,
                 tx_generation=5, counters={"accepted": 3, "sequence_gaps": 7})
    failed = base(**{**start, "run_state": "RS_FAULT", "last_rx_seq": 6,
                     "counters": {"accepted": 3, "sequence_gaps": 9,
                                  "rejected_TE_RESOURCE": 1}})
    return {"id": "device/d48_gap_tx_sequence_exhausted",
            "requirements": ["D36", "D43", "D48"], "start": start,
            "steps": [step(stats(6, 100), failed, accepted=False,
                           action="response_capacity_exhausted", local_class="TE_RESOURCE")]}


def batch21_semantic_gap() -> dict:
    """D48: an eligible invalid payload loses its ERROR, never its RX gap."""
    start = base(run_state="RS_SESSION", now_ms=100, bound_session_id=S,
                 last_rx_seq=3, tx_seq=4, tx_generation=U32_MAX,
                 counters={"accepted": 3, "sequence_gaps": 7})
    bad = at(rx(STATS_REQ, b"\x01", seq=6), 100)
    failed = base(**{**start, "run_state": "RS_FAULT", "last_rx_seq": 6,
                     "counters": {"accepted": 3, "sequence_gaps": 9,
                                  "rejected_TE_PAYLOAD": 1,
                                  "rejected_TE_RESOURCE": 1}})
    return {"id": "device/d48_gap_semantic_error_reservation_exhausted",
            "requirements": ["D36", "D43", "D48"], "start": start,
            "steps": [step(bad, failed, accepted=False,
                           action="response_capacity_exhausted", local_class="TE_RESOURCE")]}


def batch21_success_gap() -> dict:
    """D48 control: a successful STATS snapshot includes its own receive gap."""
    start = base(run_state="RS_SESSION", now_ms=100, bound_session_id=S,
                 last_rx_seq=3, tx_seq=4, tx_generation=3,
                 counters={"accepted": 3, "sequence_gaps": 7})
    request = stats(6, 100)
    counted = {"accepted": 4, "sequence_gaps": 9}
    payload = stats_payload(counted)
    served = base(**{**start, "work_active": True, "last_rx_seq": 6,
                     "tx_seq": 5, "tx_generation": 4, "counters": counted,
                     "tx_pending": tx("STATS_RESULT", 6, payload, "STATS_RESULT",
                                      "RS_SESSION", 4, 100, 100, 1000, 4),
                     "cache": {"request_logical_hex": request["logical_hex"],
                               "response": {"type_name": "STATS_RESULT",
                                            "reply_to_seq": 6, "payload_hex": payload,
                                            "seq": 4}}})
    return {"id": "device/d48_gap_successful_stats_control",
            "requirements": ["D36", "D46", "D48"], "start": start,
            "steps": [step(request, served, accepted=True, action="none")]}


def batch21_flows() -> list[dict]:
    return [batch21_generation_gap(), batch21_sequence_gap(),
            batch21_semantic_gap(), batch21_success_gap()]


def sample_config(ch: int) -> int:
    return 0x8000 | ((4 + ch) << 12) | 0x0200 | 0x0100 | 0x0080 | 3


def batch22_driver_failure_while_run_accepted_tx_owned() -> dict:
    """R1: a driver failure while RUN_ACCEPTED is still owned keeps cancellation.

    Batch22 design choice: successful completion of an ordinary, non-terminal TX
    releases only that descriptor; its captured release_to (RS_RUNNING) cannot
    supersede the newer driver-failure cancellation (sections 10.1, 11.4.1).  The
    device therefore stays RS_ABORTING with the run operation still owned.  A
    later owner HEARTBEAT is answered with the ABORTING phase (value 5) and does
    not renew host-loss supervision; a later successful conversion is not
    acquisition and records nothing.  The D37 diagnostic terminal is dated from
    the 70010 trigger, and its release one millisecond before that deadline is
    the only transition back to RS_READY.
    """
    token = "run-R1D"
    uptime = 70_000_000
    start = base(run_state="RS_READY", now_ms=69990, bound_session_id=S,
                 last_rx_seq=20, tx_seq=40, tx_generation=39, selftest_overall=1,
                 uptime_us=uptime, counters={"accepted": 20})
    admission = at(rx(RUN_START, run_payload(), run=R, seq=21, token=token), 70000)
    admitted = base(**{**start, "run_state": "RS_RUNNING", "work_active": True,
                       "operation": "run", "operation_token": token, "now_ms": 70000,
                       "last_rx_seq": 21, "active_run_id": R, "highest_run_id": R,
                       "admit_seq": 21, "run_start_ms": 70000, "last_owner_hb_ms": 70000,
                       "tx_seq": 41, "tx_generation": 40, "counters": {"accepted": 21},
                       "tx_pending": tx("RUN_ACCEPTED", 21, RUN_ACCEPTED_ECHO,
                                        "RUN_ACCEPTED", "RS_RUNNING", 40, 70000,
                                        70000, 1000, 40),
                       "cache": {"request_logical_hex": admission["logical_hex"],
                                 "response": {"type_name": "RUN_ACCEPTED",
                                              "reply_to_seq": 21,
                                              "payload_hex": RUN_ACCEPTED_ECHO,
                                              "seq": 40}}})
    trigger = 70010
    cancelled = base(**{**admitted, "run_state": "RS_ABORTING", "now_ms": trigger,
                        "first_driver_status": 6,
                        "cancellation": diagnostic_cancel(token, trigger)})
    # Only the RUN_ACCEPTED buffer is freed; the run and its cancellation stay owned.
    released = base(**{**cancelled, "now_ms": 70020, "tx_pending": None})
    hb = at(rx(HEARTBEAT, b"", run=R, seq=22), 70100)
    ack_hex = heartbeat_ack_payload(5, uptime)          # 5 = RS_ABORTING, section 9.4
    acked = base(**{**released, "now_ms": 70100, "last_rx_seq": 22, "tx_seq": 42,
                    "tx_generation": 41, "counters": {"accepted": 22},
                    "tx_pending": tx("HEARTBEAT_ACK", 22, ack_hex, "HEARTBEAT_ACK",
                                     "RS_ABORTING", 41, 70100, 70100, 1000, 41),
                    "cache": {"request_logical_hex": hb["logical_hex"],
                              "response": {"type_name": "HEARTBEAT_ACK",
                                           "reply_to_seq": 22, "payload_hex": ack_hex,
                                           "seq": 41}}})
    ack_released = base(**{**acked, "now_ms": 70110, "tx_pending": None})
    late = base(**{**ack_released, "now_ms": 70200})
    payload = failed_complete_payload(0, 6, 300_000, 0)
    prepared = base(**{**late, "run_state": "RS_COMPLETING", "operation": None,
                       "operation_token": None, "cancellation": None, "now_ms": 70300,
                       "tx_seq": 43, "tx_generation": 42,
                       "tx_pending": tx("RUN_COMPLETE", 21, payload, "RUN_COMPLETE",
                                        "RS_READY", 42, 70300, trigger, 1000, 42)})
    final = base(**{**prepared, "run_state": "RS_READY", "work_active": False,
                    "now_ms": trigger + 999, "tx_pending": None, "active_run_id": 0,
                    "admit_seq": 0, "run_start_ms": None, "last_owner_hb_ms": None,
                    "samples": []})
    steps = [step(admission, admitted, accepted=True, action="start_run"),
             step({"kind": "conversion_done", "now_ms": trigger,
                   "operation_token": token, "session_id": S, "boot_id": B,
                   "request_seq": 21, "channel_index": 0, "raw_code": 0,
                   "config_readback": 0, "driver_status": 6, "t_start_us": 1000,
                   "t_ready_us": 1040, "t_result_us": 1080}, cancelled,
                  accepted=False, action="driver_failure_cancel"),
             step({"kind": "tx_done", "now_ms": 70020, "seq": 40, "token": 40,
                   "session_id": S, "boot_id": B, "ok": True}, released,
                  accepted=True, action="tx_released"),
             step(hb, acked, accepted=True, action="none"),
             step({"kind": "tx_done", "now_ms": 70110, "seq": 41, "token": 41,
                   "session_id": S, "boot_id": B, "ok": True}, ack_released,
                  accepted=True, action="tx_released"),
             step({"kind": "conversion_done", "now_ms": 70200,
                   "operation_token": token, "session_id": S, "boot_id": B,
                   "request_seq": 21, "channel_index": 0, "raw_code": 100,
                   "config_readback": sample_config(0), "driver_status": 0,
                   "t_start_us": 2000, "t_ready_us": 2040, "t_result_us": 2080},
                  late, accepted=False, action="late_or_wrong_conversion"),
             step({"kind": "cancel_done", "now_ms": 70300, "target": "run",
                   "request_seq": None, "operation_token": token, "session_id": S,
                   "boot_id": B, "run_elapsed_us": 300_000, "missed_heartbeats": 0},
                  prepared, accepted=True, action="prepare_failed_terminal"),
             step({"kind": "tx_done", "now_ms": trigger + 999, "seq": 42, "token": 42,
                   "session_id": S, "boot_id": B, "ok": True}, final,
                  accepted=True, action="tx_released")]
    return {"id": "device/r1_driver_failure_while_run_accepted_tx_owned_keeps_cancellation",
            "requirements": ["R2-2", "R2-3", "R2-5", "D36", "D37"],
            "start": start, "steps": steps}


def batch22_host_loss_while_sample_tx_owned() -> dict:
    """R1: host loss while a SAMPLE TX is owned keeps cancellation.

    The run starts at 80000 with no later owner heartbeat, so host loss is due
    by equality at 83000 while the SAMPLE reserved at 82900 is still owned.  Its
    successful completion at 83010 is inside every budget, yet it releases only
    the buffer: the captured RS_RUNNING cannot revive the cancelled run.  The
    reserved sample remains in the ledger (D43).  A later HEARTBEAT reports
    ABORTING and cannot renew supervision; HOST_LOSS is consumed once and is not
    recounted.  A later conversion is rejected.  The diagnostic RUN_COMPLETE
    carries the one reserved sample and releases locally into RS_FAULT because
    host loss caused it.
    """
    token = "run-R1H"
    uptime = 83_000_000
    admission = at(rx(RUN_START, run_payload(), run=R2, seq=31, token=token), 80000)
    start = base(run_state="RS_RUNNING", work_active=True, operation="run",
                 operation_token=token, now_ms=82800, bound_session_id=S,
                 last_rx_seq=31, active_run_id=R2, highest_run_id=R2, admit_seq=31,
                 run_start_ms=80000, last_owner_hb_ms=80000, tx_seq=51,
                 tx_generation=50, selftest_overall=1, uptime_us=uptime,
                 counters={"accepted": 31},
                 cache={"request_logical_hex": admission["logical_hex"],
                        "response": {"type_name": "RUN_ACCEPTED", "reply_to_seq": 31,
                                     "payload_hex": RUN_ACCEPTED_ECHO, "seq": 50}})
    sample_hex = sample_payload(0, 100, 1000, 1040, 1080)
    sampled = base(**{**start, "now_ms": 82900, "tx_seq": 52, "tx_generation": 51,
                      "samples": [{"channel_index": 0, "sample_index": 0,
                                   "payload_hex": sample_hex}],
                      "tx_pending": tx("SAMPLE", 31, sample_hex, "SAMPLE",
                                       "RS_RUNNING", 51, 82900, 80000, 30000, 51)})
    loss_at = 83000
    lost = base(**{**sampled, "run_state": "RS_ABORTING", "now_ms": loss_at,
                   "cancellation": diagnostic_cancel(token, loss_at),
                   "expired_conditions": ["HOST_LOSS"],
                   "counters": {"accepted": 31, "rejected_TE_DEADLINE": 1,
                                "missed_heartbeat": 1}})
    released = base(**{**lost, "now_ms": 83010, "tx_pending": None})
    hb = at(rx(HEARTBEAT, b"", run=R2, seq=32), 83100)
    ack_hex = heartbeat_ack_payload(5, uptime)          # 5 = RS_ABORTING
    acked = base(**{**released, "now_ms": 83100, "last_rx_seq": 32, "tx_seq": 53,
                    "tx_generation": 52,
                    "counters": {"accepted": 32, "rejected_TE_DEADLINE": 1,
                                 "missed_heartbeat": 1},
                    "tx_pending": tx("HEARTBEAT_ACK", 32, ack_hex, "HEARTBEAT_ACK",
                                     "RS_ABORTING", 52, 83100, 83100, 1000, 52),
                    "cache": {"request_logical_hex": hb["logical_hex"],
                              "response": {"type_name": "HEARTBEAT_ACK",
                                           "reply_to_seq": 32, "payload_hex": ack_hex,
                                           "seq": 52}}})
    ack_released = base(**{**acked, "now_ms": 83110, "tx_pending": None})
    late = base(**{**ack_released, "now_ms": 83200})
    payload = failed_complete_payload(1, 0, 3_300_000, 3)
    prepared = base(**{**late, "run_state": "RS_COMPLETING", "operation": None,
                       "operation_token": None, "cancellation": None, "now_ms": 83300,
                       "tx_seq": 54, "tx_generation": 53,
                       "tx_pending": tx("RUN_COMPLETE", 31, payload, "RUN_COMPLETE",
                                        "RS_FAULT", 53, 83300, loss_at, 1000, 53)})
    final = base(**{**prepared, "run_state": "RS_FAULT", "work_active": False,
                    "now_ms": loss_at + 999, "tx_pending": None, "active_run_id": 0,
                    "admit_seq": 0, "run_start_ms": None, "last_owner_hb_ms": None,
                    "samples": []})
    steps = [step({"kind": "conversion_done", "now_ms": 82900,
                   "operation_token": token, "session_id": S, "boot_id": B,
                   "request_seq": 31, "channel_index": 0, "raw_code": 100,
                   "config_readback": sample_config(0), "driver_status": 0,
                   "t_start_us": 1000, "t_ready_us": 1040, "t_result_us": 1080},
                  sampled, accepted=True, action="prepare_sample"),
             step({"kind": "tick", "now_ms": loss_at}, lost, accepted=False,
                  action="expiry", due=["HOST_LOSS"]),
             step({"kind": "tx_done", "now_ms": 83010, "seq": 51, "token": 51,
                   "session_id": S, "boot_id": B, "ok": True}, released,
                  accepted=True, action="tx_released"),
             step(hb, acked, accepted=True, action="none"),
             step({"kind": "tx_done", "now_ms": 83110, "seq": 52, "token": 52,
                   "session_id": S, "boot_id": B, "ok": True}, ack_released,
                  accepted=True, action="tx_released"),
             step({"kind": "conversion_done", "now_ms": 83200,
                   "operation_token": token, "session_id": S, "boot_id": B,
                   "request_seq": 31, "channel_index": 1, "raw_code": 101,
                   "config_readback": sample_config(1), "driver_status": 0,
                   "t_start_us": 2000, "t_ready_us": 2040, "t_result_us": 2080},
                  late, accepted=False, action="late_or_wrong_conversion"),
             step({"kind": "cancel_done", "now_ms": 83300, "target": "run",
                   "request_seq": None, "operation_token": token, "session_id": S,
                   "boot_id": B, "run_elapsed_us": 3_300_000, "missed_heartbeats": 3},
                  prepared, accepted=True, action="prepare_failed_terminal"),
             step({"kind": "tx_done", "now_ms": loss_at + 999, "seq": 53, "token": 53,
                   "session_id": S, "boot_id": B, "ok": True}, final,
                  accepted=True, action="tx_released")]
    return {"id": "device/r1_host_loss_while_sample_tx_owned_keeps_cancellation",
            "requirements": ["R2-2", "R2-3", "R2-4", "R2-5", "D36", "D37", "D43"],
            "start": start, "steps": steps}


def batch22_flows() -> list[dict]:
    return [batch22_driver_failure_while_run_accepted_tx_owned(),
            batch22_host_loss_while_sample_tx_owned()]


def main() -> None:
    ap=argparse.ArgumentParser(); ap.add_argument("--out",type=Path,required=True); args=ap.parse_args()
    corpus={"schema":1,"origin":"synthetic","endpoint":"device","flows":old_flows()+batch19_flows()+batch20_flows()+batch21_flows()+batch22_flows()}
    args.out.parent.mkdir(parents=True,exist_ok=True); args.out.write_text(json.dumps(corpus,indent=2,sort_keys=True)+"\n",encoding="utf-8")


if __name__ == "__main__": main()
