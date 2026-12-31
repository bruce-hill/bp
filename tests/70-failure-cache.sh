# Failures are cached for rules that are defined after other patterns or captures.
# These patterns take exponential time without the cache.
rules='foo: foo2 "x" / foo2 "y" / "a"; foo2: "(" foo ")"; foo'
text="q$(printf '(%.0s' $(seq 40))b"
echo "$text" | bp "q{$rules}" || echo "No match."
echo "$text" | bp "q{@z=\"\" ($rules) @z}" || echo "No match."
# A rule's cached failures for one capture don't affect the next capture
echo 'cbab' | bp '{@x=Abc (same: @x; ..same)}' -r '<@0>'
