/*
 * fsimg.h - the FAT12 filesystem in an image file, for LIST, EXTRACT
 * and INFO of an image
 *
 * The image is opened read-only and read with ordinary DOS file calls,
 * a sector or a chunk at a time: nothing is loaded whole but the first
 * copy of the FAT (6 KB at most).  No floppy drive is touched.
 *
 * Nothing in the image is trusted.  The boot sector is checked as for
 * --allocated (fat.c), and the image must hold the whole volume.  Every
 * other copy of the FAT is compared with the first, and a cluster
 * whose entries differ cannot be part of any chain that is followed.
 * A chain is followed only through clusters of the volume that are
 * neither free, bad nor reserved; a file's chain must have exactly as
 * many clusters as its size needs, and a directory's no more than the
 * volume has.  Names must be valid DOS names and not devices'.  What
 * fails is reported, with the reason, and never taken as good.
 */

#ifndef FSIMG_H
#define FSIMG_H

#include "fat.h"

/* Directories below the root that are followed: DOS's 64-character
 * paths have room for no more. */
#define DIR_DEPTH 32

/* An image path's most characters ("GAMES\SAVES\GAME1.SAV") */
#define IPATH_BYTES 128

struct vol {
    int fd;
    const char *path;
    unsigned long length;       /* of the image file */
    struct plan plan;           /* the boot sector, and the first FAT */
    unsigned long cluster_bytes;
    unsigned long root_at;      /* byte offset of the root directory */
    unsigned long data_at;      /* ... and of cluster 2 */
    unsigned differ;            /* clusters whose entries the copies of
                                   the FAT disagree on */
    int have_label;
    char label[12];             /* the root's volume label */
    unsigned char oem[8];
};

/* A directory entry that is a file or a directory, not deleted, a
 * volume label, a long name's part, "." or "..". */
struct entry {
    unsigned char raw[11];      /* the name as stored, 05h made E5h */
    char name[13];              /* "NAME.EXT"; ? for what cannot be shown */
    unsigned char attr;
    unsigned time, date;
    unsigned first;             /* cluster */
    unsigned long size;
    const char *bad;            /* null, or why the entry is not trusted */
};

/* Where a reading of a directory is. */
struct dir {
    unsigned first;             /* 0 for the root */
    unsigned cluster;           /* the cluster `index` is in */
    unsigned long index;        /* the next entry */
    int mark;                   /* mark its clusters as seen (vol_walk) */
    int checked;                /* its whole chain has been checked */
    int ended;
};

/* The cluster the last reason given (*why) is about, 0 if none. */
extern unsigned fsimg_cluster;

/* Opens the image read-only and checks its filesystem.  Returns a null
 * pointer, or why it cannot be read; *open_failed is set if the file
 * could not be opened at all (errno says why).  Either way vol_close
 * may be called. */
const char *vol_open(struct vol *v, const char *path, int *open_failed);
void vol_close(struct vol *v);

/* Forgets the directory clusters seen so far: the start of a walk. */
void vol_walk(struct vol *v);

/* Reads n bytes at offset of the image.  Returns 0, or -1. */
int vol_read(struct vol *v, unsigned long offset, void *buf, unsigned n);

/* The byte offset of cluster n. */
unsigned long vol_cluster_at(const struct vol *v, unsigned n);

/* The cluster after n in its chain: 1 and *next, 0 at the end of the
 * chain, or -1 and *why if n's entry cannot be followed. */
int vol_next(const struct vol *v, unsigned n, unsigned *next,
             const char **why);

/* Checks the chain of a file of `size` bytes from cluster `first`.
 * Returns a null pointer, or why it is not the file's. */
const char *vol_chain_check(const struct vol *v, unsigned first,
                            unsigned long size);

void dir_begin(struct dir *d, unsigned first, int mark);

/* The next entry of a directory: 1 and *e, 0 at its end, or -1 and *why
 * if it cannot be read on (a broken chain, a loop, a read that
 * failed). */
int dir_next(struct vol *v, struct dir *d, struct entry *e, const char **why);

/* Whether two entries of the directory at `first` have the same name,
 * which is a damaged directory: which one is meant cannot be told, and
 * extracted, one would replace the other.  Names are hashed into a
 * bitmap, and only a name whose bit is already set is looked for among
 * the entries before it.  Returns a null pointer, or why the directory
 * cannot be trusted. */
const char *dir_unique(struct vol *v, unsigned first);

/* Finds the image path `path` ("GAMES\FOO.EXE", either slash; "" for
 * the root, which is given as a directory of first cluster 0).
 * Returns 1 and *e, 0 if it is not there, or -1 and *why (a name that
 * is in its directory twice, too). */
int vol_lookup(struct vol *v, const char *path, struct entry *e,
               const char **why);

/* DOS names and wildcards */

/* Parses n characters of s, one name ("readme.txt", "*.E?E" if wild),
 * into the 11 bytes of a directory entry, upper case, padded with
 * spaces; * fills the rest of its part with ?.  Returns 1, or 0 if it
 * is no DOS name.  *wild is set if it has a wildcard. */
int name_parse(const char *s, unsigned n, unsigned char *out, int *wild);

/* Whether a name matches a pattern: ? matches any character, the
 * padding too, so that "*" is a name with no extension and "*.*"
 * every name, as in DOS. */
int name_match(const unsigned char *pattern, const unsigned char *name);

/* "NAME.EXT" from the 11 bytes; characters that cannot be shown are ?. */
void name_format(const unsigned char *raw, char *out);

/* Whether the 11 bytes are a name DOS can have and FDIMG can make:
 * returns a null pointer, or why not. */
const char *name_check(const unsigned char *raw);

/* Whether a name that name_check passes is one EXTRACT makes: one of
 * ASCII only.  DOS folds the case of characters from 80h by the code
 * page's table, which the image does not say, so two names that differ
 * there may be one file's; such names are listed but not extracted. */
const char *name_extractable(const unsigned char *raw);

#endif
