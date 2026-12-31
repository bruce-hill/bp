# "@name=" and "@=" capture text, and "@name" matches a capture's text again
echo 'ab=ab cd=ce' | bp '{@x=id "=" @x}' -r '<@x>'
# Rules and captures have separate names
echo 'ab,cd,ab ab,ab,cd' | bp '{@id=id "," id "," @id}' -r '<@id>'
echo 'ab=cd' | bp '{@k=id "=" @=id}' -r '@1=@k'
# "=>" is always a replacement
echo 'ab-ab' | bp '{@x=id "-" (@x=>"<@0>")}'
# A backreference matches the original text of a capture that has replacements
echo 'aa ba' | bp '{@x=("a" => "Z") @x}'
