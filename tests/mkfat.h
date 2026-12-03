/*
 * mkfat.h - FAT12 floppies built in memory, for the host tests
 */

#ifndef MKFAT_H
#define MKFAT_H

#include <stdlib.h>
#include <string.h>

#include "fdimg.h"

/* A FAT12 volume's layout. */
struct layout {
    struct geometry geometry;
    unsigned char spc;
    unsigned reserved;
    unsigned char fats;
    unsigned root_entries;
    unsigned fat_sectors;
    unsigned char media;
};

/* DOS's layouts for 1.44M and 360K floppies. */
static const struct layout layout_1440 =
    { { 80, 2, 18 }, 1, 1, 2, 224, 9, 0xF0 };
static const struct layout layout_360 =
    { { 40, 2, 9 }, 2, 1, 2, 112, 2, 0xFD };

static inline unsigned layout_data_start(const struct layout *l)
{
    return l->reserved + l->fats * l->fat_sectors + l->root_entries / 16;
}

static inline unsigned layout_clusters(const struct layout *l)
{
    return (GEOMETRY_SECTORS(&l->geometry) - layout_data_start(l)) / l->spc;
}

/* The first sector of cluster n. */
static inline unsigned layout_cluster(const struct layout *l, unsigned n)
{
    return layout_data_start(l) + (n - 2) * l->spc;
}

/* The first sector of copy `copy` of the FAT. */
static inline unsigned layout_fat(const struct layout *l, unsigned copy)
{
    return l->reserved + copy * l->fat_sectors;
}

static inline void put16(unsigned char *b, unsigned v)
{
    b[0] = (unsigned char)v;
    b[1] = (unsigned char)(v >> 8);
}

/* Sets cluster n's entry in a FAT's bytes. */
static inline void fat_set(unsigned char *fat, unsigned n, unsigned value)
{
    unsigned at = n + n / 2;
    unsigned old = fat[at] | (fat[at + 1] << 8);

    if (n & 1)
        put16(fat + at, (old & 0x000F) | ((value & 0xFFF) << 4));
    else
        put16(fat + at, (old & 0xF000) | (value & 0xFFF));
}

/* What sector `lba` of a built disk holds where nothing else was put:
 * a pattern, never all zeros, so that skipping a sector shows. */
static inline unsigned char pattern(unsigned lba, unsigned i)
{
    return (unsigned char)(0xE5 ^ lba ^ (lba >> 8) ^ (i * 7));
}

/* A disk laid out as l with clusters `used` allocated (as ends of
 * chains).  Every data sector, free or not, holds its pattern.  The
 * caller frees it. */
static inline unsigned char *mkfat(const struct layout *l, const unsigned *used,
                            unsigned nused)
{
    unsigned total = GEOMETRY_SECTORS(&l->geometry);
    unsigned char *v = malloc((size_t)total * SECTOR);
    unsigned char *boot = v;
    unsigned char *fat;
    unsigned lba, i, copy;

    if (v == NULL)
        abort();
    for (lba = 0; lba < total; lba++) {
        for (i = 0; i < SECTOR; i++)
            v[(size_t)lba * SECTOR + i] = pattern(lba, i);
    }
    memset(v, 0, (size_t)layout_data_start(l) * SECTOR);

    boot[0] = 0xEB;
    boot[1] = 0x3C;
    boot[2] = 0x90;
    memcpy(boot + 3, "FDIMG16 ", 8);
    put16(boot + 0x0B, SECTOR);
    boot[0x0D] = l->spc;
    put16(boot + 0x0E, l->reserved);
    boot[0x10] = l->fats;
    put16(boot + 0x11, l->root_entries);
    put16(boot + 0x13, total);
    boot[0x15] = l->media;
    put16(boot + 0x16, l->fat_sectors);
    put16(boot + 0x18, l->geometry.sectors);
    put16(boot + 0x1A, l->geometry.heads);
    boot[510] = 0x55;
    boot[511] = 0xAA;

    fat = v + (size_t)layout_fat(l, 0) * SECTOR;
    fat_set(fat, 0, 0xF00 | l->media);
    fat_set(fat, 1, 0xFFF);
    for (i = 0; i < nused; i++)
        fat_set(fat, used[i], 0xFFF);
    for (copy = 1; copy < l->fats; copy++)
        memcpy(v + (size_t)layout_fat(l, copy) * SECTOR, fat,
               (size_t)l->fat_sectors * SECTOR);
    return v;
}

#endif
