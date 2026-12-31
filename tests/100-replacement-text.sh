# Replacements can use captures: @name, @{name}, @1, @{1} and @0. "\@" is a literal "@".
echo 'ab=cd' | bp '{@k=id "=" @v=id => "@v=@k"}'
echo 'ab=cd' | bp '{@k=id "=" @=id => "@{k}s;@{1}0@{0};"}'
echo 'ab=cd' | bp '{@k=id "="}' -r 'return @k;'
echo 'ab=cd' | bp '{@k=id "="}' -r '\@k a@ @@k "\""\q'
# A capture that isn't part of the match is empty
echo 'a ab' | bp '{"a" [@b="b"] => "<@b>"}'
echo 'ab=cd' | bp '{@=id "=" => "<@1@2>"}'
seq 2 | bp -f plain '{.. [@x="x"] $}' -r '@x#@0'
# A capture's text includes its replacements
echo 'ab' | bp '{@x=("a" => "Z") => "<@x>"}'
# Repetitions and separators can have any number of captures
echo '1,2,3' | bp '{+@=int % ","}' -r '@3@2@1@4'
echo '1,2;3' | bp '{+int % @=`,,;}' -r '@2@1'
# The captures in a rule are private, but the rule's own replacements can use them
echo 'a=b c=d' | bp '{pair: @k=id "=" @v=id => "@v=@k"; pair _ @k=pair}' -r '@k'
echo 'abc' | bp '{r: (r @=("b" / "c") / @="a") => "<@0:@1>"; r}'
