# If worker processes die, their files are still searched. Each worker waits for a pipe,
# so the workers can't finish before they're killed.
mkfifo pipe1 pipe2
bp -j 2 -f plain foo pipe1 pipe2 2>err &
until pkill -KILL -P $!; do sleep 0.01; done
echo foo 1 >pipe1
echo foo 2 >pipe2
wait $!
echo "exit code: $?"
cat err
