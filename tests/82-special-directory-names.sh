# Directory names are literal text, not glob patterns.
mkdir 'a[b]' 'a*' ab
for d in 'a[b]' 'a*' ab; do echo "foo in $d" >"$d/file"; done
bp -f plain foo 'a[b]'
echo ---
bp -f plain foo .
