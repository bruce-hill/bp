//
// pattern.h - Header file for BP pattern compilation.
//
#pragma once

#include <err.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <sys/types.h>

#include "utf8.h"

// BP virtual machine pattern types
enum bp_pattype_e {
    BP_ERROR,
    BP_ANYCHAR,
    BP_ID_START,
    BP_ID_CONTINUE,
    BP_STRING,
    BP_RANGE,
    BP_CODEPOINT_RANGE,
    BP_NOT,
    BP_UPTO,
    BP_REPEAT,
    BP_BEFORE,
    BP_AFTER,
    BP_CAPTURE,
    BP_OTHERWISE,
    BP_CHAIN,
    BP_MATCH,
    BP_REPLACE,
    BP_REF,
    BP_NODENT,
    BP_CURDENT,
    BP_START_OF_FILE,
    BP_START_OF_LINE,
    BP_END_OF_FILE,
    BP_END_OF_LINE,
    BP_WORD_BOUNDARY,
    BP_DEFINITIONS,
    BP_BACKREF,
};

//
// A struct reperesenting a BP virtual machine operation
//
typedef struct bp_pat_s bp_pat_t;
struct bp_pat_s {
    bp_pat_t *next, **home;
    enum bp_pattype_e type;
    uint32_t id;
    const char *start, *end;
    // The bounds of the match length when case matters, and when it's ignored (used for lookbehinds). Ignoring
    // case never changes whether a pattern can match the empty string.
    len_bounds_t len_bounds, ignorecase_len_bounds;
    union {
        struct {
            const char *start, *end, *msg;
        } BP_ERROR;
        struct {
        } BP_ANYCHAR;
        struct {
        } BP_ID_START;
        struct {
        } BP_ID_CONTINUE;
        struct {
            const char *string;
            size_t len;
            // Every case of the first character, starting with the one in `string`:
            encoded_char_t first_cases[MAX_CASES];
            uint8_t num_cases; // 0 only for empty strings
        } BP_STRING;
        struct {
            unsigned char low, high;
        } BP_RANGE; // A range of bytes
        struct {
            uint32_t low, high;
        } BP_CODEPOINT_RANGE;
        struct {
            bp_pat_t *pat;
        } BP_NOT;
        struct {
            bp_pat_t *target, *skip;
            bool only_skip; // Whether this is "..=", which can't pass over anything except `skip`
        } BP_UPTO;
        struct {
            uint32_t min;
            int32_t max;
            bp_pat_t *sep, *repeat_pat;
        } BP_REPEAT;
        struct {
            bp_pat_t *pat;
        } BP_BEFORE;
        struct {
            bp_pat_t *pat;
        } BP_AFTER;
        struct {
            bp_pat_t *pat;
            const char *name;
            uint16_t namelen;
        } BP_CAPTURE;
        struct {
            bp_pat_t *first, *second;
        } BP_OTHERWISE;
        struct {
            bp_pat_t *first, *second;
            bool has_backref; // Whether a backreference uses the capture in `first`. Set by bp_resolve()
        } BP_CHAIN;
        struct {
            bp_pat_t *pat, *inner;
            bool is_negated; // Whether this is "!~"
        } BP_MATCH;
        struct {
            bp_pat_t *pat;
            const char *text;
            uint32_t len;
            bool owns_text;
        } BP_REPLACE;
        struct {
            const char *name;
            uint32_t len;
            bp_pat_t *meaning; // Set by bp_resolve()
        } BP_REF;
        struct {
            const char *name;
            uint32_t len;
            bp_pat_t *chain; // The chain whose first pattern captures the name. Set by bp_resolve()
        } BP_BACKREF;
        struct {
        } BP_NODENT;
        struct {
        } BP_CURDENT;
        struct {
        } BP_START_OF_FILE;
        struct {
        } BP_START_OF_LINE;
        struct {
        } BP_END_OF_FILE;
        struct {
        } BP_END_OF_LINE;
        struct {
        } BP_WORD_BOUNDARY;
        struct {
            const char *name;
            uint32_t namelen;
            bp_pat_t *meaning, *next_def;
            bool is_resolved; // Whether bp_resolve() has resolved the names in `meaning`
        } BP_DEFINITIONS;
    } __tagged;
};

typedef struct {
    bool success;
    union {
        bp_pat_t *pat;
        struct {
            const char *start, *end, *msg;
        } error;
    } value;
} maybe_pat_t;

// A reference to a capture in replacement text
typedef struct {
    const char *name; // NULL for numbered captures
    size_t namelen;
    int number;
    const char *end;
} capture_ref_t;

__attribute__((returns_nonnull)) bp_pat_t *allocate_pat(bp_pat_t pat);
__attribute__((nonnull(1))) maybe_pat_t bp_stringpattern(const char *str, const char *end);
__attribute__((nonnull(1, 2))) maybe_pat_t bp_replacement(bp_pat_t *replacepat, const char *replacement,
                                                          const char *end);
__attribute__((nonnull)) capture_ref_t parse_capture_ref(const char *str, const char *end);
bp_pat_t *chain_together(bp_pat_t *first, bp_pat_t *second);
bp_pat_t *either_pat(bp_pat_t *first, bp_pat_t *second);
__attribute__((nonnull(1))) maybe_pat_t bp_pattern(const char *str, const char *end);
__attribute__((nonnull(1))) maybe_pat_t bp_resolve(bp_pat_t *pat, bp_pat_t *defs);
void free_all_pats(void);
__attribute__((nonnull)) void delete_pat(bp_pat_t **at_pat, bool recursive);
int fprint_pattern(FILE *stream, bp_pat_t *pat);

// vim: ts=4 sw=0 et cino=L2,l1,(0,W4,m1,\:0
