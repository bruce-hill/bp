# Commas can't separate escape sequences. Use a choice instead.
printf 'a\tb\rc\n' | bp '{\t / \r}' -r ' '
echo ab | bp '{\t,r}'
