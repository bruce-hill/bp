# These captures and backreferences are errors
for pat in '@x:id' '@"a"' '@id' '@=id "=" @id' '@=' '@x=id x' '(@x=id "=") @x' '@:x=id' 'x:: id; x'; do
    echo 'ab=ab' | bp "{$pat}"
done
