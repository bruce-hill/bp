//
// files.c - Implementation of some file loading functionality.
//

#include <err.h>
#include <fcntl.h>
#include <limits.h>
#include <stdarg.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>

#include "files.h"
#include "utils.h"

// Smaller files are read instead of being mapped into memory. Reading was faster below
// roughly 128-256 KB on a Ryzen 7840U with a warm page cache.
#define MIN_MMAP_SIZE (256 * 1024)

//
// Set the text of a file that was just loaded.
//
static void set_text(file_t *f, char *text, size_t len) {
    f->start = text;
    f->end = &text[len];
    f->counted_to = text;
    f->line_number = 1;
}

//
// Read an entire file into memory, using a printf-style formatting string to
// construct the filename.
//
public
file_t *load_filef(file_t **files, const char *fmt, ...) {
    char filename[PATH_MAX + 1] = {'\0'};
    va_list args;
    va_start(args, fmt);
    if (vsnprintf(filename, PATH_MAX, fmt, args) >= (int)PATH_MAX) errx(EXIT_FAILURE, "File name is too large");
    va_end(args);
    return load_file(files, filename);
}

//
// Read an entire file into memory.
//
public
file_t *load_file(file_t **files, const char *filename) {
    int fd = filename[0] == '\0' ? STDIN_FILENO : open(filename, O_RDONLY);
    if (fd < 0) return NULL;

    filename = checked_strdup(filename);
    for (const char *slashes = strstr(filename, "//"); slashes; slashes = strstr(slashes, "//"))
        memmove((char *)slashes, slashes + 1, strlen(slashes + 1) + 1);
    file_t *f = new (file_t);
    f->filename = filename;

    struct stat sb = {0};
    if (fstat(fd, &sb) == -1) goto read_file;
    // Another program can read part of stdin before bp starts, and read() continues from there.
    if (fd == STDIN_FILENO || sb.st_size < MIN_MMAP_SIZE) goto read_file;

    f->mmapped = mmap(NULL, (size_t)sb.st_size, PROT_READ, MAP_PRIVATE, fd, 0);
    if (f->mmapped == MAP_FAILED) {
        f->mmapped = NULL;
        goto read_file;
    }
    set_text(f, f->mmapped, (size_t)sb.st_size);
    goto finished_loading;

read_file: {
    // There is room for a null byte and for the read() that finds the end of the file.
    size_t capacity = sb.st_size > 0 ? (size_t)sb.st_size + 2 : 1000, length = 0;
    f->allocated = require(malloc(capacity), "Failed to allocate memory for a file");
    ssize_t just_read;
    while ((just_read = read(fd, &f->allocated[length], (capacity - 1) - length)) > 0) {
        length += (size_t)just_read;
        if (length >= capacity - 1) f->allocated = grow(f->allocated, capacity *= 2);
    }
    f->allocated[length] = '\0';
    set_text(f, f->allocated, length);
}

finished_loading:
    if (fd != STDIN_FILENO) require(close(fd), "Failed to close file");

    if (files != NULL) {
        f->next = *files;
        *files = f;
    }
    return f;
}

//
// Create a virtual file from a string.
//
public
file_t *spoof_file(file_t **files, const char *filename, const char *text, ssize_t _len) {
    if (filename == NULL) filename = "";
    file_t *f = new (file_t);
    size_t len = _len < 0 ? strlen(text) : (size_t)_len;
    f->filename = checked_strdup(filename);
    f->allocated = new (char[len + 1]);
    memcpy(f->allocated, text, len);
    set_text(f, f->allocated, len);
    if (files != NULL) {
        f->next = *files;
        *files = f;
    }
    return f;
}

//
// Free a file and all memory contained inside its members, then set the input
// pointer to NULL.
//
public
void destroy_file(file_t **at_f) {
    file_t *f = (file_t *)*at_f;
    if (f->filename) delete (&f->filename);

    if (f->allocated) delete (&f->allocated);

    if (f->mmapped) {
        require(munmap(f->mmapped, (size_t)(f->end - f->start)), "Failure to un-memory-map some memory");
        f->mmapped = NULL;
    }

    delete (at_f);
}

//
// Count the newlines in some text.
//
static size_t count_newlines(const char *str, const char *end) {
    size_t count = 0;
    for (; str < end; ++str)
        count += *str == '\n';
    return count;
}

//
// Return the number of the line that contains `p`. This counts from the position of the previous
// call, so it's fast for positions that are close together or in order.
//
public
size_t get_line_number(file_t *f, const char *p) {
    if (p >= f->counted_to) f->line_number += count_newlines(f->counted_to, p);
    else f->line_number -= count_newlines(p, f->counted_to);
    f->counted_to = p;
    return f->line_number;
}

// vim: ts=4 sw=0 et cino=L2,l1,(0,W4,m1,\:0
