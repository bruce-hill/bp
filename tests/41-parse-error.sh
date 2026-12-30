# Parse errors go to stderr and exit with code 1
echo foo | bp '{("foo"}'
