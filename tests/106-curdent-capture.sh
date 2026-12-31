# A capture that contains curdent includes the indentation of the line, so only the indented "END" matches
printf '  <<-END\nEND\n  x\n  END\nafter\n' | bp '{"<<-" @end=(curdent id) ..%\n (^@end$)}' -r '[@0]'
