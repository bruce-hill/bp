# --explain doesn't split multi-byte characters
echo 'aéb→c' | bp --explain '{"é" "b" "→"}'
