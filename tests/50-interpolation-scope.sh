# Backreferences and definitions are visible in later interpolations
printf 'a-b=a-b\na-b=a-c\n' | bp '{@x=Abc "-" @y=Abc}={@x}-{@y}' -r '<@0>'
printf 'xx=yx\n' | bp '{let: `x,y; let}={let}' -r '<@0>'
