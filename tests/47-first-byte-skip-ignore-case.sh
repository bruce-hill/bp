# Case-insensitive searches skip to either case of the first letter
printf 'Hello hELLO World wORLD he llo\n' | bp -i '{"hello"/"World"}' -r '<@0>'
