"""Strict lookup of declared firmware and driver-source build identities.

This module validates only a local, supplied schema-1 manifest.  It neither
loads files nor establishes that a build, device, fixture, or test result is
authentic.  Real manifest population is owned by later, hardware-gated work.
"""

from __future__ import annotations

from dataclasses import dataclass
import json
import re
from typing import Any


_MAX_MANIFEST_BYTES = 65_536
_MAX_BUILD_PAIRS = 256
_PREFIX_BYTES = 8
_SHA256_RE = re.compile(r"[0-9a-f]{64}\Z")


class BuildIdentityError(ValueError):
    """Base class for build-manifest validation and lookup failures."""


class InvalidManifest(BuildIdentityError):
    """The manifest, or a resolve argument, violates this module's contract."""


class UnknownBuild(BuildIdentityError):
    """An eight-byte prefix matches no declared full SHA-256 value."""


class AmbiguousBuild(BuildIdentityError):
    """An eight-byte prefix matches more than one distinct full SHA-256 value."""


class BuildPairMismatch(BuildIdentityError):
    """Individually unique hashes are not declared together in one build pair."""


@dataclass(frozen=True, slots=True)
class BuildIdentity:
    """One declared pair of complete lowercase SHA-256 hexadecimal strings."""

    firmware_sha256: str
    driver_source_sha256: str


@dataclass(frozen=True, slots=True)
class BuildRegistry:
    """An immutable collection of validated build-identity pairs."""

    _pairs: frozenset[BuildIdentity]

    def resolve(self, firmware_prefix: bytes, driver_prefix: bytes) -> BuildIdentity:
        """Resolve a declared pair from its two exact eight-byte SHA-256 prefixes.

        Prefixes are resolved independently.  Firmware lookup failures take
        precedence over driver lookup failures; a unique result for one prefix
        never disambiguates an ambiguous result for the other.
        """
        _validate_prefix("firmware_prefix", firmware_prefix)
        _validate_prefix("driver_prefix", driver_prefix)

        firmware_hashes = _matching_hashes(
            self._pairs, firmware_prefix, "firmware_sha256"
        )
        firmware_hash = _resolve_one("firmware", firmware_hashes)

        driver_hashes = _matching_hashes(
            self._pairs, driver_prefix, "driver_source_sha256"
        )
        driver_hash = _resolve_one("driver", driver_hashes)

        identity = BuildIdentity(firmware_hash, driver_hash)
        if identity not in self._pairs:
            raise BuildPairMismatch(
                "unique firmware and driver hashes are not a declared build pair"
            )
        return identity


def load_manifest(data: bytes) -> BuildRegistry:
    """Load one bounded schema-1 JSON manifest from UTF-8 encoded bytes.

    The accepted representation is exactly ``{"schema_version": 1,
    "builds": [...]}``, where each list item has exactly the two full hash
    fields specified by the T03-ID dispatch.  No filesystem access occurs.
    """
    if type(data) is not bytes:
        raise InvalidManifest("manifest data must be bytes")
    if len(data) > _MAX_MANIFEST_BYTES:
        raise InvalidManifest("manifest exceeds 65536 encoded bytes")
    if data.startswith(b"\xef\xbb\xbf"):
        raise InvalidManifest("UTF-8 BOM is not permitted")

    try:
        decoded = data.decode("utf-8")
    except UnicodeDecodeError as exc:
        raise InvalidManifest("manifest is not valid UTF-8") from exc

    try:
        document = json.loads(
            decoded,
            object_pairs_hook=_reject_duplicate_keys,
            parse_constant=_reject_nonfinite_number,
        )
    except InvalidManifest:
        raise
    except (json.JSONDecodeError, RecursionError, ValueError) as exc:
        raise InvalidManifest("manifest is not valid JSON") from exc

    if type(document) is not dict or set(document) != {"schema_version", "builds"}:
        raise InvalidManifest("manifest must contain exactly schema_version and builds")
    if type(document["schema_version"]) is not int or document["schema_version"] != 1:
        raise InvalidManifest("schema_version must be integer 1")
    if type(document["builds"]) is not list:
        raise InvalidManifest("builds must be an array")
    if len(document["builds"]) > _MAX_BUILD_PAIRS:
        raise InvalidManifest("manifest exceeds 256 build pairs")

    pairs: set[BuildIdentity] = set()
    for index, item in enumerate(document["builds"]):
        if type(item) is not dict or set(item) != {
            "firmware_sha256",
            "driver_source_sha256",
        }:
            raise InvalidManifest(
                f"builds[{index}] must contain exactly firmware_sha256 and "
                "driver_source_sha256"
            )
        firmware_hash = item["firmware_sha256"]
        driver_hash = item["driver_source_sha256"]
        if type(firmware_hash) is not str or not _SHA256_RE.fullmatch(firmware_hash):
            raise InvalidManifest(f"builds[{index}].firmware_sha256 is not lowercase SHA-256 hex")
        if type(driver_hash) is not str or not _SHA256_RE.fullmatch(driver_hash):
            raise InvalidManifest(
                f"builds[{index}].driver_source_sha256 is not lowercase SHA-256 hex"
            )
        identity = BuildIdentity(firmware_hash, driver_hash)
        if identity in pairs:
            raise InvalidManifest(f"builds[{index}] duplicates an earlier build pair")
        pairs.add(identity)

    return BuildRegistry(frozenset(pairs))


def _reject_duplicate_keys(pairs: list[tuple[str, Any]]) -> dict[str, Any]:
    result: dict[str, Any] = {}
    for key, value in pairs:
        if key in result:
            raise InvalidManifest(f"duplicate JSON key: {key!r}")
        result[key] = value
    return result


def _reject_nonfinite_number(value: str) -> None:
    raise InvalidManifest(f"nonfinite JSON number is not permitted: {value}")


def _validate_prefix(name: str, value: bytes) -> None:
    if type(value) is not bytes or len(value) != _PREFIX_BYTES:
        raise InvalidManifest(f"{name} must be exactly 8 bytes")


def _matching_hashes(
    pairs: frozenset[BuildIdentity], prefix: bytes, field: str
) -> frozenset[str]:
    return frozenset(
        full_hash
        for identity in pairs
        if bytes.fromhex(full_hash := getattr(identity, field)).startswith(prefix)
    )


def _resolve_one(kind: str, hashes: frozenset[str]) -> str:
    if not hashes:
        raise UnknownBuild(f"{kind} prefix is not present in the manifest")
    if len(hashes) != 1:
        raise AmbiguousBuild(f"{kind} prefix matches multiple full hashes")
    return next(iter(hashes))


__all__ = [
    "AmbiguousBuild",
    "BuildIdentity",
    "BuildIdentityError",
    "BuildPairMismatch",
    "BuildRegistry",
    "InvalidManifest",
    "UnknownBuild",
    "load_manifest",
]
