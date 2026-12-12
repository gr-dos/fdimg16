/*
 * fsimg.c - the FAT12 filesystem in an image file (see fsimg.h)
 */

#include <fcntl.h>
#include <stdio.h>
#include <string.h>

#ifdef __WATCOMC__
#include <io.h>
#else
#include <unistd.h>
#ifndef O_BINARY
#define O_BINARY 0
#endif
#endif

#include "fsimg.h"

unsigned fsimg_cluster;

#define MAP_BYTES ((FAT12_MAX_CLUSTERS + 2 + 7) / 8)
#define NO_SECTOR 0xFFFFFFFFUL

/* A sector of a directory, kept while its entries are read. */
static unsigned char sector[SECTOR];
static unsigned long sector_at = NO_SECTOR;

/* Clusters the copies of the FAT disagree on; directory clusters seen
 * in this walk. */
static unsigned char differ_map[MAP_BYTES];
static unsigned char seen_map[MAP_BYTES];

static int bit(const unsigned char *map, unsigned n)
{
    return (map[n >> 3] >> (n & 7)) & 1;
}

static void set_bit(unsigned char *map, unsigned n)
{
    map[n >> 3] |= (unsigned char)(1u << (n & 7));
}

static unsigned u16_at(const unsigned char *b)
{
    return (unsigned)b[0] | ((unsigned)b[1] << 8);
}

/* ------------------------------------------------------------------ */
/* names */

/* Characters DOS allows in a name, besides letters and digits; and
 * every one from 80h, which are the code page's. */
static int name_char(unsigned char c)
{
    if ((c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c >= 0x80)
        return 1;
    return c != '\0' && strchr("!#$%&'()-@^_`{}~", c) != NULL;
}

static int upper(int c)
{
    return c >= 'a' && c <= 'z' ? c - 'a' + 'A' : c;
}

int name_parse(const char *s, unsigned n, unsigned char *out, int *wild)
{
    unsigned i;
    unsigned base = 0, k = 0, limit = 8;
    int starred = 0;

    memset(out, ' ', 11);
    *wild = 0;
    for (i = 0; i < n; i++) {
        int c = upper((unsigned char)s[i]);

        if (c == '.') {
            if (base != 0 || k == 0)
                return 0;       /* a second dot, or no name before it */
            base = 8;
            k = 0;
            limit = 3;
            starred = 0;
            continue;
        }
        if (starred)
            return 0;           /* nothing but a dot after a * */
        if (c == '*') {
            *wild = 1;
            while (k < limit)
                out[base + k++] = '?';
            starred = 1;
            continue;
        }
        if (c == '?')
            *wild = 1;
        else if (!name_char((unsigned char)c))
            return 0;
        if (k >= limit)
            return 0;
        out[base + k++] = (unsigned char)c;
    }
    return base != 0 || k != 0;
}

int name_match(const unsigned char *pattern, const unsigned char *name)
{
    unsigned i;

    for (i = 0; i < 11; i++) {
        if (pattern[i] != '?' && pattern[i] != name[i])
            return 0;
    }
    return 1;
}

void name_format(const unsigned char *raw, char *out)
{
    unsigned i, n = 8, e = 11;

    while (n > 0 && raw[n - 1] == ' ')
        n--;
    while (e > 8 && raw[e - 1] == ' ')
        e--;
    for (i = 0; i < n; i++)
        *out++ = (char)(raw[i] < 0x20 || raw[i] == 0x7F ? '?' : raw[i]);
    if (e > 8) {
        *out++ = '.';
        for (i = 8; i < e; i++)
            *out++ = (char)(raw[i] < 0x20 || raw[i] == 0x7F ? '?' : raw[i]);
    }
    *out = '\0';
}

/* One part of a name: characters DOS allows, then only padding. */
static int part_ok(const unsigned char *p, unsigned n)
{
    unsigned i;

    for (i = 0; i < n && p[i] != ' '; i++) {
        if (!name_char(p[i]))
            return 0;
    }
    for (; i < n; i++) {
        if (p[i] != ' ')
            return 0;
    }
    return 1;
}

const char *name_check(const unsigned char *raw)
{
    static const char devices[][9] = {
        "CON     ", "PRN     ", "AUX     ", "NUL     ", "CLOCK$  "
    };
    unsigned i;

    if (raw[0] == ' ')
        return "it has no name";
    if (!part_ok(raw, 8) || !part_ok(raw + 8, 3))
        return "its name is not one DOS allows";
    for (i = 0; i < sizeof devices / sizeof devices[0]; i++) {
        if (memcmp(raw, devices[i], 8) == 0)
            return "its name is a DOS device's";
    }
    if ((memcmp(raw, "COM", 3) == 0 || memcmp(raw, "LPT", 3) == 0) &&
        raw[3] >= '1' && raw[3] <= '9' && memcmp(raw + 4, "    ", 4) == 0)
        return "its name is a DOS device's";
    return NULL;
}

/* ------------------------------------------------------------------ */
/* the volume */

int vol_read(struct vol *v, unsigned long offset, void *buf, unsigned n)
{
    if (lseek(v->fd, (long)offset, SEEK_SET) != (long)offset)
        return -1;
    return read(v->fd, buf, n) == (int)n ? 0 : -1;
}

unsigned long vol_cluster_at(const struct vol *v, unsigned n)
{
    return v->data_at + (unsigned long)(n - 2) * v->cluster_bytes;
}

/* Marks the clusters whose entries hold a byte of the FAT that differs
 * by d between two copies.  Entries 2t and 2t + 1 share bytes 3t to
 * 3t + 2, the middle one a nibble of each. */
static void mark_differ(struct vol *v, unsigned at, unsigned char d)
{
    unsigned t = at / 3 * 2;
    unsigned n[2];
    unsigned i, count = 0;

    switch (at % 3) {
    case 0:
        n[count++] = t;
        break;
    case 1:
        if (d & 0x0F)
            n[count++] = t;
        if (d & 0xF0)
            n[count++] = t + 1;
        break;
    default:
        n[count++] = t + 1;
        break;
    }
    for (i = 0; i < count; i++) {
        if (n[i] >= 2 && n[i] < v->plan.clusters + 2 &&
            !bit(differ_map, n[i])) {
            set_bit(differ_map, n[i]);
            v->differ++;
        }
    }
}

/* The root's volume label, if it has one. */
static void find_label(struct vol *v)
{
    unsigned i;

    for (i = 0; i < v->plan.bpb.root_entries; i++) {
        unsigned long at = v->root_at + (unsigned long)i * 32;
        const unsigned char *p = sector + (unsigned)(at % SECTOR);

        if (at / SECTOR * SECTOR != sector_at) {
            sector_at = at / SECTOR * SECTOR;
            if (vol_read(v, sector_at, sector, SECTOR) != 0) {
                sector_at = NO_SECTOR;
                return;
            }
        }
        if (p[0] == 0)
            return;
        if (p[0] != 0xE5 && p[11] != 0x0F && (p[11] & 0x08)) {
            unsigned n = 11;

            while (n > 0 && p[n - 1] == ' ')
                n--;
            memcpy(v->label, p, n);
            v->label[n] = '\0';
            for (n = 0; v->label[n] != '\0'; n++) {
                if ((unsigned char)v->label[n] < 0x20 || v->label[n] == 0x7F)
                    v->label[n] = '?';
            }
            v->have_label = 1;
            return;
        }
    }
}

const char *vol_open(struct vol *v, const char *path, int *open_failed)
{
    const char *why;
    struct bpb b;
    unsigned used, copy, s, i;
    long len;

    memset(v, 0, sizeof *v);
    memset(differ_map, 0, sizeof differ_map);
    sector_at = NO_SECTOR;
    fsimg_cluster = 0;
    v->path = path;
    *open_failed = 0;
    v->fd = open(path, O_RDONLY | O_BINARY);
    if (v->fd < 0) {
        *open_failed = 1;
        return "it cannot be opened";
    }
    len = lseek(v->fd, 0L, SEEK_END);
    if (len < 0)
        return "it cannot be read";
    v->length = (unsigned long)len;
    if (v->length < SECTOR)
        return "it is too short to hold a boot sector";
    if (vol_read(v, 0, sector, SECTOR) != 0)
        return "it cannot be read";
    memcpy(v->oem, sector + 3, 8);

    why = bpb_parse(sector, &b);
    if (why != NULL)
        return why;
    if (b.total > v->length / SECTOR)
        return "the image is shorter than the volume its boot sector "
               "describes";
    why = plan_begin(&v->plan, sector, v->length / SECTOR);
    if (why != NULL)
        return why;
    v->cluster_bytes = (unsigned long)v->plan.bpb.spc * SECTOR;
    v->root_at = ((unsigned long)v->plan.bpb.reserved +
                  (unsigned long)v->plan.bpb.fats * v->plan.bpb.fat_sectors) *
                 SECTOR;
    v->data_at = v->plan.bpb.data_start * SECTOR;

    /* The first copy, whole: every chain is followed in it. */
    if (vol_read(v, (unsigned long)v->plan.bpb.reserved * SECTOR, fatbuf,
                 v->plan.fat_sectors * SECTOR) != 0)
        return "its FAT cannot be read";
    why = plan_add_fat(&v->plan, fatbuf, 1);
    if (why != NULL)
        return why;

    /* The others, a sector at a time, against it. */
    used = ((v->plan.clusters + 2) * 3 + 1) / 2;
    for (copy = 1; copy < v->plan.bpb.fats; copy++) {
        unsigned long at = ((unsigned long)v->plan.bpb.reserved +
                            (unsigned long)copy * v->plan.bpb.fat_sectors) *
                           SECTOR;

        for (s = 0; s < v->plan.fat_sectors; s++) {
            if (vol_read(v, at + (unsigned long)s * SECTOR, sector,
                         SECTOR) != 0)
                return "a copy of its FAT cannot be read";
            for (i = 0; i < SECTOR && s * SECTOR + i < used; i++) {
                unsigned char d = (unsigned char)(sector[i] ^
                                                  fatbuf[s * SECTOR + i]);

                if (d != 0)
                    mark_differ(v, s * SECTOR + i, d);
            }
        }
    }
    sector_at = NO_SECTOR;
    find_label(v);
    return NULL;
}

void vol_close(struct vol *v)
{
    if (v->fd >= 0)
        close(v->fd);
    v->fd = -1;
}

void vol_walk(struct vol *v)
{
    (void)v;
    memset(seen_map, 0, sizeof seen_map);
}

/* Why cluster n cannot be the first of a chain, or a null pointer.
 * FF0h to FF6h are FAT12's reserved values, so a volume of more than
 * 4,078 clusters cannot use the clusters of those numbers: they are
 * refused as such, before the volume's range is asked. */
static const char *first_why(const struct vol *v, unsigned n)
{
    if (n >= 0xFF0 && n < v->plan.clusters + 2)
        return "its first cluster has a number FAT12 reserves";
    if (n < 2 || n >= v->plan.clusters + 2)
        return "its first cluster is not on the volume";
    return NULL;
}

int vol_next(const struct vol *v, unsigned n, unsigned *next,
             const char **why)
{
    unsigned e;

    fsimg_cluster = n;
    if (bit(differ_map, n)) {
        *why = "the copies of the FAT disagree about a cluster of it";
        return -1;
    }
    e = fat12_entry(fatbuf, n);
    /* the values with a meaning of their own first, then the volume's */
    if (e >= 0xFF8)
        return 0;
    if (e == 0xFF7)
        *why = "the FAT marks a cluster of it bad";
    else if (e >= 0xFF0)
        *why = "the FAT marks a cluster of it reserved";
    else if (e == 0)
        *why = "the FAT marks a cluster of it free";
    else if (e == 1 || e >= v->plan.clusters + 2)
        *why = "its chain leads off the volume";
    else {
        *next = e;
        return 1;
    }
    return -1;
}

const char *vol_chain_check(const struct vol *v, unsigned first,
                            unsigned long size)
{
    unsigned long need, i;
    const char *why;
    unsigned n = first, next;
    int r;

    fsimg_cluster = first;
    if (size == 0)
        return first == 0 ? NULL : "it is empty, and yet has a cluster";
    why = first_why(v, first);
    if (why != NULL)
        return why;
    need = (size - 1) / v->cluster_bytes + 1;
    if (need > v->plan.clusters)
        return "it is larger than the volume";
    for (i = 1; i < need; i++) {
        r = vol_next(v, n, &next, &why);
        if (r < 0)
            return why;
        if (r == 0)
            return "its chain ends before its size";
        n = next;
    }
    r = vol_next(v, n, &next, &why);
    if (r < 0)
        return why;
    if (r > 0)
        return "its chain is longer than its size";
    return NULL;
}

/* ------------------------------------------------------------------ */
/* directories */

/* Checks a directory's whole chain, to its end: the clusters after the
 * entry that ends its entries are the directory's too, and are as
 * much to be trusted.  With mark, its clusters are marked seen, and
 * one seen already, in this directory or another, is a loop or a
 * cross-link. */
static const char *dir_chain(const struct vol *v, unsigned first, int mark)
{
    unsigned n = first, next, count = 0;
    const char *why;
    int r;

    for (;;) {
        fsimg_cluster = n;
        if (++count > v->plan.clusters)
            return "its chain goes round in a loop";
        if (mark) {
            if (bit(seen_map, n))
                return "its chain goes round in a loop, or into another "
                       "directory";
            set_bit(seen_map, n);
        }
        r = vol_next(v, n, &next, &why);
        if (r < 0)
            return why;
        if (r == 0)
            return NULL;
        n = next;
    }
}

void dir_begin(struct dir *d, unsigned first, int mark)
{
    memset(d, 0, sizeof *d);
    d->first = first;
    d->cluster = first;
    d->mark = mark;
}

int dir_next(struct vol *v, struct dir *d, struct entry *e, const char **why)
{
    unsigned long per = v->cluster_bytes / 32;

    if (d->first != 0 && !d->checked && !d->ended) {
        *why = dir_chain(v, d->first, d->mark);
        if (*why != NULL) {
            d->ended = 1;
            return -1;
        }
        d->checked = 1;
    }
    while (!d->ended) {
        unsigned long at;
        const unsigned char *p;

        if (d->first == 0) {
            if (d->index >= v->plan.bpb.root_entries)
                break;
            at = v->root_at + d->index * 32;
        } else {
            /* the chain has been checked: each step is to a cluster */
            if (d->index % per == 0 && d->index != 0) {
                unsigned next;

                if (vol_next(v, d->cluster, &next, why) <= 0)
                    break;
                d->cluster = next;
            }
            at = vol_cluster_at(v, d->cluster) + d->index % per * 32;
        }
        if (at / SECTOR * SECTOR != sector_at) {
            sector_at = at / SECTOR * SECTOR;
            if (vol_read(v, sector_at, sector, SECTOR) != 0) {
                sector_at = NO_SECTOR;
                fsimg_cluster = 0;
                *why = "the image cannot be read";
                return -1;
            }
        }
        p = sector + (unsigned)(at % SECTOR);
        d->index++;

        if (p[0] == 0)
            break;              /* no entry is used after this one */
        if (p[0] == 0xE5 || p[11] == 0x0F || (p[11] & 0x08))
            continue;           /* deleted, part of a long name, a label */
        if (d->first != 0 && (memcmp(p, ".          ", 11) == 0 ||
                              memcmp(p, "..         ", 11) == 0))
            continue;

        memcpy(e->raw, p, 11);
        if (e->raw[0] == 0x05)
            e->raw[0] = 0xE5;
        name_format(e->raw, e->name);
        e->attr = p[11];
        e->time = u16_at(p + 22);
        e->date = u16_at(p + 24);
        e->first = u16_at(p + 26);
        e->size = (unsigned long)u16_at(p + 28) |
                  ((unsigned long)u16_at(p + 30) << 16);
        fsimg_cluster = 0;
        e->bad = name_check(e->raw);
        if (e->bad == NULL && (e->attr & 0x10))
            e->bad = first_why(v, e->first);
        return 1;
    }
    d->ended = 1;
    return 0;
}

int vol_lookup(struct vol *v, const char *path, struct entry *e,
               const char **why)
{
    struct dir d;
    unsigned char want[11];
    unsigned first = 0;
    int wild, r;

    memset(e, 0, sizeof *e);
    e->attr = 0x10;
    for (;;) {
        unsigned n = 0;

        while (*path == '\\' || *path == '/')
            path++;
        if (*path == '\0')
            return 1;
        while (path[n] != '\0' && path[n] != '\\' && path[n] != '/')
            n++;
        if (e->bad != NULL) {
            *why = e->bad;      /* a directory not to follow */
            return -1;
        }
        if (!(e->attr & 0x10))
            return 0;           /* a file has nothing in it */
        if (!name_parse(path, n, want, &wild) || wild)
            return 0;
        dir_begin(&d, first, 0);
        while ((r = dir_next(v, &d, e, why)) > 0) {
            if (memcmp(e->raw, want, 11) == 0)
                break;
        }
        if (r < 0)
            return -1;
        if (r == 0)
            return 0;
        /* and only once: which of two is meant cannot be told */
        {
            struct entry f;
            int r2;

            while ((r2 = dir_next(v, &d, &f, why)) > 0) {
                if (memcmp(f.raw, want, 11) == 0) {
                    fsimg_cluster = 0;
                    *why = "two entries of its directory have its name";
                    return -1;
                }
            }
            if (r2 < 0)
                return -1;
        }
        first = e->first;
        path += n;
    }
}

const char *dir_unique(struct vol *v, unsigned first)
{
    static unsigned char seen[512];
    struct dir a, b;
    struct entry e, f;
    const char *why;
    int r;

    memset(seen, 0, sizeof seen);
    dir_begin(&a, first, 0);
    while ((r = dir_next(v, &a, &e, &why)) > 0) {
        unsigned h = 0, i;

        for (i = 0; i < 11; i++)
            h = h * 31 + e.raw[i];
        h &= 4095;
        if (seen[h >> 3] & (1u << (h & 7))) {
            dir_begin(&b, first, 0);
            while ((r = dir_next(v, &b, &f, &why)) > 0 &&
                   b.index < a.index) {
                if (memcmp(f.raw, e.raw, 11) == 0) {
                    fsimg_cluster = 0;
                    return "two of its entries have the same name";
                }
            }
            if (r < 0)
                return why;
        }
        seen[h >> 3] |= (unsigned char)(1u << (h & 7));
    }
    return r < 0 ? why : NULL;
}

const char *name_extractable(const unsigned char *raw)
{
    unsigned i;

    for (i = 0; i < 11; i++) {
        if (raw[i] >= 0x80)
            return "its name has a character beyond ASCII, whose case "
                   "depends on the code page: it could be another "
                   "name's file";
    }
    return NULL;
}
