# --explain makes room for text matched by lookbehinds and lookaheads
echo 'one two' | bp --explain '{<"one" " two"}'
echo 'one two' | bp --explain '{"one" >" two"}'
echo 'one two three' | bp --explain '{<("one" " ") "two" >(" " "three")}'
# Overlapping matches don't erase each other
echo 'one two' | bp --explain '{"two" <("one two")}'
echo 'one two' | bp --explain '{>("one" " two") "one"}'
