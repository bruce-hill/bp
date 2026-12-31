# An open ".." after an operator goes to the end of the line
echo 'ab cd' | bp '{"a" @=(>..) "b"}' -r '<@0>'
echo 'ab cd' | bp '{"b" >..}' -r '<@0>'
echo 'ab cd' | bp '{(.. $) ~ ..}' -r '<@0>'
# With parentheses, the ".." stops at the pattern inside of the lookahead
echo 'ab cd' | bp '{"a" >(.. "d")}' -r '<@0>'
echo 'ab cd' | bp '{"a" >(.. "x")}' -r '<@0>'
