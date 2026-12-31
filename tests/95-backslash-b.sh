# "\b" is an error, because it means different things in regex and C
echo 'a b' | bp '{\b "b"}'
echo 'a b' | bp '{\a-b}'
printf 'a\bb\n' | bp '{\a-x08}' -r '-'
