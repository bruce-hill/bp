# A failed match attempt skips the rest of a run of repeated bytes
echo 'abc_ abc( ab' | bp '{+`a-z "("}' -r '[@0]'
echo '12 123 1234 12345' | bp '{4+`0-9}' -r '[@0]'
echo 'abc_ (' | bp '{*`a-z "("}' -r '[@0]'
echo 'aéb éa' | bp '{+\x80-xff `a}' -r '[@0]'
echo 'foo1_é foo1_é( 12ab(' | bp '{id "("}' -r '[@0]'
echo 'foo 1é(' | bp '{+xid-continue "("}' -r '[@0]'
echo 'ab a( _9é( z09AZ(' | bp '{xid-start +xid-continue "("}' -r '[@0]'
# Every ASCII identifier character, and the characters next to them
printf '/09:@AZ[^_`az{\n' | bp '{+xid-continue}' -r '[@0]'
printf '/09:@AZ[^_`az{\n' | bp '{+xid-start}' -r '[@0]'
# Backreferences depend on where the run starts, so nothing is skipped
echo 'foo=oo;' | bp '{@x=+`a-z "=" @x ";"}' -r '[@0]'
