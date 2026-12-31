# Parse error if a closing quote is missing
echo foo | bp '{"foo}'
echo foo | bp "{'foo}"
echo foo | bp '{"}'
