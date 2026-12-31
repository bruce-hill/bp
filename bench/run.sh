#!/bin/bash
# Compare bp, grep and ripgrep on common searches.
#
# Usage: bash bench/run.sh [corpus-dir]
#
# The corpus directory defaults to /usr/include. The script builds one
# concatenated file from the corpus's .h files in a temporary directory.
# Environment: BP (path to bp), RUNS (runs per command, default 5), BP_GRAMMARS
# (the grammar directory, default: this repository's grammars).
# Each cell shows the best wall time in ms and the number of output lines.
# The bp patterns are hand translations, so the comparison is approximate.

BP=${BP:-./bp}
RUNS=${RUNS:-5}
export BP_GRAMMARS=${BP_GRAMMARS:-$(cd "$(dirname "$0")/.." && pwd)/grammars}
DIR=${1:-/usr/include}
export LC_ALL=${LC_ALL:-en_US.UTF-8}
B="$BP -f plain"

WORK=$(mktemp -d)
trap 'rm -rf "$WORK"' EXIT
BIG=$WORK/big.txt
OUT=$WORK/out

have_rg=1
command -v rg >/dev/null || { have_rg=0; echo "rg not found; skipping its column." >&2; }

find "$DIR" -type f -name '*.h' -print0 | sort -z | xargs -0 cat > "$BIG" 2>/dev/null
echo "Corpus file: $(du -h "$BIG" | cut -f1), $(wc -l < "$BIG") lines. Tree: $DIR."

best_ms() {
    local best=999999999 s e ms
    for _ in $(seq "$RUNS"); do
        s=$(date +%s%N); eval "$1" >"$OUT" 2>&1; e=$(date +%s%N)
        ms=$(( (e-s)/1000000 ))
        (( ms < best )) && best=$ms
    done
    echo "$best"
}

# bench <label> <grep cmd> <rg cmd> <bp cmd>
bench() {
    printf "%-24s" "$1"
    local c
    for c in "$2" "$3" "$4"; do
        if [ -z "$c" ] || { [ "$have_rg" = 0 ] && [[ $c == rg\ * ]]; }; then
            printf " %-18s" "-"
        else
            local ms lines
            ms=$(best_ms "$c"); lines=$(wc -l < "$OUT")
            printf " %-18s" "${ms}ms/${lines}"
        fi
    done
    echo
}

header() { echo; echo "$1"; printf "%-24s %-18s %-18s %-18s\n" case grep rg bp; }

header "Single file"
f=$BIG
bench "literal, rare"       "grep -n pthread_mutexattr_destroy $f" "rg -n pthread_mutexattr_destroy $f" "$B pthread_mutexattr_destroy $f"
bench "literal, common"     "grep -n struct $f"                    "rg -n struct $f"                    "$B struct $f"
bench "literal, no match"   "grep -n ZZQXNOPE $f"                  "rg -n ZZQXNOPE $f"                  "$B ZZQXNOPE $f"
bench "case-insensitive"    "grep -ni errno $f"                    "rg -ni errno $f"                    "$B -i errno $f"
bench "line start"          "grep -n '^#include' $f"               "rg -n '^#include' $f"               "$B '{^}#include' $f"
bench "line end"            "grep -n ';\$' $f"                     "rg -n ';\$' $f"                     "$B ';{\$}' $f"
bench "whole word"          "grep -nw int $f"                      "rg -nw int $f"                      "$B -w int $f"
bench "a then b"            "grep -n 'static.*inline' $f"          "rg -n 'static.*inline' $f"          "$B 'static{..}inline' $f"
bench "alternation of 3"    "grep -nE 'EINVAL|ENOENT|EPERM' $f"   "rg -n 'EINVAL|ENOENT|EPERM' $f"    "$B '{\"EINVAL\"/\"ENOENT\"/\"EPERM\"}' $f"
bench "4+ digits"           "grep -nE '[0-9]{4,}' $f"              "rg -n '[0-9]{4,}' $f"               "$B '{4+\`0-9}' $f"
bench "identifier then ("   "grep -nE '[a-z_]+\\(' $f"             "rg -n '[a-z_]+\\(' $f"              "$B '{+\`a-z,_}(' $f"

header "Directory tree"
d=$DIR
bench "literal, rare"       "grep -rn pthread_mutexattr_destroy $d" "rg -n pthread_mutexattr_destroy $d" "$B pthread_mutexattr_destroy $d"
bench "literal, common"     "grep -rn 'struct stat' $d"             "rg -n 'struct stat' $d"             "$B 'struct stat' $d"
bench "list files"          "grep -rl EINVAL $d"                    "rg -l EINVAL $d"                    "$B -l EINVAL $d"
