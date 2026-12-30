echo 'see http://bob@example.com/x now' | bp -g "$BP_ROOT/grammars/web.bp" '{url}' -r '<@0>'
