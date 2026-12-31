# Each interpolation is a group, so "bar" follows both choices
printf 'fooxq\nfooxbar\nfooybar\n' | bp 'foo{"x"/"y"}bar' -r '<@0>'
# ".." stops at the whole interpolation that follows it
printf 'a1y\na2x\na3z\n' | bp 'a{..}{"x"/"y"}' -r '<@0>'
# Text after a replacement is part of the pattern
printf 'ab ac\n' | bp '{"a" => "R"}b' -r '<@0>'
printf 'ab ac\n' | bp '{"a" => ""}b'
