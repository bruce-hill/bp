# Searches skip to bytes that can start a match. The replacements show where each match starts.
printf 'EPER EINVAL\nnothing\nxx ENOENT EPERM\n' | bp '{"EINVAL"/"ENOENT"/"EPERM"}' -r '<@0>'
printf 'abc12 x9876 7\n' | bp '{4+`0-9}' -r '<@0>'
printf '1 foo_bar(1) baz\n' | bp '{+`a-z,_}(' -r '<@0>'
# A failed attempt at the first "static" must not hide the second one:
printf 'static int\nxstatic inline\n' | bp 'static{..}inline' -r '<@0>'
# The first element is optional, so a match can start with either byte:
printf 'foo xfoo\n' | bp '{["x"] "foo"}' -r '<@0>'
