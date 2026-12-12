/*
 * file.c - the calls on DOS for the files FDIMG makes (file.h), by the
 * C library; on the host, where the tests run, by POSIX
 */

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>

#ifdef __WATCOMC__
#include <direct.h>
#include <dos.h>
#include <io.h>
#else
#include <sys/stat.h>
#include <time.h>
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

#ifdef __WATCOMC__

int file_attr(const char *path)
{
    unsigned attr;

    if (_dos_getfileattr(path, &attr) != 0)
        return -1;
    return (int)(attr & 0xFF);
}

int file_mkdir(const char *path)
{
    return mkdir(path) == 0 ? 0 : -1;
}

int file_set_time(int fd, unsigned date, unsigned time)
{
    return _dos_setftime(fd, date, time) == 0 ? 0 : -1;
}

int file_set_attr(const char *path, unsigned attr)
{
    return _dos_setfileattr(path, attr) == 0 ? 0 : -1;
}

#else

/* The host has no hidden, system or archive bits: read-only is a file
 * no one may write, and the rest are left to the tests' mockfile.c to
 * record. */
int file_attr(const char *path)
{
    struct stat st;
    int attr = 0;

    if (stat(path, &st) != 0)
        return -1;
    if (S_ISDIR(st.st_mode))
        attr |= FILE_DIR;
    else
        attr |= FILE_ARCH;
    if ((st.st_mode & S_IWUSR) == 0)
        attr |= FILE_RDONLY;
    return attr;
}

int file_mkdir(const char *path)
{
    return mkdir(path, 0777) == 0 ? 0 : -1;
}

/* DOS's date and time are local time, as the host's clock shows it. */
int file_set_time(int fd, unsigned date, unsigned time)
{
    struct tm tm = { 0 };
    struct timespec ts[2];

    tm.tm_year = (int)(date >> 9) + 80;
    tm.tm_mon = (int)((date >> 5) & 15) - 1;
    tm.tm_mday = (int)(date & 31);
    tm.tm_hour = (int)(time >> 11);
    tm.tm_min = (int)((time >> 5) & 63);
    tm.tm_sec = (int)(time & 31) * 2;
    tm.tm_isdst = -1;
    ts[0].tv_sec = ts[1].tv_sec = mktime(&tm);
    ts[0].tv_nsec = ts[1].tv_nsec = 0;
    return futimens(fd, ts) == 0 ? 0 : -1;
}

int file_set_attr(const char *path, unsigned attr)
{
    return chmod(path, (attr & FILE_RDONLY) ? 0444 : 0644) == 0 ? 0 : -1;
}

#endif
