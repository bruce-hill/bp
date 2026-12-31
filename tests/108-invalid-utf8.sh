# Each byte that isn't part of a valid UTF-8 character counts as one character
show() { od -An -c | tr -s ' '; }
# Latin-1 text
printf '\351abc\n' | bp '{^ .}' -r '<@0>' | show
# A dot doesn't match a newline that follows an invalid byte
printf 'a\351\nbc\n' | bp '{"a" @=.}' -r '<@1>' | show
# Truncated character
printf '\342\202\n' | bp '{.}' -r '<@0>' | show
# Overlong encoding of "/"
printf '\300\257\n' | bp '{.}' -r '<@0>' | show
# Surrogate
printf '\355\240\200\n' | bp '{.}' -r '<@0>' | show
# Codepoint above U+10FFFF
printf '\364\220\200\200\n' | bp '{.}' -r '<@0>' | show
# The largest codepoint is valid
printf '\364\217\277\277\n' | bp '{.}' -r '<@0>' | show
# Lookbehinds step backwards over the same characters
printf '\351ab\n' | bp '{<(^ @=. "a") "b"}' -r '<@1>' | show
# An invalid byte in a string doesn't hide the closing quote
printf 'x\351y\n' | bp "$(printf '{"\351" "y"}')" -r '<@0>' | show
# Character ranges treat bytes as unsigned
printf 'b\350\n' | bp "$(printf '{`a-\351}')" -r '<@0>' | show
