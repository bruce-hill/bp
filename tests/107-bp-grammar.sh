# grammars/bp.bp describes the same syntax that bp accepts
while IFS= read -r pat; do
    echo | bp "{$pat}" 2>&1 | grep -q '{.*}' && actual=error || actual=ok
    printf '%s' "$pat" | bp -c -g bp '{^^ __ line-pat __ $$}' -r '@0' >out && ! grep -qE 'Expected|Invalid' out &&
        grammar=ok || grammar=error
    printf '%s\n' "$actual $grammar: $pat"
done <<'END'
"a" => "x" / "b"
"a" => "x" => "<@0>"
"a" => "\"q\""
("a" => "x") "b"
"a" => "x" "b"
"a" => "@{x"
(q: "a"; q "b")
q: "a" / "b"; q
"it's"
"a" ..%`x "b" ~ "c"
2- "a" % ","
`a-z,0,-
`a-é
\u{E9}
\u{3B1}-u{3C9}
\u{3B1}-\u{3C9}
\x20-\
\u00E9
"a" => "\u{E9}"
"a" => "\u00E9"
\q
\i
\N
nodent curdent
\7
\xZZ
"a" .. => "x"
"a" /
["a"
END
