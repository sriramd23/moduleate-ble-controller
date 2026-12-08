#!/usr/bin/env python3
"""R2 synthetic integration/adversarial checks, not production tests."""
from __future__ import annotations

import json
import pathlib
import sys
import unittest

HERE = pathlib.Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
sys.path.insert(0, str(HERE.parents[2]))

import derive as d
import state_model as m
from author_host_flows import S2, B2, N2, host, pending, event_frame
from host.moduleate.build_identity import AmbiguousBuild, UnknownBuild, load_manifest


def full(prefix: bytes, fill: str) -> str:
    return prefix.hex() + fill * 48


def registry(entries: list[tuple[str, str]]):
    return load_manifest(json.dumps({"schema_version": 1, "builds": [
        {"firmware_sha256": firmware, "driver_source_sha256": driver}
        for firmware, driver in entries
    ]}, separators=(",", ":")).encode())


def connecting_host() -> dict:
    return host(phase="CONNECTING", session_id=S2, boot_id=0, host_nonce=N2,
                run_id=0, admit_seq=0, selftest_overall=None, tx_seq=2,
                pending=[pending(d.HELLO, 1, 1000)], last_rx_seq=0,
                last_rx_logical_hex=None, now_ms=1000)


def hello_ack() -> dict:
    payload = d.pl_hello_ack(1, N2, d.LABEL_A, d.CAP_SINGLE_SHOT,
                             d.FW_BUILD_A, d.DRV_SRC_A, 0, 0, b"\0" * 8,
                             d.MAX_PAYLOAD, 4)
    return event_frame(d.HELLO_ACK, payload, now_ms=1001, session_id=S2,
                       boot_id=B2, seq=1, reply_to_seq=1)


def running_device(*, now_ms: int = 100) -> dict:
    return {
        "endpoint": "device", "run_state": "RS_RUNNING", "work_active": True,
        "epoch_valid": True, "boot_id": 2, "bound_session_id": 1,
        "selftest_overall": 1, "last_rx_seq": 4, "tx_seq": 3,
        "highest_run_id": 7, "active_run_id": 7, "admit_seq": 4,
        "selftest_req_seq": 0, "cache": None, "now_ms": now_ms,
        "run_start_ms": now_ms, "last_owner_hb_ms": now_ms,
        "selftest_start_ms": None, "uptime_us": 0, "samples": [],
        "first_driver_status": 0, "partial_frame": None,
        "cancellation_completes": True, "counters": {}, "operation": "run",
        "operation_token": 9, "tx_pending": None, "cancellation": None,
        "tx_generation": 3, "expired_conditions": []
    }


class R2ReviewChecks(unittest.TestCase):
    def test_valid_synthetic_pair_resolves_but_session_is_not_run_ready(self):
        state, observed = m.r2_apply_host(connecting_host(), hello_ack())
        self.assertTrue(observed["accepted"])
        self.assertEqual(state["phase"], "SESSION")
        self.assertIsNone(state["selftest_overall"])
        payload = bytes.fromhex(hello_ack()["decoded"]["payload_hex"])
        firmware_prefix, driver_prefix = payload[26:34], payload[34:42]
        self.assertEqual(firmware_prefix, d.FW_BUILD_A)
        self.assertEqual(driver_prefix, d.DRV_SRC_A)
        expected_firmware, expected_driver = full(firmware_prefix, "0"), full(driver_prefix, "1")
        identity = registry([(expected_firmware, expected_driver)]).resolve(
            firmware_prefix, driver_prefix)
        self.assertEqual(identity.firmware_sha256, expected_firmware)
        self.assertEqual(identity.driver_source_sha256, expected_driver)
        # A lookup only describes supplied synthetic bytes.  It cannot turn a
        # session into a selftest PASS or admit a normal run.
        self.assertNotEqual(state["phase"], "READY")

    def test_unknown_prefix_is_not_a_success_path(self):
        state, observed = m.r2_apply_host(connecting_host(), hello_ack())
        self.assertTrue(observed["accepted"])
        with self.assertRaises(UnknownBuild):
            registry([]).resolve(d.FW_BUILD_A, d.DRV_SRC_A)
        self.assertIsNone(state["selftest_overall"])

    def test_ambiguous_prefix_is_not_disambiguated_by_the_other_half(self):
        other_firmware = full(d.FW_BUILD_A, "2")
        with self.assertRaises(AmbiguousBuild):
            registry([(full(d.FW_BUILD_A, "0"), full(d.DRV_SRC_A, "1")),
                      (other_firmware, full(bytes.fromhex("1112131415161718"), "3"))]).resolve(
                          d.FW_BUILD_A, d.DRV_SRC_A)

    def test_foreign_abort_does_not_change_a_current_operation(self):
        # The device engine must retain its own injected ownership; a foreign
        # typed ABORT cannot become cancellation completion evidence.
        state = running_device()
        logical = d.logical_frame(d.ABORT, d.pl_abort(1), session_id=99,
                                  boot_id=2, run_id=7, seq=5, reply_to_seq=0)
        after, observed = m.r2_apply_device(state, {"kind": "rx_frame", "now_ms": 101,
            "logical_hex": logical.hex(), "decoded": d.decode_fields(logical)})
        self.assertFalse(observed["accepted"])
        self.assertEqual(after["operation"], "run")
        self.assertIsNone(after["cancellation"])

    def test_abort_deadline_is_not_renewed_by_late_cancellation_completion(self):
        state, accepted = m.r2_apply_device(running_device(), {
            "kind": "abort_request", "now_ms": 200, "target": "run",
            "operation_token": 9, "session_id": 1, "boot_id": 2,
            "request_seq": 5, "reason_code": 7})
        self.assertTrue(accepted["accepted"])
        state, completed = m.r2_apply_device(state, {
            "kind": "cancel_done", "now_ms": 1199, "target": "run",
            "request_seq": 5, "operation_token": 9, "session_id": 1, "boot_id": 2})
        self.assertTrue(completed["accepted"])
        tx = state["tx_pending"]
        self.assertEqual(tx["deadline_from_ms"], 200)
        state, expired = m.r2_apply_device(state, {"kind": "tick", "now_ms": 1200})
        self.assertIn("TX_DEADLINE", expired["due"])
        self.assertEqual(state["run_state"], "RS_FAULT")
        self.assertTrue(state["tx_pending"]["expired"])
        state, late = m.r2_apply_device(state, {
            "kind": "tx_done", "now_ms": 1201, "seq": tx["seq"], "token": tx["token"],
            "session_id": tx["session_id"], "boot_id": tx["boot_id"], "ok": True})
        self.assertFalse(late["accepted"])
        self.assertEqual(late["action"], "expired_tx_released")
        self.assertEqual(state["run_state"], "RS_FAULT")
        self.assertIsNone(state["tx_pending"])

    def test_partial_expiry_does_not_suppress_valid_heartbeat(self):
        state = running_device(now_ms=1999)
        state["run_start_ms"] = 1999
        state["last_owner_hb_ms"] = 1999
        state["partial_frame"] = {"age_start_ms": 0, "bytes_held": 3}
        logical = d.logical_frame(d.HEARTBEAT, b"", session_id=1, boot_id=2,
                                  run_id=7, seq=5, reply_to_seq=0)
        after, observed = m.r2_apply_device(state, {"kind": "rx_frame", "now_ms": 2000,
            "logical_hex": logical.hex(), "decoded": d.decode_fields(logical)})
        self.assertTrue(observed["accepted"])
        self.assertEqual(observed["action"], "renew_liveness")
        self.assertIsNone(after["partial_frame"])
        self.assertEqual(after["last_owner_hb_ms"], 2000)
        self.assertEqual(after["counters"]["partial_expiry"], 1)


if __name__ == "__main__":
    unittest.main(verbosity=2)
