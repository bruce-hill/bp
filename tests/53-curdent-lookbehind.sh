# curdent matches the empty string, so it doesn't add to a lookbehind's length
echo ab | bp '{<(curdent "a") "b"}' -r '<@0>'
