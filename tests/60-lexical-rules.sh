# Definitions in a pattern don't change the meaning of names inside grammar rules
printf 'word: "global"\nouter: "[" word "]"\n' >g.bp
echo '[global] [local]' | bp -g ./g.bp '{word: "local"; outer}' -r '<@0>'
echo '[global] local' | bp -g ./g.bp '{word: "local"; word}' -r '<@0>'
# A nested definition doesn't change the rules outside of it
echo 'g l' | bp '{a: "g"; b: a; (a: "l"; b)}' -r '<@0>'
