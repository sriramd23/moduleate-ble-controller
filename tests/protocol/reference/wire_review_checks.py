"""Focused regressions for the T03A-R wire-checker correction.

These tests exercise the checker and corpus metadata only. They do not claim
agreement with a production parser, firmware, a serial link, or hardware.
"""

from __future__ import annotations

import copy
import json
import pathlib
import tempfile
import unittest

import sys

ROOT = pathlib.Path(__file__).resolve().parents[3]
sys.path.insert(0, str(ROOT / "tests" / "protocol"))
sys.path.insert(0, str(ROOT / "tests" / "protocol" / "reference"))
import verify_vectors as checker  # noqa: E402


CORPUS_PATH = ROOT / "tests" / "protocol" / "vectors-v1.json"


class WireReviewChecks(unittest.TestCase):
    @classmethod
    def setUpClass(cls) -> None:
        cls.corpus = json.loads(CORPUS_PATH.read_text(encoding="utf-8"))
        cls.by_id = {vector["id"]: vector for vector in cls.corpus["vectors"]}

    def run_corpus(self, corpus: dict) -> int:
        # main() uses module counters, so reset them for each isolated probe.
        checker.FAILURES.clear()
        checker.CHECKS = 0
        with tempfile.TemporaryDirectory() as directory:
            path = pathlib.Path(directory) / "vectors.json"
            path.write_text(json.dumps(corpus), encoding="utf-8")
            return checker.main(["verify_vectors.py", str(path)])

    def test_canonical_metadata_is_pinned(self) -> None:
        self.assertEqual(self.corpus["constants"]["crc_bytes"], 2)
        self.assertEqual(self.corpus["constants"]["delimiter"], "0x00")
        self.assertEqual(tuple(self.corpus["stats_counter_order"]),
                         checker.STATS_COUNTER_ORDER)

    def test_metadata_mutations_fail_checker(self) -> None:
        for key, value in (("crc_bytes", 3), ("delimiter", "0x7E")):
            with self.subTest(key=key):
                mutated = copy.deepcopy(self.corpus)
                mutated["constants"][key] = value
                self.assertNotEqual(self.run_corpus(mutated), 0)

        mutated = copy.deepcopy(self.corpus)
        mutated["stats_counter_order"] = list(
            reversed(mutated["stats_counter_order"])
        )
        self.assertNotEqual(self.run_corpus(mutated), 0)

    def test_accept_vector_cannot_hide_a_second_frame(self) -> None:
        mutated = copy.deepcopy(self.corpus)
        vector = next(v for v in mutated["vectors"]
                      if v["id"] == "catalogue/hello")
        vector["wire_hex"] += vector["wire_hex"]
        vector["wire_len"] = len(bytes.fromhex(vector["wire_hex"]))
        self.assertNotEqual(self.run_corpus(mutated), 0)

    def test_accept_vector_cannot_hide_a_semantically_wrong_second_frame(self) -> None:
        mutated = copy.deepcopy(self.corpus)
        vector = next(v for v in mutated["vectors"]
                      if v["id"] == "catalogue/hello")
        wrong_length = next(v for v in mutated["vectors"]
                            if v["id"] == "sizes/max_payload_all_zero")
        vector["wire_hex"] += wrong_length["wire_hex"]
        vector["wire_len"] = len(bytes.fromhex(vector["wire_hex"]))
        self.assertNotEqual(self.run_corpus(mutated), 0)

    def test_max_frame_with_idle_delimiter_is_valid_stream(self) -> None:
        vector = self.by_id["sizes/max_payload_nonzero_pattern"]
        stream = bytes([0]) + bytes.fromhex(vector["wire_hex"])
        result = checker.evaluate(stream)
        self.assertEqual(len(result["accepted"]), 1)
        self.assertEqual(result["ignored"], 1)
        self.assertEqual(result["rejected"], [])

    def test_overflow_is_detected_before_the_216th_byte_is_stored(self) -> None:
        at_limit = checker.evaluate(bytes([0x41]) * checker.MAX_ENCODED)
        self.assertEqual(at_limit["oversize_events"], 0)
        self.assertTrue(at_limit["incomplete_tail"])

        over_limit = checker.evaluate(bytes([0x41]) * (checker.MAX_ENCODED + 1))
        self.assertEqual(over_limit["oversize_events"], 1)
        self.assertEqual(over_limit["events"], [{
            "kind": "dropped", "class": "TE_FRAMING",
            "detail": "BLOCK_OVERSIZE",
        }])

    def test_ordered_discard_details_are_pinned(self) -> None:
        vector = self.by_id["framing/zero_inside_block"]
        result = checker.evaluate(bytes.fromhex(vector["wire_hex"]))
        actual = [event for event in result["events"]
                  if event["kind"] in ("rejected", "dropped")]
        self.assertEqual(actual, vector["expected_discard_events"])

        mutated = copy.deepcopy(self.corpus)
        target = next(v for v in mutated["vectors"]
                      if v["id"] == vector["id"])
        target["expected_discard_events"][0]["detail"] = "LEN_MISMATCH"
        self.assertNotEqual(self.run_corpus(mutated), 0)


if __name__ == "__main__":
    unittest.main(verbosity=2)
