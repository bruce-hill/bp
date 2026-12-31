# The name after a group isn't the capture inside the group
echo 'xabxcQ' | bp '{id: "Q"; (@id="x" ..) id}' -r '<@0>'
# The capture isn't finished when its ".." looks for a place to stop
echo 'abab' | bp '{@x=(..) @x}' -r '<@0>'
