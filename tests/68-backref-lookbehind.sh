# Lookbehinds work with backreferences, including multi-line ones
printf 'aba abc\n' | bp '{@x=Abc . . <@x}' -r '<@0>'
printf 'a\nb-a\nb\n' | bp '{@x=(Abc \n Abc) "-" Abc \n Abc <@x}' -r '<@0>'
