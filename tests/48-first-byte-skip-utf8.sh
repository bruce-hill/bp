# Skipping moves by whole characters
printf 'caf\303\251 \303\251cole na\303\257ve\n' | bp '{"é"/"ï"}' -r '<@0>'
# The byte 0xC3 starts a two-byte character, so "foo" isn't at a character boundary here:
printf '\303foo|bar\n' | bp '{"foo"/"bar"}' -r '<@0>'
