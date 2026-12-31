# A replacement needs a pattern. An empty string matches without consuming any text.
echo ab | bp '{"a" @x=("" => "-") "b" => "@x"}' -r '<@0>'
echo ab | bp '{=> "x"}'
echo ab | bp '{"z" / => "x"}'
