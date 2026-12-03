/*
 * test_fat.c - boot sectors and the allocated-only plan (src/fat.c)
 */

#include <stdlib.h>
#include <string.h>

#include "fat.h"
#include "mkfat.h"
#include "unit.h"

static struct plan p;

/* Plans disk v of layout l from both copies of its FAT.  Returns why
 * not, or a null pointer. */
static const char *plan_disk(const struct layout *l, const unsigned char *v)
{
    const char *why = plan_begin(&p, v, GEOMETRY_SECTORS(&l->geometry));
    unsigned copy;

    for (copy = 0; why == NULL && copy < p.bpb.fats; copy++)
        why = plan_add_fat(&p, v + (size_t)layout_fat(l, copy) * SECTOR, 1);
    return why;
}

static void test_bpb(void)
{
    unsigned char *v = mkfat(&layout_1440, NULL, 0);
    unsigned char boot[SECTOR];
    struct bpb b;

    CHECK(bpb_parse(v, &b) == NULL);
    CHECK(b.spc == 1 && b.reserved == 1 && b.fats == 2);
    CHECK(b.root_entries == 224 && b.root_sectors == 14);
    CHECK(b.total == 2880 && b.media == 0xF0 && b.fat_sectors == 9);
    CHECK(b.track_sectors == 18 && b.heads == 2);
    CHECK(b.data_start == 33 && b.clusters == 2847);

    /* each number that cannot be relied on is refused */
#define BAD(change) \
    do { \
        memcpy(boot, v, SECTOR); \
        change; \
        CHECK(bpb_parse(boot, &b) != NULL); \
    } while (0)
    BAD(boot[0] = 0x00);                /* no jump */
    BAD(put16(boot + 0x0B, 1024));      /* bytes per sector */
    BAD(put16(boot + 0x0B, 0));
    BAD(boot[0x0D] = 0);                /* sectors per cluster */
    BAD(boot[0x0D] = 3);
    BAD(put16(boot + 0x0E, 0));         /* reserved sectors */
    BAD(boot[0x10] = 0);                /* FATs */
    BAD(boot[0x10] = 3);
    BAD(put16(boot + 0x11, 0));         /* root entries */
    BAD(put16(boot + 0x11, 100));       /* ... not whole sectors */
    BAD(boot[0x15] = 0xF1);             /* media byte */
    BAD(boot[0x15] = 0x00);
    BAD(put16(boot + 0x13, 0));         /* no sectors, either field */
    BAD(put16(boot + 0x16, 0));         /* sectors per FAT */
    BAD(put16(boot + 0x13, 33));        /* data area at the end */
    BAD(put16(boot + 0x13, 20));        /* ... and beyond it */
#undef BAD

    /* E9h is a jump too, and the 55AAh signature is not asked for */
    memcpy(boot, v, SECTOR);
    boot[0] = 0xE9;
    boot[510] = boot[511] = 0;
    CHECK(bpb_parse(boot, &b) == NULL);

    /* the 32-bit sector count is read when the 16-bit one is zero */
    memcpy(boot, v, SECTOR);
    put16(boot + 0x13, 0);
    put16(boot + 0x20, 2880);
    CHECK(bpb_parse(boot, &b) == NULL && b.total == 2880);
    free(v);
}

static void test_entries(void)
{
    unsigned char fat[16];

    memset(fat, 0, sizeof fat);
    fat_set(fat, 0, 0xFF0);
    fat_set(fat, 1, 0xFFF);
    fat_set(fat, 2, 0x003);
    fat_set(fat, 3, 0xABC);
    fat_set(fat, 4, 0xFF7);
    CHECK(fat[0] == 0xF0 && fat[1] == 0xFF && fat[2] == 0xFF);
    CHECK(fat12_entry(fat, 0) == 0xFF0);
    CHECK(fat12_entry(fat, 1) == 0xFFF);
    CHECK(fat12_entry(fat, 2) == 0x003);
    CHECK(fat12_entry(fat, 3) == 0xABC);
    CHECK(fat12_entry(fat, 4) == 0xFF7);
    CHECK(fat12_entry(fat, 5) == 0);
}

static void test_plan(void)
{
    static const unsigned used[] = { 2, 3, 100, 2848 };
    const struct layout *l = &layout_1440;
    unsigned char *v = mkfat(l, used, 4);
    unsigned char *fat1 = v + (size_t)layout_fat(l, 0) * SECTOR;
    unsigned char *fat2 = v + (size_t)layout_fat(l, 1) * SECTOR;
    unsigned lba, skipped;

    CHECK(plan_disk(l, v) == NULL);
    CHECK(p.clusters == 2847 && p.fat_sectors == 9);
    CHECK(p.free_clusters == 2843 && p.bad_clusters == 0);
    CHECK(plan_skipped(&p) == 2843);

    /* the boot sector, FATs and root directory are never skipped */
    for (lba = 0; lba < 33; lba++)
        CHECK(!plan_skips(&p, lba) && plan_cluster(&p, lba) == 0);
    /* allocated clusters are kept, the first and the last included */
    CHECK(plan_cluster(&p, 33) == 2 && !plan_skips(&p, 33));
    CHECK(!plan_skips(&p, 34));
    CHECK(plan_skips(&p, 35));
    CHECK(!plan_skips(&p, layout_cluster(l, 100)));
    CHECK(plan_skips(&p, layout_cluster(l, 99)));
    CHECK(plan_skips(&p, layout_cluster(l, 101)));
    CHECK(plan_cluster(&p, 2879) == 2848 && !plan_skips(&p, 2879));
    CHECK(plan_skips(&p, 2878));
    skipped = 0;
    for (lba = 0; lba < 2880; lba++)
        skipped += plan_skips(&p, lba);
    CHECK(skipped == 2843);

    /* a cluster is free only if every copy says so */
    fat_set(fat2, 500, 0xFFF);
    CHECK(plan_disk(l, v) == NULL);
    CHECK(!plan_skips(&p, layout_cluster(l, 500)));
    CHECK(p.free_clusters == 2842);
    fat_set(fat2, 500, 0);
    fat_set(fat1, 501, 0x123);
    CHECK(plan_disk(l, v) == NULL);
    CHECK(!plan_skips(&p, layout_cluster(l, 501)));

    /* clusters marked bad or reserved are kept, and bad ones counted */
    fat_set(fat1, 600, 0xFF7);
    fat_set(fat2, 600, 0xFF7);
    fat_set(fat1, 601, 0xFF0);
    fat_set(fat2, 601, 0xFF0);
    CHECK(plan_disk(l, v) == NULL);
    CHECK(p.bad_clusters == 1);
    CHECK(!plan_skips(&p, layout_cluster(l, 600)));
    CHECK(!plan_skips(&p, layout_cluster(l, 601)));

    /* nothing is skipped until both copies have been added */
    CHECK(plan_begin(&p, v, 2880) == NULL);
    CHECK(!plan_skips(&p, 35) && plan_skipped(&p) == 0);
    CHECK(plan_add_fat(&p, fat1, 1) == NULL);
    CHECK(!plan_skips(&p, 35) && plan_skipped(&p) == 0);
    CHECK(plan_add_fat(&p, fat2, 1) == NULL);
    CHECK(plan_skips(&p, 35));

    /* an unreadable sector of a FAT, filled with FFh, keeps the
     * clusters it describes: entries 0 to 340 are in the first */
    memset(fat2, 0xFF, SECTOR);
    CHECK(plan_begin(&p, v, 2880) == NULL);
    CHECK(plan_add_fat(&p, fat1, 1) == NULL);
    CHECK(plan_add_fat(&p, fat2, 0) == NULL);
    CHECK(!plan_skips(&p, 35));
    CHECK(!plan_skips(&p, layout_cluster(l, 340)));
    CHECK(!plan_skips(&p, layout_cluster(l, 341)));  /* straddles */
    CHECK(plan_skips(&p, layout_cluster(l, 342)));
    free(v);
}

static void test_refused(void)
{
    const struct layout *l = &layout_1440;
    unsigned char *v = mkfat(l, NULL, 0);
    unsigned char *fat1 = v + (size_t)layout_fat(l, 0) * SECTOR;
    unsigned char *fat2 = v + (size_t)layout_fat(l, 1) * SECTOR;
    unsigned char boot[SECTOR];

    /* a volume larger than the disk */
    CHECK(plan_begin(&p, v, 2880) == NULL);
    CHECK(plan_begin(&p, v, 2879) != NULL);
    CHECK(plan_begin(&p, v, 1440) != NULL);

    /* a FAT that does not start with the media byte, in either copy */
    fat1[0] = 0xF9;
    CHECK(plan_disk(l, v) != NULL);
    fat1[0] = 0xF0;
    fat2[0] = 0xFD;
    CHECK(plan_disk(l, v) != NULL);
    fat2[0] = 0xF0;
    CHECK(plan_disk(l, v) == NULL);
    /* ... or whose second entry does not end a chain */
    fat_set(fat1, 1, 0x000);
    CHECK(plan_disk(l, v) != NULL);
    fat_set(fat1, 1, 0xFF8);
    CHECK(plan_disk(l, v) == NULL);
    /* an all-zero FAT: a disk never formatted, or wiped */
    memset(fat1, 0, 9 * SECTOR);
    CHECK(plan_disk(l, v) != NULL);

    /* a FAT too small for the clusters */
    memcpy(boot, v, SECTOR);
    put16(boot + 0x16, 8);
    CHECK(plan_begin(&p, boot, 2880) != NULL);

    /* too many clusters for FAT12: 2.88M with one-sector clusters */
    memcpy(boot, v, SECTOR);
    put16(boot + 0x13, 5760);
    put16(boot + 0x16, 12);
    CHECK(plan_begin(&p, boot, 5760) != NULL);
    boot[0x0D] = 2;
    CHECK(plan_begin(&p, boot, 5760) == NULL);
    CHECK(p.clusters == 2860 && p.fat_sectors == 9);
    free(v);
}

/* Sectors after the last whole cluster, and a volume smaller than its
 * disk, are kept. */
static void test_tail(void)
{
    const struct layout *l = &layout_360;
    unsigned char *v = mkfat(l, NULL, 0);
    unsigned lba;

    /* 360K: 12 sectors before the data, 354 clusters of 2 */
    CHECK(layout_data_start(l) == 12 && layout_clusters(l) == 354);
    CHECK(plan_disk(l, v) == NULL);
    CHECK(p.clusters == 354 && p.fat_sectors == 2);
    CHECK(plan_skipped(&p) == 708);
    CHECK(plan_skips(&p, 12) && plan_skips(&p, 719));

    /* one sector fewer leaves a sector that is in no cluster */
    put16(v + 0x13, 719);
    CHECK(plan_disk(l, v) == NULL);
    CHECK(p.clusters == 353);
    CHECK(plan_skips(&p, 717));
    CHECK(!plan_skips(&p, 718) && plan_cluster(&p, 718) == 0);
    CHECK(!plan_skips(&p, 719));

    /* a 180K volume on a 360K disk: the rest of the disk is kept */
    put16(v + 0x13, 360);
    CHECK(plan_disk(l, v) == NULL);
    CHECK(p.clusters == 174);
    for (lba = 360; lba < 720; lba++)
        CHECK(!plan_skips(&p, lba));
    CHECK(plan_skips(&p, 359));
    free(v);
}

int main(void)
{
    test_bpb();
    test_entries();
    test_plan();
    test_refused();
    test_tail();
    return UNIT_DONE();
}
