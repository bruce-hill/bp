# A capture that contains \C includes the indentation of the line, so only the indented "END" matches
printf '  <<-END\nEND\n  x\n  END\nafter\n' | bp '{"<<-" @end=(\C id) ..%\n (^@end$)}' -r '[@0]'
