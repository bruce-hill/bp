# Searches find characters at every position when a match can start with 1, 4 or 5 ranges of bytes
for pat in '`0-9' '`0-1,3,5,7' '`0-1,3,5,7,9' '\x37-xFF'; do
    pad=
    while [ ${#pad} -lt 40 ]; do
        [ "$(printf '%s7%s7' "$pad" "$pad" | bp "{$pat}" -r '<@0>')" = "$(printf '%s<7>%s<7>' "$pad" "$pad")" ] ||
            echo "Failed: $pat after ${#pad} bytes"
        pad=$pad.
    done
done
# Repeated characters have a minimum and a maximum
echo '1 12 123 1234 12345' | bp '{2-3 `0-9}' -r '<@0>'
# Explanations don't show each repeated character
echo 'abc12' | bp --explain '{+`a-z 2 `0-9}'
