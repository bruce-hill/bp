# Rules that invoke themselves in a lookbehind don't recurse forever
echo ') ' | bp '{p: . <p; p}' -r '<@0>' || echo "No match."
echo ')aabaab(b)' | bp '{p: .. <p; p}' -r '<@0>' || echo "No match."
echo 'aaaa' | bp '{p: . p / <p "a" / "a"; p}' -r '<@0>'
# A lookbehind can use the rule that contains it
echo 'abb b' | bp '{r: "a" / <r "b"; +r}' -r '<@0>'
