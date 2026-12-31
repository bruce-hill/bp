# bp raises a low stack limit, so deeply nested text matches
nest() { awk -v n="$1" 'BEGIN { while (i++ < n) printf "("; while (j++ < n) printf ")"; print "" }'; }
nest 5000 >deep.txt
(ulimit -S -s 1024 && bp '{parens}' -r 'matched' deep.txt)
# If the stack overflows anyway, then the file that is being modified is restored
(echo '(a)' && nest 50000) >deeper.txt
cp deeper.txt original.txt
(ulimit -s 8192 && bp -I '{parens}' -r 'X' deeper.txt)
echo "Exit code: $?"
cmp original.txt deeper.txt && echo "The file is unchanged."
