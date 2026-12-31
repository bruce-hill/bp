//
// driver.c - Run one conformance case with the C implementation. `run.py` starts this program.
//
// The input is a list of fields. Each field is a line with a key and a byte count, then that
// many bytes, then a newline. The output is one line of JSON. Its format is {error} or
// {matches, output_hex}. The match format is {start, end, captures}, and the capture format is
// {name, start, end}. Positions are byte offsets, and `name` is null for captures without names.
//

#include <err.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../../match.h"
#include "../../pattern.h"
#include "../../printmatch.h"
#include "../../utils.h"

static bool match_failed = false;

static void on_match_error(char **msg) {
    (void)msg;
    match_failed = true;
}

static void print_error(const char *stage) {
    printf("{\"error\": \"%s\"}\n", stage);
    exit(EXIT_SUCCESS);
}

static bp_pat_t *check(maybe_pat_t maybe, const char *stage) {
    if (!maybe.success) print_error(stage);
    return maybe.value.pat;
}

//
// Print the captures that a replacement for `m` can use. Captures inside rules or other
// captures are private.
//
static void print_captures(FILE *out, bp_match_t *m, const char *text, bool *is_first) {
    if (m->pat->type == BP_CAPTURE) {
        auto capture = When(m->pat, BP_CAPTURE);
        fprintf(out, "%s{\"name\": ", *is_first ? "" : ", ");
        if (capture->namelen > 0) fprintf(out, "\"%.*s\"", (int)capture->namelen, capture->name);
        else fprintf(out, "null");
        fprintf(out, ", \"start\": %td, \"end\": %td}", m->start - text, m->end - text);
        *is_first = false;
    } else if (m->pat->type != BP_REF) {
        for (int i = 0; m->children && m->children[i]; i++)
            print_captures(out, m->children[i], text, is_first);
    }
}

int main(void) {
    bp_pat_t *defs = NULL, *pat = NULL;
    char *text = NULL, *replacement = NULL;
    size_t text_len = 0, replacement_len = 0;
    bool ignorecase = false;

    char key[32];
    size_t len;
    while (scanf("%31s %zu", key, &len) == 2) {
        char *value = calloc(len + 1, 1); // Patterns point into this memory, so it isn't freed.
        if (!value || getchar() != '\n' || fread(value, 1, len, stdin) != len)
            errx(EXIT_FAILURE, "Couldn't read the field '%s'.", key);

        if (streq(key, "grammar")) defs = chain_together(defs, check(bp_pattern(value, value + len), "grammar"));
        else if (streq(key, "pattern")) pat = check(bp_pattern(value, value + len), "pattern");
        else if (streq(key, "string_pattern")) pat = check(bp_stringpattern(value, value + len), "pattern");
        else if (streq(key, "replacement")) replacement = value, replacement_len = len;
        else if (streq(key, "text")) text = value, text_len = len;
        else if (streq(key, "ignore_case")) ignorecase = true;
        else errx(EXIT_FAILURE, "Unknown field: '%s'.", key);
    }
    if (!pat || !text) errx(EXIT_FAILURE, "A pattern and a text are required.");

    if (replacement) pat = check(bp_replacement(pat, replacement, replacement + replacement_len), "replacement");
    pat = check(bp_resolve(pat, defs), "names");

    char *matches = NULL, *output = NULL;
    size_t matches_len = 0, output_len = 0;
    FILE *matches_file = open_memstream(&matches, &matches_len);
    FILE *output_file = open_memstream(&output, &output_len);
    if (!matches_file || !output_file) err(EXIT_FAILURE, "Couldn't allocate memory");

    bp_set_error_handler(on_match_error);
    const char *prev = text;
    bool is_first_match = true;
    for (bp_match_t *m = NULL; next_match(&m, text, text + text_len, pat, NULL, ignorecase);) {
        fprintf(matches_file, "%s{\"start\": %td, \"end\": %td, \"captures\": [", is_first_match ? "" : ", ",
                m->start - text, m->end - text);
        bool is_first_capture = true;
        print_captures(matches_file, m, text, &is_first_capture);
        fprintf(matches_file, "]}");
        is_first_match = false;

        fwrite(prev, 1, (size_t)(m->start - prev), output_file);
        fprint_match(output_file, text, m, NULL);
        prev = m->end;
    }
    if (match_failed) print_error("match");
    fwrite(prev, 1, (size_t)(text + text_len - prev), output_file);
    fclose(matches_file);
    fclose(output_file);

    printf("{\"matches\": [%s], \"output_hex\": \"", matches);
    for (size_t i = 0; i < output_len; i++)
        printf("%02x", (unsigned char)output[i]);
    printf("\"}\n");
    return EXIT_SUCCESS;
}

// vim: ts=4 sw=0 et cino=L2,l1,(0,W4,m1,\:0
