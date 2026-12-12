/*
 * fat.h - FAT12 boot sectors and allocated-only imaging
 *
 * Which sectors of a FAT12 floppy belong to free clusters, and so need
 * not be read.  The rules are Sprocket's (github.com/plicease/sprocket,
 * docs/imaging.md and src/imaging/fat.rs), for the one case a floppy
 * has: an unpartitioned FAT12 volume.
 *
 * No cluster chain or directory is followed.  A cluster is free only
 * when its entry is zero in every copy of the FAT, so lost chains and
 * clusters marked bad or reserved are kept.  Everything that is not a
 * cluster is kept too: the reserved sectors, every copy of the FAT, the
 * root directory, and whatever follows the last whole cluster.
 *
 * It fails closed: a boot sector or FAT that is inconsistent is
 * refused, with the reason, and nothing is skipped.
 */

#ifndef FAT_H
#define FAT_H

#include "fdimg.h"

/* The most sectors of a FAT that FAT12's 4,084 clusters need. */
#define FAT12_MAX_SECTORS 12
#define FAT12_MAX_CLUSTERS 4084

/* A boot sector's BIOS parameter block. */
struct bpb {
    unsigned char spc;          /* sectors per cluster */
    unsigned reserved;
    unsigned char fats;
    unsigned root_entries;
    unsigned long total;        /* sectors of the volume */
    unsigned char media;
    unsigned fat_sectors;       /* per copy */
    unsigned track_sectors;     /* the geometry it claims */
    unsigned heads;
    unsigned root_sectors;
    unsigned long data_start;   /* first sector of cluster 2 */
    unsigned long clusters;
};

/* Fills *b from a boot sector.  Returns a null pointer, or why it is
 * not a boot sector whose numbers can be relied on. */
const char *bpb_parse(const unsigned char *boot, struct bpb *b);

/* The plan of an allocated-only image. */
struct plan {
    struct bpb bpb;
    unsigned clusters;
    unsigned fat_sectors;       /* of each copy, that hold its entries */
    unsigned free_clusters;
    unsigned bad_clusters;      /* marked FF7h in the first copy read */
    unsigned copies;            /* copies of the FAT added so far */
    /* bit n: cluster n is free in every copy added */
    unsigned char free_map[(FAT12_MAX_CLUSTERS + 2 + 7) / 8];
};

/* Starts a plan for a disk of disk_sectors from its boot sector.
 * Returns a null pointer, or why the disk cannot be imaged by
 * allocation. */
const char *plan_begin(struct plan *p, const unsigned char *boot,
                       unsigned long disk_sectors);

/* Adds one copy of the FAT: its first p->fat_sectors sectors.  An
 * unreadable sector must be filled with FFh, which keeps its clusters;
 * first_readable says whether the first sector, which holds the two
 * reserved entries, was read.  Returns a null pointer, or why the copy
 * is not a FAT of this volume. */
const char *plan_add_fat(struct plan *p, const unsigned char *fat,
                         int first_readable);

/* Whether sector lba is in a free cluster, and so is skipped. */
int plan_skips(const struct plan *p, unsigned lba);

/* The sectors the plan skips. */
unsigned plan_skipped(const struct plan *p);

/* The cluster sector lba is in, 0 if it is not in one. */
unsigned plan_cluster(const struct plan *p, unsigned lba);

/* image.c: a copy of the FAT, a buffer the commands share */
extern unsigned char fatbuf[FAT12_MAX_SECTORS * SECTOR];

/* Cluster n's entry in a copy of the FAT. */
unsigned fat12_entry(const unsigned char *fat, unsigned n);

#endif
