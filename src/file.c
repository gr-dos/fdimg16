/*
 * file.c - the image file's calls on DOS (file.h), by the C library
 */

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>

#ifdef __WATCOMC__
#include <io.h>
#else
#include <unistd.h>
#ifndef O_BINARY
#define O_BINARY 0
#endif
#endif

#include "file.h"

int file_create(const char *path)
{
    return open(path, O_WRONLY | O_CREAT | O_EXCL | O_BINARY, 0600);
}

int file_write(int fd, const void *buf, unsigned n)
{
    return (int)write(fd, buf, n);
}

int file_close(int fd)
{
    return close(fd) == 0 ? 0 : -1;
}

int file_rename(const char *from, const char *to)
{
    /* DOS does not rename onto a file.  Other systems do, and the
     * host tests run on one. */
    if (access(to, 0) == 0) {
        errno = EEXIST;
        return -1;
    }
    return rename(from, to) == 0 ? 0 : -1;
}

int file_remove(const char *path)
{
    return remove(path) == 0 ? 0 : -1;
}

int file_exists(const char *path)
{
    return access(path, 0) == 0;
}

long file_length(const char *path)
{
    int fd = open(path, O_RDONLY | O_BINARY);
    long size;

    if (fd < 0)
        return -1;
    size = lseek(fd, 0L, SEEK_END);
    close(fd);
    return size;
}
