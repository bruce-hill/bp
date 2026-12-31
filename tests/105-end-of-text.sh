# A search tries the end of the text, even if the text doesn't end with a newline
printf 'ab' | bp '{$}' -r '!'
echo
printf 'ab' | bp '{"z" / $$}' -r '!'
echo
# The end isn't an empty line if the text ends with a newline
echo 'ab' | bp '{^ $}' -r '!' || echo "No match."
