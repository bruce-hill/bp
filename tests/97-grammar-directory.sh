# BP_GRAMMARS replaces the default grammar directories
mkdir dir
echo 'word: "builtin"' >dir/builtins.bp
echo 'other: "<" word ">"' >dir/custom.bp
export BP_GRAMMARS=dir
echo 'foo builtin' | bp '{word}' -r '[@0]'
echo '<foo> <builtin>' | bp -g custom '{other}' -r '[@0]'
echo 'foo' | bp -g lua '{word}'
echo 'foo' | BP_GRAMMARS=missing bp foo
