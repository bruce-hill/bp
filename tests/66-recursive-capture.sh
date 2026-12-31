# Each recursive use of a rule has its own captures
echo '<a>x<b>y</b><a>q</a></a> <c></d>' |
    bp '{tag: "<" @t=+Abc ">" *(tag / !"</" .) "</" @t ">"; tag}' -r '{@0}'
