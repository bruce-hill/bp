# Case-insensitive search finds a match at the very end of a file with no trailing newline
printf 'xxHELLO' | bp -i '{"llo"}'
