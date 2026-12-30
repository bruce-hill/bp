# --explain labels only include braces when they're balanced
echo 'ab' | bp --explain '{"a" "b"}'
echo 'ab' | bp --explain '{ ("a" "b") }'
echo 'ab' | bp --explain '{"a"}b'
echo 'ab' | bp --explain 'a{"b"}'
echo 'ab' | bp --explain '{"a"}{"b"}'
echo 'ab' | bp --explain '{}'
echo 'ab' | bp --explain '{x: "a"; x}b'
echo 'ab' | bp --explain 'ab{}'
# Errors only highlight the undefined name
bp '{}{a}' </dev/null 2>&1
