"""Compare a migrated mod's callback captures with its independent baseline."""
import argparse
import json
import re
from pathlib import Path


def unique(pairs):
    result = {}
    for key, value in pairs:
        if key in result:
            raise ValueError(f"duplicate key {key!r}")
        result[key] = value
    return result


def load(path):
    return json.loads(path.read_text(encoding="utf-8-sig"), object_pairs_hook=unique)


def verify(wiki, expected, observed):
    text = wiki.read_text(encoding="utf-8-sig")
    section = re.search(r"^## Language codes[ \t]*\n(.*?)(?=^## |\Z)", text, re.M | re.S)
    if not section:
        raise ValueError("missing Language codes section")
    rows = re.findall(r"^\s*\|\s*([a-z]{3}(?:-[a-z]+)?)\s*\|",
                      section.group(1), re.M)
    codes = set(rows)
    if len(codes) < 15 or len(rows) != len(codes) or "eng" not in codes:
        raise ValueError("check target wiki language table and parser")
    required = codes | {"unsupported"}
    if not isinstance(expected, dict) or set(expected) != required:
        raise ValueError(f"expected exactly {sorted(required)}")
    fields = expected["eng"]
    if not isinstance(fields, dict) or not fields:
        raise ValueError("empty or invalid English baseline")
    for code, record in expected.items():
        if not isinstance(record, dict) or record.keys() != fields.keys():
            raise ValueError(f"{code}: inconsistent baseline fields")
    if not isinstance(observed, list):
        raise ValueError("expected ordered callback captures")
    before, after = set(), set()
    seen_unknown = False
    for i, pair in enumerate(observed):
        if not isinstance(pair, list) or len(pair) != 2:
            raise ValueError(f"invalid capture {i}")
        code, actual = pair
        if not isinstance(code, str) or code not in required or not isinstance(actual, dict):
            raise ValueError(f"invalid capture {i}: {code!r}")
        if code == "unsupported":
            if before == codes:
                seen_unknown = True
        else:
            (after if seen_unknown else before).add(code)
        if actual.keys() != fields.keys():
            raise ValueError(f"capture {i} {code}: different fields {actual.keys() ^ fields.keys()}")
        for key, want in expected[code].items():
            got = actual[key]
            if json.dumps(got, allow_nan=False) != json.dumps(want, allow_nan=False):
                raise ValueError(f"capture {i} {code} {key}: expected {want!r}, received {got!r}")
    if not seen_unknown or after != codes:
        raise ValueError(f"need all codes, unsupported, all codes again. Missing before {codes-before}, after {codes-after}")
    print(f"PASS: {len(codes)} languages, {len(fields)} fields, {len(observed)} captures")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ("wiki", "expected", "observed"):
        parser.add_argument(name, type=Path)
    args = parser.parse_args()
    try:
        verify(args.wiki, load(args.expected), load(args.observed))
    except (ValueError, OSError) as error:
        parser.exit(1, f"FAIL: {error}\n")
