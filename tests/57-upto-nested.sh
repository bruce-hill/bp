# Nested ".." patterns take linear time to parse
p='"q"'
for i in $(seq 200); do p="..($p)"; done
echo 'abcq' | bp "{$p}" -r '<@0>'
