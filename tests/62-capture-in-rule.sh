# A rule can use a capture if the rule is defined after the capture in the same chain
echo 'aa ab bb' | bp '{@x=Abc (same: @x; same)}' -r '<@0>'
# A rule can't use a capture from the pattern that invokes the rule
echo 'aa ab bb' | bp '{same: @x; @x=Abc same}' -r '<@0>'
