# Replacements can't use captures that the pattern doesn't have
for text in '@nope' '@x-y' '@1' '@{x' '@{1}' 'bob@example.com' '@inner'; do
    echo 'ab=cd' | bp '{@x=(@inner=id "=") id}' -r "$text"
done
echo 'ab' | bp '{r: id => "@y"; r}'
echo 'ab' | bp '{r: @x=id; r}' -r '@x'
echo 'ab' | bp '{r: @=id; r => "@1"}'
echo 'ab' | bp '{"a" =>}'
