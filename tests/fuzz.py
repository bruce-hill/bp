#!/usr/bin/env python3
"""
Fuzzer for bp. It runs random patterns on random text and reports two problems:

  crash     bp crashed, or a sanitizer reported an error.
  old       The output is different from the output of an older binary (see --old).

Each problem is shrunk to a small example. Without --old, the fuzzer can't tell
whether output is correct.
"""
import argparse
import os
import random
import re
import resource
import shlex
import subprocess
import sys
import time
from concurrent.futures import ThreadPoolExecutor

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
BUILTINS = os.path.join(ROOT, "grammars", "builtins.bp")
SANITIZER_EXIT_CODE = 99
ENV = {
    **os.environ,
    "NO_COLOR": "1",
    "BP_GRAMMARS": os.path.join(ROOT, "grammars"),
    # handle_segv=2 stops bp from replacing the sanitizer's SIGSEGV handler:
    "ASAN_OPTIONS": f"exitcode={SANITIZER_EXIT_CODE}:detect_leaks=1:handle_segv=2",
    "UBSAN_OPTIONS": f"halt_on_error=1:exitcode={SANITIZER_EXIT_CODE}",
}

LEAVES = ['"a"', '"b"', '"k"', '"\u212a"', '"ß"', '"("', '")"', '"é"', '""', ".", "|", "^", "$", "^^", "$$", "_", "__",
          "`a-b", "`a,(", "`a-é", "`à-ÿ", "\\u{E9}", "\\x00-u{10FFFF}", "\\x80-xFF",
          "\\n", "\\t", "xid-continue", "xid-start", "nodent", "curdent", "..", "Abc", "id", "parens", "letter", "emoji",
          "unicode-mark"]
# Each %s is replaced with a random pattern:
TEMPLATES = ["(%s %s)"] * 6 + ["(%s / %s)"] * 4 + [
    "[%s]", "*(%s)", "+(%s)", "2 (%s)", "1-2 (%s)", "2+ (%s)", "+(%s) %% (%s)", "(.. %s)", "(..%%(%s) %s)", "(..=(%s) %s)",
    "!(%s)", ">(%s)", "<(%s)", "((%s) ~ (%s))", "((%s) !~ (%s))", "@=(%s)", "@n=(%s)",
    '(%s => "<@0>")', '(@n=(%s) @=(%s) => "@n@{1}\\@")']
FLAGS = [[], [], ["-r", "<@0>"], ["-r", "<@0>"], ["-e"], ["-i"], ["-f", "plain"], ["-s", '"a"']]


def random_pattern(rng, depth, rules, captures):
    if depth <= 0 or rng.random() < 0.25:
        return rng.choice(LEAVES + rules * 8 + captures * 12)
    kind = rng.random()
    if kind < 0.12:
        name = rng.choice(["x", "y"])
        first = random_pattern(rng, depth - 1, rules, captures)
        return f"(@{name}=({first}) {random_pattern(rng, depth - 1, rules, captures + ['@' + name])})"
    if kind < 0.15:
        meaning = random_pattern(rng, depth - 1, rules + ["z"], captures)
        return f"(z: {meaning}; {random_pattern(rng, depth - 1, rules + ['z'], captures)})"
    template = rng.choice(TEMPLATES)
    holes = len(re.findall("%s", template.replace("%%", "")))
    return template % tuple(random_pattern(rng, depth - 1, rules, captures) for _ in range(holes))


def random_rule(rng, rules):
    if rng.random() < 0.5:
        return random_pattern(rng, rng.randint(1, 4), rules, [])
    # Rules that start with other rules are often left-recursive, which purely random patterns rarely are:
    first, rest, other = rng.choice(rules), random_pattern(rng, 1, rules, []), random_pattern(rng, 1, rules, [])
    return rng.choice([f"{first} {rest} / {other}", f"{other} / {first} {rest}", first])


def random_case(seed):
    """Return (flags, pattern, text) for a seed."""
    rng = random.Random(seed)
    rules = ["p", "q", "s", "t"][: rng.randint(0, 4)]
    definitions = [f"{name}: {random_rule(rng, rules)}; " for name in rules]
    pattern = "{" + "".join(definitions) + random_pattern(rng, rng.randint(1, 4), rules, []) + "}"
    if rng.random() < 0.2:  # Break the syntax
        for _ in range(rng.randint(1, 3)):
            start = rng.randrange(len(pattern) + 1)
            end = min(len(pattern), start + rng.randint(0, 3))
            pattern = pattern[:start] + rng.choice(["", *"(){}[]:;@%~=>!.`\\\"'0"]) + pattern[end:]
    chars = ["a", "a", "b", "b", "(", ")", " ", "\n", "\t", "é", "A", "É", "k", "\u212a", "ẞ"]
    text = "".join(rng.choice(chars) for _ in range(rng.randint(0, 12)))
    return rng.choice(FLAGS), pattern, text


class Fuzzer:
    def __init__(self, args):
        self.args = args

    def run(self, binary, case):
        """Return (exit code, stdout, stderr), or None if bp timed out."""
        flags, pattern, text = case
        command = [binary, "-g", BUILTINS, pattern, *flags]
        try:
            result = subprocess.run(command, input=text.encode(), capture_output=True, env=ENV, timeout=self.args.timeout)
        except subprocess.TimeoutExpired:
            return None
        return result.returncode, result.stdout, result.stderr

    def find_problem(self, case):
        """Return a short description of what went wrong, or None. Similar problems have the same description."""
        if case[1].startswith("-"):  # This would be a flag instead of a pattern
            return None
        result = self.run(self.args.asan, case)
        if result is None:
            return "timeout"
        code, output, errors = result
        if code not in (0, 1):
            errors = errors.decode(errors="replace")
            if "stack-overflow" in errors:
                return "crash: stack overflow"
            summary = re.search(r"SUMMARY: \w+: (.*)|(\S+: runtime error: .*)", errors)
            return "crash: " + (summary[0] if summary else f"exit code {code}")
        old = self.run(self.args.old, case) if self.args.old else None
        if old and old[0] in (0, 1) and old[:2] != (code, output):
            return "old: different output"
        return None

    def shrink(self, case, problem):
        """Remove as much of the pattern, text and flags as possible without losing the problem."""
        flags, pattern, text = case
        deadline = time.monotonic() + self.args.shrink_time

        def smaller_cases():
            if flags:
                yield [], pattern, text
            for size in (32, 16, 8, 4, 2, 1):
                for i in range(0, len(pattern) - size + 1):
                    yield flags, pattern[:i] + pattern[i + size:], text
                for i in range(0, len(text) - size + 1):
                    yield flags, pattern, text[:i] + text[i + size:]
            for i in range(len(pattern)):  # Remove pairs, like parentheses
                for j in range(i + 1, len(pattern)):
                    yield flags, pattern[:i] + pattern[i + 1:j] + pattern[j + 1:], text

        found = True
        while found:
            found = False
            for smaller in smaller_cases():
                if time.monotonic() > deadline:
                    return flags, pattern, text
                if self.find_problem(smaller) == problem:
                    flags, pattern, text = smaller
                    found = True
                    break
        return flags, pattern, text


def shell_quote(string):
    if "\n" in string or "\t" in string:  # Bash's $'...' strings keep these readable
        string = string.replace("\\", "\\\\").replace("'", "\\'").replace("\n", "\\n").replace("\t", "\\t")
        return f"$'{string}'"
    return shlex.quote(string)


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--asan", default=os.path.join(ROOT, "bp-asan"), help="the sanitizer build to test")
    parser.add_argument("--old", help="an older bp binary to compare with")
    parser.add_argument("--count", type=int, default=20000, help="the number of cases to run (default: 20000)")
    parser.add_argument("--seed", type=int, help="the seed of the first case (default: random)")
    parser.add_argument("--timeout", type=float, default=3, help="seconds before a case is stopped (default: 3)")
    parser.add_argument("--shrink-time", type=float, default=30, help="seconds to spend on each example (default: 30)")
    args = parser.parse_args()
    for binary in filter(None, (args.asan, args.old)):
        if not os.access(binary, os.X_OK):
            sys.exit(f"Can't find the bp binary: {binary}. Run `make fuzz` to build it.")

    resource.setrlimit(resource.RLIMIT_CORE, (0, 0))
    first = random.randrange(10**9) if args.seed is None else args.seed
    print(f"Running {args.count} cases, starting at seed {first}.", flush=True)

    fuzzer = Fuzzer(args)
    problems = {}
    seeds = range(first, first + args.count)
    with ThreadPoolExecutor(os.cpu_count()) as pool:
        try:
            for seed, problem in zip(seeds, pool.map(lambda seed: fuzzer.find_problem(random_case(seed)), seeds)):
                if problem:
                    problems.setdefault(problem, []).append(seed)
        except KeyboardInterrupt:
            pool.shutdown(cancel_futures=True)
            print("Stopped early. These are the problems found so far.")

    # Timeouts aren't failures, because some patterns take exponential time.
    timeouts = problems.pop("timeout", [])
    if timeouts:
        print(f"{len(timeouts)} cases timed out. The first seeds are: {', '.join(map(str, timeouts[:5]))}.")

    for problem, failed in sorted(problems.items()):
        seed = min(failed, key=lambda seed: len(random_case(seed)[1]))
        flags, pattern, text = fuzzer.shrink(random_case(seed), problem)
        command = " ".join(["bp", *map(shell_quote, [pattern, *flags])])
        print(f"\n{problem} ({len(failed)} cases, seed {seed})\n    printf %s {shell_quote(text)} | {command}", flush=True)

    print(f"\nKinds of problems found: {len(problems)}.")
    sys.exit(1 if problems else 0)


if __name__ == "__main__":
    main()
