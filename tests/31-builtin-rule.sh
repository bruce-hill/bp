# Use a rule from a grammar file
echo 'x (a (b) c) y' | bp -g "$BP_ROOT/grammars/builtins.bp" '{parens}'
