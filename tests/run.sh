#!/usr/bin/env bash
#
# Test runner. Usage: run.sh check|update [name...]
#
# Each test NAME has these files in tests/:
#   NAME.sh   The test script. It runs with `sh` in an empty temporary directory.
#   NAME.in   Optional. It is the script's stdin.
#   NAME.out  The expected stdout.
#   NAME.rc   Optional. It holds the expected exit code of the script.
#   NAME.err  Optional. It holds the expected stderr.
#   NAME.d/   Optional. Its contents are copied into the temporary directory.
#
# Environment:
#   BP            The bp binary to test (default: ./bp).
#   WRAP          A command that runs bp, like "valgrind -q --error-exitcode=99".
#   TEST_TIMEOUT  Seconds before a test is killed (default: 10).
#
# Scripts can use $BP_ROOT, the repository directory. Tests use the grammar files in
# $BP_ROOT/grammars instead of the installed ones.

mode=${1:-check}
[ $# -gt 0 ] && shift
case "$mode" in check | update) ;; *)
    echo "Usage: $0 check|update [name...]" >&2
    exit 2
    ;;
esac

root=$(cd "$(dirname "$0")/.." && pwd)
bp=${BP:-$root/bp}
case "$bp" in /*) ;; *) bp=$PWD/$bp ;; esac
[ -x "$bp" ] || {
    echo "Can't find the bp binary: $bp" >&2
    exit 2
}
limit=${TEST_TIMEOUT:-10}

work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
mkdir "$work/bin" "$work/out" "$work/run"
if [ -n "$WRAP" ]; then
    printf '#!/bin/sh\nexec %s "%s" "$@"\n' "$WRAP" "$bp" >"$work/bin/bp"
    chmod +x "$work/bin/bp"
else
    ln -s "$bp" "$work/bin/bp"
fi

# Sanitizers must not use bp's own exit codes (0 and 1):
export ASAN_OPTIONS=${ASAN_OPTIONS:-exitcode=99:detect_leaks=1}
export UBSAN_OPTIONS=${UBSAN_OPTIONS:-halt_on_error=1:exitcode=99:print_stacktrace=1}
export BP_ROOT=$root
export BP_GRAMMARS=$root/grammars
export NO_COLOR=1

if [ -t 1 ]; then red=$'\033[31m' green=$'\033[32m' off=$'\033[m'; else red= green= off=; fi

tests=()
for t in "$root"/tests/*.sh; do
    [ "$t" = "$root/tests/run.sh" ] && continue
    if [ $# -eq 0 ]; then
        tests+=("$t")
        continue
    fi
    for pattern in "$@"; do
        case "$t" in *"$pattern"*)
            tests+=("$t")
            break
            ;;
        esac
    done
done
[ ${#tests[@]} -gt 0 ] || {
    echo "No tests matched." >&2
    exit 2
}

passed=0
failed=0
changed=0
failures=()

# Print a unified diff of expected vs. actual, or report a missing expectation.
compare() { # <label> <expected-file> <actual-file>
    if [ ! -f "$2" ]; then
        echo "  missing expected file: ${2#"$root"/} (run 'make test-update')"
        return 1
    fi
    cmp -s "$2" "$3" && return 0
    echo "  $1 differs:"
    diff -u --label expected --label actual "$2" "$3" | tail -n +3 | head -n 30 | sed 's/^/    /'
    return 1
}

for t in "${tests[@]}"; do
    base=$(basename "$t" .sh)
    stem=${t%.sh}
    dir=$work/run/$base
    mkdir "$dir"
    [ -d "$stem.d" ] && cp -r "$stem.d/." "$dir/"
    input=/dev/null
    [ -f "$stem.in" ] && input=$stem.in
    (cd "$dir" && PATH="$work/bin:$PATH" timeout "$limit" sh "$t" <"$input" >"$work/out/$base.out" 2>"$work/out/$base.err")
    rc=$?
    echo "$rc" >"$work/out/$base.rc"

    problems=$(
        ok=0
        if [ $rc -eq 124 ]; then
            echo "  timed out after ${limit}s"
            ok=1
        fi
        if [ $rc -eq 99 ] || grep -qE 'AddressSanitizer|LeakSanitizer|runtime error:|Invalid (read|write)|definitely lost' "$work/out/$base.err"; then
            echo "  sanitizer or memory error:"
            head -n 15 "$work/out/$base.err" | sed 's/^/    /'
            ok=1
        fi
        if [ "$mode" = check ]; then
            compare stdout "$stem.out" "$work/out/$base.out" || ok=1
            [ -f "$stem.rc" ] && { compare "exit code" "$stem.rc" "$work/out/$base.rc" || ok=1; }
            [ -f "$stem.err" ] && { compare stderr "$stem.err" "$work/out/$base.err" || ok=1; }
        fi
        exit $ok
    )
    bad=$?

    if [ $bad -ne 0 ]; then
        failed=$((failed + 1))
        failures+=("$base")
        echo "${red}FAIL${off} $base"
        echo "$problems"
    elif [ "$mode" = update ]; then
        for kind in out rc err; do
            # .out is always written. .rc and .err are only kept up to date if they exist.
            if [ "$kind" = out ] || [ -f "$stem.$kind" ]; then
                cmp -s "$work/out/$base.$kind" "$stem.$kind" 2>/dev/null || {
                    cp "$work/out/$base.$kind" "$stem.$kind"
                    changed=$((changed + 1))
                }
            fi
        done
        passed=$((passed + 1))
    else
        passed=$((passed + 1))
    fi
done

if [ "$mode" = update ]; then
    echo "Updated $changed expectation file(s). Review them before committing:"
    git -C "$root" status --short -- tests 2>/dev/null
    git -C "$root" --no-pager diff --color=auto -- tests 2>/dev/null
    [ $failed -eq 0 ] || echo "${red}$failed test(s) were not updated because they crashed or timed out.${off}"
else
    echo "$passed passed, $failed failed"
    [ $failed -eq 0 ] || echo "Failed: ${failures[*]}"
fi
[ $failed -eq 0 ]
