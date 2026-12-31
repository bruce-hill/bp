# Unclosed parentheses take linear time. This times out if every level rescans the rest of the text.
awk 'BEGIN { while (i++ < 200) pairs = pairs "()"; while (j++ < 2000) print "(" pairs }' >unclosed.txt
bp '{parens "zzz"}' unclosed.txt
echo "Exit code: $?"
echo '((a) ((b) (c)' | bp '{parens}' -r '[@0]'
