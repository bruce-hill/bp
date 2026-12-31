# A repeated rule can be recursive and have its own captures
echo 'aabb!!' | bp '{r: @x=Abc (foo: @x [r] "!"; foo); +r}' -r '<@0>'
# A repeated rule can be left-recursive
echo 'aaa' | bp '{r: [r] "a"; +r}' -r '<@0>'
echo 'xbaa' | bp '{r: r "a" / "b"; ..r}' -r '<@0>'
