//
// utf8.c - UTF8 helper functions
//
#include <ctype.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <unistd.h>

#include "unicode_tables.h"
#include "utf8.h"
#include "utils.h"

static_assert(LARGEST_CASE_GROUP <= MAX_CASES, "Increase MAX_CASES, because the case table has a larger group.");

#define ARRAY_LEN(a) (sizeof(a) / sizeof((a)[0]))
#define likely(x) __builtin_expect((x), 1)
#define unlikely(x) __builtin_expect((x), 0)

//
// Return the location of the next character when the byte at `str` isn't ASCII. `str` must be
// before `end`. Call next_char() instead of calling this function directly.
//
public
const char *next_nonascii_char(const char *str, const char *end) {
    const unsigned char *s = (const unsigned char *)str;
    unsigned char c = s[0];
    ptrdiff_t len = end - str;
    // XORing a continuation byte with 0x80 gives a value below 0x40, so one comparison can check several bytes.
    if (c < 0xE0) {
        if (likely(c >= 0xC2 && len >= 2) && likely((s[1] ^ 0x80) < 0x40)) return str + 2;
    } else if (c < 0xF0) {
        if (likely(len >= 3) && likely(((s[1] ^ 0x80) | (s[2] ^ 0x80)) < 0x40)
            && likely(!(c == 0xE0 && s[1] < 0xA0) && !(c == 0xED && s[1] >= 0xA0))) // Overlong or a surrogate
            return str + 3;
    } else if (c < 0xF5) {
        if (likely(len >= 4) && likely(((s[1] ^ 0x80) | (s[2] ^ 0x80) | (s[3] ^ 0x80)) < 0x40)
            && likely(!(c == 0xF0 && s[1] < 0x90) && !(c == 0xF4 && s[1] >= 0x90))) // Overlong or above U+10FFFF
            return str + 4;
    }
    return str + 1;
}

//
// Return the location of the previous character. This function splits text into the same
// characters as next_char().
//
public
const char *prev_char(const char *start, const char *str) {
    if (unlikely(str <= start)) return start;
    if (likely((str[-1] & 0x80) == 0)) return str - 1;
    for (int len = 2; len <= UTF8_MAXCHARLEN && len <= str - start; ++len) {
        if (next_char(str - len, str) == str) return str - len;
    }
    return str - 1;
}

//
// Return the codepoint of the character from `str` to `next`, or -1 if it's an invalid byte.
// `next` must be the result of next_char(), and it must be after `str`.
//
public
uint32_t get_codepoint(const char *str, const char *next) {
    const unsigned char *s = (const unsigned char *)str;
    switch (next - str) {
    case 2: return (uint32_t)(s[0] & 0x1F) << 6 | (s[1] & 0x3F);
    case 3: return (uint32_t)(s[0] & 0x0F) << 12 | (uint32_t)(s[1] & 0x3F) << 6 | (s[2] & 0x3F);
    case 4:
        return (uint32_t)(s[0] & 0x07) << 18 | (uint32_t)(s[1] & 0x3F) << 12 | (uint32_t)(s[2] & 0x3F) << 6
               | (s[3] & 0x3F);
    default: return s[0] < 0x80 ? s[0] : (uint32_t)-1;
    }
}

//
// Write a codepoint to `buf` as UTF-8 and return its length in bytes. `buf` must have room
// for UTF8_MAXCHARLEN bytes. `codepoint` must be a valid codepoint.
//
public
int encode_char(char *buf, uint32_t codepoint) {
    int len = codepoint_len(codepoint);
    for (int i = len - 1; i > 0; i--) {
        buf[i] = (char)(0x80 | (codepoint & 0x3F));
        codepoint >>= 6;
    }
    // The first byte of a longer character starts with `len` one bits and a zero bit:
    buf[0] = (char)(len == 1 ? codepoint : (0xF00 >> len) | codepoint);
    return len;
}

//
// Return the index of the entry in `case_table` for a codepoint, or -1 if the character
// doesn't have more than one case.
//
static int find_case(uint32_t codepoint) {
    int lo = 0, hi = (int)ARRAY_LEN(case_table) - 1;
    while (lo <= hi) {
        int mid = (lo + hi) / 2;
        if (codepoint < case_table[mid].first) hi = mid - 1;
        else if (codepoint > case_table[mid].last) lo = mid + 1;
        else return mid;
    }
    return -1;
}

//
// Return whether a character is an uppercase letter that also has a lowercase letter.
//
public
bool is_uppercase(uint32_t codepoint) {
    if (codepoint < 0x80) return isupper((int)codepoint);
    int i = find_case(codepoint);
    if (i == -1) return false;
    if (case_table[i].offset == CASE_PAIRS) return (codepoint - case_table[i].first) % 2 == 0;
    return case_table[i].is_upper;
}

//
// Store every case of the character at `str`, starting with the character itself, and return
// the number of them. The result is 0 if `str` is at the end of the text.
//
public
int get_cases(const char *str, const char *end, encoded_char_t cases[MAX_CASES]) {
    if (str >= end) return 0;
    const char *next = next_char(str, end);
    cases[0].len = (uint8_t)(next - str);
    memcpy(cases[0].bytes, str, cases[0].len);

    const uint32_t original = get_codepoint(str, next);
    uint32_t codepoint = original;
    int count;
    for (count = 1; count < MAX_CASES; count++) {
        int i = find_case(codepoint);
        if (i == -1) break; // This is an invalid byte or a character with only one case
        uint32_t first = case_table[i].first;
        if (case_table[i].offset == CASE_PAIRS) codepoint = first + ((codepoint - first) ^ 1);
        else codepoint += (uint32_t)case_table[i].offset;
        if (codepoint == original) break;
        cases[count].len = (uint8_t)encode_char(cases[count].bytes, codepoint);
    }
    return count;
}

//
// Do the same thing as after_text_ignorecase(), but for text that isn't all ASCII. Call
// after_text_ignorecase() instead of calling this function directly.
//
public
const char *after_text_ignorecase_unicode(const char *str, const char *end, const char *text, const char *text_end) {
    for (const char *next; text < text_end; text = next) {
        next = next_char(text, text_end);
        ptrdiff_t len = next - text;
        // Most characters are identical, so check that before looking up the other cases:
        if (len <= end - str && memcmp(str, text, (size_t)len) == 0) {
            str += len;
        } else {
            encoded_char_t cases[MAX_CASES];
            int num_cases = get_cases(text, text_end, cases);
            str = after_any_case(str, end, cases, num_cases);
            if (!str) return NULL;
        }
    }
    return str;
}

//
// Return the shortest and longest lengths that after_text_ignorecase() can match for `text`. If the
// longest length might not fit in a len_bounds_t, then `max` is -1.
//
public
len_bounds_t get_ignorecase_len_bounds(const char *text, const char *end) {
    len_bounds_t bounds = {0, 0};
    for (; text < end; text = next_char(text, end)) {
        if (bounds.max > INT32_MAX - UTF8_MAXCHARLEN) return (len_bounds_t){bounds.min, -1};
        encoded_char_t cases[MAX_CASES];
        int num_cases = get_cases(text, end, cases);
        uint8_t shortest = cases[0].len, longest = cases[0].len;
        for (int i = 1; i < num_cases; i++) {
            if (cases[i].len < shortest) shortest = cases[i].len;
            if (cases[i].len > longest) longest = cases[i].len;
        }
        bounds.min += shortest;
        bounds.max += longest;
    }
    return bounds;
}

static bool find_in_ranges(uint32_t codepoint, const uint32_t ranges[][2], size_t nranges) {
    // Binary search:
    int lo = 0, hi = nranges - 1;
    while (lo <= hi) {
        int mid = (lo + hi) / 2;
        if (ranges[mid][0] <= codepoint && codepoint <= ranges[mid][1]) return true;
        else if (codepoint > ranges[mid][1]) lo = mid + 1;
        else if (codepoint < ranges[mid][0]) hi = mid - 1;
    }
    return false;
}

//
// Return the first location after the character at `str` if the character can start an
// identifier. Otherwise, return NULL.
//
public
const char *after_id_start(const char *str, const char *end) {
    if (unlikely(str >= end)) return NULL;
    if (isalpha((unsigned char)*str) || *str == '_') return str + 1;
    if (likely((*str & 0x80) == 0)) return NULL;
    const char *next = next_char(str, end);
    uint32_t codepoint = get_codepoint(str, next);
    return find_in_ranges(codepoint, XID_Start, ARRAY_LEN(XID_Start)) ? next : NULL;
}

//
// Return the first location after the character at `str` if the character can be in an
// identifier. Otherwise, return NULL.
//
public
const char *after_id_continue(const char *str, const char *end) {
    if (unlikely(str >= end)) return NULL;
    if (isalnum((unsigned char)*str) || *str == '_') return str + 1;
    if (likely((*str & 0x80) == 0)) return NULL;
    const char *next = next_char(str, end);
    uint32_t codepoint = get_codepoint(str, next);
    return find_in_ranges(codepoint, XID_Continue, ARRAY_LEN(XID_Continue)) ? next : NULL;
}

// vim: ts=4 sw=0 et cino=L2,l1,(0,W4,m1,\:0
