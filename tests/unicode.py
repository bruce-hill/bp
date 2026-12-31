#!/usr/bin/env python3
"""
Compare bp's identifiers, sets of characters and case-insensitive matching with Python's Unicode data. Two
characters are the same letter if str.casefold() returns the same text for both of them.

If a check that isn't random fails, then unicode_tables.h might be for a different version of Unicode
than this version of Python supports.
"""
import os
import random
import subprocess
import sys
import unicodedata

BP = os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), "bp")
RANDOM_CASES = 300
# Letters with several cases, or with cases that have different lengths in UTF-8:
ALPHABET = "kK\u212asS\u017faAéÉßẞåÅ\u212bιΙ\u1fbe\u0345σςΣдДȺⱥx "


def fold(text):
    # The separator keeps "ß" from matching "ss":
    return [char.casefold() for char in text]


def replace(pattern, text):
    result = subprocess.run([BP, "-i", "-f", "bare", "-C", "all", pattern], input=text.encode(), capture_output=True)
    if result.stderr:
        sys.exit(f"bp failed for the pattern {pattern}:\n{result.stderr.decode()}")
    return result.stdout.decode() if result.returncode == 0 else text  # There's no output without a match


def bracket_matches(text, length, is_match):
    """Put <> around every match that a left-to-right search finds. Matches have `length` characters."""
    output, i = "", 0
    while i < len(text):
        if i + length <= len(text) and is_match(text[i:i + length]):
            output += f"<{text[i:i + length]}>"
            i += length
        else:
            output += text[i]
            i += 1
    return output


def main():
    failures = 0

    def check(pattern, text, expected):
        nonlocal failures
        actual = replace(pattern, text)
        if actual != expected:
            failures += 1
            wrong = [pair for pair in zip(text.split("\n"), actual.split("\n"), expected.split("\n")) if pair[1] != pair[2]]
            print(f"Wrong result for {pattern}. The first wrong lines (text, actual, expected) are: {wrong[:3]!a}")

    # Each line has one character:
    chars = [char for char in map(chr, range(0x20, sys.maxunicode + 1)) if not "\ud800" <= char <= "\udfff"]
    check('{^ xid-start $ => "<@0>"}', "\n".join(chars), "\n".join(f"<{c}>" if c.isidentifier() else c for c in chars))
    check('{^ xid-continue $ => "<@0>"}', "\n".join(chars), "\n".join(f"<{c}>" if ("a" + c).isidentifier() else c for c in chars))

    categories = {
        "unicode-letter": ("Lu", "Ll", "Lt", "Lm", "Lo"), "unicode-upper": ("Lu",), "unicode-lower": ("Ll",),
        "unicode-mark": ("Mn", "Mc", "Me"),
        "numeral": ("Nd", "Nl", "No"), "punct": ("Pc", "Pd", "Ps", "Pe", "Pi", "Pf", "Po"),
        "symbol": ("Sm", "Sc", "Sk", "So"), "space": ("Zs",),
    }
    extra_chars = {"unicode-mark": "\u200c\u200d", "space": "\t"}
    chars.append("\t")
    for name, members in categories.items():
        check(f'{{^ {name} $ => "<@0>"}}', "\n".join(chars), "\n".join(
            f"<{c}>" if unicodedata.category(c) in members or c in extra_chars.get(name, "") else c for c in chars))

    # Each line has two characters. Check every pair of cases, and every character with the next one:
    letters = {}
    for char in map(chr, range(sys.maxunicode + 1)):
        if char.isprintable() or char.casefold() != char:
            letters.setdefault(char.casefold(), []).append(char)
    pairs = [a + b for cases in letters.values() for a in cases for b in cases]
    chars = [char for cases in letters.values() for char in cases]
    pairs += [a + b for a, b in zip(chars, chars[1:])]
    check('{^ @x=. @x $ => "<@0>"}', "\n".join(pairs), "\n".join(f"<{p}>" if fold(p[0]) == fold(p[1]) else p for p in pairs))

    rng = random.Random(0)
    for _ in range(RANDOM_CASES):
        text = "".join(rng.choices(ALPHABET, k=rng.randint(1, 30)))
        start = rng.randrange(len(text))
        word = "".join(rng.choice([c for c in ALPHABET if fold(c) == fold(char)])
                       for char in text[start:start + rng.randint(1, 3)])
        check(f'{{"{word}" => "<@0>"}}', text, bracket_matches(text, len(word), lambda t: fold(t) == fold(word)))
        check('{@x=(. .) @x => "<@0>"}', text, bracket_matches(text, 4, lambda t: fold(t[:2]) == fold(t[2:])))
        after_word = [i >= len(word) and fold(text[i - len(word):i]) == fold(word) for i in range(len(text))]
        check(f'{{<"{word}" . => "<@0>"}}', text, "".join(f"<{c}>" if a else c for c, a in zip(text, after_word)))

    print(f"{3 + len(categories) + 3 * RANDOM_CASES - failures} passed, {failures} failed")
    sys.exit(1 if failures else 0)


if __name__ == "__main__":
    main()
