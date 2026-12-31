//
// match.c - Code for the BP virtual machine that performs the matching.
//

#include <err.h>
#include <limits.h>
#include <setjmp.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/param.h>
#ifdef __SSE2__
#include <emmintrin.h>
#endif

#include "match.h"
#include "pattern.h"
#include "utf8.h"
#include "utils.h"

// Cache entries for results of matching a pattern at a string position
typedef struct cache_entry_s {
    bp_pat_t *pat;
    const char *start;
    // Cache entries use a chained scatter approach modeled after Lua's tables
    struct cache_entry_s *next_probe;
} cache_entry_t;

// Cache uses a hash table to store places where matches will always fail
typedef struct {
    unsigned int size, occupancy, next_free;
    const char *last; // The last position in the text that has a cached failure
    cache_entry_t *fails;
    // The last ".." without a skip that failed, and the text that it searched
    bp_pat_t *failed_upto;
    const char *failed_start, *failed_end;
} cache_t;

// The text that a chain's first pattern captured, for backreferences in the rest of the chain
typedef struct captured_s {
    struct captured_s *parent;
    bp_pat_t *chain;
    const char *start, *end;
    char *owned_text; // Non-NULL only for text that was copied to add indentation. It must be freed.
} captured_t;

// A rule that is being matched. Left recursion occurs when a rule directly or
// indirectly invokes itself at the same position in the text.
// See: left-recursion.md for more details.
typedef struct active_rule_s {
    struct active_rule_s *parent;
    bp_pat_t *meaning;
    const char *at;
    struct match_ctx_s *ctx; // The context that the rule was invoked in
    bp_match_t *match; // The result for a left-recursive invocation
    bool visited; // Whether left recursion occurred
} active_rule_t;

// A lookbehind that is being matched. A recursive rule can reach the same lookbehind
// at the same position again, and it would do that forever if it weren't stopped.
typedef struct active_lookbehind_s {
    struct active_lookbehind_s *parent;
    bp_pat_t *pat;
    const char *at;
    bool visited; // Whether the lookbehind was reached again
} active_lookbehind_t;

// Data structure for holding ambient state values during matching
typedef struct match_ctx_s {
    captured_t *captured;
    active_rule_t *active_rules;
    active_lookbehind_t *active_lookbehinds;
    cache_t *cache;
    const char *start, *end;
    jmp_buf *error_jump;
    bool ignorecase;
} match_ctx_t;

// New match objects are either recycled from unused match objects or allocated
// from the heap. While it is in use, the match object is stored in the
// `in_use_matches` linked list. Once it is no longer needed, it is moved to
// the `unused_matches` linked list so it can be reused without the need for
// additional calls to malloc/free. Thus, it is an invariant that every match
// object is in one of these two lists:
static bp_match_t *unused_matches = NULL;
static bp_match_t *in_use_matches = NULL;

static void default_error_handler(char **msg) { errx(EXIT_FAILURE, "%s", *msg); }

static bp_errhand_t error_handler = default_error_handler;

public
bp_errhand_t bp_set_error_handler(bp_errhand_t new_handler) {
    bp_errhand_t old_handler = error_handler;
    error_handler = new_handler;
    return old_handler;
}

#define MATCHES(...)                                                                                                   \
    (bp_match_t *[]) { __VA_ARGS__, NULL }

__attribute__((hot, nonnull(1, 2, 3))) static bp_match_t *match(match_ctx_t *ctx, const char *str, bp_pat_t *pat);
__attribute__((returns_nonnull)) static bp_match_t *new_match(bp_pat_t *pat, const char *start, const char *end,
                                                              bp_match_t *children[]);

char *error_message = NULL;

__attribute__((format(printf, 2, 3))) static inline void match_error(match_ctx_t *ctx, const char *fmt, ...) {
    va_list args;
    va_start(args, fmt);
    if (error_message) free(error_message);
    vasprintf(&error_message, fmt, args);
    va_end(args);
    longjmp(*ctx->error_jump, 1);
}

static bp_match_t *clone_match(bp_match_t *m) {
    if (!m) return NULL;
    bp_match_t *ret = new_match(m->pat, m->start, m->end, NULL);
    if (m->children) {
        size_t child_cap = 0, nchildren = 0;
        if (!m->children[0] || !m->children[1] || !m->children[2]) {
            child_cap = 3;
            ret->children = ret->_children;
        }
        for (int i = 0; m->children[i]; i++) {
            if (nchildren + 1 >= child_cap) {
                ret->children = grow(ret->children, child_cap += 5);
                for (size_t j = nchildren; j < child_cap; j++)
                    ret->children[j] = NULL;
            }
            ret->children[nchildren++] = clone_match(m->children[i]);
        }
    }
    return ret;
}

// Prepend to a doubly linked list
static inline void gc_list_prepend(bp_match_t **head, bp_match_t *m) {
    if (m->gc.home) errx(1, "Node already has a home");
    m->gc.home = head;
    m->gc.next = *head;
    if (*head) (*head)->gc.home = &m->gc.next;
    *head = m;
}

// Remove from a doubly linked list
static inline void gc_list_remove(bp_match_t *m) {
    if (!m->gc.home) errx(1, "Attempt to remove something that isn't in a list");
    *m->gc.home = m->gc.next;
    if (m->gc.next) m->gc.next->gc.home = m->gc.home;
    m->gc.home = NULL;
    m->gc.next = NULL;
}

//
// Hash a string position/pattern.
//
static inline size_t hash(const char *str, size_t pat_id) { return (size_t)str + 2 * pat_id; }

//
// Check if we have cached a failure to match a given pattern at the given position.
//
static bool has_cached_failure(match_ctx_t *ctx, const char *str, bp_pat_t *pat) {
    if (!ctx->cache->fails) return false;
    for (cache_entry_t *fail = &ctx->cache->fails[hash(str, pat->id) & (ctx->cache->size - 1)]; fail;
         fail = fail->next_probe) {
        if (fail->pat == pat && fail->start == str) return true;
    }
    return false;
}

//
// Insert into the hash table using a chained scatter table approach.
//
static void _hash_insert(cache_t *cache, const char *str, bp_pat_t *pat) {
    size_t h = hash(str, pat->id) & (cache->size - 1);
    if (cache->fails[h].pat == NULL) { // No collision
        cache->fails[h].pat = pat;
        cache->fails[h].start = str;
        cache->fails[h].next_probe = NULL;
        ++cache->occupancy;
        return;
    }

    if (cache->fails[h].pat == pat && cache->fails[h].start == str) return; // Duplicate entry, just leave it be

    // Shuffle the colliding entry along to a free space:
    while (cache->fails[cache->next_free].pat)
        ++cache->next_free;
    cache_entry_t *free_slot = &cache->fails[cache->next_free];
    *free_slot = cache->fails[h];
    size_t h_orig = hash(free_slot->start, free_slot->pat->id) & (cache->size - 1);

    // Put the new entry in its desired slot
    cache->fails[h].pat = pat;
    cache->fails[h].start = str;
    cache->fails[h].next_probe = h_orig == h ? free_slot : NULL;
    ++cache->occupancy;

    if (h_orig != h) { // Maintain the chain that points to the colliding entry
        cache_entry_t *prev = &cache->fails[h_orig]; // Start of the chain
        while (prev->next_probe != &cache->fails[h])
            prev = prev->next_probe;
        prev->next_probe = free_slot;
    }
}

//
// Save a match in the cache.
//
static void cache_failure(match_ctx_t *ctx, const char *str, bp_pat_t *pat) {
    cache_t *cache = ctx->cache;
    // Grow the hash if needed (>99% utilization):
    if (cache->occupancy + 1 > (cache->size * 99) / 100) {
        cache_entry_t *old_fails = cache->fails;
        size_t old_size = cache->size;
        cache->size = old_size == 0 ? 16 : 2 * old_size;
        cache->fails = new (cache_entry_t[cache->size]);
        cache->next_free = 0;

        // Rehash:
        for (size_t i = 0; i < old_size; i++) {
            if (old_fails[i].pat) _hash_insert(cache, old_fails[i].start, old_fails[i].pat);
        }
        if (old_fails) delete (&old_fails);
    }

    _hash_insert(cache, str, pat);
    if (str > cache->last) cache->last = str;
}

//
// Return whether a failure to match at the given position can be cached. A failure
// isn't final if it could depend on an unfinished left-recursive rule or lookbehind.
//
static bool is_failure_final(match_ctx_t *ctx, const char *str) {
    for (active_rule_t *r = ctx->active_rules; r; r = r->parent) {
        if (r->visited && r->at >= str) return false;
    }
    for (active_lookbehind_t *l = ctx->active_lookbehinds; l; l = l->parent) {
        if (l->visited) return false;
    }
    return true;
}

//
// Clear and deallocate the cache.
//
void cache_destroy(match_ctx_t *ctx) {
    cache_t *cache = ctx->cache;
    if (cache->fails) delete (&cache->fails);
    memset(cache, 0, sizeof(cache_t));
}

//
// Find the text that a backreference must match.
//
static captured_t *find_captured(match_ctx_t *ctx, bp_pat_t *pat) {
    auto backref = When(pat, BP_BACKREF);
    for (captured_t *captured = ctx->captured; captured; captured = captured->parent) {
        if (captured->chain == backref->chain) return captured;
    }
    // This happens for patterns like `@x=(..) @x`, because `@x` is the target of the "..".
    match_error(ctx,
                "The \"..\" in the capture '%.*s' can't stop at '@%.*s', because the capture isn't finished yet. "
                "Put a different pattern after the \"..\".",
                (int)backref->len, backref->name, (int)backref->len, backref->name);
    return NULL;
}

//
// Find and return the first and simplest pattern that will definitely have to
// match for the whole pattern to match (if any). Ideally, this would be a
// string literal that can be quickly scanned for.
//
static bp_pat_t *get_prerequisite(bp_pat_t *pat) {
    int derefs = 0;
    for (bp_pat_t *p = pat; p;) {
        switch (p->type) {
        case BP_BEFORE: p = When(p, BP_BEFORE)->pat; break;
        case BP_REPEAT:
            if (When(p, BP_REPEAT)->min == 0) return p;
            p = When(p, BP_REPEAT)->repeat_pat;
            break;
        case BP_CAPTURE: p = When(p, BP_CAPTURE)->pat; break;
        case BP_CHAIN: {
            auto chain = When(p, BP_CHAIN);
            // If pattern is something like (|"foo"|), then use "foo" as the first thing to scan for
            p = chain->first->len_bounds[false].max == 0 ? chain->second : chain->first;
            break;
        }
        case BP_MATCH: p = When(p, BP_MATCH)->pat; break;
        case BP_REPLACE: p = When(p, BP_REPLACE)->pat; break;
        case BP_REF: {
            if (++derefs > 10 || !When(p, BP_REF)->meaning) return p; // In case of left recursion
            p = When(p, BP_REF)->meaning;
            break;
        }
        default: return p;
        }
    }
    return pat;
}

static inline void byteset_add(byteset_t *set, uint8_t c) { set->bitmap[c / 8] |= (uint8_t)(1 << (c % 8)); }

static inline void byteset_add_range(byteset_t *set, uint8_t low, uint8_t high) {
    for (int i = low / 8; i <= high / 8; i++) {
        uint8_t bits = 0xFF;
        if (i == low / 8) bits &= (uint8_t)(0xFF << (low % 8));
        if (i == high / 8) bits &= (uint8_t)(0xFF >> (7 - high % 8));
        set->bitmap[i] |= bits;
    }
}

//
// Return a set that contains every byte that a match of `pat` can start with.
// The set contains all bytes if `pat` can match the empty string, or if its
// starting bytes can't be worked out.
//
static byteset_t possible_start_bytes(bp_pat_t *pat, bool ignorecase) {
    byteset_t set = {0};
    if (pat->len_bounds[ignorecase].min > 0) {
        switch (pat->type) {
        case BP_STRING: {
            auto string = When(pat, BP_STRING);
            for (int i = 0; i < (ignorecase ? string->num_cases : 1); i++)
                byteset_add(&set, (uint8_t)string->first_cases[i].bytes[0]);
            return set;
        }
        case BP_RANGE: {
            auto range = When(pat, BP_RANGE);
            byteset_add_range(&set, range->low, range->high);
            return set;
        }
        case BP_CODEPOINT_RANGE: {
            auto range = When(pat, BP_CODEPOINT_RANGE);
            char low[UTF8_MAXCHARLEN], high[UTF8_MAXCHARLEN];
            encode_char(low, range->low);
            encode_char(high, range->high);
            // UTF-8 has the same order as codepoints:
            byteset_add_range(&set, (uint8_t)low[0], (uint8_t)high[0]);
            // Remove the continuation bytes (0x80-0xBF), because they can't start a character:
            memset(&set.bitmap[0x80 / 8], 0, 8);
            return set;
        }
        case BP_CHAR_SET: return When(pat, BP_CHAR_SET)->set->first_bytes;
        case BP_OTHERWISE: {
            set = possible_start_bytes(When(pat, BP_OTHERWISE)->first, ignorecase);
            byteset_t second = possible_start_bytes(When(pat, BP_OTHERWISE)->second, ignorecase);
            for (size_t i = 0; i < sizeof(set.bitmap); i++)
                set.bitmap[i] |= second.bitmap[i];
            return set;
        }
        case BP_CHAIN: {
            auto chain = When(pat, BP_CHAIN);
            return possible_start_bytes(chain->first->len_bounds[ignorecase].max == 0 ? chain->second : chain->first,
                                        ignorecase);
        }
        case BP_REPEAT: return possible_start_bytes(When(pat, BP_REPEAT)->repeat_pat, ignorecase);
        case BP_CAPTURE: return possible_start_bytes(When(pat, BP_CAPTURE)->pat, ignorecase);
        case BP_MATCH: return possible_start_bytes(When(pat, BP_MATCH)->pat, ignorecase);
        case BP_REPLACE: return possible_start_bytes(When(pat, BP_REPLACE)->pat, ignorecase);
        default: break;
        }
    }
    memset(&set, 0xFF, sizeof(set));
    return set;
}

//
// Return whether `pat` matches one character, based only on that character.
//
static bool is_char_class(bp_pat_t *pat) {
    switch (pat->type) {
    case BP_RANGE:
    case BP_CODEPOINT_RANGE:
    case BP_CHAR_SET: return true;
    case BP_STRING: return When(pat, BP_STRING)->len == 1;
    case BP_OTHERWISE:
        return is_char_class(When(pat, BP_OTHERWISE)->first) && is_char_class(When(pat, BP_OTHERWISE)->second);
    default: return false;
    }
}

// The ASCII bytes that match the start of a pattern like "+`a-z" or "xid-start *xid-continue". The pattern
// matches a byte from `first`, and then as many bytes from `rest` as it can.
typedef struct {
    byteset_t first, rest;
} leading_run_t;

//
// Find the leading run of a pattern. Both sets are empty if there isn't one.
//
// If a match fails at the start of a run, then it also fails everywhere else in the run.
// Repetitions don't backtrack, so every attempt continues from the end of the run. This is
// only true if the rest of the pattern can't tell where the match started, so patterns that
// start with a backreferenced capture don't have a leading run.
//
static leading_run_t get_leading_run(bp_pat_t *pat, bool ignorecase) {
    bp_pat_t *first = NULL;
    for (int derefs = 0; pat && pat->type != BP_REPEAT;) {
        if (pat->type == BP_CHAIN && When(pat, BP_CHAIN)->has_backref) {
            return (leading_run_t){0};
        } else if (pat->type == BP_CHAIN && !first && is_char_class(When(pat, BP_CHAIN)->first)) {
            first = When(pat, BP_CHAIN)->first;
            pat = When(pat, BP_CHAIN)->second;
        } else if (pat->type == BP_CHAIN) {
            pat = When(pat, BP_CHAIN)->first;
        } else if (pat->type == BP_CAPTURE) {
            pat = When(pat, BP_CAPTURE)->pat;
        } else if (pat->type == BP_REF && ++derefs <= 10) { // In case of left recursion
            pat = When(pat, BP_REF)->meaning;
        } else {
            return (leading_run_t){0};
        }
    }
    if (!pat) return (leading_run_t){0};

    auto repeat = When(pat, BP_REPEAT);
    if (repeat->max != -1 || repeat->sep || !is_char_class(repeat->repeat_pat)) return (leading_run_t){0};
    leading_run_t run = {
        .first = possible_start_bytes(first ? first : repeat->repeat_pat, ignorecase),
        .rest = possible_start_bytes(repeat->repeat_pat, ignorecase),
    };
    // Remove the non-ASCII bytes:
    memset(&run.first.bitmap[16], 0, 16);
    memset(&run.rest.bitmap[16], 0, 16);
    return run;
}

//
// Find the first place where some text occurs, like memmem(). The text can't be empty.
//
static const char *find_text(const char *str, const char *end, const char *text, size_t len) {
#ifdef __SSE2__
    // Check 16 positions at a time for the text's first and last bytes. Few places have both bytes the right
    // distance apart, so this is faster than memmem().
    const __m128i first = _mm_set1_epi8(text[0]), last = _mm_set1_epi8(text[len - 1]);
    for (; len > 1 && (size_t)(end - str) >= len - 1 + 16; str += 16) {
        __m128i has_first = _mm_cmpeq_epi8(_mm_loadu_si128((const __m128i *)str), first);
        __m128i has_last = _mm_cmpeq_epi8(_mm_loadu_si128((const __m128i *)&str[len - 1]), last);
        // Each bit is a position. The loop clears the lowest bit after checking its position.
        for (unsigned int bits = (unsigned int)_mm_movemask_epi8(_mm_and_si128(has_first, has_last)); bits;
             bits &= bits - 1) {
            const char *found = &str[__builtin_ctz(bits)];
            if (memcmp(found + 1, text + 1, len - 2) == 0) return found;
        }
    }
#endif
    // After the loop, only the last few bytes are left, because loading 16 bytes there would go past the end.
    // One-byte texts skip the loop, so memmem() searches everything for them.
    return memmem(str, (size_t)(end - str), text, len);
}

#ifdef __SSE2__
// The ranges of bytes in a set, for checking 16 bytes at a time. `count` is 0 if the set has too many ranges.
typedef struct {
    int count;
    __m128i lows[4], widths[4]; // Every byte of `lows[i]` is a range's lowest byte. `widths[i]` is high - low.
} byte_ranges_t;

//
// Split a set of bytes into ranges.
//
static byte_ranges_t get_byte_ranges(const byteset_t *set) {
    byte_ranges_t ranges = {0};
    uint64_t words[4], previous = 0;
    memcpy(words, set->bitmap, sizeof(words));
    for (int i = 0, low = 0; i < 4; i++) {
        // Each bit is a byte that is in the set when the byte before it isn't, or the other way around.
        for (uint64_t changes = words[i] ^ (words[i] << 1 | previous); changes; changes &= changes - 1) {
            int byte = 64 * i + __builtin_ctzll(changes);
            if (byteset_has(set, (uint8_t)byte)) {
                if (ranges.count == 4) return (byte_ranges_t){0};
                low = byte;
                ranges.lows[ranges.count] = _mm_set1_epi8((char)low);
                ranges.widths[ranges.count++] = _mm_set1_epi8((char)(255 - low)); // Until the range's end is found
            } else {
                ranges.widths[ranges.count - 1] = _mm_set1_epi8((char)(byte - 1 - low));
            }
        }
        previous = words[i] >> 63;
    }
    return ranges;
}
#endif

// memcasemem() searches this many bytes at a time. Sizes from 256 to 1024 were about equally fast.
#define CASE_WINDOW 512

//
// Find the first place where a BP_STRING pattern's text occurs when case is ignored. The text can't be empty.
//
static const char *memcasemem(const char *str, const char *end, bp_pat_t *pat) {
    auto string = When(pat, BP_STRING);
    const char *rest = string->string + string->first_cases[0].len, *text_end = string->string + string->len;
    // The cases that occur in the rest of the window, and the next place where each one's last byte occurs. The
    // last byte is rarer than the first one, because nearby letters share their first byte.
    struct {
        const encoded_char_t *letter;
        const char *last_byte;
    } found[MAX_CASES];
    // The window limits how far memchr() looks for a case of the letter that is rare in this text.
    for (const char *window = str, *window_end; window < end; window = window_end) {
        window_end = end - window > CASE_WINDOW ? window + CASE_WINDOW : end;
        int num_found = 0;
        for (int i = 0; i < string->num_cases; i++) {
            const encoded_char_t *letter = &string->first_cases[i];
            const char *last_byte = memchr(window, letter->bytes[letter->len - 1], (size_t)(window_end - window));
            if (last_byte) {
                found[num_found].letter = letter;
                found[num_found++].last_byte = last_byte;
            }
        }
        while (num_found > 0) {
            int first = 0;
            for (int i = 1; i < num_found; i++)
                if (found[i].last_byte < found[first].last_byte) first = i;

            const encoded_char_t *letter = found[first].letter;
            const char *last_byte = found[first].last_byte;
            // This is negative if the letter would start before `str`:
            ptrdiff_t start = last_byte - str - (letter->len - 1);
            // memchr() already found the whole letter if it's only one byte, so skip the slower check:
            if ((letter->len == 1 || (start >= 0 && memcmp(&str[start], letter->bytes, letter->len) == 0))
                && after_text_ignorecase(last_byte + 1, end, rest, text_end))
                return &str[start];
            found[first].last_byte = memchr(last_byte + 1, *last_byte, (size_t)(window_end - last_byte - 1));
            if (!found[first].last_byte) found[first] = found[--num_found];
        }
    }
    return NULL;
}

//
// Find the next match after prev (or the first match if prev is NULL)
//
__attribute__((nonnull(1, 2, 3))) static bp_match_t *_next_match(match_ctx_t *ctx, const char *str, bp_pat_t *pat,
                                                                 bp_pat_t *skip) {
    // Clear the cache so it's not full of old cache values from different parts of the file:
    cache_destroy(ctx);

    bp_pat_t *first = get_prerequisite(pat);

    // Don't bother looping if this can only match at the start/end:
    if (first->type == BP_START_OF_FILE) return match(ctx, str, pat);
    else if (first->type == BP_END_OF_FILE) return match(ctx, ctx->end, pat);

    if (!skip && str > ctx->start && (first->type == BP_START_OF_LINE || first->type == BP_END_OF_LINE)) {
        const char *found = memchr(str, '\n', (size_t)(ctx->end - str));
        str = found ? (first->type == BP_START_OF_LINE ? found + 1 : found) : ctx->end;
    }

    byteset_t start_bytes = possible_start_bytes(pat, ctx->ignorecase);
    // Every byte except a continuation byte (0x80-0xBF) starts a character. If a match can't start with a
    // continuation byte, then the search can skip one byte at a time and still stop at the start of a character.
    bool bytewise = true;
    for (int i = 0x80 / 8; i <= 0xBF / 8; i++)
        if (start_bytes.bitmap[i]) bytewise = false;
    leading_run_t run = {0};
    bool checked_run = false;
    bool starts_with_text = first->type == BP_STRING && first->len_bounds[false].min > 0;
#ifdef __SSE2__
    byte_ranges_t ranges = {0};
    if (!skip && bytewise && !starts_with_text) ranges = get_byte_ranges(&start_bytes);
#endif
    do {
        // If the pattern starts with a string literal, then jump to the next place where the literal occurs.
        if (!skip && starts_with_text) {
            auto string = When(first, BP_STRING);
            const char *found = ctx->ignorecase ? memcasemem(str, ctx->end, first)
                                                : find_text(str, ctx->end, string->string, string->len);
            str = found ? found : ctx->end;
        }

#ifdef __SSE2__
        // Skip 16 bytes at a time until some of them can start a match:
        for (unsigned int bits = 0; ranges.count > 0 && !bits && ctx->end - str >= 16;) {
            __m128i text = _mm_loadu_si128((const __m128i *)str), in_set = _mm_setzero_si128();
            for (int i = 0; i < ranges.count; i++) {
                // Bytes below the range wrap around to large offsets:
                __m128i offset = _mm_sub_epi8(text, ranges.lows[i]);
                in_set = _mm_or_si128(in_set, _mm_cmpeq_epi8(_mm_min_epu8(offset, ranges.widths[i]), offset));
            }
            bits = (unsigned int)_mm_movemask_epi8(in_set);
            str += bits ? __builtin_ctz(bits) : 16;
        }
#endif

        // Jump to the next character that can start a match. If the first loop runs, then the second one
        // stops immediately.
        while (!skip && bytewise && str < ctx->end && !byteset_has(&start_bytes, (uint8_t)*str))
            ++str;
        while (!skip && str < ctx->end && !byteset_has(&start_bytes, (uint8_t)*str))
            str = next_char(str, ctx->end);
        bp_match_t *m = match(ctx, str, pat);
        if (m) return m;
        if (str == ctx->end) return NULL;

        // Many calls match on the first attempt, so don't look for a leading run until one fails:
        if (!skip && !checked_run) {
            run = get_leading_run(pat, ctx->ignorecase);
            checked_run = true;
        }

        bp_match_t *skipped = skip ? match(ctx, str, skip) : NULL;
        if (skipped) {
            str = skipped->end > str ? skipped->end : next_char(str, ctx->end);
            recycle_match(&skipped);
        } else if (str < ctx->end && byteset_has(&run.first, (uint8_t)*str)) {
            do {
                ++str;
            } while (str < ctx->end && byteset_has(&run.rest, (uint8_t)*str));
        } else {
            str = next_char(str, ctx->end);
        }

        // Empty the cache instead of growing it if every entry is for text that has been passed:
        cache_t *cache = ctx->cache;
        if (cache->occupancy > cache->size / 2 && str > cache->last) {
            memset(cache->fails, 0, cache->size * sizeof(cache_entry_t));
            cache->occupancy = cache->next_free = 0;
        }

        // Patterns like `$` can match at the end of the text. If the text ends with a newline, then
        // the end isn't on any line, so `^ $` doesn't match there.
        if (str == ctx->end && str[-1] != '\n') return match(ctx, str, pat);
    } while (str < ctx->end);
    return NULL;
}

//
// Match a ".." pattern. If `target_match` is non-NULL, then the match of the ".."
// pattern's target is stored there, if there is one, and the caller must recycle it.
//
static bp_match_t *match_upto(match_ctx_t *ctx, const char *str, bp_pat_t *pat, bp_match_t **target_match) {
    // Don't search the same text again. The failed search never started inside a multi-byte character, so
    // the target could still match at a UTF-8 continuation byte (0x80-0xBF).
    cache_t *cache = ctx->cache;
    if (cache->failed_upto == pat && str >= cache->failed_start && str < cache->failed_end && (*str & 0xC0) != 0x80)
        return NULL;

    bp_match_t *m = new_match(pat, str, str, NULL);
    auto upto = When(pat, BP_UPTO);
    bp_pat_t *target = upto->target, *skip = upto->skip;
    if (!target && !skip) {
        while (str < ctx->end && *str != '\n')
            ++str;
        m->end = str;
        return m;
    }

    const char *start = str;
    size_t child_cap = 0, nchildren = 0;
    for (const char *prev = NULL; prev < str;) {
        prev = str;
        // If this pattern already failed from here, then it fails again. This keeps nested
        // rules like `parens` from rescanning the rest of the text at every level.
        if (has_cached_failure(ctx, str, pat)) break;
        if (target) {
            bp_match_t *p = match(ctx, str, target);
            if (p != NULL) {
                if (target_match) *target_match = p;
                else recycle_match(&p);
                m->end = str;
                return m;
            }
        } else if (str == ctx->end || *str == '\n') {
            m->end = str;
            return m;
        }
        if (skip) {
            bp_match_t *s = match(ctx, str, skip);
            if (s != NULL) {
                str = s->end;
                if (nchildren + 2 >= child_cap) {
                    m->children = grow(m->children, child_cap += 5);
                    for (size_t i = nchildren; i < child_cap; i++)
                        m->children[i] = NULL;
                }
                m->children[nchildren++] = s;
                continue;
            }
        }
        // This isn't in the for() structure because there needs to
        // be at least once chance to match the pattern, even if
        // we're at the end of the string already (e.g. "..$").
        if (str < ctx->end && *str != '\n' && !upto->only_skip) str = next_char(str, ctx->end);
    }
    if (is_failure_final(ctx, start)) {
        cache_failure(ctx, start, pat);
        if (!skip) {
            cache->failed_upto = pat;
            cache->failed_start = start;
            cache->failed_end = str;
        }
    }
    recycle_match(&m);
    return NULL;
}

//
// Add the current line's indentation to the captured text at each `curdent` in `m`. `end` is the end
// of the whole capture's match.
//
static void add_indentation(match_ctx_t *ctx, bp_match_t *m, const char *end, captured_t *captured) {
    if (m->pat->type == BP_CURDENT) {
        const char *line = m->start;
        while (line > ctx->start && line[-1] != '\n')
            --line;
        size_t dents = 0;
        if (line < ctx->end && (*line == ' ' || *line == '\t')) {
            while (&line[dents] < ctx->end && line[dents] == *line)
                ++dents;
        }
        if (dents == 0) return;

        // Matches are visited in order, so the text after this `curdent` hasn't changed yet:
        size_t len = (size_t)(captured->end - captured->start), after = (size_t)(end - m->start);
        size_t before = len - after;
        char *text = new (char[len + dents]);
        memcpy(text, captured->start, before);
        memcpy(&text[before], line, dents);
        memcpy(&text[before + dents], &captured->start[before], after);
        free(captured->owned_text);
        captured->start = captured->owned_text = text;
        captured->end = &text[len + dents];
    } else if (m->pat->type == BP_MATCH) {
        add_indentation(ctx, m->children[0], end, captured); // The other child is a search inside this one
    } else if (m->pat->type != BP_BEFORE && m->pat->type != BP_AFTER) {
        for (int i = 0; m->children && m->children[i]; i++)
            add_indentation(ctx, m->children[i], end, captured);
    }
}

//
// Match a chain. `m1` is the match of the chain's first pattern at `str`, or NULL if
// the first pattern hasn't been matched yet. This function takes ownership of `m1`.
//
static bp_match_t *match_chain(match_ctx_t *ctx, const char *str, bp_pat_t *pat, bp_match_t *m1) {
    auto chain = When(pat, BP_CHAIN);
    if (chain->first->type == BP_DEFINITIONS) return match(ctx, str, chain->second);

    bp_pat_t *target = NULL;
    if (chain->first->type == BP_UPTO) target = When(chain->first, BP_UPTO)->target;

    // The target of a ".." is the next pattern in the chain, so keep its match for later.
    bp_match_t *target_match = NULL;
    if (!m1) {
        if (target) m1 = match_upto(ctx, str, chain->first, &target_match);
        else m1 = match(ctx, str, chain->first);
    }
    if (m1 == NULL) return NULL;

    bp_match_t *m2;
    if (chain->has_backref) {
        // Backreferences match the exact text of the original match (no replacements)
        captured_t captured = {.parent = ctx->captured, .chain = pat, .start = m1->start, .end = m1->end};
        add_indentation(ctx, m1, m1->end, &captured);
        match_ctx_t ctx2 = *ctx;
        ctx2.captured = &captured;
        // Rules defined after the capture can use its text, so their failures are only valid for this capture:
        ctx2.cache = &(cache_t){0};
        m2 = match(&ctx2, m1->end, chain->second);
        cache_destroy(&ctx2);
        free(captured.owned_text);
    } else if (target_match) {
        m2 = target == chain->second ? target_match : match_chain(ctx, m1->end, chain->second, target_match);
    } else {
        m2 = match(ctx, m1->end, chain->second);
    }

    if (m2 == NULL) {
        recycle_match(&m1);
        return NULL;
    }

    return new_match(pat, str, m2->end, MATCHES(m1, m2));
}

//
// If the text at `str` starts with the given literal text, then return the location after it.
// Otherwise, return NULL.
//
static inline const char *after_text(match_ctx_t *ctx, const char *str, const char *text, size_t len) {
    if (ctx->ignorecase) return after_text_ignorecase(str, ctx->end, text, text + len);
    return len <= (size_t)(ctx->end - str) && memcmp(str, text, len) == 0 ? str + len : NULL;
}

//
// If the text at `str` matches a BP_STRING pattern, then return the location after it. Otherwise,
// return NULL.
//
static const char *after_string(match_ctx_t *ctx, const char *str, bp_pat_t *pat) {
    auto string = When(pat, BP_STRING);
    if (!ctx->ignorecase || string->len == 0) return after_text(ctx, str, string->string, string->len);
    // Most attempts fail at the first character, and its cases don't need a lookup:
    const char *rest = string->string + string->first_cases[0].len, *text_end = string->string + string->len;
    const char *after = after_any_case(str, ctx->end, string->first_cases, string->num_cases);
    return after ? after_text_ignorecase(after, ctx->end, rest, text_end) : NULL;
}

//
// If the character at `str` matches a character class (see is_char_class()), then return the location
// after it. Otherwise, return NULL.
//
static const char *after_char(match_ctx_t *ctx, const char *str, bp_pat_t *pat) {
    if (str >= ctx->end) return NULL;
    switch (pat->type) {
    case BP_CHAR_SET: return after_char_in_set(str, ctx->end, When(pat, BP_CHAR_SET)->set);
    case BP_RANGE: {
        auto range = When(pat, BP_RANGE);
        return (unsigned char)*str >= range->low && (unsigned char)*str <= range->high ? str + 1 : NULL;
    }
    case BP_CODEPOINT_RANGE: {
        auto range = When(pat, BP_CODEPOINT_RANGE);
        const char *next = next_char(str, ctx->end);
        // An invalid byte's codepoint is -1, so it's higher than any range:
        uint32_t codepoint = get_codepoint(str, next);
        return codepoint >= range->low && codepoint <= range->high ? next : NULL;
    }
    case BP_STRING: return after_string(ctx, str, pat);
    case BP_OTHERWISE: {
        const char *after = after_char(ctx, str, When(pat, BP_OTHERWISE)->first);
        return after ? after : after_char(ctx, str, When(pat, BP_OTHERWISE)->second);
    }
    default: errx(EXIT_FAILURE, "Not a character class: %u", pat->type);
    }
}

//
// Attempt to match the given pattern against the input string and return a
// match object, or NULL if no match is found.
// The returned value should be free()'d to avoid memory leaking.
//
static bp_match_t *match(match_ctx_t *ctx, const char *str, bp_pat_t *pat) {
    cache_t new_cache; // Each case that needs a new cache uses this one, to save stack space
    switch (pat->type) {
    case BP_DEFINITIONS: return match(ctx, str, When(pat, BP_DEFINITIONS)->meaning);
    case BP_ANYCHAR: {
        return (str < ctx->end && *str != '\n') ? new_match(pat, str, next_char(str, ctx->end), NULL) : NULL;
    }
    case BP_CHAR_SET:
    case BP_RANGE:
    case BP_CODEPOINT_RANGE: {
        const char *after = after_char(ctx, str, pat);
        return after ? new_match(pat, str, after, NULL) : NULL;
    }
    case BP_START_OF_FILE: {
        return (str == ctx->start) ? new_match(pat, str, str, NULL) : NULL;
    }
    case BP_START_OF_LINE: {
        return (str == ctx->start || str[-1] == '\n') ? new_match(pat, str, str, NULL) : NULL;
    }
    case BP_END_OF_FILE: {
        return (str == ctx->end || (str == ctx->end - 1 && *str == '\n')) ? new_match(pat, str, str, NULL) : NULL;
    }
    case BP_END_OF_LINE: {
        return (str == ctx->end || *str == '\n') ? new_match(pat, str, str, NULL) : NULL;
    }
    case BP_WORD_BOUNDARY: {
        if (str > ctx->start) {
            bool id_before = after_char_in_set(prev_char(ctx->start, str), ctx->end, &xid_continue_chars) != NULL;
            bool id_after = after_char_in_set(str, ctx->end, &xid_continue_chars) != NULL;
            if (id_before == id_after) return NULL;
        }
        return new_match(pat, str, str, NULL);
    }
    case BP_STRING: {
        const char *after = after_string(ctx, str, pat);
        return after ? new_match(pat, str, after, NULL) : NULL;
    }
    case BP_NOT: {
        bp_match_t *m = match(ctx, str, When(pat, BP_NOT)->pat);
        if (m != NULL) {
            recycle_match(&m);
            return NULL;
        }
        return new_match(pat, str, str, NULL);
    }
    case BP_UPTO: return match_upto(ctx, str, pat, NULL);
    case BP_REPEAT: {
        auto repeat = When(pat, BP_REPEAT);
        size_t reps = 0;
        if (!repeat->sep && is_char_class(repeat->repeat_pat)) {
            // One match covers the whole run, because making a match for each character is slow.
            const char *end = str;
            for (; repeat->max == -1 || reps < (size_t)repeat->max; ++reps) {
                const char *after = after_char(ctx, end, repeat->repeat_pat);
                if (!after) break;
                end = after;
            }
            return reps >= repeat->min ? new_match(pat, str, end, NULL) : NULL;
        }

        bp_match_t *m = new_match(pat, str, str, NULL);
        bp_pat_t *repeating = repeat->repeat_pat, *sep = repeat->sep;
        size_t child_cap = 0, nchildren = 0;
        for (reps = 0; repeat->max == -1 || reps < (size_t)repeat->max; ++reps) {
            const char *start = str;
            // Separator
            bp_match_t *msep = NULL;
            if (sep != NULL && reps > 0) {
                msep = match(ctx, str, sep);
                if (msep == NULL) break;
                str = msep->end;
            }
            bp_match_t *mp = match(ctx, str, repeating);
            if (mp == NULL) {
                str = start;
                if (msep) recycle_match(&msep);
                break;
            }
            if (mp->end == start && reps > 0) {
                // Since no forward progress was made on either `repeating`
                // or `sep` and BP does not have mutable state, it's
                // guaranteed that no progress will be made on the next
                // loop either. We know that this will continue to loop
                // until reps==max, so let's just cut to the chase instead
                // of looping infinitely.
                if (msep) recycle_match(&msep);
                recycle_match(&mp);
                if (repeat->max == -1) reps = ~(size_t)0;
                else reps = (size_t)repeat->max;
                break;
            }
            if (msep) {
                if (nchildren + 2 >= child_cap) {
                    m->children = grow(m->children, child_cap += 5);
                    for (size_t i = nchildren; i < child_cap; i++)
                        m->children[i] = NULL;
                }
                m->children[nchildren++] = msep;
            }

            if (nchildren + 2 >= child_cap) {
                m->children = grow(m->children, child_cap += 5);
                for (size_t i = nchildren; i < child_cap; i++)
                    m->children[i] = NULL;
            }
            m->children[nchildren++] = mp;
            str = mp->end;
        }

        if (reps < (size_t)repeat->min) {
            recycle_match(&m);
            return NULL;
        }
        m->end = str;
        return m;
    }
    case BP_AFTER: {
        bp_pat_t *back = When(pat, BP_AFTER)->pat;

        for (active_lookbehind_t *active = ctx->active_lookbehinds; active; active = active->parent) {
            if (active->pat == pat && active->at == str) {
                active->visited = true;
                return NULL;
            }
        }
        active_lookbehind_t lookbehind = {.parent = ctx->active_lookbehinds, .pat = pat, .at = str};

        // We only care about the region from the backtrack pos up to the
        // current pos, so mock it out as a file slice.
        // TODO: this breaks ^/^^/$/$$, but that can probably be ignored
        // because you rarely need to check those in a backtrack.
        match_ctx_t slice_ctx = *ctx;
        new_cache = (cache_t){0};
        slice_ctx.cache = &new_cache;
        slice_ctx.active_lookbehinds = &lookbehind;
        slice_ctx.start = ctx->start;
        slice_ctx.end = str;
        bp_pat_t *meaning = back->type == BP_REF && When(back, BP_REF)->meaning ? When(back, BP_REF)->meaning : back;
        len_bounds_t bounds = meaning->len_bounds[ctx->ignorecase];
        if (back->type == BP_BACKREF) {
            captured_t *captured = find_captured(ctx, back);
            ptrdiff_t len = captured->end - captured->start;
            if (ctx->ignorecase) bounds = get_ignorecase_len_bounds(captured->start, captured->end);
            else bounds = (len_bounds_t){MIN(len, INT32_MAX), len > INT32_MAX ? -1 : len};
        }
        if (bounds.min > str - ctx->start) return NULL;
        const char *pos = &str[-(ssize_t)bounds.min];
        // The minimum length is in bytes, so move back if `pos` is inside a multi-byte character:
        const char *lead = pos;
        while (lead > ctx->start && lead < str && pos - lead < UTF8_MAXCHARLEN - 1 && (*lead & 0xC0) == 0x80)
            --lead;
        if (next_char(lead, str) > pos) pos = lead;

        for (; pos >= ctx->start && (bounds.max == -1 || pos >= &str[-bounds.max]); pos = prev_char(ctx->start, pos)) {
            cache_destroy(&slice_ctx);
            slice_ctx.start = (char *)pos;
            bp_match_t *m = match(&slice_ctx, pos, back);
            // Match should not go past str (i.e. (<"AB" "B") should match "ABB", but not "AB")
            if (m && m->end != str) recycle_match(&m);
            else if (m) {
                cache_destroy(&slice_ctx);
                return new_match(pat, str, str, MATCHES(m));
            }
            if (pos == ctx->start) break;
            // To prevent extreme performance degradation, don't keep
            // walking backwards endlessly over newlines.
            if (bounds.max == -1 && *pos == '\n') break;
        }
        cache_destroy(&slice_ctx);
        return NULL;
    }
    case BP_BEFORE: {
        bp_match_t *after = match(ctx, str, When(pat, BP_BEFORE)->pat);
        return after ? new_match(pat, str, str, MATCHES(after)) : NULL;
    }
    case BP_CAPTURE: {
        bp_match_t *p = match(ctx, str, When(pat, BP_CAPTURE)->pat);
        return p ? new_match(pat, str, p->end, MATCHES(p)) : NULL;
    }
    case BP_OTHERWISE: {
        bp_match_t *m = match(ctx, str, When(pat, BP_OTHERWISE)->first);
        return m ? m : match(ctx, str, When(pat, BP_OTHERWISE)->second);
    }
    case BP_CHAIN: return match_chain(ctx, str, pat, NULL);
    case BP_MATCH: {
        auto filter = When(pat, BP_MATCH);
        bp_match_t *m1 = match(ctx, str, filter->pat);
        if (m1 == NULL) return NULL;

        // <p1>~<p2> matches iff the text of <p1> matches <p2>
        // <p1>!~<p2> matches iff the text of <p1> does not match <p2>
        match_ctx_t slice_ctx = *ctx;
        new_cache = (cache_t){0};
        slice_ctx.cache = &new_cache;
        slice_ctx.start = m1->start;
        slice_ctx.end = m1->end;
        bp_match_t *m2 = _next_match(&slice_ctx, slice_ctx.start, filter->inner, NULL);
        cache_destroy(&slice_ctx);
        bool found = m2 != NULL;
        // If `m2` is NULL, then `m1` is the only child:
        if (found != filter->is_negated) return new_match(pat, m1->start, m1->end, MATCHES(m1, m2));
        if (m2) recycle_match(&m2);
        recycle_match(&m1);
        return NULL;
    }
    case BP_REPLACE: {
        bp_match_t *p = NULL;
        auto replace = When(pat, BP_REPLACE);
        if (replace->pat) {
            p = match(ctx, str, replace->pat);
            if (p == NULL) return NULL;
        }
        return new_match(pat, str, p ? p->end : str, MATCHES(p));
    }
    case BP_REF: {
        auto ref = When(pat, BP_REF);
        if (!ref->meaning)
            match_error(ctx, "The name '%.*s' is unresolved. Call bp_resolve() before matching, and check its result.",
                        (int)ref->len, ref->name);
        if (has_cached_failure(ctx, str, pat)) return NULL;

        // Check whether the rule is already being matched. Lookbehinds and `~` match a smaller
        // range of the text, and results from a different range don't apply to this one.
        active_rule_t *active = ctx->active_rules;
        while (active
               && (active->meaning != ref->meaning || active->ctx->start != ctx->start || active->ctx->end != ctx->end))
            active = active->parent;
        if (active) {
            if (str != active->at) { // This can be handled with normal recursion
                match_ctx_t ctx2 = *active->ctx;
                ctx2.active_lookbehinds = ctx->active_lookbehinds;
                return match(&ctx2, str, pat);
            }
            active->visited = true;
            bp_match_t *previous = clone_match(active->match);
            return previous ? new_match(pat, previous->start, previous->end, MATCHES(previous)) : NULL;
        }

        active_rule_t rule = {.parent = ctx->active_rules, .meaning = ref->meaning, .at = str, .ctx = ctx};
        match_ctx_t ctx2 = *ctx;
        ctx2.active_rules = &rule;

        bp_match_t *m = match(&ctx2, str, ref->meaning);
        // If left recursion was involved, keep retrying while forward progress can be made:
        if (m && rule.visited) {
            while (1) {
                const char *prev = m->end;
                rule.match = m;
                new_cache = (cache_t){0};
                ctx2.cache = &new_cache;
                bp_match_t *m2 = match(&ctx2, str, ref->meaning);
                cache_destroy(&ctx2);
                if (!m2) break;
                if (m2->end <= prev) {
                    recycle_match(&m2);
                    break;
                }
                recycle_match(&m);
                m = m2;
            }
        }

        if (!m) {
            if (is_failure_final(ctx, str)) cache_failure(ctx, str, pat);
            return NULL;
        }

        // This match wrapper mainly exists for record-keeping purposes.
        // It also helps with visualization of match results.
        // OPTIMIZE: remove this if necessary
        return new_match(pat, m->start, m->end, MATCHES(m));
    }
    case BP_BACKREF: {
        captured_t *captured = find_captured(ctx, pat);
        const char *after = after_text(ctx, str, captured->start, (size_t)(captured->end - captured->start));
        return after ? new_match(pat, str, after, NULL) : NULL;
    }
    case BP_NODENT: {
        if (str >= ctx->end || *str != '\n') return NULL;
        const char *start = str;

        const char *p = str;
        while (p > ctx->start && p[-1] != '\n')
            --p;

        // Current indentation:
        char denter = *p;
        int dents = 0;
        if (denter == ' ' || denter == '\t') {
            for (; *p == denter && p < ctx->end; ++p)
                ++dents;
        }

        // Subsequent indentation:
        while (str < ctx->end && (*str == '\n' || *str == '\r'))
            ++str;
        for (int i = 0; i < dents; i++)
            if (&str[i] >= ctx->end || str[i] != denter) return NULL;

        return new_match(pat, start, &str[dents], NULL);
    }
    case BP_CURDENT: {
        return new_match(pat, str, str, NULL);
    }
    default: {
        match_error(ctx, "Unknown pattern type: %u", pat->type);
        return NULL;
    }
    }
}

//
// Return a match object which can be used (may be allocated or recycled).
//
bp_match_t *new_match(bp_pat_t *pat, const char *start, const char *end, bp_match_t *children[]) {
    bp_match_t *m;
    if (unused_matches) {
        m = unused_matches;
        gc_list_remove(m);
        memset(m, 0, sizeof(bp_match_t));
    } else {
        m = new (bp_match_t);
    }
    // Keep track of the object:
    gc_list_prepend(&in_use_matches, m);

    m->pat = pat;
    m->start = start;
    m->end = end;

    if (children) {
        for (int i = 0; children[i]; i++)
            m->_children[i] = children[i];
        m->children = m->_children;
    }
    return m;
}

//
// If the given match is not currently a child member of another match (or
// otherwise reserved) then put it back in the pool of unused match objects.
//
public
void recycle_match(bp_match_t **at_m) {
    bp_match_t *m = *at_m;
    if (m->children) {
        for (int i = 0; m->children[i]; i++)
            recycle_match(&m->children[i]);
        if (m->children != m->_children) delete (&m->children);
    }

    gc_list_remove(m);
    (void)memset(m, 0, sizeof(bp_match_t));
    gc_list_prepend(&unused_matches, m);
    *at_m = NULL;
}

//
// Force all match objects into the pool of unused match objects.
//
public
size_t recycle_all_matches(void) {
    size_t count = 0;
    for (bp_match_t *m; (m = in_use_matches); ++count) {
        gc_list_remove(m);
        if (m->children && m->children != m->_children) delete (&m->children);
        gc_list_prepend(&unused_matches, m);
    }
    return count;
}

//
// Free all match objects in memory.
//
public
size_t free_all_matches(void) {
    size_t count = 0;
    recycle_all_matches();
    for (bp_match_t *m; (m = unused_matches); ++count) {
        gc_list_remove(m);
        delete (&m);
    }
    return count;
}

//
// Iterate over matches.
// Usage: for (bp_match_t *m = NULL; next_match(&m, ...); ) {...}
//
public
bool next_match(bp_match_t **m, const char *start, const char *end, bp_pat_t *pat, bp_pat_t *skip, bool ignorecase) {
    const char *volatile pos;
    if (*m) {
        pos = (*m)->end;
        // Make sure forward progress is occurring, even after zero-width matches. After a
        // zero-width match at the end of the text, `pos` goes past `end` to stop matching.
        if ((*m)->end == (*m)->start) pos = pos < end ? next_char(pos, end) : pos + 1;
        recycle_match(m);
    } else {
        pos = start;
    }

    if (!pat) {
        error_handler = default_error_handler;
        return false;
    }

    jmp_buf error_jump;
    match_ctx_t ctx = {
        .cache = &(cache_t){0},
        .error_jump = &error_jump,
        .start = start,
        .end = end,
        .ignorecase = ignorecase,
    };
    if (setjmp(error_jump) == 0) {
        *m = (pos <= end) ? _next_match(&ctx, pos, pat, skip) : NULL;
        cache_destroy(&ctx);
    } else {
        recycle_all_matches();
        cache_destroy(&ctx);
        *m = NULL;
        if (error_handler) error_handler(&error_message);

        if (error_message) {
            free(error_message);
            error_message = NULL;
        }
    }
    return *m != NULL;
}

//
// Helper function to track state while doing a depth-first search.
//
__attribute__((nonnull)) static bp_match_t *_get_numbered_capture(bp_match_t *m, int *n) {
    if (m->pat->type == BP_CAPTURE) return When(m->pat, BP_CAPTURE)->namelen == 0 && --(*n) == 0 ? m : NULL;
    if (m->pat->type == BP_REF) return NULL;

    if (m->children) {
        for (int i = 0; m->children[i]; i++) {
            bp_match_t *cap = _get_numbered_capture(m->children[i], n);
            if (cap) return cap;
        }
    }
    return NULL;
}

//
// Get a specific numbered pattern capture. Captures inside rules or other captures don't count.
//
public
bp_match_t *get_numbered_capture(bp_match_t *m, int n) { return n <= 0 ? m : _get_numbered_capture(m, &n); }

//
// Helper function for get_named_capture()
//
static bp_match_t *_get_named_capture(bp_match_t *m, const char *name, size_t namelen) {
    if (m->pat->type == BP_CAPTURE && When(m->pat, BP_CAPTURE)->name && When(m->pat, BP_CAPTURE)->namelen == namelen
        && strncmp(When(m->pat, BP_CAPTURE)->name, name, When(m->pat, BP_CAPTURE)->namelen) == 0)
        return m;

    if (m->pat->type == BP_CAPTURE || m->pat->type == BP_REF) return NULL;

    if (m->children) {
        for (int i = 0; m->children[i]; i++) {
            bp_match_t *cap = _get_named_capture(m->children[i], name, namelen);
            if (cap) return cap;
        }
    }
    return NULL;
}

//
// Get a capture with a specific name. Captures inside rules or other captures don't count.
//
public
bp_match_t *get_named_capture(bp_match_t *m, const char *name, ssize_t namelen) {
    return _get_named_capture(m, name, namelen < 0 ? strlen(name) : (size_t)namelen);
}

// vim: ts=4 sw=0 et cino=L2,l1,(0,W4,m1,\:0
