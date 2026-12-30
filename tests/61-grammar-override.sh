# Later grammar files can redefine names that earlier grammar files use
printf 'word: "first"\nouter: "[" word "]"\n' >first.bp
echo 'word: "second"' >second.bp
echo '[first] [second]' | bp -g ./first.bp -g ./second.bp '{outer}' -r '<@0>'
