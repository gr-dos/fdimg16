/*
 * mockfile.c - src/file.c with failures to order
 *
 * The real file.c is compiled in here under other names, and each of
 * its calls is made through a function that first asks whether the test
 * wants this one to fail.
 */

#include <errno.h>
#include <string.h>

#include "mockfile.h"

#define file_create   real_create
#define file_write    real_write
#define file_close    real_close
#define file_rename   real_rename
#define file_remove   real_remove
#define file_mkdir    real_mkdir
#define file_set_time real_set_time
#define file_set_attr real_set_attr
#include "../src/file.c"
#undef file_create
#undef file_write
#undef file_close
#undef file_rename
#undef file_remove
#undef file_mkdir
#undef file_set_time
#undef file_set_attr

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
    mockfile.writes++;
    if (mockfile.write_hook != NULL && mockfile.write_hook_after != 0 &&
        mockfile.writes > mockfile.write_hook_after) {
        mockfile.write_hook_after = 0;
        mockfile.write_hook();
    }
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

int file_mkdir(const char *path)
{
    mockfile.mkdirs++;
    if (fails(&mockfile.mkdir)) {
        errno = EACCES;
        return -1;
    }
    return real_mkdir(path);
}

int file_set_time(int fd, unsigned date, unsigned time)
{
    if (fails(&mockfile.set_time)) {
        errno = EACCES;
        return -1;
    }
    return real_set_time(fd, date, time);
}

int file_set_attr(const char *path, unsigned attr)
{
    mockfile.attr_sets++;
    mockfile.last_attr = attr;
    strncpy(mockfile.last_attr_path, path, sizeof mockfile.last_attr_path - 1);
    if (fails(&mockfile.set_attr)) {
        errno = EACCES;
        return -1;
    }
    return real_set_attr(path, attr);
}
