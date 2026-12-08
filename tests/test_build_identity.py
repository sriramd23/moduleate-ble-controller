"""Synthetic software tests for the bounded T03-ID build-manifest lookup."""

from __future__ import annotations

from dataclasses import FrozenInstanceError
import json
import unittest

from host.moduleate.build_identity import (
    AmbiguousBuild,
    BuildIdentity,
    BuildIdentityError,
    BuildPairMismatch,
    InvalidManifest,
    UnknownBuild,
    load_manifest,
)


def full_hash(prefix: str, tail: str) -> str:
    """Make a synthetic 64-character lowercase hexadecimal test value."""
    assert len(prefix) == 16
    assert all(character in "0123456789abcdef" for character in prefix + tail)
    return prefix + tail * (48 // len(tail)) + tail[: 48 % len(tail)]


def manifest(builds: list[dict[str, str]]) -> bytes:
    return json.dumps(
        {"schema_version": 1, "builds": builds}, separators=(",", ":")
    ).encode("utf-8")


def entry(firmware: str, driver: str) -> dict[str, str]:
    return {"firmware_sha256": firmware, "driver_source_sha256": driver}


class BuildIdentityTests(unittest.TestCase):
    def setUp(self) -> None:
        self.firmware_one = full_hash("deadbeef00000000", "0")
        self.driver_one = full_hash("cafebabe00000000", "1")
        self.firmware_two = full_hash("feedface00000000", "2")
        self.driver_two = full_hash("0123456700000000", "3")

    def test_valid_pair_resolves_to_complete_hashes(self) -> None:
        registry = load_manifest(manifest([entry(self.firmware_one, self.driver_one)]))
        identity = registry.resolve(
            bytes.fromhex("deadbeef00000000"), bytes.fromhex("cafebabe00000000")
        )
        self.assertEqual(identity.firmware_sha256, self.firmware_one)
        self.assertEqual(identity.driver_source_sha256, self.driver_one)

    def test_empty_manifest_and_unknown_prefix_are_unknown(self) -> None:
        empty = load_manifest(manifest([]))
        with self.assertRaises(UnknownBuild):
            empty.resolve(
                bytes.fromhex("deadbeef00000000"), bytes.fromhex("cafebabe00000000")
            )

        registry = load_manifest(manifest([entry(self.firmware_one, self.driver_one)]))
        with self.assertRaises(UnknownBuild):
            registry.resolve(
                bytes.fromhex("ffffffff00000000"), bytes.fromhex("cafebabe00000000")
            )
        with self.assertRaises(UnknownBuild):
            registry.resolve(
                bytes.fromhex("deadbeef00000000"), bytes.fromhex("ffffffff00000000")
            )

    def test_ambiguous_firmware_prefix_is_not_disambiguated_by_driver(self) -> None:
        other_firmware = full_hash("deadbeef00000000", "4")
        registry = load_manifest(
            manifest([
                entry(self.firmware_one, self.driver_one),
                entry(other_firmware, self.driver_two),
            ])
        )
        with self.assertRaises(AmbiguousBuild):
            registry.resolve(
                bytes.fromhex("deadbeef00000000"), bytes.fromhex("cafebabe00000000")
            )

    def test_ambiguous_driver_prefix_is_not_disambiguated_by_firmware(self) -> None:
        other_driver = full_hash("cafebabe00000000", "4")
        registry = load_manifest(
            manifest([
                entry(self.firmware_one, self.driver_one),
                entry(self.firmware_two, other_driver),
            ])
        )
        with self.assertRaises(AmbiguousBuild):
            registry.resolve(
                bytes.fromhex("feedface00000000"), bytes.fromhex("cafebabe00000000")
            )

    def test_same_driver_may_be_reused_by_distinct_firmware_builds(self) -> None:
        registry = load_manifest(
            manifest([
                entry(self.firmware_one, self.driver_one),
                entry(self.firmware_two, self.driver_one),
            ])
        )
        identity = registry.resolve(
            bytes.fromhex("feedface00000000"), bytes.fromhex("cafebabe00000000")
        )
        self.assertEqual(identity, BuildIdentity(self.firmware_two, self.driver_one))

    def test_unique_hashes_from_unlisted_cross_pair_are_rejected(self) -> None:
        registry = load_manifest(
            manifest([
                entry(self.firmware_one, self.driver_one),
                entry(self.firmware_two, self.driver_two),
            ])
        )
        with self.assertRaises(BuildPairMismatch):
            registry.resolve(
                bytes.fromhex("deadbeef00000000"), bytes.fromhex("0123456700000000")
            )

    def test_firmware_lookup_failure_precedes_driver_lookup_failure(self) -> None:
        registry = load_manifest(manifest([entry(self.firmware_one, self.driver_one)]))
        with self.assertRaises(UnknownBuild) as raised:
            registry.resolve(
                bytes.fromhex("ffffffff00000000"), bytes.fromhex("eeeeeeee00000000")
            )
        self.assertIn("firmware", str(raised.exception))

    def test_invalid_lookup_arguments_use_invalid_manifest(self) -> None:
        registry = load_manifest(manifest([]))
        invalid_values = [b"short", b"123456789", bytearray(b"12345678"), "12345678", None]
        for value in invalid_values:
            with self.subTest(value=value):
                with self.assertRaises(InvalidManifest):
                    registry.resolve(value, b"12345678")
                with self.assertRaises(InvalidManifest):
                    registry.resolve(b"12345678", value)

    def test_manifest_rejects_duplicate_pairs_and_duplicate_json_keys(self) -> None:
        duplicate_pair = manifest([
            entry(self.firmware_one, self.driver_one),
            entry(self.firmware_one, self.driver_one),
        ])
        duplicate_top_key = (
            b'{"schema_version":1,"schema_version":1,"builds":[]}'
        )
        duplicate_entry_key = (
            b'{"schema_version":1,"builds":[{"firmware_sha256":"'
            + self.firmware_one.encode("ascii")
            + b'","firmware_sha256":"'
            + self.firmware_two.encode("ascii")
            + b'","driver_source_sha256":"'
            + self.driver_one.encode("ascii")
            + b'"}]}'
        )
        for data in [duplicate_pair, duplicate_top_key, duplicate_entry_key]:
            with self.subTest(data=data[:40]):
                with self.assertRaises(InvalidManifest):
                    load_manifest(data)

    def test_schema_fields_types_and_hashes_are_strict(self) -> None:
        valid = entry(self.firmware_one, self.driver_one)
        variants: list[object] = [
            {},
            {"schema_version": 1, "builds": [], "extra": None},
            {"schema_version": True, "builds": []},
            {"schema_version": 1.0, "builds": []},
            {"schema_version": "1", "builds": []},
            {"schema_version": 1, "builds": {}},
            {"schema_version": 1, "builds": [{}]},
            {"schema_version": 1, "builds": [{**valid, "extra": 0}]},
            {"schema_version": 1, "builds": [{**valid, "firmware_sha256": 1}]},
            {"schema_version": 1, "builds": [{**valid, "firmware_sha256": "A" * 64}]},
            {"schema_version": 1, "builds": [{**valid, "driver_source_sha256": "a" * 63}]},
        ]
        for document in variants:
            with self.subTest(document=document):
                with self.assertRaises(InvalidManifest):
                    load_manifest(json.dumps(document).encode("utf-8"))

    def test_invalid_encoding_bom_and_nonfinite_numbers_are_rejected(self) -> None:
        nonfinite = b'{"schema_version":NaN,"builds":[]}'
        bom = b"\xef\xbb\xbf" + manifest([])
        deeply_nested = b"[" * 2_000 + b"]" * 2_000
        oversized_integer = b'{"schema_version":' + b"1" * 5_000 + b',"builds":[]}'
        for data in [b"\xff", bom, nonfinite, deeply_nested, oversized_integer]:
            with self.subTest(data=data[:8]):
                with self.assertRaises(InvalidManifest):
                    load_manifest(data)

    def test_size_limit_accepts_exact_maximum_and_rejects_one_byte_more(self) -> None:
        exact_limit = manifest([])
        exact_limit += b" " * (65_536 - len(exact_limit))
        self.assertEqual(len(exact_limit), 65_536)
        self.assertIsInstance(load_manifest(exact_limit), object)
        with self.assertRaises(InvalidManifest):
            load_manifest(exact_limit + b" ")

    def test_entry_limit_accepts_256_and_rejects_257(self) -> None:
        builds = [
            entry(f"{index:064x}", f"{index + 256:064x}")
            for index in range(256)
        ]
        self.assertIsInstance(load_manifest(manifest(builds)), object)
        with self.assertRaises(InvalidManifest):
            load_manifest(manifest(builds + [entry("f" * 64, "e" * 64)]))

    def test_result_and_registry_internals_are_immutable(self) -> None:
        registry = load_manifest(manifest([entry(self.firmware_one, self.driver_one)]))
        identity = registry.resolve(
            bytes.fromhex("deadbeef00000000"), bytes.fromhex("cafebabe00000000")
        )
        with self.assertRaises(FrozenInstanceError):
            identity.firmware_sha256 = self.firmware_two  # type: ignore[misc]
        with self.assertRaises(FrozenInstanceError):
            registry._pairs = frozenset()  # type: ignore[misc]
        with self.assertRaises(AttributeError):
            registry._pairs.add(identity)
        self.assertEqual(
            registry.resolve(
                bytes.fromhex("deadbeef00000000"), bytes.fromhex("cafebabe00000000")
            ),
            identity,
        )

    def test_all_task_errors_share_the_documented_value_error_base(self) -> None:
        for error_type in [
            InvalidManifest,
            UnknownBuild,
            AmbiguousBuild,
            BuildPairMismatch,
        ]:
            with self.subTest(error_type=error_type):
                self.assertTrue(issubclass(error_type, BuildIdentityError))
                self.assertTrue(issubclass(error_type, ValueError))


if __name__ == "__main__":
    unittest.main()
