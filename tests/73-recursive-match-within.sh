# When `~` searches inside a match, recursive rules can't match text outside of it
echo 'b a' | bp '{p: . (Abc / _ ~ p); p}' -r '<@0>'
echo 'abc' | bp '{p: (. ~ p) "bc" / "ab"; p}' -r '<@0>'
