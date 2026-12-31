# Large searches are split between worker processes, but the output is in order.
mkdir dir
i=100
while [ $i -lt 300 ]; do
    echo "foo $i" >dir/$i
    i=$((i + 1))
done
# This output is bigger than a pipe's buffer.
yes foo | head -n 100000 >dir/150
bp -j 4 -f plain foo dir >out
grep -c '^dir/' out
grep -c '^$' out
grep '^dir/' out | sort -c && echo sorted
grep -c '|foo$' out
head -n 5 out
tail -n 2 out
echo ---
bp -j 4 -l 'foo 2{2 digit}' dir | wc -l
bp -j 4 -l nothing dir || echo "no matches"
