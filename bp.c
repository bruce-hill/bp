//
// bp.c - Source code for the bp parser
//
// See `man ./bp.1` for more details
//

#include <dirent.h>
#include <err.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <signal.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/param.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

#include "files.h"
#include "match.h"
#include "pattern.h"
#include "printmatch.h"
#include "utf8.h"
#include "utils.h"

#ifndef BP_NAME
#define BP_NAME "bp"
#endif

static const char *description = BP_NAME " - a Parsing Expression Grammar command line tool";
static const char *usage =
    ("Usage:\n"
     "  " BP_NAME " [flags] <pattern> [<files>...]\n\n"
     "Flags:\n"
     " -A --context-after <n>           set number of lines of context to print after the match\n"
     " -B --context-before <n>          set number of lines of context to print before the match\n"
     " -C --context <context>           set number of lines of context to print before and after the match\n"
     " -G --git                         in a git repository, treat filenames as patterns for `git ls-files`\n"
     " -I --inplace                     modify a file in-place\n"
     " -c --case                        use case sensitivity\n"
     " -e --explain                     explain the matches\n"
     " -f --format fancy|plain|bare|file:line    set the output format\n"
     " -g --grammar <grammar-file>      use the specified file as a grammar\n"
     " -h --help                        print the usage and quit\n"
     " -i --ignore-case                 preform matching case-insensitively\n"
     " -j --jobs <n>                    set the number of processes that search files\n"
     " -l --list-files                  list filenames only\n"
     " -r --replace <replacement>       replace the input pattern with the given replacement\n"
     " -s --skip <skip-pattern>         skip over the given pattern when looking for matches\n"
     " -v --verbose                     print verbose debugging info\n"
     " -w --word <string-pat>           find words matching the given string pattern\n");

// Used as a heuristic to check if a file is binary or text:
#define CHECK_FIRST_N_BYTES 4096

// Large searches use two worker processes per hardware thread, up to a limit. Having more workers
// than threads makes searches faster when files have to be read from disk. Each worker must have
// enough files to be worth starting. The --jobs flag overrides these defaults.
#define DEFAULT_MAX_WORKERS 32
#define DEFAULT_FILES_PER_WORKER 25
#define MAX_WORKERS 256

#define USE_DEFAULT_CONTEXT -3
#define ALL_CONTEXT -2
#define NO_CONTEXT -1

// Flag-configurable options:
static struct {
    int context_before, context_after;
    int workers; // The number of processes that search files, or 0 before it has been chosen
    bool ignorecase, verbose, git_mode, print_filenames;
    enum { MODE_NORMAL, MODE_LISTFILES, MODE_INPLACE, MODE_EXPLAIN } mode;
    enum { FORMAT_AUTO, FORMAT_FANCY, FORMAT_PLAIN, FORMAT_BARE, FORMAT_FILE_LINE } format;
    bp_pat_t *skip;
} options = {
    .context_before = USE_DEFAULT_CONTEXT,
    .context_after = USE_DEFAULT_CONTEXT,
    .ignorecase = false,
    .print_filenames = true,
    .verbose = false,
    .mode = MODE_NORMAL,
    .format = FORMAT_AUTO,
    .skip = NULL,
};

const char *LINE_FORMATS[] = {
    [FORMAT_FANCY] = "\033[0;2m#\033(0\x78\033(B",
    [FORMAT_PLAIN] = "#|",
    [FORMAT_BARE] = "",
    [FORMAT_FILE_LINE] = "@:#0:",
};

typedef struct {
    char *path;
    bool from_dir; // Whether the file was found by listing a directory
} listed_file_t;

// The files to search, in the order that their matches are printed.
typedef struct {
    listed_file_t *files;
    size_t count, capacity;
} file_list_t;

// A worker sends this for each file that it searches, followed by `length` bytes of output.
typedef struct {
    size_t length;
    int matches; // This is -1 if the parent process has to open the file again to print the error.
} result_t;

// If a file is partly through being modified when the program exits, restore it from backup.
static FILE *modifying_file = NULL;
static file_t *backup_file;

// Matching nested text is recursive, so bp raises the stack limit to this size if it's lower.
#define MIN_STACK_LIMIT ((rlim_t)64 * 1024 * 1024)

// These are used to tell stack overflows from other crashes.
static uintptr_t stack_base;
static rlim_t stack_limit = RLIM_INFINITY;
static const char *current_filename = "";

//
// Helper function to reduce code duplication
//
static inline void fprint_filename(FILE *out, const char *filename) {
    if (!filename[0]) return;
    if (options.format == FORMAT_FANCY) fprintf(out, "\033[0;1;4;93m%s\033[m\n", filename);
    else fprintf(out, "%s:\n", filename);
}

static void *portable_memrchr(const void *s, int c, size_t n) {
    const unsigned char *p = (const unsigned char *)s + n;
    while (n--) {
        if (*--p == (unsigned char)c) return (void *)p;
    }
    return NULL;
}

//
// If there was a parse error while building a pattern, print an error message and exit.
//
static inline bp_pat_t *assert_pat(const char *start, const char *end, maybe_pat_t maybe_pat) {
    if (!end) end = start + strlen(start);
    if (!maybe_pat.success) {
        const char *err_start = maybe_pat.value.error.start, *err_end = maybe_pat.value.error.end,
                   *err_msg = maybe_pat.value.error.msg;

        const char *nl = portable_memrchr(start, '\n', (size_t)(err_start - start));
        const char *sol = nl ? nl + 1 : start;
        nl = memchr(err_start, '\n', (size_t)(end - err_start));
        const char *eol = nl ? nl : end;
        if (eol < err_end) err_end = eol;

        fprintf(stderr, "\033[91;1m%s\033[0m\n", err_msg);
        fprintf(stderr, "%.*s\033[41;30m%.*s\033[m%.*s\n", (int)(err_start - sol), sol, (int)(err_end - err_start),
                err_start, (int)(eol - err_end), err_end);
        fprintf(stderr, "\033[94;1m");
        const char *p = sol;
        for (; p < err_start; ++p)
            (void)fputc(*p == '\t' ? '\t' : ' ', stderr);
        if (err_start == err_end) ++err_end;
        for (; p < err_end; ++p)
            if (*p == '\t')
                // Some janky hacks: 8 ^'s, backtrack 8 spaces, move forward a tab stop, clear any ^'s that overshot
                fprintf(stderr, "^^^^^^^^\033[8D\033[I\033[K");
            else (void)fputc('^', stderr);
        fprintf(stderr, "\033[m\n");
        exit(EXIT_FAILURE);
    }
    return maybe_pat.value.pat;
}

//
// Look for a key/value flag at the first position in the given argument list.
// If the flag is found, update `next` to point to the next place to check for a flag.
// The contents of argv[0] may be modified for single-char flags.
// Return the flag's value.
//
__attribute__((nonnull)) static char *get_flag(char *argv[], const char *flag, char ***next) {
    size_t n = strlen(flag);
    if (strncmp(argv[0], flag, n) != 0) return NULL;
    if (argv[0][n] == '=') { // --foo=baz, -f=baz
        *next = &argv[1];
        return &argv[0][n + 1];
    } else if (argv[0][n] == '\0') { // --foo baz, -f baz
        if (!argv[1]) errx(EXIT_FAILURE, "Expected argument after '%s'\n\n%s", flag, usage);
        *next = &argv[2];
        return argv[1];
    } else if (flag[0] == '-' && flag[1] != '-' && flag[2] == '\0') { // -f...
        *next = &argv[1];
        return &argv[0][n];
    }
    return NULL;
}

//
// Look for a flag at the first position in the given argument list.
// If the flag is found, update `next` to point to the next place to check for a flag.
// The contents of argv[0] may be modified for single-char flags.
// Return a boolean for whether or not the flag was found.
//
__attribute__((nonnull)) static bool get_boolflag(char *argv[], const char *flag, char ***next) {
    size_t n = strlen(flag);
    if (strncmp(argv[0], flag, n) != 0) return false;
    if (argv[0][n] == '\0') { // --foo, -f
        *next = &argv[1];
        return true;
    } else if (flag[0] == '-' && flag[1] != '-' && flag[2] == '\0') { // -f...
        memmove(&argv[0][1], &argv[0][2], 1 + strlen(&argv[0][2])); // Shift the flags down
        *next = argv;
        return true;
    }
    return false;
}

//
// Return whether a file looks like text. Binary files nearly always have a null byte near the start.
//
static bool is_text_file(file_t *f) {
    size_t len = (size_t)(f->end - f->start);
    return !memchr(f->start, '\0', len < CHECK_FIRST_N_BYTES ? len : CHECK_FIRST_N_BYTES);
}

//
// Print matches in a visual explanation style
//
static int explain_matches(file_t *f, bp_pat_t *pattern) {
    int nmatches = 0;
    for (bp_match_t *m = NULL; next_match(&m, f->start, f->end, pattern, options.skip, options.ignorecase);) {
        if (++nmatches == 1) {
            if (options.print_filenames) fprint_filename(stdout, f->filename);
        } else printf("\n\n");
        explain_match(m);
    }
    return nmatches;
}

//
// Cleanup function to ensure no temp files are left around if the program
// exits unexpectedly.
//
static void cleanup(void) {
    if (modifying_file && backup_file) {
        rewind(modifying_file);
        ftruncate(fileno(modifying_file), 0);
        (void)fwrite(backup_file->start, 1, (size_t)(backup_file->end - backup_file->start), modifying_file);
        fclose(modifying_file);
        modifying_file = NULL;
    }
    if (backup_file) destroy_file(&backup_file);
}

//
// Signal handler to ensure cleanup happens.
//
static void sig_handler(int sig) {
    cleanup();
    if (kill(0, sig)) _exit(EXIT_FAILURE);
}

static void write_stderr(const char *str) { (void)!write(STDERR_FILENO, str, strlen(str)); }

//
// Restore the file that is being modified, and report the crash if it's a stack
// overflow. The handler has its own stack. It can't allocate memory or use buffered output,
// because the crash can happen in the middle of malloc() or a stdio function.
//
static void segv_handler(int sig, siginfo_t *info, void *context) {
    (void)context;
    if (modifying_file && backup_file) {
        int fd = fileno(modifying_file);
        (void)!ftruncate(fd, 0);
        (void)lseek(fd, 0, SEEK_SET);
        for (const char *p = backup_file->start; p < backup_file->end;) {
            ssize_t written = write(fd, p, (size_t)(backup_file->end - p));
            if (written <= 0) break;
            p += written;
        }
    }

    // A stack frame can start a little past the limit:
    const rlim_t max_overshoot = 64 * 1024;
    uintptr_t addr = (uintptr_t)info->si_addr;
    if (stack_limit != RLIM_INFINITY && addr < stack_base && stack_base - addr < stack_limit + max_overshoot) {
        write_stderr(BP_NAME ": ");
        write_stderr(current_filename);
        write_stderr(current_filename[0] ? ": " : "");
        write_stderr("The text is nested too deeply. Raise the stack limit with `ulimit -s` and try again.\n");
        _exit(EXIT_FAILURE);
    }
    // SA_RESETHAND restored the default handler, so this reports other crashes as usual:
    raise(sig);
}

int fprint_linenum(FILE *out, file_t *f, int linenum, const char *normal_color) {
    int printed = 0;
    switch (options.format) {
    case FORMAT_FANCY:
    case FORMAT_PLAIN: {
        int space = 0;
        for (int i = (int)f->nlines; i > 0; i /= 10)
            ++space;
        if (options.format == FORMAT_FANCY)
            printed += fprintf(out, "\033[0;2m%*d\033(0\x78\033(B%s", space, linenum, normal_color ? normal_color : "");
        else printed += fprintf(out, "%*d|", space, linenum);
        break;
    }
    case FORMAT_FILE_LINE: {
        printed += fprintf(out, "%s:%d:", f->filename, linenum);
        break;
    }
    default: break;
    }
    return printed;
}

static file_t *printing_file = NULL;
static int last_line_num = -1;
static int printed_filenames = 0;
static int _fprint_between(FILE *out, const char *start, const char *end, const char *normal_color) {
    int printed = 0;
    do {
        // Cheeky lookbehind to see if line number should be printed. For `file:line` arguments,
        // `printing_file->start` is that line, but the context can go back to the first line.
        if (start == printing_file->lines[0] || start[-1] == '\n') {
            int linenum = (int)get_line_number(printing_file, start);
            if (last_line_num != linenum) {
                printed += fprint_linenum(out, printing_file, linenum, normal_color);
                last_line_num = linenum;
            }
        }
        const char *line_end = memchr(start, '\n', (size_t)(end - start));
        if (line_end && line_end != end) {
            printed += fwrite(start, sizeof(char), (size_t)(line_end - start + 1), out);
            start = line_end + 1;
        } else {
            if (end > start) printed += fwrite(start, sizeof(char), (size_t)(end - start), out);
            break;
        }
    } while (start < end);
    return printed;
}

static void fprint_context(FILE *out, file_t *f, const char *prev, const char *next) {
    if (options.context_before == ALL_CONTEXT || options.context_after == ALL_CONTEXT) {
        _fprint_between(out, prev ? prev : f->start, next ? next : f->end, "\033[m");
        return;
    }
    const char *before_next = next;
    if (next && options.context_before >= 0) {
        size_t line_before_next = get_line_number(printing_file, next);
        line_before_next =
            options.context_before >= (int)line_before_next ? 1 : line_before_next - (size_t)options.context_before;
        before_next = get_line(printing_file, line_before_next);
        if (prev && before_next < prev) before_next = prev;
    }
    const char *after_prev = prev;
    if (prev && options.context_after >= 0) {
        size_t line_after_prev = get_line_number(printing_file, prev) + (size_t)options.context_after + 1;
        after_prev = line_after_prev > printing_file->nlines
                         ? printing_file->end
                         : get_line(printing_file,
                                    line_after_prev > printing_file->nlines ? printing_file->nlines : line_after_prev);
        if (next && after_prev > next) after_prev = next;
    }
    if (next && prev && after_prev >= before_next) {
        _fprint_between(out, prev, next, "\033[m");
    } else {
        if (prev) _fprint_between(out, prev, after_prev, "\033[m");
        if (next) _fprint_between(out, before_next, next, "\033[m");
    }
}

static void on_nl(FILE *out) {
    switch (options.format) {
    case FORMAT_FANCY:
    case FORMAT_PLAIN:
        for (int i = (int)printing_file->nlines; i > 0; i /= 10)
            fputc('.', out);
        fprintf(out, "%s", options.format == FORMAT_FANCY ? "\033[0;2m\033(0\x78\033(B\033[m" : "|");
        break;
    default: break;
    }
}

//
// Print all the matches in a file.
//
static int print_matches(FILE *out, file_t *f, bp_pat_t *pattern) {
    int matches = 0;
    const char *prev = NULL;

    printing_file = f;
    last_line_num = -1;

    print_options_t print_opts = {.fprint_between = _fprint_between, .on_nl = on_nl};
    if (options.format == FORMAT_FANCY) {
        print_opts.match_color = "\033[0;91;1m";
        print_opts.replace_color = "\033[0;94;1m";
        print_opts.normal_color = "\033[m";
    }
    for (bp_match_t *m = NULL; next_match(&m, f->start, f->end, pattern, options.skip, options.ignorecase);) {
        if (++matches == 1) {
            populate_lines(f);
            if (options.print_filenames) {
                if (printed_filenames++ > 0) fputc('\n', out);
                fprint_filename(out, f->filename);
            }
        }
        fprint_context(out, f, prev, m->start);
        if (print_opts.normal_color) fprintf(out, "%s", print_opts.normal_color);
        fprint_match(out, f->start, m, &print_opts);
        if (print_opts.normal_color) fprintf(out, "%s", print_opts.normal_color);
        prev = m->end;
    }
    // Print trailing context if needed:
    if (matches > 0) {
        fprint_context(out, f, prev, NULL);
        if (last_line_num < 0) { // Hacky fix to ensure line number gets printed for `bp '{$$}'`
            fprint_linenum(out, f, f->nlines, print_opts.normal_color);
            fputc('\n', out);
        }
    }

    printing_file = NULL;
    last_line_num = -1;
    return matches;
}

//
// Attempt to match the given pattern against a loaded file, printing any
// results according to the flags. `filename` is the path that the file was
// loaded from. This function destroys the file. Explanations and in-place
// summaries are always printed to stdout instead of `out`.
//
__attribute__((nonnull)) static int search_file(FILE *out, file_t *f, const char *filename, bp_pat_t *pattern) {
    current_filename = filename;
    int matches = 0;
    if (options.mode == MODE_EXPLAIN) {
        matches += explain_matches(f, pattern);
    } else if (options.mode == MODE_LISTFILES) {
        bp_match_t *m = NULL;
        if (next_match(&m, f->start, f->end, pattern, options.skip, options.ignorecase)) {
            fprintf(out, "%s\n", f->filename);
            matches += 1;
        }
        stop_matching(&m);
    } else if (options.mode == MODE_INPLACE) {
        bp_match_t *m = NULL;
        bool found = next_match(&m, f->start, f->end, pattern, options.skip, options.ignorecase);
        stop_matching(&m);
        if (!found) {
            destroy_file(&f);
            return 0;
        }

        // Ensure the file is resident in memory:
        if (f->mmapped) {
            file_t *copy = spoof_file(NULL, f->filename, f->start, (ssize_t)(f->end - f->start));
            destroy_file(&f);
            f = copy;
        }
        FILE *modified = fopen(filename, "w");
        if (!modified) {
            fprintf(stderr, "Could not open output file: %s\n%s\n", filename, strerror(errno));
            destroy_file(&f);
            fflush(stdout);
            return 0;
        }
        // Set these temporary values in case the program crashes while in the
        // middle of inplace modifying a file. If that happens, these variables
        // are used to restore the original file contents.
        modifying_file = modified;
        backup_file = f;
        {
            matches += print_matches(modified, f, pattern);
        }
        modifying_file = NULL;
        backup_file = NULL;
        fclose(modified);
        if (matches > 0)
            printf(getenv("NO_COLOR") ? "%s: %d replacement%s\n" : "\x1b[93;1m%s:\x1b[m %d replacement%s\n", filename,
                   matches, matches == 1 ? "" : "s");
    } else {
        matches += print_matches(out, f, pattern);
    }
    fflush(out);

    if (recycle_all_matches() != 0)
        fprintf(stderr, "\033[93;1mMemory leak: there should no longer be any matches in use at this point.\033[m\n");
    destroy_file(&f);
    return matches;
}

//
// Load a file from the list and search it. Files from directories are skipped if they're
// binary or can't be opened. Return the number of matches, or -1 if this printed an error
// because the file can't be opened.
//
__attribute__((nonnull)) static int process_file(FILE *out, listed_file_t *file, bp_pat_t *pattern) {
    const char *filename = file->path;
    file_t *f = load_file(NULL, filename);
    if (file->from_dir && !f) return 0;
    if (f == NULL) {
        fprintf(stderr, "Could not open file: %s\n%s\n", filename, strerror(errno));
        return -1;
    }
    if (file->from_dir && !is_text_file(f)) {
        destroy_file(&f);
        return 0;
    }
    // If the file was loaded but nothing has this exact name, then the argument is <file>:<line>.
    if (options.mode == MODE_INPLACE && filename[0] && access(filename, F_OK) != 0) {
        fprintf(stderr, "Could not modify one line of a file in-place: %s\nUse the filename without the line number.\n",
                filename);
        destroy_file(&f);
        return 0;
    }
    return search_file(out, f, filename, pattern);
}

__attribute__((nonnull)) static void add_file(file_list_t *list, const char *path, bool from_dir) {
    if (list->count >= list->capacity) {
        list->capacity = list->capacity ? 2 * list->capacity : 64;
        list->files = grow(list->files, list->capacity);
    }
    list->files[list->count++] = (listed_file_t){.path = checked_strdup(path), .from_dir = from_dir};
}

//
// Recursively add all non-dotfile regular files in the given directory to the list. Symbolic
// links are skipped. Devices and pipes are also skipped, because reading them might never finish.
//
__attribute__((nonnull)) static void add_dir(file_list_t *list, const char *dirname) {
    struct dirent **entries;
    int nentries = scandir(dirname, &entries, NULL, alphasort);
    if (nentries < 0) {
        if (errno == ENOMEM) errx(EXIT_FAILURE, "Failed to get directory contents: %s", dirname);
        return; // Skip directories that can't be read
    }
    for (int i = 0; i < nentries; i++) {
        const char *name = entries[i]->d_name;
        unsigned char type = entries[i]->d_type;
        if (name[0] == '.' || type == DT_LNK) continue;

        char path[PATH_MAX];
        if (snprintf(path, sizeof(path), "%s/%s", dirname, name) >= (int)sizeof(path)) {
            fprintf(stderr,
                    "Skipped a path that is too long. Run " BP_NAME " from a directory closer to this path: %s/%s\n",
                    dirname, name);
            continue;
        }

        struct stat statbuf;
        // Some filesystems don't provide the type.
        if (type == DT_UNKNOWN && lstat(path, &statbuf) == 0) type = IFTODT(statbuf.st_mode);

        if (type == DT_DIR) {
            add_dir(list, path);
        } else if (type == DT_REG) {
            add_file(list, path, true);
        }
    }
    for (int i = 0; i < nentries; i++)
        free(entries[i]);
    free(entries);
}

//
// Add the files from `git ls-files ...` to the list.
//
__attribute__((nonnull(1))) static void add_git_files(file_list_t *list, int argc, char *argv[]) {
    int fds[2];
    require(pipe(fds), "Failed to create pipe");
    pid_t child = require(fork(), "Failed to fork");
    if (child == 0) {
        const char **git_args = new (char * [3 + argc + 1]);
        int g = 0;
        git_args[g++] = "git";
        git_args[g++] = "ls-files";
        git_args[g++] = "-z";
        while (*argv)
            git_args[g++] = *(argv++);
        require(dup2(fds[STDOUT_FILENO], STDOUT_FILENO), "Failed to hook up pipe to stdout");
        require(close(fds[STDIN_FILENO]), "Failed to close read end of pipe");
        (void)execvp("git", (char **)git_args);
        _exit(EXIT_FAILURE);
    }
    require(close(fds[STDOUT_FILENO]), "Failed to close write end of pipe");
    FILE *fp = require(fdopen(fds[STDIN_FILENO], "r"), "Could not open pipe file descriptor");
    char *path = NULL;
    size_t path_size = 0;
    while (getdelim(&path, &path_size, '\0', fp) > 0)
        add_file(list, path, false);
    if (path) delete (&path);
    require(fclose(fp), "Failed to close read end of pipe");
    int status;
    while (waitpid(child, &status, 0) != child)
        continue;
    if (!((WIFEXITED(status) == 1) && (WEXITSTATUS(status) == 0))) errx(EXIT_FAILURE, "`git ls-files -z` failed.");
}

//
// Search every `nworkers`th file, starting at `worker`, and write the results to a pipe.
// This runs in a worker process and never returns.
//
__attribute__((nonnull, noreturn)) static void run_worker(int fd, file_list_t *list, size_t worker, size_t nworkers,
                                                          bp_pat_t *pattern) {
    // The parent process prints the output and the errors. If a worker kept stdout open, then
    // programs that read bp's output could wait for the worker after the parent exits.
    int devnull = require(open("/dev/null", O_WRONLY), "Failed to open /dev/null");
    require(dup2(devnull, STDOUT_FILENO), "Failed to redirect stdout");
    require(dup2(devnull, STDERR_FILENO), "Failed to redirect stderr");
    close(devnull);

    FILE *results = require(fdopen(fd, "w"), "Could not open pipe file descriptor");
    char *text = NULL;
    size_t text_size = 0;
    FILE *out = require(open_memstream(&text, &text_size), "Failed to create an output buffer");
    for (size_t i = worker; i < list->count; i += nworkers) {
        rewind(out);
        printed_filenames = 0;
        result_t result = {.matches = process_file(out, &list->files[i], pattern)};
        require(fflush(out), "Failed to store the output");
        result.length = (size_t)ftello(out);
        (void)fwrite(&result, sizeof(result), 1, results);
        (void)fwrite(text, 1, result.length, results);
        // The parent process might be waiting for this result.
        if (fflush(results) != 0) _exit(EXIT_FAILURE);
    }
    _exit(EXIT_SUCCESS);
}

//
// Search all the files in the list and print the results in order.
//
__attribute__((nonnull)) static int search_files(file_list_t *list, bp_pat_t *pattern) {
    int found = 0;
    // With only one worker or one file, this process does the searching.
    long nworkers = MIN((long)options.workers, (long)list->count);
    if (nworkers <= 1) nworkers = 0;

    struct {
        FILE *results;
        pid_t pid;
    } workers[MAX_WORKERS];
    fflush(stdout); // Otherwise, workers could inherit unprinted output
    for (long w = 0; w < nworkers; w++) {
        int fds[2];
        if (pipe(fds) != 0)
            errx(EXIT_FAILURE, "Failed to start %ld jobs: %s. Use a smaller number with `-j`.", nworkers,
                 strerror(errno));
        workers[w].results = require(fdopen(fds[0], "r"), "Could not open pipe file descriptor");
        workers[w].pid = fork();
        if (workers[w].pid == 0) {
            // Workers only get SIGPIPE when the parent exits if no worker has a read end open.
            for (long i = 0; i <= w; i++)
                close(fileno(workers[i].results));
            run_worker(fds[1], list, (size_t)w, (size_t)nworkers, pattern);
        }
        // If fork() failed, then the pipe is empty and this process searches the worker's files.
        close(fds[1]);
    }

    char *text = NULL;
    size_t text_size = 0;
    for (size_t i = 0; i < list->count; i++) {
        FILE *results = nworkers ? workers[i % (size_t)nworkers].results : NULL;
        result_t result;
        bool received = results && fread(&result, sizeof(result), 1, results) == 1 && result.matches >= 0;
        if (received && result.length > 0) {
            if (result.length > text_size) text = grow(text, text_size = result.length);
            received = fread(text, 1, result.length, results) == result.length;
        }
        if (!received) {
            // If a worker had an error, searching the file here prints the error.
            int matches = process_file(stdout, &list->files[i], pattern);
            if (matches > 0) found += matches;
            continue;
        }
        found += result.matches;
        if (result.length == 0) continue;
        if (options.mode == MODE_NORMAL && options.print_filenames && printed_filenames++ > 0) putchar('\n');
        (void)fwrite(text, 1, result.length, stdout);
        fflush(stdout);
    }
    free(text);

    bool worker_died = false;
    for (long w = 0; w < nworkers; w++) {
        fclose(workers[w].results);
        int status;
        if (workers[w].pid > 0 && waitpid(workers[w].pid, &status, 0) == workers[w].pid && status != 0)
            worker_died = true;
    }
    if (worker_died)
        warnx("A worker process died, so its remaining files were searched without it. "
              "Use `-j 1` to search without worker processes.");
    return found;
}

//
// Load the given grammar (semicolon-separated definitions)
// and return the first rule defined.
//
static bp_pat_t *load_grammar(bp_pat_t *defs, file_t *f) {
    return chain_together(defs, assert_pat(f->start, f->end, bp_pattern(f->start, f->end)));
}

//
// Resolve the names in a pattern, or print an error and exit. `files` must include
// the source text of the pattern and of the definitions.
//
static bp_pat_t *resolve_pat(bp_pat_t *pat, bp_pat_t *defs, file_t *files) {
    maybe_pat_t resolved = bp_resolve(pat, defs);
    if (!resolved.success) {
        const char *err = resolved.value.error.start;
        while (files->next && !(files->start <= err && err <= files->end))
            files = files->next;
        assert_pat(files->start, files->end, resolved);
    }
    return pat;
}

//
// Convert a context string to an integer
//
static int context_from_flag(const char *flag) {
    if (streq(flag, "all")) return ALL_CONTEXT;
    if (streq(flag, "none")) return NO_CONTEXT;
    return (int)strtol(flag, NULL, 10);
}

//
// Check if any letters are uppercase
//
static bool any_uppercase(const char *str) {
    const char *end = str + strlen(str);
    for (const char *next; str < end; str = next) {
        next = next_char(str, end);
        if (is_uppercase(get_codepoint(str, next))) return true;
    }
    return false;
}

#define FLAG(f) (flag = get_flag(argv, f, &argv))
#define BOOLFLAG(f) get_boolflag(argv, f, &argv)

int main(int argc, char *argv[]) {
    char *flag = NULL;

    stack_base = (uintptr_t)__builtin_frame_address(0);
    struct rlimit stack;
    if (getrlimit(RLIMIT_STACK, &stack) == 0) {
        rlim_t wanted = stack.rlim_max < MIN_STACK_LIMIT ? stack.rlim_max : MIN_STACK_LIMIT;
        if (stack.rlim_cur < wanted) {
            rlim_t original = stack.rlim_cur;
            stack.rlim_cur = wanted;
            if (setrlimit(RLIMIT_STACK, &stack) != 0) stack.rlim_cur = original;
        }
        stack_limit = stack.rlim_cur;
    }

    bp_pat_t *defs = NULL;
    file_t *loaded_files = NULL;
    bp_pat_t *pattern = NULL;

    // If $BP_GRAMMARS is set, it replaces all of the default grammar directories:
    const char *grammar_dir = getenv("BP_GRAMMARS");
    if (grammar_dir && grammar_dir[0] == '\0') grammar_dir = NULL;

    // Load builtins:
    if (grammar_dir) {
        file_t *builtins_file = load_filef(&loaded_files, "%s/builtins.bp", grammar_dir);
        if (!builtins_file)
            errx(EXIT_FAILURE, "Couldn't find %s/builtins.bp. Set BP_GRAMMARS to a directory of grammar files.",
                 grammar_dir);
        defs = load_grammar(defs, builtins_file);
    } else {
        file_t *builtins_file = load_file(&loaded_files, BP_PREFIX "/" BP_NAME "/builtins.bp");
        if (builtins_file) defs = load_grammar(defs, builtins_file);
        file_t *local_file = load_file(&loaded_files, BP_PREFIX "/share/" BP_NAME "/grammars/builtins.bp");
        if (local_file) defs = load_grammar(defs, local_file);
    }

    bool explicit_case_sensitivity = false;

    ++argv; // skip program name
    while (argv[0]) {
        if (streq(argv[0], "--")) {
            ++argv;
            break;
        } else if (BOOLFLAG("-h") || BOOLFLAG("--help")) {
            printf("%s\n\n%s", description, usage);
            exit(EXIT_SUCCESS);
        } else if (BOOLFLAG("-v") || BOOLFLAG("--verbose")) {
            options.verbose = true;
        } else if (BOOLFLAG("-e") || BOOLFLAG("--explain")) {
            options.mode = MODE_EXPLAIN;
        } else if (BOOLFLAG("-I") || BOOLFLAG("--inplace")) {
            options.mode = MODE_INPLACE;
            options.print_filenames = false;
            options.format = FORMAT_BARE;
        } else if (BOOLFLAG("-G") || BOOLFLAG("--git")) {
            options.git_mode = true;
        } else if (BOOLFLAG("-i") || BOOLFLAG("--ignore-case")) {
            options.ignorecase = true;
            explicit_case_sensitivity = true;
        } else if (BOOLFLAG("-c") || BOOLFLAG("--case")) {
            options.ignorecase = false;
            explicit_case_sensitivity = true;
        } else if (BOOLFLAG("-l") || BOOLFLAG("--list-files")) {
            options.mode = MODE_LISTFILES;
        } else if (FLAG("-r") || FLAG("--replace")) {
            if (!pattern) errx(EXIT_FAILURE, "No pattern has been defined for replacement to operate on");
            // TODO: spoof file as sprintf("pattern => '%s'", flag)
            // except that would require handling edge cases like quotation marks etc.
            pattern = assert_pat(flag, NULL, bp_replacement(pattern, flag, flag + strlen(flag)));
            if (options.context_before == USE_DEFAULT_CONTEXT) options.context_before = ALL_CONTEXT;
            if (options.context_after == USE_DEFAULT_CONTEXT) options.context_after = ALL_CONTEXT;
        } else if (FLAG("-g") || FLAG("--grammar")) {
            file_t *f = NULL;
            if (strlen(flag) > 3 && strncmp(&flag[strlen(flag) - 3], ".bp", 3) == 0) f = load_file(&loaded_files, flag);
            if (f == NULL) {
                if (grammar_dir) {
                    f = load_filef(&loaded_files, "%s/%s.bp", grammar_dir, flag);
                } else {
                    f = load_filef(&loaded_files, "%s/.config/" BP_NAME "/%s.bp", getenv("HOME"), flag);
                    if (f == NULL) f = load_filef(&loaded_files, BP_PREFIX "/share/" BP_NAME "/grammars/%s.bp", flag);
                }
            }
            if (f == NULL) errx(EXIT_FAILURE, "Couldn't find grammar: %s", flag);
            defs = load_grammar(defs, f); // Keep in memory for debug output
        } else if (FLAG("-w") || FLAG("--word")) {
            require(asprintf(&flag, "{|}%s{|}", flag), "Could not allocate memory");
            file_t *arg_file = spoof_file(&loaded_files, "<word pattern>", flag, -1);
            if (!explicit_case_sensitivity) options.ignorecase = !any_uppercase(flag);
            delete (&flag);
            bp_pat_t *p = assert_pat(arg_file->start, arg_file->end, bp_stringpattern(arg_file->start, arg_file->end));
            pattern = chain_together(pattern, p);
        } else if (FLAG("-s") || FLAG("--skip")) {
            file_t *arg_file = spoof_file(&loaded_files, "<skip pattern>", flag, -1);
            bp_pat_t *s = assert_pat(arg_file->start, arg_file->end, bp_pattern(arg_file->start, arg_file->end));
            options.skip = either_pat(options.skip, s);
        } else if (FLAG("-C") || FLAG("--context")) {
            options.context_before = options.context_after = context_from_flag(flag);
        } else if (FLAG("-B") || FLAG("--context-before") || FLAG("--before-context")) {
            options.context_before = context_from_flag(flag);
        } else if (FLAG("-A") || FLAG("--context-after") || FLAG("--after-context")) {
            options.context_after = context_from_flag(flag);
        } else if (FLAG("-j") || FLAG("--jobs")) {
            char *end;
            long workers = strtol(flag, &end, 10);
            if (end == flag || *end != '\0' || workers < 1 || workers > MAX_WORKERS)
                errx(EXIT_FAILURE, "Invalid number of jobs: '%s'. Use a number from 1 to " S2(MAX_WORKERS) ".", flag);
            options.workers = (int)workers;
        } else if (FLAG("-f") || FLAG("--format")) {
            if (streq(flag, "fancy")) options.format = FORMAT_FANCY;
            else if (streq(flag, "plain")) options.format = FORMAT_PLAIN;
            else if (streq(flag, "bare")) options.format = FORMAT_BARE;
            else if (streq(flag, "file:line")) {
                options.format = FORMAT_FILE_LINE;
                options.print_filenames = 0;
            } else if (!streq(flag, "auto")) errx(EXIT_FAILURE, "Unknown --format option: %s", flag);
        } else if (argv[0][0] != '-' || strncmp(argv[0], "->", 2) == 0) {
            // As a special case, support `bp '->foo'` as a way to search for
            // pointer field accesses without needing to escape anything.
            if (pattern != NULL) break;
            file_t *arg_file = spoof_file(&loaded_files, "<pattern>", argv[0], -1);
            bp_pat_t *p = assert_pat(arg_file->start, arg_file->end, bp_stringpattern(arg_file->start, arg_file->end));
            if (!explicit_case_sensitivity) options.ignorecase = !any_uppercase(argv[0]);
            pattern = chain_together(pattern, p);
            ++argv;
        } else {
            errx(EXIT_FAILURE, "Unrecognized flag: %s\n\n%s", argv[0], usage);
        }
    }

    if (pattern == NULL) errx(EXIT_FAILURE, "No pattern provided.\n\n%s", usage);

    // Every grammar file has been loaded at this point, even if its flag came after the pattern.
    pattern = resolve_pat(pattern, defs, loaded_files);
    if (options.skip) options.skip = resolve_pat(options.skip, defs, loaded_files);

    for (argc = 0; argv[argc]; ++argc)
        ; // update argc

    if (options.context_before == USE_DEFAULT_CONTEXT) options.context_before = 0;
    if (options.context_after == USE_DEFAULT_CONTEXT) options.context_after = 0;

    if (options.format == FORMAT_AUTO)
        options.format = isatty(STDOUT_FILENO) ? (getenv("NO_COLOR") ? FORMAT_PLAIN : FORMAT_FANCY) : FORMAT_BARE;

    // If any of these signals triggers, and there is a temporary file in use,
    // be sure to clean it up before exiting.
    int signals[] = {SIGTERM, SIGINT, SIGXCPU, SIGXFSZ, SIGVTALRM, SIGPROF, SIGTSTP};
    // Without SA_RESTART, suspending and resuming bp would make reads from pipes fail.
    struct sigaction sa = {.sa_handler = &sig_handler, .sa_flags = (int)(SA_NODEFER | SA_RESETHAND | SA_RESTART)};
    for (size_t i = 0; i < sizeof(signals) / sizeof(signals[0]); i++)
        require(sigaction(signals[i], &sa, NULL), "Failed to set signal handler");

    // A stack overflow leaves no room to run a signal handler, so SIGSEGV's handler has its own stack:
    static char signal_stack[64 * 1024];
    stack_t altstack = {.ss_sp = signal_stack, .ss_size = sizeof(signal_stack)};
    require(sigaltstack(&altstack, NULL), "Failed to set the signal stack");
    struct sigaction segv = {.sa_sigaction = &segv_handler, .sa_flags = (int)(SA_SIGINFO | SA_ONSTACK | SA_RESETHAND)};
    sigfillset(&segv.sa_mask); // Other signals must not interrupt restoring a file
    require(sigaction(SIGSEGV, &segv, NULL), "Failed to set signal handler");

    // Handle exit() calls gracefully:
    require(atexit(&cleanup), "Failed to set cleanup handler at exit");

    if (options.verbose) {
        fputs("Matching pattern: ", stderr);
        fprint_pattern(stderr, pattern);
        fputc('\n', stderr);
    }

    // Default to git mode if there's a .git directory and no files were specified:
    struct stat gitdir;
    if (argc == 0 && stat(".git", &gitdir) == 0 && S_ISDIR(gitdir.st_mode)) options.git_mode = true;

    file_list_t list = {0};
    if (!isatty(STDIN_FILENO) && !argv[0]) {
        // Piped in input:
        options.print_filenames = false; // Don't print filename on stdin
        add_file(&list, "", false);
    } else if (options.git_mode) {
        // Get the list of files from `git --ls-files ...`
        add_git_files(&list, argc, argv);
    } else if (argv[0]) {
        // Files passed in as command line args:
        struct stat statbuf;
        if (!argv[1]
            && !(stat(argv[0], &statbuf) == 0
                 && S_ISDIR(statbuf.st_mode))) // Don't print filename for single-file matching
            options.print_filenames = false;
        for (; argv[0]; argv++) {
            if (stat(argv[0], &statbuf) == 0 && S_ISDIR(statbuf.st_mode)) // Symlinks are okay if manually specified
                add_dir(&list, argv[0]);
            else add_file(&list, argv[0], false);
        }
    } else {
        // No files, no piped in input, so use files in current dir, recursively
        add_dir(&list, ".");
    }

    if (options.mode == MODE_INPLACE || options.mode == MODE_EXPLAIN) {
        options.workers = 1;
    } else if (options.workers == 0) {
        long max_workers = MIN(2 * sysconf(_SC_NPROCESSORS_ONLN), DEFAULT_MAX_WORKERS);
        options.workers = (int)MIN(max_workers, (long)(list.count / DEFAULT_FILES_PER_WORKER));
    }
    int found = search_files(&list, pattern);

    // This code frees up all residual heap-allocated memory. Since the program
    // is about to exit, this step is unnecessary. However, it is useful for
    // tracking down memory leaks.
    free_all_matches();
    free_all_pats();
    for (size_t i = 0; i < list.count; i++)
        free(list.files[i].path);
    free(list.files);
    while (loaded_files) {
        file_t *next = loaded_files->next;
        destroy_file(&loaded_files);
        loaded_files = next;
    }

    exit(found > 0 ? EXIT_SUCCESS : EXIT_FAILURE);
}

// vim: ts=4 sw=0 et cino=L2,l1,(0,W4,m1,\:0
