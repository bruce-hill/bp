# Searching a directory skips files that have a null byte in the first 4096 bytes.
mkdir dir
printf 'foo\0\n' >dir/binary
{ printf '%4000s\n' ''; printf 'foo\0\n'; } >dir/binary-late-null
printf '\033[31mfoo\033[m\n' >dir/text-color-codes
printf '日本語 🎉 foo\n' >dir/text-utf8
# The 256th and 257th bytes are one character:
printf '%255sé foo\n' '' >dir/text-utf8-long
: >dir/text-empty
bp -l foo dir
