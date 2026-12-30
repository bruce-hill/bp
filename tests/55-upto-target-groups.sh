# A ".." at the end of a group stops at the pattern that follows the group
echo 'xx c d' | bp '{("a" / ..) "c"}' -r '<@0>'
echo 'xx c d' | bp '{[..] "c"}' -r '<@0>'
echo 'xx c d' | bp '{(@s=..) "c"}' -r '<@s>'
# A rule's ".." doesn't depend on where the rule is used, so it stops at the end of the line
echo 'xx c d' | bp '{r: ..; r "c"}' -r '<@0>'
echo 'xx c d' | bp '{r: ..; r $}' -r '<@0>'
