#include "tar.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "strbuf.h"

#define BLOCK 512
#define END_BYTES (2 * BLOCK) /* two zero blocks end an archive */
#define MAX_OCTAL 077777777777ULL /* the largest number a 12-byte header field holds */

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

/* Puts path in the header's name and prefix fields, split at a '/': false when it doesn't fit. */
static bool put_name(char *h, const char *path)
{
    size_t len = strlen(path);

    if (len <= 100) {
        memcpy(h, path, len);
        return true;
    }
    for (size_t i = 1; i < len && i <= 155; i++) {
        size_t rest = len - i - 1;
        if (path[i] == '/' && rest > 0 && rest <= 100) {
            memcpy(h + 345, path, i);
            memcpy(h, path + i + 1, rest);
            return true;
        }
    }
    return false;
}

static size_t decimal_digits(size_t n)
{
    size_t digits = 1;

    while (n >= 10) {
        n /= 10;
        digits++;
    }
    return digits;
}

/* Appends a pax record, "LENGTH key=value\n", its length counting itself. */
static void pax_record(ts_strbuf *b, const char *key, const char *value)
{
    size_t base = strlen(key) + strlen(value) + 3, digits = 1, total;
    char number[32];

    for (;;) {
        total = base + digits;
        if (decimal_digits(total) == digits)
            break;
        digits = decimal_digits(total);
    }
    snprintf(number, sizeof number, "%zu ", total);
    ts_strbuf_append_str(b, number);
    ts_strbuf_append_str(b, key);
    ts_strbuf_append_str(b, "=");
    ts_strbuf_append_str(b, value);
    ts_strbuf_append_str(b, "\n");
}

/* An entry's headers: a pax header and its records if it needs them, then its ustar header. */
static char *entry_head(const entry *e, size_t *len)
{
    char h[BLOCK];
    ts_strbuf pax, out;
    char *records;
    size_t pax_len = 0;

    memset(h, 0, sizeof h);
    ts_strbuf_init(&pax);
    if (!put_name(h, e->path)) {
        pax_record(&pax, "path", e->path);
        memcpy(h, e->path, 100);
    }
    if (e->link != NULL) {
        size_t link_len = strlen(e->link);
        if (link_len > 100)
            pax_record(&pax, "linkpath", e->link);
        memcpy(h + 157, e->link, link_len < 100 ? link_len : 100);
    }
    if (e->type == ENTRY_FILE && e->size > MAX_OCTAL) {
        char number[32];
        snprintf(number, sizeof number, "%llu", (unsigned long long)e->size);
        pax_record(&pax, "size", number);
        put_octal(h + 124, 12, 0);
    } else {
        put_octal(h + 124, 12, e->type == ENTRY_FILE ? e->size : 0);
    }
    /* Owned by no one in particular: so no setuid, setgid or sticky bit, which
     * tar run as root would give to root's files. */
    put_octal(h + 100, 8, e->mode & 0777);
    put_octal(h + 108, 8, 0);
    put_octal(h + 116, 8, 0);
    put_octal(h + 136, 12, e->mtime < MAX_OCTAL ? e->mtime : MAX_OCTAL);
    h[156] = e->type == ENTRY_DIR ? '5' : e->type == ENTRY_LINK ? '2' : '0';
    put_magic(h);
    put_checksum(h);

    records = ts_strbuf_finish(&pax, &pax_len);
    if (records == NULL)
        return NULL;
    ts_strbuf_init(&out);
    if (pax_len > 0) {
        char x[BLOCK];
        static const char zeros[BLOCK];

        memset(x, 0, sizeof x);
        memcpy(x, "PaxHeader", 9);
        put_octal(x + 100, 8, 0644);
        put_octal(x + 108, 8, 0);
        put_octal(x + 116, 8, 0);
        put_octal(x + 124, 12, pax_len);
        put_octal(x + 136, 12, e->mtime < MAX_OCTAL ? e->mtime : MAX_OCTAL);
        x[156] = 'x';
        put_magic(x);
        put_checksum(x);
        ts_strbuf_append(&out, x, BLOCK);
        ts_strbuf_append(&out, records, pax_len);
        ts_strbuf_append(&out, zeros, padding(pax_len));
    }
    free(records);
    ts_strbuf_append(&out, h, BLOCK);
    return ts_strbuf_finish(&out, len);
}

static void entry_clear(entry *e)
{
    free(e->path);
    free(e->source);
    free(e->link);
}

static char *join(const char *a, const char *b, const char *suffix)
{
    size_t n = strlen(a) + strlen(b) + strlen(suffix) + 2;
    char *s = malloc(n);

    if (s != NULL)
        snprintf(s, n, "%s/%s%s", a, b, suffix);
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

/* A folder's entry names, but "." and "..", in byte order, each once, though readdir may give one
 * twice while the folder changes: else a name could be a link and a folder, with entries under it. */
static int list_names(const char *source, char ***out, size_t *count)
{
    DIR *dir = opendir(source);
    char **names = NULL;
    size_t n = 0, cap = 0;
    struct dirent *d;
    int err = 0;

    *out = NULL;
    *count = 0;
    if (dir == NULL)
        return errno;
    for (;;) {
        errno = 0;
        d = readdir(dir);
        if (d == NULL) {
            err = errno;
            break;
        }
        if (strcmp(d->d_name, ".") == 0 || strcmp(d->d_name, "..") == 0)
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
    if (n > 1) {
        size_t kept = 1;

        qsort(names, n, sizeof *names, compare_names);
        for (size_t i = 1; i < n; i++) {
            if (strcmp(names[i], names[kept - 1]) == 0)
                free(names[i]);
            else
                names[kept++] = names[i];
        }
        n = kept;
    }
    *out = names;
    *count = n;
    return 0;
}

static uint64_t mtime_of(const struct stat *st)
{
    return st->st_mtime > 0 ? (uint64_t)st->st_mtime : 0;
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

/*
 * Adds what the folder at source holds, as path/... in the archive. What
 * can't be read fails it, there and then, rather than once the archive gets
 * to it: *where then names it. It stops, ECANCELED, once cancel_fd says to.
 */
static int walk(ts_tar *t, const char *source, const char *path, int cancel_fd, char **where)
{
    char **names;
    size_t n;
    int err = list_names(source, &names, &n);

    if (err != 0)
        return failed_at(where, source, err);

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
        if (lstat(e.source, &st) != 0) {
            err = failed_at(where, e.source, errno);
            entry_clear(&e);
            break;
        }
        e.mode = (unsigned)st.st_mode;
        e.mtime = mtime_of(&st);
        if (S_ISDIR(st.st_mode)) {
            e.type = ENTRY_DIR;
            e.path = join(path, names[i], "/");
        } else if (S_ISREG(st.st_mode)) {
            int fd = open(e.source, O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK);
            if (fd < 0) {
                err = failed_at(where, e.source, errno);
                entry_clear(&e);
                break;
            }
            close(fd);
            e.type = ENTRY_FILE;
            e.size = (uint64_t)st.st_size;
            e.path = join(path, names[i], "");
        } else if (S_ISLNK(st.st_mode)) {
            size_t cap = st.st_size > 0 ? (size_t)st.st_size + 1 : 256;
            ssize_t got;
            e.type = ENTRY_LINK;
            e.path = join(path, names[i], "");
            e.link = malloc(cap);
            if (e.link == NULL) {
                err = ENOMEM;
                entry_clear(&e);
                break;
            }
            got = readlink(e.source, e.link, cap);
            if (got < 0 || (size_t)got >= cap) {
                err = failed_at(where, e.source, got < 0 ? errno : ENAMETOOLONG);
                entry_clear(&e);
                break;
            }
            e.link[got] = '\0';
        } else { /* sockets, pipes and devices aren't files to send */
            entry_clear(&e);
            continue;
        }
        if (e.path == NULL) {
            err = ENOMEM;
            entry_clear(&e);
            break;
        }
        if (e.type == ENTRY_DIR) {
            char *sub_source = strdup(e.source), *sub_path = strndup(e.path, strlen(e.path) - 1);
            err = sub_source != NULL && sub_path != NULL ? add(t, &e) : ENOMEM;
            if (err == 0)
                err = walk(t, sub_source, sub_path, cancel_fd, where);
            else if (sub_source == NULL || sub_path == NULL)
                entry_clear(&e);
            free(sub_source);
            free(sub_path);
        } else {
            err = add(t, &e);
        }
    }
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
    if (stat(path, &st) != 0) {
        *err = failed_at(where, path, errno);
    } else if (!S_ISDIR(st.st_mode)) {
        *err = ENOTDIR;
    } else {
        top.type = ENTRY_DIR;
        top.mode = (unsigned)st.st_mode;
        top.mtime = mtime_of(&st);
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
    for (size_t i = 0; *err == 0 && i < t->n; i++) {
        size_t head_len = 0;
        char *head = entry_head(&t->entries[i], &head_len);
        if (head == NULL) {
            *err = ENOMEM;
            break;
        }
        free(head);
        t->size += head_len;
        if (t->entries[i].type == ENTRY_FILE)
            t->size += t->entries[i].size + padding(t->entries[i].size);
    }
    if (*err != 0) {
        ts_tar_free(t);
        return NULL;
    }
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
        if (t->head != NULL && t->head_off < t->head_len) {
            size_t step = smaller(n - done, t->head_len - t->head_off);
            memcpy(buf + done, t->head + t->head_off, step);
            t->head_off += step;
            done += step;
        } else if (t->data_left > 0) {
            ssize_t got;
            if (t->fd < 0) {
                struct stat st;
                /* Without waiting, should a pipe have taken the file's place. */
                t->fd = open(t->current->source, O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK);
                if (t->fd < 0) {
                    t->failed = t->current->source;
                    t->error = errno;
                    return done > 0 ? (ssize_t)done : -1;
                }
                if (fstat(t->fd, &st) != 0) {
                    t->failed = t->current->source;
                    t->error = errno;
                    return done > 0 ? (ssize_t)done : -1;
                }
                if (!S_ISREG(st.st_mode)) {
                    t->shrank = true; /* not the file listed: the archive ends early */
                    t->failed = t->current->source;
                    break;
                }
            }
            got = read(t->fd, buf + done, smaller(n - done, t->data_left));
            if (got < 0 && errno == EINTR)
                continue;
            if (got < 0) {
                t->failed = t->current->source;
                t->error = errno;
                return done > 0 ? (ssize_t)done : -1;
            }
            if (got == 0) {
                t->shrank = true;
                t->failed = t->current->source;
                break;
            }
            done += (size_t)got;
            t->data_left -= (uint64_t)got;
            if (t->data_left == 0) {
                close(t->fd);
                t->fd = -1;
            }
        } else if (t->pad_left > 0) {
            size_t step = smaller(n - done, t->pad_left);
            memset(buf + done, 0, step);
            t->pad_left -= step;
            done += step;
        } else if (t->next < t->n) {
            free(t->head);
            t->head = entry_head(&t->entries[t->next], &t->head_len);
            t->head_off = 0;
            if (t->head == NULL) { /* the entry isn't skipped: the read fails */
                t->error = ENOMEM;
                errno = ENOMEM;
                return done > 0 ? (ssize_t)done : -1;
            }
            t->current = &t->entries[t->next++];
            t->data_left = t->current->type == ENTRY_FILE ? t->current->size : 0;
            t->pad_left = t->current->type == ENTRY_FILE ? padding(t->current->size) : 0;
        } else if (t->end_left > 0) {
            size_t step = smaller(n - done, t->end_left);
            memset(buf + done, 0, step);
            t->end_left -= step;
            done += step;
        } else {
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
    for (size_t i = 0; i < tar->n; i++)
        entry_clear(&tar->entries[i]);
    free(tar->entries);
    free(tar->head);
    free(tar);
}
