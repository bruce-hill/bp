#!/usr/bin/env python3
"""Check the C implementation of BP against the conformance suite.

Usage: run.py check|update [name...]

`check` compares BP's results with the JSON files. `update` writes BP's results into the
JSON files, so review the changes with `git diff`. Names select the cases whose names contain
them. See README.md for the format of the JSON files.
"""

import json
import os
import subprocess
import sys
import unicodedata
from pathlib import Path

HERE = Path(__file__).resolve().parent
DRIVER = Path(os.environ.get("DRIVER", HERE / "driver"))
BUILTINS = HERE.parent.parent / "grammars" / "builtins.bp"
TIMEOUT = 10

INPUT_KEYS = ["pattern", "string_pattern", "replacement", "text", "text_hex", "ignore_case", "grammars"]
RESULT_KEYS = ["error", "matches", "output", "output_hex"]
KEYS = ["name", "description", "features", *INPUT_KEYS, *RESULT_KEYS]
FEATURES = {"builtins", "bytes", "curdent", "left-recursion", "lookbehind", "unicode-sets"}


def get_bytes(obj, key):
    """Return the bytes of `key`, which can also be written in hex as `key`_hex."""
    return bytes.fromhex(obj[key + "_hex"]) if key + "_hex" in obj else obj[key].encode()


def text_field(key, value):
    """Return {key: value}, or the hex version if `value` isn't valid UTF-8."""
    try:
        return {key: value.decode()}
    except UnicodeDecodeError:
        return {key + "_hex": value.hex()}


def validate(case, seen):
    """Raise a ValueError if the case has a mistake in its format."""
    if unknown := set(case) - set(KEYS):
        raise ValueError(f"unknown keys: {', '.join(sorted(unknown))}")
    if case["name"] in seen:
        raise ValueError("another case has the same name")
    seen.add(case["name"])
    if unknown := set(case.get("features", [])) - FEATURES:
        raise ValueError(f"unknown features: {', '.join(sorted(unknown))}")
    if ("pattern" in case) == ("string_pattern" in case):
        raise ValueError("a case needs either `pattern` or `string_pattern`")
    if ("text" in case) == ("text_hex" in case):
        raise ValueError("a case needs either `text` or `text_hex`")


def run(case):
    """Run a case with the C implementation and return its RESULT_KEYS."""
    fields = []
    # Cases that don't have the "builtins" feature must work without the builtins:
    if "builtins" in case.get("features", []):
        fields.append(("grammar", BUILTINS.read_bytes()))
    fields += [("grammar", source.encode()) for source in case.get("grammars", [])]
    fields += [(key, case[key].encode()) for key in ("pattern", "string_pattern", "replacement") if key in case]
    if case.get("ignore_case"):
        fields.append(("ignore_case", b""))
    text = get_bytes(case, "text")
    fields.append(("text", text))

    request = b"".join(b"%s %d\n%s\n" % (key.encode(), len(value), value) for key, value in fields)
    proc = subprocess.run([DRIVER], input=request, capture_output=True, timeout=TIMEOUT)
    if proc.returncode != 0:
        raise RuntimeError(f"the driver failed with exit code {proc.returncode}: {proc.stderr.decode()}")
    response = json.loads(proc.stdout)
    if "error" in response:
        return {"error": True}

    def span(m):
        return {"start": m["start"], "end": m["end"], **text_field("text", text[m["start"] : m["end"]])}

    matches = []
    for m in response["matches"]:
        captures = [({"name": c["name"]} if c["name"] else {}) | span(c) for c in m["captures"]]
        matches.append(span(m) | ({"captures": captures} if captures else {}))
    result = {"matches": matches}
    sources = [case.get("pattern", ""), case.get("string_pattern", ""), *case.get("grammars", [])]
    if "replacement" in case or any("=>" in source for source in sources):
        result |= text_field("output", bytes.fromhex(response["output_hex"]))
    return result


def is_readable(char):
    """Return whether a character is visible and doesn't look the same as its normalized form, like the
    Kelvin sign and "K" do."""
    return char.isprintable() and unicodedata.category(char)[0] != "M" and unicodedata.is_normalized("NFC", char)


def format_suite(suite):
    """Format a suite as JSON with one line for each field and each match."""

    def dump(value):
        text = json.dumps(value, ensure_ascii=False)
        return "".join(c if is_readable(c) else json.dumps(c)[1:-1] for c in text)

    cases = []
    for case in suite["cases"]:
        lines = []
        for key in KEYS:
            if key not in case:
                continue
            value = dump(case[key])
            if key == "matches" and case[key]:
                value = "[\n" + ",\n".join(f"        {dump(m)}" for m in case[key]) + "\n      ]"
            lines.append(f"      {dump(key)}: {value}")
        cases.append("    {\n" + ",\n".join(lines) + "\n    }")
    return f'{{\n  "description": {dump(suite["description"])},\n  "cases": [\n' + ",\n".join(cases) + "\n  ]\n}\n"


def main():
    if len(sys.argv) < 2 or sys.argv[1] not in ("check", "update"):
        sys.exit("Usage: run.py check|update [name...]")
    mode, names = sys.argv[1], sys.argv[2:]
    if not DRIVER.exists():
        sys.exit(f"Can't find the driver: {DRIVER}. Run `make test-conformance` to build it.")

    passed = failed = changed = 0
    seen = set()
    for path in sorted(HERE.glob("*.json")):
        suite = json.loads(path.read_text(encoding="utf-8"))
        for case in suite["cases"]:
            name = case.get("name", "(a case without a name)")
            if names and not any(n in name for n in names):
                continue
            expected = {key: case[key] for key in RESULT_KEYS if key in case}
            try:
                validate(case, seen)
                actual = run(case)
            except (KeyError, ValueError, RuntimeError, subprocess.TimeoutExpired) as e:
                print(f"FAIL {path.name}: {name}\n  {type(e).__name__}: {e}")
                failed += 1
                continue
            if actual == expected:
                passed += 1
            elif mode == "update":
                for key in RESULT_KEYS:
                    case.pop(key, None)
                case.update(actual)
                changed += 1
            else:
                print(f"FAIL {path.name}: {name}")
                print(f"  expected: {json.dumps(expected, ensure_ascii=False)}")
                print(f"  actual:   {json.dumps(actual, ensure_ascii=False)}")
                failed += 1
        if mode == "update":
            path.write_text(format_suite(suite), encoding="utf-8")

    print(f"{passed} passed, {failed} failed" + (f", {changed} updated" if mode == "update" else ""))
    if passed + failed + changed == 0:
        sys.exit("No cases matched.")
    sys.exit(1 if failed else 0)


if __name__ == "__main__":
    main()
