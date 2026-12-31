# Lookbehinds don't start inside multi-byte characters
echo 'éb' | bp '{<(@=.) "b"}' -r '[@1]'
echo 'éb' | bp '{<(!"é" .) "b"}' -r '[@0]' || echo "No match."
echo 'x世b' | bp '{<(@=(. .)) "b"}' -r '[@1]'
echo '👍b' | bp '{<(@=.) "b"}' -r '[@1]'
echo 'éb' | bp '{<\xA9 "b"}' -r '[@0]' || echo "No match."
# Stray bytes can still be matched
printf 'x\xA9b\n' | bp '{<\xA9 "b"}' -r '[@0]' | od -An -c
