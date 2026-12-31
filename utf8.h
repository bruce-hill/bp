//
// utf8.h - UTF8 helper functions
//
#pragma once

#include <stdint.h>

#define UTF8_MAXCHARLEN 4

__attribute__((nonnull, pure)) const char *next_nonascii_char(const char *str, const char *end);
__attribute__((nonnull, pure)) const char *prev_char(const char *start, const char *str);
__attribute__((nonnull, pure)) uint32_t get_codepoint(const char *str, const char *next);
__attribute__((nonnull)) int encode_char(char *buf, uint32_t codepoint);
__attribute__((nonnull, pure)) const char *after_id_start(const char *str, const char *end);
__attribute__((nonnull, pure)) const char *after_id_continue(const char *str, const char *end);

//
// Return the length of a codepoint's UTF-8 encoding in bytes.
//
static inline int codepoint_len(uint32_t codepoint) {
    return codepoint < 0x80 ? 1 : codepoint < 0x800 ? 2 : codepoint < 0x10000 ? 3 : 4;
}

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
