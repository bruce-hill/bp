# Case-insensitive searches ignore the case of non-ASCII letters
echo 'ÉCOLE École école' | bp -i 'école' -r '<@0>'
echo 'МЯГКИХ мягких' | bp -i 'мягких' -r '<@0>'
# A lowercase final sigma isn't uppercase
echo 'ΛΌΓΟΣ λόγος' | bp -i 'λόγος' -r '<@0>'
# Searches are case-sensitive by default
echo 'ÉCOLE École école' | bp 'école' -r '<@0>'
# The first letter can have cases with different lengths
echo 'ſet Set 5K 5k' | bp -i '{"set" / <"5" "k"}' -r '<@0>'
# The match is after the first window of text that the search checks
printf '%0600dſET\n' 0 | bp -i 'set' -r '<@0>' | tail -c 9
