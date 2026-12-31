# A ".." that fails at many places in a long line only searches the line once
awk 'BEGIN { while (i++ < 200000) printf "ab"; print ""; print "ab;" }' | bp '{`a .. ";"}' -r '<@0>' | tail -n 1
# The target can match inside a multi-byte character, even if an earlier search passed the character
printf 'a\303\251\n' | bp '{("a" / \xC3) .. \xA9}' -r 'X' | od -An -tx1
