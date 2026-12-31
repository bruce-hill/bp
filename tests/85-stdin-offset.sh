# If another program reads part of stdin first, bp searches the rest of it.
printf 'foo 1\nfoo 2\n' >small
{ read -r line; bp -f plain foo; } <small
{ printf 'foo 1\nfoo 2\n'; yes filler | head -n 50000; } >big
{ read -r line; bp -f plain foo; } <big
