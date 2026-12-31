# The target of ".." is a choice, a group, the start of a longer chain, a reference or a backreference
echo 'a1y a2x' | bp '{"a" .. ("x"/"y") " "}' -r '<@0>'
echo 'a b bc d' | bp '{"a" .. ("b" "c") " d"}' -r '<@0>'
echo 'a b bc d' | bp '{"a" .. "b" "c"}' -r '<@0>'
echo 'k=v; k=w;' | bp '{@k=id "=" .. @end=`; => "@k@end"}' -r '<@0>'
echo 'say (hi (you)) now' | bp '{"say" .. parens}' -r '<@0>'
echo 'q1 2q3' | bp '{.. @c=`0-9 .. "q" @d=`0-9}' -r '<@c,@d>'
printf 'a\nb "c"\n' | bp '{"a" ..%\n `" @s=.. `"}' -r '<@s>'
