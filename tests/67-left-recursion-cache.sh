# A failure that depends on unfinished left recursion doesn't affect later matches
echo '1y' | bp '{a: c "x" / "1"; c: d; d: a "y"; (a "!" / c)}' -r '<@0>'
