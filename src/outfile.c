/*
 * outfile.c - making a file under a temporary name (see outfile.h)
 */

#include <errno.h>
#include <stdio.h>
#include <string.h>

#include "file.h"
#include "out.h"
#include "outfile.h"

/* The nth name ~FDInnn.$$$ in the directory of the path. */
static void scratch_at(const char *path, char *out, unsigned n)
{
    unsigned dir = strlen(path);

    while (dir > 0 && path[dir - 1] != '\\' && path[dir - 1] != '/' &&
           path[dir - 1] != ':')
        dir--;
    memcpy(out, path, dir);
    strcpy(out + dir, "~FDI000.$$$");
    out[dir + 4] = (char)('0' + n / 100);
    out[dir + 5] = (char)('0' + n / 10 % 10);
    out[dir + 6] = (char)('0' + n % 10);
}

int outfile_fits(const char *path)
{
    return strlen(path) + sizeof "~FDI000.$$$" <= PATH_BYTES;
}

int outfile_create(const char *path, char *temp)
{
    unsigned i;
    int fd;

    for (i = 0; i < SCRATCH_NAMES; i++) {
        scratch_at(path, temp, i);
        fd = file_create(temp);
        if (fd >= 0 || errno != EEXIST)
            return fd;
    }
    errno = EEXIST;
    return -1;
}

void outfile_discard(const char *temp)
{
    if (file_remove(temp) != 0 && file_exists(temp)) {
        out_str(stderr, "This file could not be removed and is left on "
                        "the disk: ");
        out_str(stderr, temp);
        fputc('\n', stderr);
    }
}

int outfile_publish(const char *path, const char *temp, int overwrite,
                    const char *what)
{
    static char aside[PATH_BYTES];
    unsigned i;
    int e;

    aside[0] = '\0';
    if (file_exists(path)) {
        if (!overwrite) {
            /* made by something else since FDIMG looked */
            out_error(path, " exists; give --overwrite to replace it",
                      (char *)NULL);
            outfile_discard(temp);
            return 0;
        }
        for (i = 0; i < SCRATCH_NAMES; i++) {
            scratch_at(path, aside, i);
            if (file_exists(aside))
                continue;
            if (file_rename(path, aside) == 0)
                break;
            if (!file_exists(aside))
                i = SCRATCH_NAMES;      /* not for the name being taken */
        }
        if (i >= SCRATCH_NAMES) {
            out_error("cannot replace ", path, ": the existing file "
                      "cannot be renamed aside", (char *)NULL);
            out_str(stderr, "It is unchanged.\n");
            outfile_discard(temp);
            return 0;
        }
    }
    /* Never onto a file: file_rename fails if one has the name now. */
    if (file_rename(temp, path) != 0) {
        e = errno;
        out_error("cannot name the ", what, " ", path, ": ", strerror(e),
                  (char *)NULL);
        if (aside[0] == '\0') {
            outfile_discard(temp);
        } else if (file_rename(aside, path) == 0) {
            out_str(stderr, "The existing ");
            out_str(stderr, what);
            out_str(stderr, " is unchanged.\n");
            outfile_discard(temp);
        } else {
            /* both are whole, under other names: keep both */
            out_str(stderr, "The existing ");
            out_str(stderr, what);
            out_str(stderr, " could not be put back.  It is kept as: ");
            out_str(stderr, aside);
            out_str(stderr, "\nThe new ");
            out_str(stderr, what);
            out_str(stderr, " is kept as: ");
            out_str(stderr, temp);
            fputc('\n', stderr);
        }
        return 0;
    }
    if (aside[0] != '\0' && file_remove(aside) != 0 && file_exists(aside)) {
        out_error("the ", what, " was replaced, but the old one could not "
                  "be removed and is kept as: ", aside, (char *)NULL);
    }
    return 1;
}
