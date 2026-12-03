/*
 * fat.c - FAT12 boot sectors and allocated-only imaging (see fat.h)
 */

#include <string.h>

#include "fat.h"

static unsigned u16_at(const unsigned char *b, unsigned at)
{
    return (unsigned)b[at] | ((unsigned)b[at + 1] << 8);
}

static unsigned long u32_at(const unsigned char *b, unsigned at)
{
    return (unsigned long)u16_at(b, at) |
           ((unsigned long)u16_at(b, at + 2) << 16);
}

static int power_of_two(unsigned n)
{
    return n != 0 && (n & (n - 1)) == 0;
}

const char *bpb_parse(const unsigned char *boot, struct bpb *b)
{
    unsigned long data_start;

    if (boot[0] != 0xEB && boot[0] != 0xE9)
        return "the boot sector does not begin with a jump (no FAT boot "
               "sector, or one from before DOS 2)";
    if (u16_at(boot, 0x0B) != SECTOR)
        return "the boot sector does not give 512 bytes per sector";
    b->spc = boot[0x0D];
    if (!power_of_two(b->spc))
        return "the boot sector's sectors per cluster is not a power of two";
    b->reserved = u16_at(boot, 0x0E);
    if (b->reserved == 0)
        return "the boot sector gives no reserved sectors";
    b->fats = boot[0x10];
    if (b->fats < 1 || b->fats > 2)
        return "the boot sector does not give one or two FATs";
    b->root_entries = u16_at(boot, 0x11);
    if (b->root_entries == 0 || b->root_entries % (SECTOR / 32) != 0)
        return "the boot sector's root directory entries do not fill "
               "whole sectors";
    b->media = boot[0x15];
    if (b->media != 0xF0 && b->media < 0xF8)
        return "the boot sector's media byte is not F0h or F8h to FFh";
    b->total = u16_at(boot, 0x13);
    if (b->total == 0)
        b->total = u32_at(boot, 0x20);
    b->fat_sectors = u16_at(boot, 0x16);
    if (b->total == 0 || b->fat_sectors == 0)
        return "the boot sector gives no sectors, or no sectors per FAT";
    b->track_sectors = u16_at(boot, 0x18);
    b->heads = u16_at(boot, 0x1A);
    b->root_sectors = b->root_entries / (SECTOR / 32);
    data_start = (unsigned long)b->reserved +
                 (unsigned long)b->fats * b->fat_sectors + b->root_sectors;
    if (data_start >= b->total)
        return "the boot sector puts the data area beyond the volume's end";
    b->data_start = data_start;
    b->clusters = (b->total - data_start) / b->spc;
    if (b->clusters == 0)
        return "the boot sector leaves room for no clusters";
    return NULL;
}

unsigned fat12_entry(const unsigned char *fat, unsigned n)
{
    unsigned v = u16_at(fat, n + n / 2);

    return (n & 1) ? v >> 4 : v & 0x0FFF;
}

const char *plan_begin(struct plan *p, const unsigned char *boot,
                       unsigned long disk_sectors)
{
    const char *why;
    unsigned long bytes;

    memset(p, 0, sizeof *p);
    why = bpb_parse(boot, &p->bpb);
    if (why != NULL)
        return why;
    if (p->bpb.total > disk_sectors)
        return "the boot sector gives more sectors than the disk has";
    if (p->bpb.clusters > FAT12_MAX_CLUSTERS)
        return "the volume has too many clusters to be FAT12";
    p->clusters = (unsigned)p->bpb.clusters;
    /* 12 bits for each of the clusters and the two reserved entries */
    bytes = ((unsigned long)(p->clusters + 2) * 3 + 1) / 2;
    p->fat_sectors = (unsigned)((bytes + SECTOR - 1) / SECTOR);
    if (p->fat_sectors > p->bpb.fat_sectors)
        return "the FAT is too small for the volume's clusters";
    memset(p->free_map, 0xFF, sizeof p->free_map);
    return NULL;
}

const char *plan_add_fat(struct plan *p, const unsigned char *fat,
                         int first_readable)
{
    unsigned n;
    unsigned bad = 0;

    if (first_readable) {
        /* Entry 0 is the media byte with every higher bit set, and
         * entry 1 marks an end of chain. */
        if (fat12_entry(fat, 0) != (0xF00u | p->bpb.media))
            return "a FAT does not begin with the boot sector's media byte";
        if (fat12_entry(fat, 1) < 0xFF8)
            return "a FAT's second entry does not mark an end of chain";
    }
    for (n = 2; n < p->clusters + 2; n++) {
        unsigned v = fat12_entry(fat, n);

        if (v != 0)
            p->free_map[n >> 3] &= (unsigned char)~(1u << (n & 7));
        if (v == 0xFF7)
            bad++;
    }
    if (p->copies++ == 0)
        p->bad_clusters = bad;

    p->free_clusters = 0;
    for (n = 2; n < p->clusters + 2; n++) {
        if (p->free_map[n >> 3] & (1u << (n & 7)))
            p->free_clusters++;
    }
    return NULL;
}

unsigned plan_cluster(const struct plan *p, unsigned lba)
{
    unsigned long n;

    if (lba < p->bpb.data_start)
        return 0;
    n = (lba - p->bpb.data_start) / p->bpb.spc;
    if (n >= p->clusters)
        return 0;               /* after the last whole cluster */
    return (unsigned)n + 2;
}

int plan_skips(const struct plan *p, unsigned lba)
{
    unsigned n = plan_cluster(p, lba);

    /* Nothing is free until every copy of the FAT has said so. */
    if (n == 0 || p->copies != p->bpb.fats)
        return 0;
    return (p->free_map[n >> 3] & (1u << (n & 7))) != 0;
}

unsigned plan_skipped(const struct plan *p)
{
    if (p->copies != p->bpb.fats)
        return 0;
    return p->free_clusters * p->bpb.spc;
}
