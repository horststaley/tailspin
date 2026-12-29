#define _GNU_SOURCE /* O_PATH */
#include "tar.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <poll.h>
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

/* The deciding is in plain functions given what the I/O read; only walk, list_names, join,
 * entry_head, add, failed_at, open_folder, open_listed, close_folder, open_file, ts_tar_open,
 * ts_tar_read and ts_tar_free call the file system or allocate. */

#define BLOCK 512
#define END_BYTES (2 * BLOCK) /* two zero blocks end an archive */
#define MAX_OCTAL 077777777777ULL /* the largest number a 12-byte header field holds */
#define MAX_DECIMAL 20            /* the digits of the largest uint64_t */
#define NAME_BYTES 256            /* readdir's d_name: a name of at most 255 bytes, and a NUL */

/* Files of 2 GiB and more, which a 32-bit system's off_t can't hold without it. */
_Static_assert(sizeof(off_t) == 8, "build with -D_FILE_OFFSET_BITS=64");

typedef enum {
    ENTRY_DIR,
    ENTRY_FILE,
    ENTRY_LINK,
} entry_type;

typedef struct {
    char *path;   /* in the archive: name/..., a folder's ending in '/' */
    char *source; /* where it is here */
    char *link;   /* a link's target, else NULL */
    entry_type type;
    uint64_t size; /* a file's */
    unsigned mode;
    uint64_t mtime;
} entry;

struct ts_tar {
    entry *entries;
    size_t n, cap;
    uint64_t size;
    int root_fd;     /* the folder chosen, which every entry is opened under */
    size_t root_len; /* its path's length: every entry's source starts with it */
    /* Reading: */
    size_t next;      /* the entry to start next */
    char *head;       /* the current entry's headers */
    size_t head_len, head_off;
    const entry *current;
    int fd;             /* the current file, once its data is read, else -1 */
    uint64_t data_left; /* its bytes still to read */
    size_t pad_left;    /* zeros after them, to the block's end */
    size_t end_left;    /* the end's zeros */
    bool shrank;        /* a file ended early: so does the archive */
    const char *failed; /* the file that ended it early, or couldn't be read, else NULL */
    int error;          /* why a read failed, an errno, after which every read of 1 byte or
                         * more fails; else 0 */
};

static size_t padding(uint64_t size)
{
    return (size_t)((BLOCK - size % BLOCK) % BLOCK);
}

/* Writes value in octal into a field of width bytes: width - 1 digits and a NUL. */
static void put_octal(char *field, size_t width, uint64_t value)
{
    field[width - 1] = '\0';
    for (size_t i = width - 1; i > 0; i--) {
        field[i - 1] = (char)('0' + (value & 7));
        value >>= 3;
    }
}

static void put_checksum(char *h)
{
    unsigned sum = 0;

    memset(h + 148, ' ', 8);
    for (size_t i = 0; i < BLOCK; i++)
        sum += (unsigned char)h[i];
    put_octal(h + 148, 7, sum); /* six digits and a NUL, then the space already there */
}

static void put_magic(char *h)
{
    memcpy(h + 257, "ustar", 6); /* with its NUL */
    memcpy(h + 263, "00", 2);
}

/*
 * Whether path fits the header's name and prefix fields, split at a '/': *prefix is then the
 * prefix's length, 0 for none.
 */
static bool name_fits(const char *path, size_t *prefix)
{
    size_t len = strlen(path);

    *prefix = 0;
    if (len <= 100)
        return true;
    for (size_t i = 1; i < len && i <= 155; i++) {
        size_t rest = len - i - 1;
        if (path[i] == '/' && rest > 0 && rest <= 100) {
            *prefix = i;
            return true;
        }
    }
    return false;
}

/* Puts path in the header's name and prefix fields, as name_fits splits it: false when it doesn't
 * fit, with the name field its first 100 bytes. */
static bool put_name(char *h, const char *path)
{
    size_t prefix;

    if (!name_fits(path, &prefix)) {
        memcpy(h, path, 100);
        return false;
    }
    if (prefix == 0) {
        memcpy(h, path, strlen(path));
    } else {
        memcpy(h + 345, path, prefix);
        memcpy(h, path + prefix + 1, strlen(path) - prefix - 1);
    }
    return true;
}

static size_t decimal_digits(uint64_t n)
{
    size_t digits = 1;

    while (n >= 10) {
        n /= 10;
        digits++;
    }
    return digits;
}

/* Writes n in decimal at out, with no NUL: how many digits. */
static size_t put_decimal(char *out, uint64_t n)
{
    size_t len = decimal_digits(n);

    for (size_t i = len; i > 0; i--) {
        out[i - 1] = (char)('0' + n % 10);
        n /= 10;
    }
    return len;
}

/* A pax record's length, "LENGTH key=value\n", which counts itself. */
static size_t pax_record_len(const char *key, const char *value)
{
    size_t base = strlen(key) + strlen(value) + 3, digits = 1, total;

    for (;;) {
        total = base + digits;
        if (decimal_digits(total) == digits)
            break;
        digits = decimal_digits(total);
    }
    return total;
}

/* Writes a pax record at out: its length, as pax_record_len gives it. */
static size_t put_pax_record(char *out, const char *key, const char *value)
{
    size_t total = pax_record_len(key, value), at = put_decimal(out, total);
    size_t key_len = strlen(key), value_len = strlen(value);

    out[at++] = ' ';
    memcpy(out + at, key, key_len);
    at += key_len;
    out[at++] = '=';
    memcpy(out + at, value, value_len);
    at += value_len;
    out[at] = '\n';
    return total;
}

/* Whether the entry's size needs a pax record, as its header's field can't hold it. */
static bool size_needs_pax(const entry *e)
{
    return e->type == ENTRY_FILE && e->size > MAX_OCTAL;
}

/* Writes the entry's size in decimal into number, NUL-terminated: for its pax record. */
static void size_text(const entry *e, char number[MAX_DECIMAL + 1])
{
    number[put_decimal(number, e->size)] = '\0';
}

/* The length of the entry's pax records: 0 when it needs none. */
static size_t pax_len(const entry *e)
{
    size_t prefix, len = 0;
    char number[MAX_DECIMAL + 1];

    if (!name_fits(e->path, &prefix))
        len += pax_record_len("path", e->path);
    if (e->link != NULL && strlen(e->link) > 100)
        len += pax_record_len("linkpath", e->link);
    if (size_needs_pax(e)) {
        size_text(e, number);
        len += pax_record_len("size", number);
    }
    return len;
}

/* The length of the entry's headers: a pax header and its records if it needs them, then its ustar
 * header. */
static size_t head_len(const entry *e)
{
    size_t pax = pax_len(e);

    return (pax > 0 ? BLOCK + pax + padding(pax) : 0) + BLOCK;
}

/* Writes the entry's headers at out, head_len(e) bytes, from the entry alone. */
static void put_head(char *out, const entry *e)
{
    char h[BLOCK];
    size_t pax = pax_len(e), at = 0;

    memset(h, 0, sizeof h);
    if (pax > 0) {
        char x[BLOCK], number[MAX_DECIMAL + 1];

        memset(x, 0, sizeof x);
        memcpy(x, "PaxHeader", 9);
        put_octal(x + 100, 8, 0644);
        put_octal(x + 108, 8, 0);
        put_octal(x + 116, 8, 0);
        put_octal(x + 124, 12, pax);
        put_octal(x + 136, 12, e->mtime < MAX_OCTAL ? e->mtime : MAX_OCTAL);
        x[156] = 'x';
        put_magic(x);
        put_checksum(x);
        memcpy(out, x, BLOCK);
        at = BLOCK;
        if (!put_name(h, e->path))
            at += put_pax_record(out + at, "path", e->path);
        if (e->link != NULL && strlen(e->link) > 100)
            at += put_pax_record(out + at, "linkpath", e->link);
        if (size_needs_pax(e)) {
            size_text(e, number);
            at += put_pax_record(out + at, "size", number);
        }
        memset(out + at, 0, padding(pax));
        at += padding(pax);
    } else {
        put_name(h, e->path);
    }
    if (e->link != NULL) {
        size_t link_len = strlen(e->link);
        memcpy(h + 157, e->link, link_len < 100 ? link_len : 100);
    }
    put_octal(h + 124, 12, e->type == ENTRY_FILE && !size_needs_pax(e) ? e->size : 0);
    /* Owned by no one in particular: so no setuid, setgid or sticky bit, which
     * tar run as root would give to root's files. */
    put_octal(h + 100, 8, e->mode & 0777);
    put_octal(h + 108, 8, 0);
    put_octal(h + 116, 8, 0);
    put_octal(h + 136, 12, e->mtime < MAX_OCTAL ? e->mtime : MAX_OCTAL);
    h[156] = e->type == ENTRY_DIR ? '5' : e->type == ENTRY_LINK ? '2' : '0';
    put_magic(h);
    put_checksum(h);
    memcpy(out + at, h, BLOCK);
}

/* The bytes the entry takes in the archive: its headers, and a file's data and padding. */
static uint64_t entry_bytes(const entry *e)
{
    uint64_t bytes = head_len(e);

    if (e->type == ENTRY_FILE)
        bytes += e->size + padding(e->size);
    return bytes;
}

/* An entry's headers, malloc'd: NULL when memory ran out. */
static char *entry_head(const entry *e, size_t *len)
{
    char *head;

    *len = head_len(e);
    head = malloc(*len);
    if (head != NULL)
        put_head(head, e);
    return head;
}

static uint64_t mtime_of(const struct stat *st)
{
    return st->st_mtime > 0 ? (uint64_t)st->st_mtime : 0;
}

/*
 * Sets the entry's kind, mode, time and a file's size from what lstat gave: false for sockets,
 * pipes and devices, which aren't files to send.
 */
static bool entry_from_stat(entry *e, const struct stat *st)
{
    if (S_ISDIR(st->st_mode)) {
        e->type = ENTRY_DIR;
    } else if (S_ISREG(st->st_mode)) {
        e->type = ENTRY_FILE;
        e->size = (uint64_t)st->st_size;
    } else if (S_ISLNK(st->st_mode)) {
        e->type = ENTRY_LINK;
    } else {
        return false;
    }
    e->mode = (unsigned)st->st_mode;
    e->mtime = mtime_of(st);
    return true;
}

/* The bytes to read a link's target into, from what lstat gave: its size and a NUL. */
static size_t link_cap(const struct stat *st)
{
    return st->st_size > 0 ? (size_t)st->st_size + 1 : 256;
}

/* What readlink's result, got bytes of cap, with errno err, means: 0 for a whole target, else an
 * errno. */
static int link_result(ssize_t got, size_t cap, int err)
{
    if (got < 0)
        return err;
    return (size_t)got >= cap ? ENAMETOOLONG : 0;
}

static void entry_clear(entry *e)
{
    free(e->path);
    free(e->source);
    free(e->link);
}

/* Writes "a/bsuffix" and a NUL at out, given each one's length. */
static void put_joined(char *out, const char *a, size_t a_len, const char *b, size_t b_len,
                       const char *suffix, size_t suffix_len)
{
    memcpy(out, a, a_len);
    out[a_len] = '/';
    memcpy(out + a_len + 1, b, b_len);
    memcpy(out + a_len + 1 + b_len, suffix, suffix_len);
    out[a_len + 1 + b_len + suffix_len] = '\0';
}

/* "a/bsuffix", malloc'd: NULL when memory ran out, or its length wouldn't fit a size_t. Copied, not
 * snprintf'd, which can't write more than INT_MAX bytes. */
static char *join(const char *a, const char *b, const char *suffix)
{
    size_t a_len = strlen(a), b_len = strlen(b), suffix_len = strlen(suffix);
    char *s;

    if (b_len > SIZE_MAX - 2 - a_len || suffix_len > SIZE_MAX - 2 - a_len - b_len)
        return NULL;
    s = malloc(a_len + b_len + suffix_len + 2);
    if (s != NULL)
        put_joined(s, a, a_len, b, b_len, suffix, suffix_len);
    return s;
}

static int add(ts_tar *t, entry *e)
{
    if (t->n == t->cap) {
        size_t cap = t->cap > 0 ? t->cap * 2 : 16;
        entry *grown = realloc(t->entries, cap * sizeof *grown);
        if (grown == NULL) {
            entry_clear(e);
            return ENOMEM;
        }
        t->entries = grown;
        t->cap = cap;
    }
    t->entries[t->n++] = *e;
    return 0;
}

static int compare_names(const void *a, const void *b)
{
    return strcmp(*(char *const *)a, *(char *const *)b);
}

static void free_names(char **names, size_t n)
{
    for (size_t i = 0; i < n; i++)
        free(names[i]);
    free(names);
}

/* Whether readdir's name is an entry's: not "." or "..". */
static bool listed(const char *name)
{
    return strcmp(name, ".") != 0 && strcmp(name, "..") != 0;
}

/*
 * Keeps each of n names in byte order once, at the front: how many. The names given twice are
 * moved after those, for their caller to free.
 */
static size_t keep_unique(char **names, size_t n)
{
    size_t kept = 1;

    if (n == 0)
        return 0;
    for (size_t i = 1; i < n; i++) {
        if (strcmp(names[i], names[kept - 1]) != 0) {
            char *name = names[kept];

            names[kept++] = names[i];
            names[i] = name;
        }
    }
    return kept;
}

/* The entry names of the folder open at fd, but "." and "..", in byte order, each once, though
 * readdir may give one twice while the folder changes: else a name could be a link and a folder,
 * with entries under it. It's listed from its start through a copy of fd, which fdopendir takes. */
static int list_names(int fd, char ***out, size_t *count)
{
    int again = fcntl(fd, F_DUPFD_CLOEXEC, 0);
    DIR *dir = again >= 0 ? fdopendir(again) : NULL;
    char **names = NULL;
    size_t n = 0, cap = 0, kept;
    struct dirent *d;
    int err = 0;

    *out = NULL;
    *count = 0;
    if (dir == NULL) {
        err = errno;
        if (again >= 0)
            close(again);
        return err;
    }
    rewinddir(dir);
    for (;;) {
        errno = 0;
        d = readdir(dir);
        if (d == NULL) {
            err = errno;
            break;
        }
        if (!listed(d->d_name))
            continue;
        if (n == cap) {
            size_t grown_cap = cap > 0 ? cap * 2 : 16;
            char **grown = realloc(names, grown_cap * sizeof *grown);
            if (grown == NULL) {
                err = ENOMEM;
                break;
            }
            names = grown;
            cap = grown_cap;
        }
        names[n] = strdup(d->d_name);
        if (names[n] == NULL) {
            err = ENOMEM;
            break;
        }
        n++;
    }
    closedir(dir);
    if (err != 0) {
        free_names(names, n);
        return err;
    }
    if (n > 1)
        qsort(names, n, sizeof *names, compare_names);
    kept = keep_unique(names, n);
    for (size_t i = kept; i < n; i++)
        free(names[i]);
    *out = names;
    *count = kept;
    return 0;
}

/* Whether cancel_fd, unless -1, is readable: the listing is to stop. */
static bool cancelled(int cancel_fd)
{
    struct pollfd pfd = {.fd = cancel_fd, .events = POLLIN, .revents = 0};

    return cancel_fd >= 0 && poll(&pfd, 1, 0) > 0 && (pfd.revents & POLLIN) != 0;
}

/* Keeps *where, unless one is kept already, as what couldn't be read: err, as given. */
static int failed_at(char **where, const char *source, int err)
{
    if (*where == NULL && err != ENOMEM)
        *where = strdup(source);
    return err;
}

/* Whether an entry's source is shorter than PATH_MAX, as lstat would need it: else ENAMETOOLONG. */
static bool source_fits(const char *source)
{
    return strlen(source) < PATH_MAX;
}

/* An entry's source below the folder chosen: its segments after the folder's path and a '/', or ""
 * for the folder itself. */
static const char *below(const ts_tar *t, const char *source)
{
    return source + t->root_len + (source[t->root_len] != '\0' ? 1 : 0);
}

/* The length of the first segment of s's first len bytes: up to a '/' or len. */
static size_t segment_len(const char *s, size_t len)
{
    size_t i = 0;

    while (i < len && s[i] != '/')
        i++;
    return i;
}

/* The length of rel's segments but its last, len bytes long, without the '/' after them: 0 for one
 * segment. */
static size_t folder_len(const char *rel, size_t len)
{
    while (len > 0 && rel[len - 1] != '/')
        len--;
    return len > 0 ? len - 1 : 0;
}

/* How a folder's segment is opened, never following a link: the folder to list, to read it; a
 * folder on the way as a path alone, which needs only search permission, as a path's lookup does. */
static int segment_flags(bool to_list)
{
    return O_CLOEXEC | O_DIRECTORY | O_NOFOLLOW | (to_list ? O_RDONLY : O_PATH);
}

/* What opening a folder's segment failed with, err, means, given whether fstatat then found the
 * segment, found, and what it found, st: ELOOP for a link, as for a file swapped for one, else err. */
static int segment_error(int err, bool found, const struct stat *st)
{
    return err == ENOTDIR && found && S_ISLNK(st->st_mode) ? ELOOP : err;
}

/* Whether opening a folder on the way failed as it does for one swapped for a link: then the
 * folder is named, rather than what was to be opened. */
static bool swapped(int err)
{
    return err == ELOOP;
}

/* The last of the first n entries that's a folder whose source is source's first len bytes: n if
 * none is. */
static size_t folder_entry(const entry *entries, size_t n, const char *source, size_t len)
{
    for (size_t i = n; i > 0; i--) {
        const entry *e = &entries[i - 1];

        if (e->type == ENTRY_DIR && strlen(e->source) == len && memcmp(e->source, source, len) == 0)
            return i - 1;
    }
    return n;
}

/*
 * Opens the folder at rel's first len bytes, segment by segment from the folder chosen, as
 * segment_flags says, the last to be listed if to_list: 0 with *fd, the folder chosen's own for
 * len 0, else an errno, ELOOP for a link, with *upto the length of rel's part whose last segment
 * couldn't be opened.
 * At most two are open at once besides the folder chosen.
 */
static int open_folder(const ts_tar *t, const char *rel, size_t len, bool to_list, int *fd,
                       size_t *upto)
{
    char name[NAME_BYTES];
    size_t at = 0;
    int dir = t->root_fd;

    while (at < len) {
        size_t seg = segment_len(rel + at, len - at);
        int next = -1, err = ENAMETOOLONG;

        *upto = at + seg;
        if (seg < sizeof name) {
            memcpy(name, rel + at, seg);
            name[seg] = '\0';
            next = openat(dir, name, segment_flags(to_list && at + seg == len));
            err = errno;
            if (next < 0 && err == ENOTDIR) {
                struct stat st;
                bool found = fstatat(dir, name, &st, AT_SYMLINK_NOFOLLOW) == 0;

                err = segment_error(err, found, &st);
            }
        }
        if (dir != t->root_fd)
            close(dir);
        if (next < 0)
            return err;
        dir = next;
        at += seg + 1;
    }
    *fd = dir;
    return 0;
}

/* Opens the folder at source, as open_folder does, to list it if to_list: an errno if it couldn't,
 * after which *where names the folder on the way found swapped, else named. */
static int open_listed(const ts_tar *t, const char *source, bool to_list, const char *named, int *fd,
                       char **where)
{
    const char *rel = below(t, source);
    size_t upto = 0, k;
    int err = open_folder(t, rel, strlen(rel), to_list, fd, &upto);

    if (err == 0)
        return 0;
    k = folder_entry(t->entries, t->n, source, (size_t)(rel - source) + upto);
    return failed_at(where, swapped(err) && k < t->n ? t->entries[k].source : named, err);
}

/* Closes the folder fd, unless it's the folder chosen's or -1. */
static void close_folder(const ts_tar *t, int fd)
{
    if (fd >= 0 && fd != t->root_fd)
        close(fd);
}

/*
 * Adds what the folder at source holds, as path/... in the archive. What
 * can't be read fails it, there and then, rather than once the archive gets
 * to it: *where then names it. It stops, ECANCELED, once cancel_fd says to.
 * Each folder is opened from the folder chosen, without following a link,
 * to list it, then again as a path for each entry, as lstat found each by
 * its path, and closed while the folders in it are walked.
 */
static int walk(ts_tar *t, const char *source, const char *path, int cancel_fd, char **where)
{
    char **names = NULL;
    size_t n = 0;
    int fd = -1, err = open_listed(t, source, true, source, &fd, where);

    if (err == 0 && (err = list_names(fd, &names, &n)) != 0)
        err = failed_at(where, source, err);

    for (size_t i = 0; err == 0 && i < n; i++) {
        entry e = {0};
        struct stat st;

        if (cancelled(cancel_fd)) {
            err = ECANCELED;
            break;
        }

        e.source = join(source, names[i], "");
        if (e.source == NULL) {
            err = ENOMEM;
            break;
        }
        if (!source_fits(e.source)) {
            err = failed_at(where, e.source, ENAMETOOLONG);
        } else { /* again, as lstat by path would find it: what fails names the entry */
            close_folder(t, fd);
            fd = -1;
            err = open_listed(t, source, false, e.source, &fd, where);
        }
        if (err == 0 && fstatat(fd, names[i], &st, AT_SYMLINK_NOFOLLOW) != 0)
            err = failed_at(where, e.source, errno);
        if (err != 0) {
            entry_clear(&e);
            break;
        }
        if (!entry_from_stat(&e, &st)) {
            entry_clear(&e);
            continue;
        }
        if (e.type == ENTRY_DIR) {
            e.path = join(path, names[i], "/");
        } else if (e.type == ENTRY_FILE) {
            int file = openat(fd, names[i], O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK);
            if (file < 0) {
                err = failed_at(where, e.source, errno);
                entry_clear(&e);
                break;
            }
            close(file);
            e.path = join(path, names[i], "");
        } else {
            size_t cap = link_cap(&st);
            ssize_t got;
            e.path = join(path, names[i], "");
            e.link = malloc(cap);
            if (e.link == NULL) {
                err = ENOMEM;
                entry_clear(&e);
                break;
            }
            got = readlinkat(fd, names[i], e.link, cap);
            err = link_result(got, cap, errno);
            if (err != 0) {
                err = failed_at(where, e.source, err);
                entry_clear(&e);
                break;
            }
            e.link[got] = '\0';
        }
        if (e.path == NULL) {
            err = ENOMEM;
            entry_clear(&e);
            break;
        }
        if (e.type == ENTRY_DIR) {
            char *sub_source = strdup(e.source), *sub_path = strndup(e.path, strlen(e.path) - 1);
            err = sub_source != NULL && sub_path != NULL ? add(t, &e) : ENOMEM;
            if (err == 0) {
                close_folder(t, fd);
                fd = -1;
                err = walk(t, sub_source, sub_path, cancel_fd, where);
            } else if (sub_source == NULL || sub_path == NULL) {
                entry_clear(&e);
            }
            free(sub_source);
            free(sub_path);
        } else {
            err = add(t, &e);
        }
    }
    close_folder(t, fd);
    free_names(names, n);
    return err;
}

ts_tar *ts_tar_open(const char *path, const char *name, int cancel_fd, int *err, char **where)
{
    ts_tar *t;
    entry top = {0};
    struct stat st;

    *where = NULL;
    /* One segment, so that every entry's name is relative and under it. */
    if (name[0] == '\0' || strcmp(name, ".") == 0 || strcmp(name, "..") == 0 ||
        strchr(name, '/') != NULL) {
        *err = EINVAL;
        return NULL;
    }
    *err = 0;
    t = calloc(1, sizeof *t);
    if (t == NULL) {
        *err = ENOMEM;
        return NULL;
    }
    t->fd = -1;
    t->root_fd = -1;
    t->root_len = strlen(path);
    if (stat(path, &st) != 0) {
        *err = failed_at(where, path, errno);
    } else if (!S_ISDIR(st.st_mode)) {
        *err = ENOTDIR;
    } else if ((t->root_fd = open(path, O_RDONLY | O_CLOEXEC | O_DIRECTORY)) < 0) {
        *err = failed_at(where, path, errno);
    } else {
        entry_from_stat(&top, &st);
        top.source = strdup(path);
        top.path = malloc(strlen(name) + 2);
        if (top.source == NULL || top.path == NULL) {
            entry_clear(&top);
            *err = ENOMEM;
        } else {
            size_t len = strlen(name);

            /* Copied, as snprintf can't write more than INT_MAX bytes. */
            memcpy(top.path, name, len);
            top.path[len] = '/';
            top.path[len + 1] = '\0';
            *err = add(t, &top);
        }
        if (*err == 0)
            *err = walk(t, path, name, cancel_fd, where);
    }
    if (*err != 0) {
        ts_tar_free(t);
        return NULL;
    }
    for (size_t i = 0; i < t->n; i++)
        t->size += entry_bytes(&t->entries[i]);
    t->size += END_BYTES;
    t->end_left = END_BYTES;
    return t;
}

uint64_t ts_tar_size(const ts_tar *tar)
{
    return tar->size;
}

static size_t smaller(size_t a, uint64_t b)
{
    return b < a ? (size_t)b : a;
}

/* What ts_tar_read does next, from the archive's state alone. */
typedef enum {
    STEP_HEAD,  /* copy the current entry's headers */
    STEP_OPEN,  /* open the current file, to read its data */
    STEP_DATA,  /* read its data */
    STEP_PAD,   /* the zeros after it */
    STEP_ENTRY, /* start the next entry */
    STEP_END,   /* the zeros that end the archive */
    STEP_DONE,  /* nothing more */
} read_step;

static read_step next_step(const ts_tar *t)
{
    if (t->head != NULL && t->head_off < t->head_len)
        return STEP_HEAD;
    if (t->data_left > 0)
        return t->fd < 0 ? STEP_OPEN : STEP_DATA;
    if (t->pad_left > 0)
        return STEP_PAD;
    if (t->next < t->n)
        return STEP_ENTRY;
    if (t->end_left > 0)
        return STEP_END;
    return STEP_DONE;
}

/* Copies up to n bytes of the current entry's headers into buf: how many. */
static size_t copy_head(ts_tar *t, char *buf, size_t n)
{
    size_t step = smaller(n, t->head_len - t->head_off);

    memcpy(buf, t->head + t->head_off, step);
    t->head_off += step;
    return step;
}

/* Writes up to n of the *left zeros into buf: how many. */
static size_t put_zeros(size_t *left, char *buf, size_t n)
{
    size_t step = smaller(n, *left);

    memset(buf, 0, step);
    *left -= step;
    return step;
}

/* Starts the next entry, whose headers, head_len bytes, t->head now holds. */
static void start_entry(ts_tar *t)
{
    t->head_off = 0;
    t->current = &t->entries[t->next++];
    t->data_left = t->current->type == ENTRY_FILE ? t->current->size : 0;
    t->pad_left = t->current->type == ENTRY_FILE ? padding(t->current->size) : 0;
}

/* Fails the archive's reads, from now on, with err, an errno, the current file's. */
static void fail(ts_tar *t, int err)
{
    t->failed = t->current->source;
    t->error = err;
}

/* What opening the current file found. */
typedef enum {
    OPENED,      /* it's still a regular file: its data is read */
    OPEN_FAILED, /* open or fstat failed: so does the read */
    OPEN_ENDED,  /* it's no longer a regular file: the archive ends early */
} open_result;

/* Decides from open's or fstat's errno, err, 0 if both worked, and fstat's st then. */
static open_result opened(ts_tar *t, int err, const struct stat *st)
{
    if (err != 0) {
        fail(t, err);
        return OPEN_FAILED;
    }
    if (!S_ISREG(st->st_mode)) {
        t->shrank = true; /* not the file listed: the archive ends early */
        t->failed = t->current->source;
        return OPEN_ENDED;
    }
    return OPENED;
}

/* Decides as opened does, but when a folder on the way to the current file couldn't be opened, the
 * one whose source is its first len bytes, len being less than all of it: that fails the read,
 * naming the folder if it was found swapped. */
static open_result opened_under(ts_tar *t, int err, size_t len, const struct stat *st)
{
    size_t k;

    if (len >= strlen(t->current->source))
        return opened(t, err, st);
    k = folder_entry(t->entries, t->next, t->current->source, len);
    fail(t, err);
    if (swapped(err) && k < t->next)
        t->failed = t->entries[k].source;
    return OPEN_FAILED;
}

/*
 * Opens the file at source under the folder chosen, each folder on the way as open_folder does,
 * and the file without following a link, or waiting, should a pipe have taken its place: 0 with
 * *fd, else an errno, with *upto the length of source's part that couldn't be opened, all of it
 * when the file itself couldn't.
 */
static int open_file(const ts_tar *t, const char *source, int *fd, size_t *upto)
{
    const char *rel = below(t, source);
    size_t len = strlen(rel), folder = folder_len(rel, len);
    int dir = -1, err = open_folder(t, rel, folder, false, &dir, upto);

    if (err != 0) {
        *upto += (size_t)(rel - source);
        return err;
    }
    *fd = openat(dir, rel + (folder > 0 ? folder + 1 : 0),
                 O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK);
    err = *fd < 0 ? errno : 0;
    close_folder(t, dir);
    *upto = strlen(source);
    return err;
}

/* What a read of the current file's data found. */
typedef enum {
    READ_AGAIN,  /* interrupted: it's read again */
    READ_FAILED, /* so does the archive's read */
    READ_ENDED,  /* the file shrank: the archive ends early */
    READ_SOME,   /* bytes, and more of the file to come */
    READ_ALL,    /* its last bytes: it's closed */
} read_result;

/* Decides from read's result, got, and its errno, err, adding the bytes read to *done. */
static read_result data_read(ts_tar *t, ssize_t got, int err, size_t *done)
{
    if (got < 0 && err == EINTR)
        return READ_AGAIN;
    if (got < 0) {
        fail(t, err);
        return READ_FAILED;
    }
    if (got == 0) {
        t->shrank = true;
        t->failed = t->current->source;
        return READ_ENDED;
    }
    *done += (size_t)got;
    t->data_left -= (uint64_t)got;
    return t->data_left == 0 ? READ_ALL : READ_SOME;
}

/* What a read that failed returns: the bytes read before, if any, else -1, with errno the
 * failure's. */
static ssize_t failed_read(const ts_tar *t, size_t done)
{
    errno = t->error;
    return done > 0 ? (ssize_t)done : -1;
}

ssize_t ts_tar_read(void *data, char *buf, size_t n)
{
    ts_tar *t = data;
    size_t done = 0;

    if (n == 0)
        return 0;
    if (t->error != 0) {
        errno = t->error;
        return -1;
    }
    while (done < n && !t->shrank) {
        read_step s = next_step(t);

        if (s == STEP_DONE)
            break;
        switch (s) {
        case STEP_HEAD:
            done += copy_head(t, buf + done, n - done);
            break;
        case STEP_OPEN: {
            struct stat st;
            size_t upto = 0;
            int err = open_file(t, t->current->source, &t->fd, &upto);

            if (err == 0 && fstat(t->fd, &st) != 0)
                err = errno;
            if (opened_under(t, err, upto, &st) == OPEN_FAILED)
                return failed_read(t, done);
            break;
        }
        case STEP_DATA: {
            ssize_t got = read(t->fd, buf + done, smaller(n - done, t->data_left));

            switch (data_read(t, got, got < 0 ? errno : 0, &done)) {
            case READ_FAILED:
                return failed_read(t, done);
            case READ_ALL:
                close(t->fd);
                t->fd = -1;
                break;
            case READ_AGAIN:
            case READ_ENDED:
            case READ_SOME:
            default:
                break;
            }
            break;
        }
        case STEP_PAD:
            done += put_zeros(&t->pad_left, buf + done, n - done);
            break;
        case STEP_ENTRY:
            free(t->head);
            t->head = entry_head(&t->entries[t->next], &t->head_len);
            if (t->head == NULL) { /* the entry isn't skipped: the read fails */
                t->error = ENOMEM;
                return failed_read(t, done);
            }
            start_entry(t);
            break;
        case STEP_END:
            done += put_zeros(&t->end_left, buf + done, n - done);
            break;
        case STEP_DONE:
        default:
            break;
        }
    }
    return (ssize_t)done;
}

const char *ts_tar_failed(const ts_tar *tar)
{
    return tar->failed;
}

void ts_tar_free(ts_tar *tar)
{
    if (tar == NULL)
        return;
    if (tar->fd >= 0)
        close(tar->fd);
    if (tar->root_fd >= 0)
        close(tar->root_fd);
    for (size_t i = 0; i < tar->n; i++)
        entry_clear(&tar->entries[i]);
    free(tar->entries);
    free(tar->head);
    free(tar);
}
