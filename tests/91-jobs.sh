# The number of jobs doesn't change the output, even if there are more jobs than files.
mkdir dir
for i in 1 2 3 4 5; do echo "foo $i" >dir/$i; done
bp -f plain -j 1 foo dir >serial
cat serial
for flag in -j2 '-j 4' --jobs=100 -lj3; do
    echo "--- $flag"
    bp -f plain $flag foo dir | cmp - serial >/dev/null && echo same
done
bp -lj3 foo dir
for n in 0 -1 257 4x ''; do bp -j "$n" foo dir 2>&1; done
