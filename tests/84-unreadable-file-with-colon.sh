# An unreadable file named "file:1" doesn't mean line 1 of "file".
mkdir dir
echo foo >dir/file
echo foo >dir/file:1
chmod 000 dir/file:1
bp -l foo dir
