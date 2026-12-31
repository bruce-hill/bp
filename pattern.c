//
// pattern.c - Compile strings into BP pattern objects that can be matched against.
//
#include <ctype.h>
#include <err.h>
#include <setjmp.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/param.h>
#include <unistd.h>

#include "pattern.h"
#include "utf8.h"
#include "utils.h"

#define PatternWithBounds(_tag, _start, _end, _len_bounds, _ignorecase_len_bounds, ...)                                \
    allocate_pat((bp_pat_t){.type = _tag,                                                                              \
                            .start = _start,                                                                           \
                            .end = _end,                                                                               \
                            .len_bounds = {_len_bounds, _ignorecase_len_bounds},                                       \
                            .__tagged._tag = {__VA_ARGS__}})
// Create a pattern whose length bounds are the same whether or not case is ignored
#define Pattern(_tag, _start, _end, _min, _max, ...)                                                                   \
    PatternWithBounds(_tag, _start, _end, ((len_bounds_t){_min, _max}), ((len_bounds_t){_min, _max}), __VA_ARGS__)
// Create a pattern whose length depends on the patterns inside it. The length is unbounded
// until bp_resolve() sets the bounds, because they can depend on what a name refers to.
#define CompoundPattern(_tag, _start, _end, ...) Pattern(_tag, _start, _end, 0, -1, __VA_ARGS__)
#define BAD_CODEPOINT "There should be a valid hexadecimal codepoint in braces after the 'u', like '\\u{e9}'."
#define MIXED_RANGE "A range can't start with a byte and end with a codepoint, or the other way around."

static bp_pat_t *allocated_pats = NULL;

__attribute__((nonnull)) static bp_pat_t *bp_pattern_nl(const char *str, const char *end, bool allow_nl);
__attribute__((nonnull)) static bp_pat_t *bp_simplepattern(const char *str, const char *end);

// For error-handling purposes, use setjmp/longjmp to break out of deeply
// recursive function calls when a parse error occurs.
bool is_in_try_catch = false;
static jmp_buf err_jmp;
static maybe_pat_t parse_error = {.success = false};

#define __TRY_PATTERN__                                                                                                \
    bool was_in_try_catch = is_in_try_catch;                                                                           \
    if (!is_in_try_catch) {                                                                                            \
        is_in_try_catch = true;                                                                                        \
        if (setjmp(err_jmp)) {                                                                                         \
            is_in_try_catch = false;                                                                                   \
            return parse_error;                                                                                        \
        }                                                                                                              \
    }
#define __END_TRY_PATTERN__                                                                                            \
    if (!was_in_try_catch) is_in_try_catch = false;

static inline void parse_err(const char *start, const char *end, const char *msg) {
    if (!is_in_try_catch) {
        fprintf(stderr, "Parse error: %s\n%.*s\n", msg, (int)(end - start), start);
        exit(1);
    }
    parse_error.value.error.start = start;
    parse_error.value.error.end = end;
    parse_error.value.error.msg = msg;
    longjmp(err_jmp, 1);
}

//
// Allocate a new pattern for this file (ensuring it will be automatically
// freed when the file is freed)
//
public
bp_pat_t *allocate_pat(bp_pat_t pat) {
    static size_t next_pat_id = 1;
    bp_pat_t *allocated = new (bp_pat_t);
    *allocated = pat;
    allocated->home = &allocated_pats;
    allocated->next = allocated_pats;
    allocated->id = next_pat_id++;
    if (allocated_pats) allocated_pats->home = &allocated->next;
    allocated_pats = allocated;
    return allocated;
}

//
// Helper function to initialize a range object.
//
__attribute__((nonnull(1, 2, 5))) static bp_pat_t *new_range(const char *start, const char *end, size_t min,
                                                             ssize_t max, bp_pat_t *repeating, bp_pat_t *sep) {
    // These are the largest numbers that fit in a BP_REPEAT. A larger maximum has no limit.
    min = MIN(min, UINT32_MAX);
    if (max > INT32_MAX) max = -1;
    return CompoundPattern(BP_REPEAT, start, end, .min = min, .max = max, .repeat_pat = repeating, .sep = sep);
}

//
// Create a pattern for literal text. A null byte ends the text.
//
static bp_pat_t *string_pat(const char *start, const char *end, const char *text, size_t len) {
    len = strnlen(text, len);
    len_bounds_t len_bounds = {(uint32_t)len, (int32_t)len};
    bp_pat_t *pat = PatternWithBounds(BP_STRING, start, end, len_bounds, get_ignorecase_len_bounds(text, text + len),
                                      .string = strndup(text, len), .len = len);
    auto string = When(pat, BP_STRING);
    string->num_cases = (uint8_t)get_cases(text, text + len, string->first_cases);
    return pat;
}

//
// Create a pattern for a range of bytes or codepoints. The two kinds of range match the
// same text if the whole range is ASCII.
//
static bp_pat_t *char_range(const char *start, const char *end, uint32_t low, uint32_t high, bool is_bytes) {
    if (is_bytes || high <= 0x7F)
        return Pattern(BP_RANGE, start, end, 1, 1, .low = (unsigned char)low, .high = (unsigned char)high);
    return Pattern(BP_CODEPOINT_RANGE, start, end, (uint32_t)codepoint_len(low), codepoint_len(high), .low = low,
                   .high = high);
}

//
// Take a pattern and expand it into a chain of patterns if it's followed by
// any patterns (e.g. "`x `y"), otherwise return the original input.
//
__attribute__((nonnull)) static bp_pat_t *expand_chain(bp_pat_t *first, const char *end, bool allow_nl) {
    const char *str = after_spaces(first->end, allow_nl, end);
    bp_pat_t *second = bp_simplepattern(str, end);
    if (second == NULL) return first;
    second = expand_chain(second, end, allow_nl);
    return chain_together(first, second);
}

//
// Parse a reference to a capture in replacement text: @name, @{name}, @1 or @{1}. `str`
// points to the "@". The result's `end` is NULL if this isn't a reference.
//
public
capture_ref_t parse_capture_ref(const char *str, const char *end) {
    capture_ref_t ref = {0};
    ++str;
    bool has_braces = str < end && *str == '{';
    if (has_braces) ++str;

    if (str < end && isdigit((unsigned char)*str)) {
        for (; str < end && isdigit((unsigned char)*str); ++str)
            if (ref.number < 1000000) ref.number = ref.number * 10 + (*str - '0'); // Avoid overflow
    } else if (str < end && isalpha((unsigned char)*str)) {
        ref.name = str;
        str = after_name(str, end);
        ref.namelen = (size_t)(str - ref.name);
    } else {
        return ref;
    }

    if (!has_braces) ref.end = str;
    else if (str < end && *str == '}') ref.end = str + 1;
    return ref;
}

//
// Return whether `pat` has a capture with the given name, or any capture without a name if
// `namelen` is 0. Captures inside rules or other captures don't count, because
// get_named_capture() and get_numbered_capture() don't find them.
//
static bool has_capture(bp_pat_t *pat, const char *name, size_t namelen) {
    if (!pat) return false;
#define HAS(tag, field) has_capture(When(pat, tag)->field, name, namelen)
    switch (pat->type) {
    case BP_CAPTURE: {
        auto capture = When(pat, BP_CAPTURE);
        return capture->namelen == namelen && (namelen == 0 || strncmp(capture->name, name, namelen) == 0);
    }
    case BP_REPEAT: return HAS(BP_REPEAT, repeat_pat) || HAS(BP_REPEAT, sep);
    case BP_UPTO: return HAS(BP_UPTO, skip);
    case BP_OTHERWISE: return HAS(BP_OTHERWISE, first) || HAS(BP_OTHERWISE, second);
    case BP_CHAIN: return HAS(BP_CHAIN, first) || HAS(BP_CHAIN, second);
    case BP_MATCH: return HAS(BP_MATCH, pat) || (!When(pat, BP_MATCH)->is_negated && HAS(BP_MATCH, inner));
    case BP_BEFORE: return HAS(BP_BEFORE, pat);
    case BP_AFTER: return HAS(BP_AFTER, pat);
    case BP_REPLACE: return HAS(BP_REPLACE, pat);
    default: return false;
    }
#undef HAS
}

//
// Report an error if replacement text refers to a capture that `pat` doesn't have.
//
static void check_replacement(bp_pat_t *pat, const char *text, const char *end) {
    for (const char *str = text; str < end; ++str) {
        if (*str == '\\') {
            ++str;
            if (str < end && *str == 'u') {
                const char *after;
                unescapechar(str, &after, end);
                if (after == str) parse_err(str - 1, str + 1, BAD_CODEPOINT);
            }
        } else if (*str == '@') {
            capture_ref_t ref = parse_capture_ref(str, end);
            if (ref.end) {
                if ((ref.name || ref.number > 0) && !has_capture(pat, ref.name, ref.namelen))
                    parse_err(str, ref.end,
                              "The pattern doesn't have this capture. Use '\\@' for a literal '@', or '@{name}' if "
                              "there is text after the name.");
                str = ref.end - 1;
            } else if (str + 1 < end && str[1] == '{') {
                parse_err(str, str + 2,
                          "There should be a capture's name and a '}' here. Use '\\@' for a literal '@'.");
            }
        }
    }
}

//
// Match trailing => replacements
//
__attribute__((nonnull)) static bp_pat_t *expand_replacements(bp_pat_t *replace_pat, const char *end, bool allow_nl) {
    const char *str = replace_pat->end;
    while (matchstr(&str, "=>", allow_nl, end)) {
        if (!matchchar(&str, '"', allow_nl, end) && !matchchar(&str, '\'', allow_nl, end))
            parse_err(str - 2, str,
                      "There should be a quoted replacement after this '=>'. Use \"\" to delete the match.");
        char closequote = str[-1];
        const char *repstr = str;
        for (; str < end && *str != closequote; str = next_char(str, end)) {
            if (*str == '\\') {
                if (!str[1] || str[1] == '\n')
                    parse_err(str, str + 1, "There should be an escape sequence after this backslash.");
                str = next_char(str, end);
            }
        }
        size_t replen = (size_t)(str - repstr);
        if (!matchchar(&str, closequote, true, end)) parse_err(repstr, str, "Unterminated replacement string.");
        check_replacement(replace_pat, repstr, repstr + replen);

        replace_pat =
            CompoundPattern(BP_REPLACE, replace_pat->start, str, .pat = replace_pat, .text = repstr, .len = replen);
    }
    return replace_pat;
}

//
// Take a pattern and parse any "=>" replacements and then expand it into a
// chain of choices if it's followed by any "/"-separated patterns (e.g.
// "`x/`y"), otherwise return the original input.
//
__attribute__((nonnull)) static bp_pat_t *expand_choices(bp_pat_t *first, const char *end, bool allow_nl) {
    first = expand_chain(first, end, allow_nl);
    first = expand_replacements(first, end, allow_nl);
    const char *str = first->end;
    if (!matchchar(&str, '/', allow_nl, end)) return first;
    str = after_spaces(str, allow_nl, end);
    bp_pat_t *second = bp_simplepattern(str, end);
    if (!second) parse_err(str, str, "There should be a pattern here after a '/'");
    second = expand_choices(second, end, allow_nl);
    return either_pat(first, second);
}

//
// Given two patterns, return a new pattern for the first pattern followed by
// the second. If either pattern is NULL, return the other.
//
public
bp_pat_t *chain_together(bp_pat_t *first, bp_pat_t *second) {
    if (first == NULL) return second;
    if (second == NULL) return first;

    if (first->type == BP_STRING && first->len_bounds[false].max == 0) return second;
    if (second->type == BP_STRING && second->len_bounds[false].max == 0) return first;

    return CompoundPattern(BP_CHAIN, first->start, second->end, .first = first, .second = second);
}

//
// Given two patterns, return a new pattern for matching either the first
// pattern or the second. If either pattern is NULL, return the other.
//
public
bp_pat_t *either_pat(bp_pat_t *first, bp_pat_t *second) {
    if (first == NULL) return second;
    if (second == NULL) return first;
    return CompoundPattern(BP_OTHERWISE, first->start, second->end, .first = first, .second = second);
}

//
// Parse a definition
//
__attribute__((nonnull)) static bp_pat_t *_bp_definition(const char *start, const char *end) {
    if (start >= end || !(isalpha(*start) || *start == '_')) return NULL;
    const char *str = after_name(start, end);
    size_t namelen = (size_t)(str - start);
    if (!matchchar(&str, ':', false, end)) return NULL;
    bp_pat_t *def = bp_pattern_nl(str, end, false);
    if (!def) parse_err(str, end, "Could not parse this definition.");
    str = def->end;
    (void)matchchar(&str, ';', false, end); // Optional semicolon
    bp_pat_t *next_def = _bp_definition(after_spaces(str, true, end), end);
    return Pattern(BP_DEFINITIONS, start, next_def ? next_def->end : str, 0, -1, .name = start, .namelen = namelen,
                   .meaning = def, .next_def = next_def);
}

//
// Compile a string of BP code into a BP pattern object.
//
__attribute__((nonnull)) static bp_pat_t *_bp_simplepattern(const char *str, const char *end) {
    str = after_spaces(str, false, end);
    if (str >= end || !*str) return NULL;
    const char *start = str;
    char c = *str;
    str = next_char(str, end);
    switch (c) {
    // Any char (dot)
    case '.': {
        // As a special case, 3+ dots is parsed as a series of "any char" followed by a single "upto"
        // In other words, `...foo` parses as `(.)(..foo)` instead of `(..(.)) (foo)`
        // This is so that `...` can mean "at least one character upto" instead of "upto any character",
        // which is tautologically the same as matching any single character.
        if (*str == '.' && (str + 1 >= end || str[1] != '.')) { // ".."
            str = next_char(str, end);
            bp_pat_t *skip = NULL;
            const char *after = str;
            // `.. => "x"` is a replacement, not `..=`:
            bool only_skip = !matchstr(&after, "=>", false, end) && matchchar(&str, '=', false, end);
            if (only_skip || matchchar(&str, '%', false, end)) {
                skip = _bp_simplepattern(str, end);
                if (!skip) parse_err(str, str, "There should be a pattern here after the '..%' or '..='.");
                str = skip->end;
            }
            // The target is filled in later by assign_targets()
            return Pattern(BP_UPTO, start, str, 0, -1, .skip = skip, .only_skip = only_skip);
        } else {
            return Pattern(BP_ANYCHAR, start, str, 1, UTF8_MAXCHARLEN);
        }
    }
    // Char literals
    case '`': {
        bp_pat_t *all = NULL;
        do { // Comma-separated items:
            if (str >= end || !*str || *str == '\n')
                parse_err(str, str, "There should be a character here after the '`'");

            const char *c1_loc = str;
            str = next_char(c1_loc, end);
            if (*str == '-') { // Range
                const char *c2_loc = str + 1;
                if (c2_loc >= end || !*c2_loc || *c2_loc == '\n')
                    parse_err(c2_loc, c2_loc, "There should be a character here to complete the character range.");
                const char *c1_end = str, *range_start = start == c1_loc - 1 ? start : c1_loc;
                str = next_char(c2_loc, end);
                // Invalid bytes can only be in a range with other single bytes:
                bool is_bytes = c1_end == c1_loc + 1 && str == c2_loc + 1;
                uint32_t low = is_bytes ? (unsigned char)*c1_loc : get_codepoint(c1_loc, c1_end);
                uint32_t high = is_bytes ? (unsigned char)*c2_loc : get_codepoint(c2_loc, str);
                if (low == (uint32_t)-1 || high == (uint32_t)-1) parse_err(range_start, str, MIXED_RANGE);
                if (low > high) { // Swap order
                    uint32_t tmp = low;
                    low = high;
                    high = tmp;
                }
                bp_pat_t *pat = char_range(range_start, str, low, high, is_bytes);
                all = either_pat(all, pat);
            } else {
                all = either_pat(all, string_pat(start, str, c1_loc, (size_t)(str - c1_loc)));
            }
        } while (*str++ == ',');

        return all;
    }
    // Escapes
    case '\\': {
        if (!*str || *str == '\n') parse_err(str, str, "There should be an escape sequence here after this backslash.");

        switch (*str) {
        case 'b': // This means a word boundary in regex, but a backspace in C
            parse_err(start, str + 1, "Use '|' to match a word boundary or '\\x08' to match a backspace.");
        default: break;
        }

        const char *opstart = str;
        uint32_t low = unescapechar(str, &str, end);
        if (str == opstart)
            parse_err(start, str + 1, *str == 'u' ? BAD_CODEPOINT : "This isn't a valid escape sequence.");
        uint32_t high = low;
        bool is_bytes = *opstart != 'u';
        if (*str == '-') { // Escape range (e.g. \x00-xFF)
            ++str;
            // A range can end with a backslash, but `\x00-\xFF` is probably a mistake:
            if (str + 1 < end && *str == '\\' && isalnum((unsigned char)str[1]))
                parse_err(
                    str, str + 1,
                    "The end of a range doesn't need a backslash. Remove it, like '\\x00-xFF' or '\\u{3b1}-u{3c9}'.");
            if (*str == 'b') parse_err(start, str + 1, "Use 'x08' to end this range with a backspace.");
            const char *seqstart = str;
            high = unescapechar(str, &str, end);
            if (str == seqstart)
                parse_err(seqstart, next_char(str, end),
                          *str == 'u' ? BAD_CODEPOINT
                                      : "The end of this range should be an escape sequence without a backslash, like "
                                        "'xFF' or 'u{e9}'.");
            if (high < low) parse_err(start, str, "Escape ranges should be low-to-high, but this is high-to-low.");
            // An ASCII character is the same as a byte and as a codepoint, so it can start either kind of range:
            if (low > 0x7F && is_bytes != (*seqstart != 'u')) parse_err(start, str, MIXED_RANGE);
            is_bytes = *seqstart != 'u';
        }
        return char_range(start, str, low, high, is_bytes);
    }
    // Word boundary
    case '|': {
        return Pattern(BP_WORD_BOUNDARY, start, str, 0, 0);
    }
    // String literal
    case '"':
    case '\'': {
        char *litstart = (char *)str;
        while (str < end && *str != c)
            str = next_char(str, end);
        if (str >= end) parse_err(start, end, "This string needs a closing quote.");
        size_t len = (size_t)(str - litstart);
        str = next_char(str, end);
        return string_pat(start, str, litstart, len);
    }
    // Not <pat>
    case '!': {
        bp_pat_t *p = bp_simplepattern(str, end);
        if (!p) parse_err(str, str, "There should be a pattern after this '!'");
        return Pattern(BP_NOT, start, p->end, 0, 0, .pat = p);
    }
    // Number of repetitions: <N>(-<N> / - / + / "")
    case '0':
    case '1':
    case '2':
    case '3':
    case '4':
    case '5':
    case '6':
    case '7':
    case '8':
    case '9': {
        size_t min = 0;
        ssize_t max = -1;
        --str;
        long n1 = strtol(str, (char **)&str, 10);
        if (matchchar(&str, '-', false, end)) {
            str = after_spaces(str, false, end);
            const char *numstart = str;
            long n2 = strtol(str, (char **)&str, 10);
            if (str == numstart) min = 0, max = (ssize_t)n1;
            else min = (size_t)n1, max = (ssize_t)n2;
        } else if (matchchar(&str, '+', false, end)) {
            min = (size_t)n1, max = -1;
        } else {
            min = (size_t)n1, max = (ssize_t)n1;
        }
        bp_pat_t *repeating = _bp_simplepattern(str, end);
        if (!repeating) parse_err(str, str, "There should be a pattern after this repetition count.");
        str = repeating->end;
        bp_pat_t *sep = NULL;
        if (matchchar(&str, '%', false, end)) {
            sep = _bp_simplepattern(str, end);
            if (!sep) parse_err(str, str, "There should be a separator pattern after this '%%'");
            str = sep->end;
        } else {
            str = repeating->end;
        }
        return new_range(start, str, min, max, repeating, sep);
    }
    // Lookbehind
    case '<': {
        bp_pat_t *behind = bp_simplepattern(str, end);
        if (!behind) parse_err(str, str, "There should be a pattern after this '<'");
        return Pattern(BP_AFTER, start, behind->end, 0, 0, .pat = behind);
    }
    // Lookahead
    case '>': {
        bp_pat_t *ahead = bp_simplepattern(str, end);
        if (!ahead) parse_err(str, str, "There should be a pattern after this '>'");
        return Pattern(BP_BEFORE, start, ahead->end, 0, 0, .pat = ahead);
    }
    // Parentheses
    case '(': {
        bp_pat_t *pat = bp_pattern_nl(str, end, true);
        if (!pat) parse_err(str, str, "There should be a valid pattern after this parenthesis.");
        str = pat->end;
        if (!matchchar(&str, ')', true, end)) parse_err(str, str, "Missing paren: )");
        pat->start = start;
        pat->end = str;
        return pat;
    }
    // Square brackets
    case '[': {
        bp_pat_t *maybe = bp_pattern_nl(str, end, true);
        if (!maybe) parse_err(str, str, "There should be a valid pattern after this square bracket.");
        str = maybe->end;
        if (!matchchar(&str, ']', true, end)) parse_err(str, str, "There should be a closing ']' here.");
        return new_range(start, str, 0, 1, maybe, NULL);
    }
    // Repeating
    case '*':
    case '+': {
        size_t min = (size_t)(c == '*' ? 0 : 1);
        bp_pat_t *repeating = _bp_simplepattern(str, end);
        if (!repeating) parse_err(str, str, "There should be a valid pattern to repeat here");
        str = repeating->end;
        bp_pat_t *sep = NULL;
        if (matchchar(&str, '%', false, end)) {
            sep = _bp_simplepattern(str, end);
            if (!sep) parse_err(str, str, "There should be a separator pattern after the '%%' here.");
            str = sep->end;
        }
        return new_range(start, str, min, -1, repeating, sep);
    }
    // Capture or backreference
    case '@': {
        const char *name = NULL;
        size_t namelen = 0;
        if (str < end && isalpha((unsigned char)*str)) {
            name = str;
            str = after_name(str, end);
            namelen = (size_t)(str - name);
        }

        const char *after = str;
        bool is_capture = !matchstr(&after, "=>", false, end) && matchchar(&after, '=', false, end);
        if (!is_capture) {
            if (!name)
                parse_err(start, str, "There should be a name or a '=' after this '@'. Use @=pattern to capture text.");
            if (matchchar(&after, ':', false, end)) parse_err(start, after, "Use @name=pattern to capture text.");
            return Pattern(BP_BACKREF, start, str, 0, -1, .name = name, .len = (uint32_t)namelen);
        }

        bp_pat_t *pat = bp_simplepattern(after, end);
        if (!pat) parse_err(after, after, "There should be a valid pattern here to capture after the '='.");

        return CompoundPattern(BP_CAPTURE, start, pat->end, .pat = pat, .name = name, .namelen = (uint16_t)namelen);
    }
    // Start of file/line
    case '^': {
        if (*str == '^') return Pattern(BP_START_OF_FILE, start, ++str, 0, 0);
        return Pattern(BP_START_OF_LINE, start, str, 0, 0);
    }
    // End of file/line:
    case '$': {
        if (*str == '$') return Pattern(BP_END_OF_FILE, start, ++str, 0, 0);
        return Pattern(BP_END_OF_LINE, start, str, 0, 0);
    }
    default: {
        bp_pat_t *def = _bp_definition(start, end);
        if (def) return def;
        // Reference
        if (!isalpha(c) && c != '_') return NULL;
        str = after_name(start, end);
        size_t namelen = (size_t)(str - start);
        return Pattern(BP_REF, start, str, 0, -1, .name = start, .len = namelen);
    }
    }
}

//
// Return whether a chain was written in parentheses. The parser extends the source
// range of a parenthesized pattern to include the parentheses.
//
static inline bool is_parenthesized_chain(bp_pat_t *pat) { return pat->end != When(pat, BP_CHAIN)->second->end; }

//
// Add a pattern to the end of a chain. Chains nest to the right, so definitions
// and backreferences in `first` are visible in `rest`. Parenthesized chains are
// kept intact.
//
static bp_pat_t *append_to_chain(bp_pat_t *first, bp_pat_t *rest) {
    if (rest && first->type == BP_CHAIN && !is_parenthesized_chain(first)) {
        auto chain = When(first, BP_CHAIN);
        return chain_together(chain->first, append_to_chain(chain->second, rest));
    }
    return chain_together(first, rest);
}

//
// Set the target of each ".." in `pat` to the pattern that follows the "..".
// `next` is the pattern that follows `pat`, or NULL if there is none. A ".." without
// a target stops at the end of the line. Targets are shared with the rest of the
// pattern, so match() can tell when a target is also the next pattern to match.
//
static void assign_targets(bp_pat_t *pat, bp_pat_t *next) {
    if (!pat) return;
    switch (pat->type) {
    case BP_UPTO:
        When(pat, BP_UPTO)->target = next;
        assign_targets(When(pat, BP_UPTO)->skip, NULL);
        break;
    case BP_CHAIN: {
        auto chain = When(pat, BP_CHAIN);
        bp_pat_t *after_first = chain->second;
        if (after_first->type == BP_CHAIN && !is_parenthesized_chain(after_first)) {
            // Definitions are only in scope inside their chain, so keep that chain whole:
            bp_pat_t *element = When(after_first, BP_CHAIN)->first;
            if (element->type != BP_DEFINITIONS) after_first = element;
        }
        assign_targets(chain->first, after_first);
        assign_targets(chain->second, next);
        break;
    }
    case BP_OTHERWISE:
        assign_targets(When(pat, BP_OTHERWISE)->first, next);
        assign_targets(When(pat, BP_OTHERWISE)->second, next);
        break;
    case BP_CAPTURE: assign_targets(When(pat, BP_CAPTURE)->pat, next); break;
    case BP_REPLACE: assign_targets(When(pat, BP_REPLACE)->pat, next); break;
    case BP_MATCH:
        assign_targets(When(pat, BP_MATCH)->pat, next);
        assign_targets(When(pat, BP_MATCH)->inner, NULL);
        break;
    case BP_REPEAT: {
        auto repeat = When(pat, BP_REPEAT);
        bool is_optional = repeat->min == 0 && repeat->max == 1;
        assign_targets(repeat->repeat_pat, is_optional ? next : NULL);
        assign_targets(repeat->sep, NULL);
        break;
    }
    case BP_NOT: assign_targets(When(pat, BP_NOT)->pat, NULL); break;
    case BP_BEFORE: assign_targets(When(pat, BP_BEFORE)->pat, NULL); break;
    case BP_AFTER: assign_targets(When(pat, BP_AFTER)->pat, NULL); break;
    case BP_DEFINITIONS:
        // A rule's meaning doesn't depend on where the rule is used:
        assign_targets(When(pat, BP_DEFINITIONS)->meaning, NULL);
        assign_targets(When(pat, BP_DEFINITIONS)->next_def, NULL);
        break;
    default: break;
    }
}

//
// Parse literal text with `{...}` interpolations. Each interpolation is a
// complete pattern, so `a{"b" / "c"}d` parses as `"a" ("b" / "c") "d"`.
//
__attribute__((nonnull)) static bp_pat_t *_bp_stringpattern(const char *str, const char *end) {
    const char *start = str;
    while (str < end && *str != '{')
        str = next_char(str, end);
    size_t len = (size_t)(str - start);
    bp_pat_t *literal = len > 0 ? string_pat(start, str, start, len) : NULL;
    if (str >= end) return literal;

    str = after_spaces(str + 1, true, end);
    bp_pat_t *interp = (str < end && *str != '}') ? bp_pattern_nl(str, end, true) : NULL;
    if (interp) str = after_spaces(interp->end, true, end);
    else interp = string_pat(str, str, "", 0);

    // The last interpolation doesn't need a closing brace:
    if (str < end && *str++ != '}')
        parse_err(str - 1, end, "This part of the pattern couldn't be parsed. Fix it or add a '}' before it.");

    bp_pat_t *rest = _bp_stringpattern(str, end);
    if (!literal && !rest) return interp;

    bp_pat_t *pat = chain_together(literal, append_to_chain(interp, rest));
    // Include the braces in the source range of a chain with more than one part. Definitions
    // aren't part of a match, so the chain after them needs the same range:
    for (bp_pat_t *chain = pat; chain->type == BP_CHAIN; chain = When(chain, BP_CHAIN)->second) {
        chain->start = start;
        chain->end = end;
        if (When(chain, BP_CHAIN)->first->type != BP_DEFINITIONS) break;
    }
    return pat;
}

//
// Compile a string pattern: literal text that can contain `{...}` interpolations.
//
public
maybe_pat_t bp_stringpattern(const char *str, const char *volatile end) {
    __TRY_PATTERN__
    if (!end) end = str + strlen(str);
    bp_pat_t *pat = _bp_stringpattern(str, end);
    assign_targets(pat, NULL);
    __END_TRY_PATTERN__
    return (maybe_pat_t){.success = true, .value.pat = pat};
}

//
// Wrapper for _bp_simplepattern() that expands any postfix operators (~, !~).
// These operators are left-associative: `a ~ b ~ c` parses as `(a ~ b) ~ c`.
//
// The operands of repetitions and ".." use _bp_simplepattern(), so `+a % b ~ c` parses as
// `(+a % b) ~ c`. The operands of `!`, `<`, `>` and `@` use this function, so `!a ~ b`
// parses as `!(a ~ b)`.
//
static bp_pat_t *bp_simplepattern(const char *str, const char *end) {
    const char *start = str;
    bp_pat_t *pat = _bp_simplepattern(str, end);
    if (pat == NULL) return pat;
    str = pat->end;

    // Expand postfix operators (if any)
    while (str < end) {
        bool is_negated = matchstr(&str, "!~", false, end);
        if (!is_negated && !matchchar(&str, '~', false, end)) break;

        bp_pat_t *first = pat;
        bp_pat_t *second = _bp_simplepattern(str, end);
        if (!second) parse_err(str, str, "There should be a valid pattern here");

        pat = CompoundPattern(BP_MATCH, start, second->end, .pat = first, .inner = second, .is_negated = is_negated);
        str = pat->end;
    }

    return pat;
}

//
// Return length bounds that fit in a len_bounds_t. A `max` that is too large becomes -1.
//
static len_bounds_t clamp_len_bounds(uint64_t min, int64_t max) {
    return (len_bounds_t){.min = (uint32_t)MIN(min, UINT32_MAX), .max = max > INT32_MAX ? -1 : (int32_t)max};
}

//
// Set the length bounds of a CompoundPattern() from the bounds of the patterns inside it.
// Other patterns already have the right bounds.
//
static void set_len_bounds(bp_pat_t *pat) {
    for (int ignorecase = 0; ignorecase <= 1; ignorecase++) {
        len_bounds_t *bounds = &pat->len_bounds[ignorecase];
        switch (pat->type) {
        case BP_REPEAT: {
            auto repeat = When(pat, BP_REPEAT);
            len_bounds_t repeating = repeat->repeat_pat->len_bounds[ignorecase];
            len_bounds_t sep = repeat->sep ? repeat->sep->len_bounds[ignorecase] : (len_bounds_t){0, 0};
            int64_t min = repeat->min, max = repeat->max;
            bool is_unbounded = max == -1 || repeating.max == -1 || (max > 1 && sep.max == -1);
            *bounds = clamp_len_bounds((uint64_t)min * repeating.min + (uint64_t)(min > 0 ? min - 1 : 0) * sep.min,
                                       is_unbounded ? -1 : max * repeating.max + (max > 0 ? max - 1 : 0) * sep.max);
            break;
        }
        case BP_CHAIN: {
            len_bounds_t first = When(pat, BP_CHAIN)->first->len_bounds[ignorecase];
            len_bounds_t second = When(pat, BP_CHAIN)->second->len_bounds[ignorecase];
            bool is_unbounded = first.max == -1 || second.max == -1;
            *bounds =
                clamp_len_bounds((uint64_t)first.min + second.min, is_unbounded ? -1 : (int64_t)first.max + second.max);
            break;
        }
        case BP_OTHERWISE: {
            len_bounds_t first = When(pat, BP_OTHERWISE)->first->len_bounds[ignorecase];
            len_bounds_t second = When(pat, BP_OTHERWISE)->second->len_bounds[ignorecase];
            bool is_unbounded = first.max == -1 || second.max == -1;
            *bounds = (len_bounds_t){MIN(first.min, second.min), is_unbounded ? -1 : MAX(first.max, second.max)};
            break;
        }
        case BP_MATCH: *bounds = When(pat, BP_MATCH)->pat->len_bounds[ignorecase]; break;
        case BP_REPLACE: *bounds = When(pat, BP_REPLACE)->pat->len_bounds[ignorecase]; break;
        case BP_CAPTURE: *bounds = When(pat, BP_CAPTURE)->pat->len_bounds[ignorecase]; break;
        default: return;
        }
    }
}

//
// Given a pattern and a replacement string, compile the two into a BP
// replace pattern.
//
public
maybe_pat_t bp_replacement(bp_pat_t *replacepat, const char *replacement, const char *volatile end) {
    const char *volatile p = replacement;
    if (!end) end = replacement + strlen(replacement);
    __TRY_PATTERN__
    for (; p < end; p++) {
        if (*p == '\\') {
            if (!p[1] || p[1] == '\n')
                parse_err(p, p, "There should be an escape sequence or pattern here after this backslash.");
            ++p;
        }
    }
    check_replacement(replacepat, replacement, end);
    __END_TRY_PATTERN__
    size_t rlen = (size_t)(p - replacement);
    char *rcpy = new (char[rlen + 1]);
    memcpy(rcpy, replacement, rlen);
    bp_pat_t *pat = CompoundPattern(BP_REPLACE, replacepat->start, replacepat->end, .pat = replacepat, .text = rcpy,
                                    .len = rlen, .owns_text = true);
    set_len_bounds(pat); // `replacepat` might already be resolved
    return (maybe_pat_t){.success = true, .value.pat = pat};
}

static bp_pat_t *bp_pattern_nl(const char *str, const char *end, bool allow_nl) {
    str = after_spaces(str, allow_nl, end);
    bp_pat_t *pat = bp_simplepattern(str, end);
    if (pat != NULL) return expand_choices(pat, end, allow_nl);
    if (matchstr(&str, "=>", allow_nl, end))
        parse_err(str - 2, str, "There should be a pattern before this '=>'. Use \"\" to match an empty string.");
    return NULL;
}

//
// Compile a string representing a BP pattern into a pattern object.
//
public
maybe_pat_t bp_pattern(const char *str, const char *volatile end) {
    if (!end) end = str + strlen(str);
    str = after_spaces(str, true, end);
    __TRY_PATTERN__
    bp_pat_t *ret = bp_pattern_nl(str, end, false);
    __END_TRY_PATTERN__
    if (ret && after_spaces(ret->end, true, end) < end) {
        return (maybe_pat_t){.success = false,
                             .value.error.start = ret->end,
                             .value.error.end = end,
                             .value.error.msg = "Failed to parse this part of the pattern"};
    } else if (ret) {
        assign_targets(ret, NULL);
        return (maybe_pat_t){.success = true, .value.pat = ret};
    } else {
        return (maybe_pat_t){.success = false,
                             .value.error.start = str,
                             .value.error.end = end,
                             .value.error.msg = "Failed to parse this pattern"};
    }
}

// A scope that bp_resolve() searches for names. Either `defs` or `chain` is non-NULL.
typedef struct scope_s {
    struct scope_s *parent;
    bp_pat_t *defs; // Definitions, or a chain of definitions from several grammar files
    bp_pat_t *chain; // A chain whose first pattern can capture names for the rest of the chain
} scope_t;

//
// Find a definition by name. Later grammar files take priority over earlier ones.
//
static bp_pat_t *find_definition(bp_pat_t *defs, const char *name, size_t namelen) {
    while (defs != NULL) {
        if (defs->type == BP_CHAIN) {
            bp_pat_t *found = find_definition(When(defs, BP_CHAIN)->second, name, namelen);
            if (found) return found;
            defs = When(defs, BP_CHAIN)->first;
        } else if (defs->type == BP_DEFINITIONS) {
            auto def = When(defs, BP_DEFINITIONS);
            if (namelen == def->namelen && strncmp(def->name, name, namelen) == 0) return defs;
            defs = def->next_def;
        } else {
            parse_err(defs->start, defs->end, "A grammar can only contain definitions. Write this as `name: pattern`.");
        }
    }
    return NULL;
}

//
// Return whether every match of `pat` is a capture that the backreference `ref` can
// refer to.
//
static bool captures_name(bp_pat_t *pat, bp_pat_t *ref) {
    switch (pat->type) {
    case BP_CAPTURE: {
        auto capture = When(pat, BP_CAPTURE);
        auto backref = When(ref, BP_BACKREF);
        return capture->namelen == backref->len && strncmp(capture->name, backref->name, backref->len) == 0;
    }
    case BP_OTHERWISE: {
        bool first = captures_name(When(pat, BP_OTHERWISE)->first, ref);
        bool second = captures_name(When(pat, BP_OTHERWISE)->second, ref);
        if (first != second)
            parse_err(ref->start, ref->end,
                      "Only some branches of a choice capture this name. Capture the name in every branch.");
        return first;
    }
    case BP_CHAIN: {
        // The match of a chain that starts with definitions is the match of the rest of the chain.
        auto chain = When(pat, BP_CHAIN);
        return chain->first->type == BP_DEFINITIONS && captures_name(chain->second, ref);
    }
    default: return false;
    }
}

//
// Resolve each name in `pat` to a rule or a capture. Names are lexically scoped. The
// names in a rule are resolved in the rule's own scope when the first reference to the
// rule is resolved, so a rule that isn't used can contain unknown names.
//
// This also sets the length bounds of each CompoundPattern().
//
static void resolve_names(bp_pat_t *pat, scope_t *scope) {
    if (!pat) return;
    switch (pat->type) {
    case BP_REF: {
        auto ref = When(pat, BP_REF);
        bp_pat_t *found = NULL;
        for (; scope; scope = scope->parent) {
            if (scope->defs) found = find_definition(scope->defs, ref->name, ref->len);
            if (found) break;
        }
        if (!found) {
            const char_set_t *set = find_char_set(ref->name, ref->len);
            len_bounds_t bounds;
            // If the name is built in, turn the reference into the pattern that it refers to:
            if (set) {
                pat->type = BP_CHAR_SET;
                When(pat, BP_CHAR_SET)->set = set;
                bounds = (len_bounds_t){1, UTF8_MAXCHARLEN};
            } else if (ref->len == strlen("nodent") && strncmp(ref->name, "nodent", ref->len) == 0) {
                pat->type = BP_NODENT;
                bounds = (len_bounds_t){1, -1};
            } else if (ref->len == strlen("curdent") && strncmp(ref->name, "curdent", ref->len) == 0) {
                pat->type = BP_CURDENT;
                bounds = (len_bounds_t){0, 0};
            } else {
                parse_err(pat->start, pat->end,
                          "There is no rule with this name here. Check the spelling, define the rule, or use @name for "
                          "a capture.");
            }
            pat->len_bounds[false] = pat->len_bounds[true] = bounds;
            break;
        }

        auto def = When(found, BP_DEFINITIONS);
        ref->meaning = def->meaning;
        if (!def->is_resolved) {
            def->is_resolved = true;
            resolve_names(def->meaning, scope);
        }
        break;
    }
    case BP_BACKREF: {
        while (scope && !(scope->chain && captures_name(When(scope->chain, BP_CHAIN)->first, pat)))
            scope = scope->parent;
        if (!scope)
            parse_err(
                pat->start, pat->end,
                "There is no capture with this name earlier in this sequence. To capture a rule's match, use @=rule.");
        When(pat, BP_BACKREF)->chain = scope->chain;
        When(scope->chain, BP_CHAIN)->has_backref = true;
        break;
    }
    case BP_DEFINITIONS:
        resolve_names(When(pat, BP_DEFINITIONS)->meaning, &(scope_t){.parent = scope, .defs = pat});
        break;
    case BP_CHAIN: {
        auto chain = When(pat, BP_CHAIN);
        if (chain->first->type == BP_DEFINITIONS) {
            resolve_names(chain->second, &(scope_t){.parent = scope, .defs = chain->first});
        } else {
            resolve_names(chain->first, scope);
            resolve_names(chain->second, &(scope_t){.parent = scope, .chain = pat});
        }
        break;
    }
    // The target of a ".." is resolved as part of the chain that contains the target:
    case BP_UPTO: resolve_names(When(pat, BP_UPTO)->skip, scope); break;
    case BP_REPEAT:
        resolve_names(When(pat, BP_REPEAT)->repeat_pat, scope);
        resolve_names(When(pat, BP_REPEAT)->sep, scope);
        break;
    case BP_OTHERWISE:
        resolve_names(When(pat, BP_OTHERWISE)->first, scope);
        resolve_names(When(pat, BP_OTHERWISE)->second, scope);
        break;
    case BP_MATCH:
        resolve_names(When(pat, BP_MATCH)->pat, scope);
        resolve_names(When(pat, BP_MATCH)->inner, scope);
        break;
    case BP_REPLACE: resolve_names(When(pat, BP_REPLACE)->pat, scope); break;
    case BP_CAPTURE: resolve_names(When(pat, BP_CAPTURE)->pat, scope); break;
    case BP_NOT: resolve_names(When(pat, BP_NOT)->pat, scope); break;
    case BP_BEFORE: resolve_names(When(pat, BP_BEFORE)->pat, scope); break;
    case BP_AFTER: resolve_names(When(pat, BP_AFTER)->pat, scope); break;
    default: break;
    }
    set_len_bounds(pat);
}

//
// Resolve the names in a pattern. This must be called once before the pattern is
// matched. `defs` holds the definitions from grammar files. The pattern refers to
// `defs`, so `defs` must not be freed before the pattern is.
//
public
maybe_pat_t bp_resolve(bp_pat_t *pat, bp_pat_t *defs) {
    __TRY_PATTERN__
    resolve_names(pat, defs ? &(scope_t){.defs = defs} : NULL);
    __END_TRY_PATTERN__
    return (maybe_pat_t){.success = true, .value.pat = pat};
}

public
void free_all_pats(void) {
    while (allocated_pats) {
        bp_pat_t *tofree = allocated_pats;
        delete_pat(&tofree, false);
    }
}

public
void delete_pat(bp_pat_t **at_pat, bool recursive) {
    bp_pat_t *pat = *at_pat;
    if (!pat) return;

#define T(tag, ...)                                                                                                    \
    case tag: {                                                                                                        \
        auto _data = When(pat, tag);                                                                                   \
        __VA_ARGS__;                                                                                                   \
        break;                                                                                                         \
    }
#define F(field) delete_pat(&_data->field, true)
    if (recursive) {
        switch (pat->type) {
            T(BP_DEFINITIONS, F(meaning), F(next_def))
            T(BP_REPEAT, F(sep), F(repeat_pat))
            T(BP_CHAIN, F(first), F(second))
            // An upto's target is owned by the pattern that follows the upto:
            T(BP_UPTO, F(skip))
            T(BP_OTHERWISE, F(first), F(second))
            T(BP_MATCH, F(pat), F(inner))
            T(BP_REPLACE, F(pat))
            T(BP_CAPTURE, F(pat))
            T(BP_NOT, F(pat))
            T(BP_AFTER, F(pat))
            T(BP_BEFORE, F(pat))
        default: break;
        }
    }
#undef F
#undef T

    if (pat->type == BP_STRING) {
        auto string = When(pat, BP_STRING);
        free((char *)string->string);
        string->string = NULL;
    } else if (pat->type == BP_REPLACE) {
        auto replace = When(pat, BP_REPLACE);
        if (replace->owns_text) free((char *)replace->text);
        replace->text = NULL;
    }

    if (pat->home) *(pat->home) = pat->next;
    if (pat->next) pat->next->home = pat->home;
    delete (at_pat);
}

int fprint_pattern(FILE *stream, bp_pat_t *pat) {
    if (!pat) return fputs("(null)", stream);
    switch (pat->type) {
#define CASE(name, ...)                                                                                                \
    case BP_##name: {                                                                                                  \
        __auto_type data = pat->__tagged.BP_##name;                                                                    \
        (void)data;                                                                                                    \
        int _printed = fputs(#name, stream);                                                                           \
        __VA_ARGS__;                                                                                                   \
        return _printed;                                                                                               \
    }
#define FMT(...) _printed += fprintf(stream, __VA_ARGS__)
#define PAT(p) _printed += fprint_pattern(stream, p)
        CASE(ERROR)
        CASE(ANYCHAR)
        CASE(CHAR_SET, FMT("(%s)", data.set->name))
        CASE(STRING, FMT("(\"%s\")", data.string))
        CASE(RANGE, FMT("('%c'-'%c')", data.low, data.high))
        CASE(CODEPOINT_RANGE, FMT("(U+%04X-U+%04X)", data.low, data.high))
        CASE(NOT, FMT("("); PAT(data.pat); FMT(")"))
        CASE(UPTO, FMT("("); PAT(data.target); FMT(data.only_skip ? ", only=" : ", skip="); PAT(data.skip); FMT(")"))
        CASE(REPEAT, FMT("(%zu-%zd, ", data.min, data.max); PAT(data.repeat_pat); FMT(", sep="); PAT(data.sep); FMT(")"))
        CASE(BEFORE, FMT("("); PAT(data.pat); FMT(")"))
        CASE(AFTER, FMT("("); PAT(data.pat); FMT(")"))
        CASE(CAPTURE, FMT("("); PAT(data.pat); FMT(", name=%.*s)", (int)data.namelen, data.name))
        CASE(OTHERWISE, FMT("("); PAT(data.first); FMT(", "); PAT(data.second); FMT(")"))
        CASE(CHAIN, FMT("("); PAT(data.first); FMT(", "); PAT(data.second); FMT(")"))
        CASE(MATCH, FMT("("); PAT(data.pat); FMT(data.is_negated ? ", without=" : ", with="); PAT(data.inner); FMT(")"))
        CASE(REPLACE, FMT("("); PAT(data.pat); FMT(", \"%.*s\")", (int)data.len, data.text))
        CASE(REF, FMT("(%.*s)", (int)data.len, data.name))
        CASE(BACKREF, FMT("(%.*s)", (int)data.len, data.name))
        CASE(NODENT)
        CASE(CURDENT)
        CASE(START_OF_FILE)
        CASE(START_OF_LINE)
        CASE(END_OF_FILE)
        CASE(END_OF_LINE)
        CASE(WORD_BOUNDARY)
        CASE(DEFINITIONS, FMT("(%.*s=", (int)data.namelen, data.name); PAT(data.meaning); FMT("); "); PAT(data.next_def))
#undef PAT
#undef FMT
#undef P
    default: return fputs("???", stream);
    }
}

// vim: ts=4 sw=0 et cino=L2,l1,(0,W4,m1,\:0
