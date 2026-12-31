//
// utf8.h - UTF8 helper functions
//
#pragma once

#define UTF8_MAXCHARLEN 4

__attribute__((nonnull, pure)) const char *next_nonascii_char(const char *str, const char *end);
__attribute__((nonnull, pure)) const char *prev_char(const char *start, const char *str);
__attribute__((nonnull, pure)) const char *after_id_start(const char *str, const char *end);
__attribute__((nonnull, pure)) const char *after_id_continue(const char *str, const char *end);

//
// Return the location of the next character. A byte that isn't part of a valid UTF-8
// character counts as one character. The ASCII case is inline because searches call
// this function for nearly every character.
//
__attribute__((nonnull, pure)) static inline const char *next_char(const char *str, const char *end) {
    if (__builtin_expect(str >= end, 0)) return end;
    if (__builtin_expect((*str & 0x80) == 0, 1)) return str + 1;
    return next_nonascii_char(str, end);
}

// vim: ts=4 sw=0 et cino=L2,l1,(0,W4,m1,\:0
