# Modifying a file in-place doesn't work with file:line arguments. bp must not create "file:2".
printf 'foo 1\nfoo 2\n' >file
bp -I foo -r bar file:2 2>&1
echo "Exit code: $?"
# A colon in the file's real name is fine:
echo foo >other:2
bp -I foo -r bar other:2
tail -n +1 *
