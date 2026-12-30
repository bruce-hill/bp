# Empty matches don't split multi-byte characters
printf 'aé€😀b\n' | bp '{""}' -r '<@0>'
# An empty match can be at the end of the text
printf 'é' | bp '{$$}' -r '<@0>'
echo
# Empty skips don't split multi-byte characters
printf 'é\n' | bp -s '""' '{\xA9}' -r '<@0>' || echo "No match."
