# With @-capturing, you can match the text of a previous capture again
# Example: bp '{@first=`a-z .. @first}' matches "aba" and "xyzx", but not "abc"
bp '{@first=+Abc _ +Abc _ @first}'
