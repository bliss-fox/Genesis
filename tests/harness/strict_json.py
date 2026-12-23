# Extracted from scripts/recheck_m22.py at aaad711 (ADR-022).
"""Strict JSON decoding and byte digests. ``require`` raises ValueError."""
from hashlib import file_digest
import json
import math
import re


def require(condition, msg):
    if not condition:
        raise ValueError(msg)


def unique(items):
    result = {}
    for name, value in items:
        require(name not in result, f"duplicate field {name}")
        result[name] = value
    return result


def finite(value):
    number = float(value)
    require(math.isfinite(number), f"non-finite {value}")
    if number == 0.0 and re.search("[1-9]", value.lower().partition("e")[0]):
        raise ValueError(f"underflow {value}")
    return number


def decode(raw):
    return json.loads(raw, object_pairs_hook=unique, parse_constant=finite, parse_float=finite)


def identical(actual, expected):
    """Compare decoded JSON without treating booleans, ints and floats as aliases."""
    if type(actual) is not type(expected):
        return False
    if isinstance(actual, dict):
        return actual.keys() == expected.keys() and all(identical(actual[k], expected[k]) for k in actual)
    if isinstance(actual, list):
        return len(actual) == len(expected) and all(map(identical, actual, expected))
    return actual == expected


def digest(path):
    with path.open("rb") as f:
        return file_digest(f, "sha256").hexdigest()
