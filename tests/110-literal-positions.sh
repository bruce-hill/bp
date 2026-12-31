# Literal searches find text at every position, including the end of the input
for text in ab abc abcdefghijklmnopqrst; do
    pad=
    while [ ${#pad} -lt 40 ]; do
        [ "$(printf '%sa%s\n%s%s' "$pad" "${text#?}x" "$pad" "$text" | bp "$text" -r '<@0>')" = \
            "$(printf '%s<%s>x\n%s<%s>' "$pad" "$text" "$pad" "$text")" ] || echo "Failed: $text after ${#pad} bytes"
        pad=$pad.
    done
done
# The first and last letters match, but the middle doesn't
echo 'aXcdefghijklmnopqrst abc aXc aXcabc abab' | bp 'abc' -r '<@0>'
echo 'aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaab' | bp 'aab' -r '<@0>'
