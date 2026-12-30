# Unknown names are errors, even if the unknown name would never be matched
echo 'a' | bp '{"a" / nonexistent}' -r '<@0>'
# Rules that aren't used can contain unknown names
echo 'unused: nonexistent' >g.bp
echo 'a' | bp -g ./g.bp '{"a"}' -r '<@0>'
# The error shows the line in the grammar file
printf 'ok: "a"\nbad: "b" nonexistent\n' >g.bp
echo 'a' | bp -g ./g.bp '{bad}' -r '<@0>'
