#!/usr/bin/env python3
"""Check that every requirement in the spec is named by a test, and vice versa."""
import pathlib
import re
import sys

root = pathlib.Path(__file__).resolve().parent.parent
spec = (root / "specs/001-mi-functions/spec.md").read_text()
defined = set(re.findall(r"^\| (FR-\d+) \|", spec, re.M))
used = {}
for path in sorted((root / "tests/sql").glob("*.sql")):
    for fr in re.findall(r"FR-\d+", path.read_text()):
        used.setdefault(fr, set()).add(path.stem)

missing = sorted(defined - set(used))
unknown = sorted(set(used) - defined)
for fr in sorted(defined & set(used)):
    print(f"{fr}  {', '.join(sorted(used[fr]))}")
if missing:
    print("Not tested:", ", ".join(missing), file=sys.stderr)
if unknown:
    print("Not in the spec:", ", ".join(unknown), file=sys.stderr)
sys.exit(bool(missing or unknown))
