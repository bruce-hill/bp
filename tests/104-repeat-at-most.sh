# "2-" means "at most 2" and "2+" means "at least 2"
echo 'a ax axx axxx' | bp '{"a" 2- "x"}' -r '<@0>'
echo 'a ax axx axxx' | bp '{"a" 2+ "x"}' -r '<@0>'
# A number after the "-" is an upper limit
echo 'a ax axx axxxx' | bp '{"a" 2 - 3 "x"}' -r '<@0>'
echo '(1,2) (1,2,3)' | bp '{"(" 2- int % "," ")"}' -r '<@0>'
