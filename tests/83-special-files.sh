# Searching a directory skips pipes. This times out if bp tries to read the pipe.
mkdir dir
mkfifo dir/pipe
echo foo >dir/file
bp -f plain foo dir
