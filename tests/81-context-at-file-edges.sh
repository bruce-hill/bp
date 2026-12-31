# The context around a match can include the first and last lines of the file
printf 'one\nfoo\nthree\n' >small
bp -f plain -C1 foo small
bp -f plain -C5 foo small
# Big files are mapped into memory, so reading before the start of the file crashes:
{ printf 'one\nfoo\n'; yes filler | head -n 50000; } >big
bp -f plain -C1 foo big
