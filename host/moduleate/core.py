"""Exact-decimal project rule and strict synthetic recipe validation."""

from decimal import Decimal, InvalidOperation
import hashlib
import json
import re


def number(value):
    # Decimal strings preserve intended boundary values across JSON and SQLite.
    if not isinstance(value, str) or not re.fullmatch(r"-?(?:0|[1-9][0-9]{0,5})(?:\.[0-9]{1,12})?", value):
        raise ValueError("use a decimal string with at most six integer and twelve fractional digits")
    try:
        result = Decimal(value)
    except InvalidOperation as exc:
        raise ValueError("invalid decimal") from exc
    if not result.is_finite():
        raise ValueError("non-finite decimal")
    return result


def verdict(observed, reference, bound):
    measured, ref = number(observed), number(reference)
    if bound is None:
        return "RETEST"
    uncertainty = number(bound)
    if uncertainty < 0:
        raise ValueError("negative bound")
    limit = Decimal("0.03") * abs(ref) + Decimal("0.020")
    error = abs(measured - ref)
    if error + uncertainty <= limit:
        return "PASS"
    if error - uncertainty > limit:
        return "FAIL"
    return "RETEST"


def validate_recipe(recipe):
    if not isinstance(recipe, dict) or set(recipe) != {
        "schema_version", "origin", "profile", "channels"
    }:
        raise ValueError("wrong recipe fields")
    if type(recipe["schema_version"]) is not int or recipe["schema_version"] != 1:
        raise ValueError("unsupported recipe schema")
    if recipe["origin"] != "synthetic" or recipe["profile"] != "bench-dc-sim-v1":
        raise ValueError("only the synthetic profile is implemented")
    channels = recipe["channels"]
    if not isinstance(channels, list) or len(channels) != 4:
        raise ValueError("exactly four channels required")
    seen = set()
    for channel in channels:
        if not isinstance(channel, dict) or set(channel) != {
            "channel", "reference_v", "bound_v"
        }:
            raise ValueError("wrong channel fields")
        cid = channel["channel"]
        if type(cid) is not int or cid not in range(4) or cid in seen:
            raise ValueError("invalid or duplicate channel")
        seen.add(cid)
        if not Decimal("0") <= number(channel["reference_v"]) <= Decimal("3.3"):
            raise ValueError("reference outside simulation profile")
        if channel["bound_v"] is not None and number(channel["bound_v"]) < 0:
            raise ValueError("negative bound")
    return recipe


def canonical(recipe):
    validate_recipe(recipe)
    return json.dumps(recipe, sort_keys=True, separators=(",", ":"), allow_nan=False)


def recipe_hash(recipe):
    return hashlib.sha256(canonical(recipe).encode("utf-8")).hexdigest()


def load_recipe(path):
    def unique_object(pairs):
        result = {}
        for key, value in pairs:
            if key in result:
                raise ValueError("duplicate JSON key")
            result[key] = value
        return result

    with open(path, encoding="utf-8") as stream:
        return validate_recipe(json.load(stream, object_pairs_hook=unique_object))
