/*
 * xfixtures.c - xfixtures DIRECTORY
 *
 * The FAT12 floppies FDIMG and Sprocket are both asked to image by
 * allocation (tests/sprocket.sh): each is written to DIRECTORY as
 * NAME.img, and a line is written to standard output for each:
 *
 *   NAME EXPECTATION [UNREADABLE-SECTOR...]
 *
 * EXPECTATION is "same" (both make an image, the same byte for byte),
 * "refused" (both refuse the disk) or "stricter" (FDIMG refuses a disk
 * that Sprocket images; why is said where the disk is made, below).
 *
 * The disks are the same every time: every sector outside the FATs
 * holds a pattern of its own (tests/mkfat.h) and never all zeros, so
 * that an image shows, sector by sector, what was kept.
 */

#include <stdio.h>

#include "mkfat.h"

static const char *dir;

/* Copy `copy` of the FAT. */
static unsigned char *fat_of(unsigned char *v, const struct layout *l,
                             unsigned copy)
{
    return v + (size_t)layout_fat(l, copy) * SECTOR;
}

/* Gives sectors first to first + count - 1 their pattern: mkfat leaves
 * the boot sector's neighbours and the root directory zeros. */
static void fill(unsigned char *v, unsigned first, unsigned count)
{
    unsigned lba, i;

    for (lba = first; lba < first + count; lba++) {
        for (i = 0; i < SECTOR; i++)
            v[(size_t)lba * SECTOR + i] = pattern(lba, i);
    }
}

static void fill_root(unsigned char *v, const struct layout *l)
{
    fill(v, layout_fat(l, l->fats), l->root_entries / 16);
}

static void emit(const char *name, const char *expect, const char *unreadable,
                 unsigned char *v, const struct layout *l)
{
    char path[512];
    size_t bytes = (size_t)GEOMETRY_SECTORS(&l->geometry) * SECTOR;
    FILE *fp;

    snprintf(path, sizeof path, "%s/%s.img", dir, name);
    fp = fopen(path, "wb");
    if (fp == NULL || fwrite(v, 1, bytes, fp) != bytes || fclose(fp) != 0) {
        perror(path);
        exit(2);
    }
    printf("%s %s%s%s\n", name, expect, *unreadable ? " " : "", unreadable);
    free(v);
}

/* A disk with files here and there, the last cluster among them. */
static unsigned char *files(const struct layout *l)
{
    unsigned used[8];
    unsigned char *v;

    used[0] = 2;
    used[1] = 3;
    used[2] = 4;
    used[3] = 10;
    used[4] = 11;
    used[5] = 300;
    used[6] = 301;
    used[7] = layout_clusters(l) + 1;
    v = mkfat(l, used, 8);
    fill_root(v, l);
    return v;
}

int main(int argc, char **argv)
{
    static const struct layout tail =
        { { 40, 2, 9 }, 2, 1, 2, 96, 2, 0xFD };
    static const struct layout reserved3 =
        { { 80, 2, 18 }, 1, 3, 2, 224, 9, 0xF0 };
    static const struct layout one_fat =
        { { 80, 2, 18 }, 1, 1, 1, 224, 9, 0xF0 };
    static const struct layout three_fats =
        { { 80, 2, 18 }, 1, 1, 3, 224, 9, 0xF0 };
    static const struct layout l720 =
        { { 80, 2, 9 }, 2, 1, 2, 112, 3, 0xF9 };
    static const struct layout l1200 =
        { { 80, 2, 15 }, 1, 1, 2, 224, 7, 0xF9 };
    static const struct layout l2880 =
        { { 80, 2, 36 }, 2, 1, 2, 240, 9, 0xF0 };
    static const struct layout big =
        { { 80, 2, 36 }, 1, 1, 2, 240, 23, 0xF0 };
    const struct layout *l = &layout_1440;
    unsigned char *v;
    unsigned i;

    if (argc != 2) {
        fputs("usage: xfixtures DIRECTORY\n", stderr);
        return 2;
    }
    dir = argv[1];

    /* ---- disks both image, the same ---- */

    emit("files1440", "same", "", files(&layout_1440), &layout_1440);
    emit("files360", "same", "", files(&layout_360), &layout_360);
    emit("files720", "same", "", files(&l720), &l720);
    emit("files1200", "same", "", files(&l1200), &l1200);
    emit("files2880", "same", "", files(&l2880), &l2880);

    /* nothing allocated, and everything */
    v = mkfat(l, NULL, 0);
    fill_root(v, l);
    emit("empty", "same", "", v, l);
    v = mkfat(l, NULL, 0);
    for (i = 2; i < layout_clusters(l) + 2; i++) {
        fat_set(fat_of(v, l, 0), i, i + 1);
        fat_set(fat_of(v, l, 1), i, i + 1);
    }
    emit("full", "same", "", v, l);

    /* A sector after the last whole cluster, which is no cluster's:
     * 709 data sectors in clusters of two. */
    emit("tail", "same", "", files(&tail), &tail);

    /* reserved sectors after the boot sector, with something in them */
    v = files(&reserved3);
    fill(v, 1, 2);
    emit("reserved", "same", "", v, &reserved3);

    /* one copy of the FAT */
    emit("onefat", "same", "", files(&one_fat), &one_fat);

    /* The copies of the FAT disagree: a cluster is free only if every
     * copy says so.  20 is allocated in the first copy alone, 30 in
     * the second alone, 2847 (whose entry ends a FAT sector's use) in
     * the second alone, and 40 in neither. */
    v = files(l);
    fat_set(fat_of(v, l, 0), 20, 0xFFF);
    fat_set(fat_of(v, l, 1), 30, 0x01F);
    fat_set(fat_of(v, l, 1), 2847, 0xFFF);
    emit("copies", "same", "", v, l);

    /* Entries that are not files' chains: a bad cluster, reserved
     * values, ends of chains of every value, 1, a link to a cluster
     * past the end, and a chain no directory names.  All are kept:
     * only 0 is free. */
    v = files(l);
    for (i = 0; i < 2; i++) {
        unsigned char *fat = fat_of(v, l, i);

        fat_set(fat, 50, 0xFF7);
        fat_set(fat, 52, 0xFF0);
        fat_set(fat, 54, 0xFF6);
        fat_set(fat, 56, 0xFF8);
        fat_set(fat, 58, 0xFFE);
        fat_set(fat, 60, 0x001);
        fat_set(fat, 62, 0xFEF);
        fat_set(fat, 700, 701);
        fat_set(fat, 701, 702);
        fat_set(fat, 702, 0xFFF);
    }
    emit("marks", "same", "", v, l);

    /* A file's last cluster and a directory's cluster are kept whole:
     * what follows the file's last byte is not looked at.  (Nothing
     * in a cluster is: this is the disk "files1440" with a directory
     * entry for a 700-byte file in clusters 10 and 11.) */
    v = files(l);
    {
        unsigned char *entry = v + (size_t)layout_fat(l, 2) * SECTOR;

        memset(entry, 0, 32);
        memcpy(entry, "SLACK   TXT", 11);
        entry[11] = 0x20;
        put16(entry + 26, 10);
        put16(entry + 28, 700);
        fat_set(fat_of(v, l, 0), 10, 11);
        fat_set(fat_of(v, l, 1), 10, 11);
    }
    emit("slack", "same", "", v, l);

    /* A sector of the first copy of the FAT cannot be read (sector 2,
     * the copy's second): the clusters whose entries are in it, or
     * partly in it, are kept whatever the other copy says, and the
     * rest go by both.  Cluster 400's entry is in it; 100's is not. */
    emit("fat1bad", "same", "2", files(l), l);
    /* the same sector of both copies */
    emit("fat12bad", "same", "2 11", files(l), l);
    /* the last sector of the second copy, most of which is no entry */
    emit("fat2last", "same", "18", files(l), l);
    /* a sector of the root directory, and of a file */
    emit("databad", "same", "20 43", files(l), l);

    /* ---- disks neither images ---- */

    v = files(l);
    put16(v + 0x0B, 1024);
    emit("m-sector", "refused", "", v, l);
    v = files(l);
    v[0x0D] = 0;
    emit("m-cluster0", "refused", "", v, l);
    v = files(l);
    v[0x0D] = 3;
    emit("m-cluster3", "refused", "", v, l);
    v = files(l);
    put16(v + 0x0E, 0);
    emit("m-reserved0", "refused", "", v, l);
    v = files(l);
    v[0x10] = 0;
    emit("m-nofat", "refused", "", v, l);
    v = files(l);
    put16(v + 0x16, 0);
    emit("m-fat0", "refused", "", v, l);
    /* a FAT too small for the clusters */
    v = files(l);
    put16(v + 0x16, 4);
    emit("m-fatshort", "refused", "", v, l);
    /* more sectors than the disk has */
    v = files(l);
    put16(v + 0x13, 5760);
    emit("m-toobig", "refused", "", v, l);
    /* no room for a cluster */
    v = files(l);
    put16(v + 0x13, 30);
    emit("m-nodata", "refused", "", v, l);
    /* three copies of the FAT, which DOS does not make */
    emit("m-threefats", "refused", "", files(&three_fats), &three_fats);
    /* not a boot sector at all */
    v = files(l);
    memset(v, 0, SECTOR);
    emit("m-zeros", "refused", "", v, l);
    v = files(l);
    fill(v, 0, 1);
    emit("m-noise", "refused", "", v, l);
    /* the boot sector cannot be read */
    emit("m-bootbad", "refused", "0", files(l), l);

    /* ---- disks FDIMG refuses and Sprocket images ---- */

    /* FAT16: 5,698 clusters, with a FAT16's first two entries.
     * FDIMG's --allocated is for FAT12 only, and says so; Sprocket
     * images hard disks too. */
    v = mkfat(&big, NULL, 0);
    for (i = 0; i < 2; i++) {
        unsigned char *fat = fat_of(v, &big, i);

        fat[0] = 0xF0;
        fat[1] = fat[2] = fat[3] = 0xFF;
    }
    emit("s-fat16", "stricter", "", v, &big);

    return 0;
}
