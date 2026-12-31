# A name can be captured in every branch of a choice
echo 'aa bb ab' | bp '{(@x="a" / @x="b") @x}' -r '<@0>'
# A name can't be used if only some branches capture it
echo 'aa bb ab' | bp '{(@x="a" / "b") @x}' -r '<@0>'
