# The context before a file:line argument's match can include the first line of the file.
printf 'one\nfoo\nthree\n' >small
bp -f plain -C1 foo small:2
# Big files are mapped into memory, so reading before the start of the file crashes:
{ printf 'one\nfoo\n'; yes filler | head -n 50000; } >big
bp -f plain -C1 foo big:2
