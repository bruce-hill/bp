# When a search is split between worker processes, errors are printed once and in order.
mkdir dir
i=100
while [ $i -lt 300 ]; do
    echo "foo" >dir/$i
    i=$((i + 1))
done
bp -j 4 -l foo dir/1* missing dir/2* 2>&1 | sed -n '100,103p'
echo ---
bp -j 4 '{@x=(..) @x}' dir 2>&1
