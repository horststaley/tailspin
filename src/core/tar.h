/*
 * A folder as a tar archive, made as it's read, for Taildrop, which sends
 * files, to send a folder. Its size is known before it's read, as a
 * request's Content-Length must be.
 */
#ifndef TAILSPIN_TAR_H
#define TAILSPIN_TAR_H

#include <stdint.h>
#include <sys/types.h>

typedef struct ts_tar ts_tar;

/*
 * Lists the folder at path, its files, folders and symbolic links, each folder's
 * entries in byte order; other kinds of file are left out. In the archive, the
 * folder is called name, one path segment: NULL with EINVAL if it's empty, "."
 * or "..", or holds a '/'. Each file is opened once, to find out at once what
 * can't be read. NULL with *err set to an errno if something can't be read,
 * and *where to its path (malloc'd; NULL when memory ran out); else *where is
 * NULL. A long listing stops, NULL with ECANCELED, once cancel_fd, unless -1,
 * is readable. Nothing outside the folder is read: path may be a link, but
 * every folder in it is opened without following one, so that a folder swapped
 * for a link can't be read, ELOOP, and *where names it. A swap is found when
 * that folder is next opened: one swapped back meanwhile, or not opened again,
 * goes unnoticed, and nothing outside is read. At most 3 files are open at
 * once, however deep the folder, 1 of them for as long as the archive.
 */
ts_tar *ts_tar_open(const char *path, const char *name, int cancel_fd, int *err, char **where);

/*
 * The archive's size in bytes: POSIX ustar, with pax headers for long names and
 * large files; its entries are owned by user and group 0, unnamed, with their
 * permissions but no setuid, setgid or sticky bit.
 */
uint64_t ts_tar_size(const ts_tar *tar);

/*
 * A ts_localapi_read_fn: reads up to n of the archive's next bytes into buf.
 * Returns how many, 0 at its end, or -1 with errno set when a file can't be
 * read or memory ran out; after that, every read of 1 byte or more fails the
 * same way. A call that read some bytes first returns those, and the next
 * fails. A file that shrank since ts_tar_open ends the archive early, with 0.
 * A folder on the way to a file, swapped for a link since, fails it, ELOOP.
 */
ssize_t ts_tar_read(void *tar, char *buf, size_t n);

/* Where the file is here that ts_tar_read couldn't read, or the folder on the
 * way to it found swapped, or the file that ended the archive early; NULL
 * while none has. */
const char *ts_tar_failed(const ts_tar *tar);

void ts_tar_free(ts_tar *tar);

#endif
