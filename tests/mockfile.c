/*
 * mockfile.c - src/file.c with failures to order
 *
 * The real file.c is compiled in here under other names, and each of
 * its calls is made through a function that first asks whether the test
 * wants this one to fail.
 */

#include <errno.h>

#include "mockfile.h"

#define file_create real_create
#define file_write  real_write
#define file_close  real_close
#define file_rename real_rename
#define file_remove real_remove
#include "../src/file.c"
#undef file_create
#undef file_write
#undef file_close
#undef file_rename
#undef file_remove

struct mockfile mockfile;

void mockfile_reset(void)
{
    static const struct mockfile none;

    mockfile = none;
}

static int fails(struct mock_fail *f)
{
    if (f->nth == 0)
        return 0;
    if (f->nth > 1) {
        f->nth--;
        return 0;
    }
    if (f->count > 1)
        f->count--;
    else
        f->nth = 0;
    return 1;
}

int file_create(const char *path)
{
    mockfile.creates++;
    if (fails(&mockfile.create)) {
        errno = EACCES;
        return -1;
    }
    return real_create(path);
}

int file_write(int fd, const void *buf, unsigned n)
{
    if (fails(&mockfile.lost))
        return (int)n;
    if (fails(&mockfile.write)) {
        if (mockfile.short_write)
            return real_write(fd, buf, n / 2);
        errno = EIO;
        return -1;
    }
    return real_write(fd, buf, n);
}

int file_close(int fd)
{
    int result = real_close(fd);

    if (fails(&mockfile.close)) {
        errno = EIO;
        return -1;
    }
    return result;
}

int file_rename(const char *from, const char *to)
{
    mockfile.renames++;
    if (fails(&mockfile.rename)) {
        errno = EACCES;
        return -1;
    }
    return real_rename(from, to);
}

int file_remove(const char *path)
{
    mockfile.removes++;
    if (fails(&mockfile.remove)) {
        errno = EACCES;
        return -1;
    }
    return real_remove(path);
}
