//
// utf8.h - UTF8 helper functions
//
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#define UTF8_MAXCHARLEN 4

// No letter has more cases than this (e.g. U+0345, U+0399, U+03B9 and U+1FBE are all cases of iota).
#define MAX_CASES 4

// The UTF-8 encoding of a character, or a single invalid byte
typedef struct {
    char bytes[UTF8_MAXCHARLEN];
    uint8_t len;
} encoded_char_t;

// A set of byte values. Byte `c` is a member if bit `c % 8` of `bitmap[c / 8]` is set.
typedef struct {
    uint8_t bitmap[32];
} byteset_t;

static inline bool byteset_has(const byteset_t *set, uint8_t c) { return (set->bitmap[c / 8] >> (c % 8)) & 1; }

// A set of characters. unicode_tables.h defines every set.
typedef struct {
    const char *name;
    byteset_t first_bytes; // Every byte that a character in the set can start with
    const uint32_t (*ranges)[2]; // The first and last codepoint of each non-ASCII range, in order
    size_t num_ranges;
} char_set_t;

extern const char_set_t xid_continue_chars;

// The bounds of a match's length in bytes. A `max` of -1 means that the length is unbounded.
typedef struct {
    uint32_t min;
    int32_t max;
} len_bounds_t;

__attribute__((nonnull, pure)) const char *next_nonascii_char(const char *str, const char *end);
__attribute__((nonnull, pure)) const char *prev_char(const char *start, const char *str);
__attribute__((nonnull, pure)) uint32_t get_codepoint(const char *str, const char *next);
__attribute__((nonnull)) int encode_char(char *buf, uint32_t codepoint);
__attribute__((nonnull)) int get_cases(const char *str, const char *end, encoded_char_t cases[MAX_CASES]);
__attribute__((const)) bool is_uppercase(uint32_t codepoint);
__attribute__((nonnull, pure)) const char *after_text_ignorecase_unicode(const char *str, const char *end,
                                                                         const char *text, const char *text_end);
__attribute__((nonnull)) len_bounds_t get_ignorecase_len_bounds(const char *text, const char *end);
__attribute__((nonnull, pure)) const char_set_t *find_char_set(const char *name, size_t namelen);
__attribute__((nonnull, pure)) const char *after_nonascii_in_set(const char *str, const char *end,
                                                                 const char_set_t *set);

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

//
// If `str` starts with one of the characters in `cases`, then return the location after it.
// Otherwise, return NULL.
//
__attribute__((nonnull, pure)) static inline const char *after_any_case(const char *str, const char *end,
                                                                        const encoded_char_t *cases, int num_cases) {
    for (int i = 0; i < num_cases; i++) {
        uint8_t len = cases[i].len;
        if (len <= end - str && *str == cases[i].bytes[0] && memcmp(str, cases[i].bytes, len) == 0) return str + len;
    }
    return NULL;
}

//
// If `str` starts with `text` when the case of letters is ignored, then return the location
// after it. Otherwise, return NULL. The two can have different lengths, because some letters
// have cases with different lengths. An invalid byte in `text` matches the same byte. The
// ASCII case is inline because searches call this function for every possible match.
//
__attribute__((nonnull, pure)) static inline const char *after_text_ignorecase(const char *str, const char *end,
                                                                               const char *text, const char *text_end) {
    for (; text < text_end; ++str, ++text) {
        if (str >= end) return NULL;
        if ((*str | *text) & 0x80) return after_text_ignorecase_unicode(str, end, text, text_end);
        // The two cases of an ASCII letter only differ in one bit:
        if (*str != *text && ((*str ^ *text) != 0x20 || (unsigned)((*str | 0x20) - 'a') >= 26)) return NULL;
    }
    return str;
}

//
// Return the location after the character at `str` if the character is in the set. Otherwise,
// return NULL.
//
__attribute__((nonnull, pure)) static inline const char *after_char_in_set(const char *str, const char *end,
                                                                           const char_set_t *set) {
    if (str >= end || !byteset_has(&set->first_bytes, (uint8_t)*str)) return NULL;
    // An ASCII character's first byte is the whole character:
    return (*str & 0x80) ? after_nonascii_in_set(str, end, set) : str + 1;
}

// vim: ts=4 sw=0 et cino=L2,l1,(0,W4,m1,\:0
