# If a path is too long to open, bp prints a warning and keeps searching.
mkdir dir
echo foo >dir/f
echo foo >dir/long-filename
prefix=$(printf '%4088s' '' | sed 's|  |./|g')
bp -f bare -l foo "${prefix}dir" 2>&1 | sed 's|\(\./\)\{2,\}|[...]/|'
