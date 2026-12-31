#!/usr/bin/env python3
"""
Compare bp's identifiers, sets of characters and case-insensitive matching with Unicode's data files.
Two characters are the same letter if CaseFolding.txt has the same full case folding for both of them.

Usage: unicode.py <directory>

`make test-unicode` downloads the files and runs this script. The script reads the files with its own
code, so that it can find mistakes in unicode_tables.py.
"""
import os
import random
import re
import subprocess
import sys

BP = os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), "bp")
DATA_DIR = sys.argv[1]
RANDOM_CASES = 300
# Letters with several cases, or with cases that have different lengths in UTF-8:
ALPHABET = "kK\u212asS\u017faAéÉßẞåÅ\u212bιΙ\u1fbe\u0345σςΣдДȺⱥx "


def read_data(filename, value):
    """Return a list of (character, value) pairs. `value` is a regex for the values to include."""
    with open(os.path.join(DATA_DIR, filename), encoding="utf-8") as f:
        lines = re.findall(rf"^([0-9A-F]+)(?:\.\.([0-9A-F]+))? *; ({value}) *[;#]", f.read(), re.MULTILINE)
    return [(chr(c), name) for first, last, name in lines for c in range(int(first, 16), int(last or first, 16) + 1)]


CATEGORIES = dict(read_data("extracted/DerivedGeneralCategory.txt", r"\w\w"))
XID_START = {char for char, _ in read_data("DerivedCoreProperties.txt", "XID_Start")}
XID_CONTINUE = {char for char, _ in read_data("DerivedCoreProperties.txt", "XID_Continue")}
# The letters that make up flags aren't emoji on their own:
EMOJI = {char for char, _ in read_data("emoji/emoji-data.txt", "Emoji") if not "\U0001f1e6" <= char <= "\U0001f1ff"}
EMOJI_PRESENTATION = {char for char, _ in read_data("emoji/emoji-data.txt", "Emoji_Presentation")}
CASE_FOLDING = dict(read_data("CaseFolding.txt", "[CF]; [0-9A-F ]+"))


def fold_char(char):
    # The values look like "C; 0061" or "F; 0073 0073":
    return "".join(chr(int(c, 16)) for c in CASE_FOLDING[char][3:].split()) if char in CASE_FOLDING else char


def fold(text):
    # The separator keeps "ß" from matching "ss":
    return [fold_char(char) for char in text]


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
    check('{^ xid-start $ => "<@0>"}', "\n".join(chars), "\n".join(f"<{c}>" if c in XID_START or c == "_" else c for c in chars))
    check('{^ xid-continue $ => "<@0>"}', "\n".join(chars), "\n".join(f"<{c}>" if c in XID_CONTINUE else c for c in chars))

    emoji_sets = {"unicode-emoji": EMOJI & EMOJI_PRESENTATION, "unicode-emoji-text": EMOJI - EMOJI_PRESENTATION}
    for name, members in emoji_sets.items():
        check(f'{{^ {name} $ => "<@0>"}}', "\n".join(chars), "\n".join(f"<{c}>" if c in members else c for c in chars))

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
            f"<{c}>" if CATEGORIES[c] in members or c in extra_chars.get(name, "") else c for c in chars))

    # Each line has two characters. Check every pair of cases, and every character with the next one:
    letters = {}
    for char in map(chr, range(sys.maxunicode + 1)):
        if CATEGORIES[char][0] not in "CZ" or fold_char(char) != char:
            letters.setdefault(fold_char(char), []).append(char)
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

    print(f"{3 + len(emoji_sets) + len(categories) + 3 * RANDOM_CASES - failures} passed, {failures} failed")
    sys.exit(1 if failures else 0)


if __name__ == "__main__":
    main()
