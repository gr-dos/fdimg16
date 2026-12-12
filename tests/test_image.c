/*
 * test_image.c - the commands, end to end, on the pretend drives of
 * mockdisk.c: fdimg_main() is called with a command line, and its exit
 * status, its output, the image file and the disk are checked.
 */

#include <fcntl.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "fdimg.h"
#include "geom.h"
#include "mkfat.h"
#include "mockdisk.h"
#include "mockfile.h"
#include "unit.h"

static char dir[64];
static char img[80];            /* dir/disk.img */
static char out[16384];         /* what the last run wrote to stdout */
static char err[16384];         /* ... and to stderr */

/* ------------------------------------------------------------------ */
/* helpers */

static void path(char *buf, const char *name)
{
    strcpy(buf, dir);
    strcat(buf, "/");
    strcat(buf, name);
}

static void slurp_text(const char *name, char *buf, size_t size)
{
    char p[80];
    FILE *fp;
    size_t n;

    path(p, name);
    fp = fopen(p, "r");
    n = fp != NULL ? fread(buf, 1, size - 1, fp) : 0;
    buf[n] = '\0';
    if (fp != NULL)
        fclose(fp);
}

/* Runs "fdimg ARGS..." (ended by a null pointer) with `input` as its
 * standard input, and returns its exit status. */
static int run(const char *input, ...)
{
    char *argv[16];
    char in_path[80], out_path[80], err_path[80];
    int argc = 0;
    int saved[3], fd, status;
    FILE *fp;
    va_list ap;

    argv[argc++] = "fdimg";
    va_start(ap, input);
    while ((argv[argc] = va_arg(ap, char *)) != NULL)
        argc++;
    va_end(ap);

    path(in_path, "stdin");
    path(out_path, "stdout");
    path(err_path, "stderr");
    fp = fopen(in_path, "w");
    fputs(input, fp);
    fclose(fp);

    fflush(stdout);
    fflush(stderr);
    for (fd = 0; fd < 3; fd++)
        saved[fd] = dup(fd);
    if (freopen(in_path, "r", stdin) == NULL ||
        freopen(out_path, "w", stdout) == NULL ||
        freopen(err_path, "w", stderr) == NULL)
        abort();

    status = fdimg_main(argc, argv);

    fflush(stdout);
    fflush(stderr);
    for (fd = 0; fd < 3; fd++) {
        dup2(saved[fd], fd);
        close(saved[fd]);
    }
    clearerr(stdin);
    slurp_text("stdout", out, sizeof out);
    slurp_text("stderr", err, sizeof err);
    return status;
}

static int has(const char *text, const char *what)
{
    return strstr(text, what) != NULL;
}

static int exists(const char *p)
{
    return access(p, F_OK) == 0;
}

/* The bytes of a file; the caller frees them. */
static unsigned char *slurp(const char *p, size_t *len)
{
    FILE *fp = fopen(p, "rb");
    unsigned char *v;
    long size;

    *len = 0;
    if (fp == NULL)
        return NULL;
    fseek(fp, 0, SEEK_END);
    size = ftell(fp);
    fseek(fp, 0, SEEK_SET);
    v = malloc((size_t)size + 1);
    if (v == NULL || fread(v, 1, (size_t)size, fp) != (size_t)size)
        abort();
    fclose(fp);
    *len = (size_t)size;
    return v;
}

static void spit(const char *p, const unsigned char *v, size_t len)
{
    FILE *fp = fopen(p, "wb");

    if (fp == NULL || fwrite(v, 1, len, fp) != len)
        abort();
    fclose(fp);
}

/* Whether file p holds exactly these bytes. */
static int file_is(const char *p, const unsigned char *v, size_t len)
{
    size_t got;
    unsigned char *f = slurp(p, &got);
    int same = f != NULL && got == len && memcmp(f, v, len) == 0;

    free(f);
    return same;
}

/* A disk of geometry g with no filesystem: every sector its pattern. */
static unsigned char *patterned(const struct geometry *g)
{
    unsigned total = GEOMETRY_SECTORS(g);
    unsigned char *v = malloc((size_t)total * SECTOR);
    unsigned lba, i;

    if (v == NULL)
        abort();
    for (lba = 0; lba < total; lba++) {
        for (i = 0; i < SECTOR; i++)
            v[(size_t)lba * SECTOR + i] = pattern(lba, i);
    }
    return v;
}

static unsigned char *zeros(const struct geometry *g)
{
    unsigned char *v = calloc(GEOMETRY_SECTORS(g), SECTOR);

    if (v == NULL)
        abort();
    return v;
}

static int sector_is(const unsigned char *v, unsigned lba, unsigned char byte)
{
    unsigned i;

    for (i = 0; i < SECTOR; i++) {
        if (v[(size_t)lba * SECTOR + i] != byte)
            return 0;
    }
    return 1;
}

static int sectors_same(const unsigned char *a, const unsigned char *b,
                        unsigned lba)
{
    return memcmp(a + (size_t)lba * SECTOR, b + (size_t)lba * SECTOR,
                  SECTOR) == 0;
}

/* The smallest drive type that takes format i of formats[]. */
static int drive_for(int i)
{
    static const int type[FORMATS] = {
        DRIVE_360K, DRIVE_360K, DRIVE_360K, DRIVE_360K, DRIVE_720K,
        DRIVE_1200K, DRIVE_1440K, DRIVE_2880K
    };

    return type[i];
}

#define G1440 (&formats[6].geometry)
#define G720  (&formats[4].geometry)
#define BYTES(g) ((size_t)GEOMETRY_SECTORS(g) * SECTOR)

/* ------------------------------------------------------------------ */

/* Every format: READ gives the disk's bytes, WRITE puts them on
 * another disk, and VERIFY agrees. */
static void test_round_trips(void)
{
    int i;

    for (i = 0; i < FORMATS; i++) {
        const struct geometry *g = &formats[i].geometry;
        unsigned total = GEOMETRY_SECTORS(g);
        unsigned char *disk = patterned(g);
        unsigned char *blank = zeros(g);

        mock_reset();
        mock_insert(0, drive_for(i), g, disk);
        remove(img);
        CHECK(run("", "read", "a:", img, NULL) == EXIT_OK);
        CHECK(file_is(img, disk, BYTES(g)));
        CHECK(fdimg_stats.total == total && fdimg_stats.done == total);
        CHECK(fdimg_stats.skipped == 0 && fdimg_stats.unreadable == 0);
        CHECK(has(out, formats[i].name));
        CHECK(mock.drive[0].writes == 0);

        CHECK(run("", "verify", "a:", img, NULL) == EXIT_OK);
        CHECK(fdimg_stats.done == total && fdimg_stats.mismatched == 0);
        CHECK(has(out, "are the same"));
        CHECK(mock.drive[0].writes == 0);

        /* onto a formatted disk in B:, a drive of the same type */
        mock_insert(1, drive_for(i), g, blank);
        CHECK(run("", "write", img, "b:", "--yes", NULL) == EXIT_OK);
        CHECK(memcmp(mock.drive[1].data, disk, BYTES(g)) == 0);
        CHECK(fdimg_stats.done == total);
        CHECK(run("", "verify", "b:", img, NULL) == EXIT_OK);

        mock_insert(1, drive_for(i), g, blank);
        CHECK(run("", "WRITE", img, "B:", "--YES", "--VERIFY", NULL) ==
              EXIT_OK);
        CHECK(memcmp(mock.drive[1].data, disk, BYTES(g)) == 0);
        CHECK(has(out, "Sectors verified:"));
        free(disk);
        free(blank);
    }
}

/* Allocated mode: the image is whole, everything but the free clusters
 * is the disk's, and the free clusters are zeros that were never read. */
static void allocated(const struct layout *l, int type, const unsigned *used,
                      unsigned nused)
{
    const struct geometry *g = &l->geometry;
    unsigned total = GEOMETRY_SECTORS(g);
    unsigned char *disk = mkfat(l, used, nused);
    unsigned char *blank = patterned(g);
    unsigned char *image;
    unsigned free_sectors = (layout_clusters(l) - nused) * l->spc;
    unsigned lba, c, i, kept = 0, zeroed = 0;
    size_t len;

    mock_reset();
    mock_insert(0, type, g, disk);
    /* a read of any free cluster's sector would fail */
    for (c = 2; c < layout_clusters(l) + 2; c++) {
        for (i = 0; i < nused && used[i] != c; i++)
            ;
        if (i < nused)
            continue;
        for (i = 0; i < l->spc; i++)
            mock.drive[0].read_fault[layout_cluster(l, c) + i] = ST_CRC;
    }

    remove(img);
    CHECK(run("", "read", "a:", img, "--allocated", NULL) == EXIT_OK);
    CHECK(fdimg_stats.skipped == free_sectors);
    CHECK(fdimg_stats.done == total - free_sectors);
    CHECK(fdimg_stats.unreadable == 0);
    CHECK(has(out, "Allocated sectors only: FAT12"));

    image = slurp(img, &len);
    CHECK(len == BYTES(g));
    for (lba = 0; lba < total; lba++) {
        if (mock.drive[0].read_fault[lba] != 0)
            zeroed += sector_is(image, lba, 0);
        else
            kept += sectors_same(image, disk, lba);
    }
    CHECK(zeroed == free_sectors);
    CHECK(kept == total - free_sectors);
    /* the boot sector, both FATs and the root directory, byte for byte */
    CHECK(memcmp(image, disk, (size_t)layout_data_start(l) * SECTOR) == 0);

    /* VERIFY --allocated does not read the free clusters either; a raw
     * VERIFY does, and cannot */
    CHECK(run("", "verify", "a:", img, "--allocated", NULL) == EXIT_OK);
    CHECK(fdimg_stats.skipped == free_sectors);
    CHECK(run("", "verify", "a:", img, NULL) == EXIT_ERROR);
    CHECK(fdimg_stats.unreadable == free_sectors);

    /* with the faults gone, a raw VERIFY finds the free clusters'
     * old contents different from the image's zeros */
    memset(mock.drive[0].read_fault, 0, sizeof mock.drive[0].read_fault);
    CHECK(run("", "verify", "a:", img, NULL) == EXIT_MISMATCH);
    CHECK(fdimg_stats.mismatched == free_sectors);

    /* WRITE writes every sector of such an image, zeros included */
    mock_insert(1, type, g, blank);
    CHECK(run("", "write", img, "b:", "-y", NULL) == EXIT_OK);
    CHECK(memcmp(mock.drive[1].data, image, BYTES(g)) == 0);
    CHECK(fdimg_stats.done == total);

    free(image);
    free(disk);
    free(blank);
}

static void test_allocated(void)
{
    static const unsigned a[] = { 2, 3, 4, 17, 18, 19, 20, 1000, 2848 };
    static const unsigned b[] = { 2, 5, 9, 200, 355 };

    allocated(&layout_1440, DRIVE_1440K, a, 9);
    allocated(&layout_1440, DRIVE_1440K, NULL, 0);
    allocated(&layout_360, DRIVE_360K, b, 5);
    /* a 360K disk in a 1.2M drive */
    allocated(&layout_360, DRIVE_1200K, b, 5);
}

/* Filesystem data that cannot be relied on: allocated mode reads
 * nothing and says to use raw mode, which works. */
static void test_corrupt(void)
{
    static const unsigned used[] = { 2, 3 };
    const struct layout *l = &layout_1440;
    unsigned char *good = mkfat(l, used, 2);
    unsigned char *disk = malloc(BYTES(G1440));
    int i;

    for (i = 0; i < 6; i++) {
        memcpy(disk, good, BYTES(G1440));
        switch (i) {
        case 0: disk[0] = 0; break;                     /* no jump */
        case 1: disk[0x0D] = 3; break;                  /* cluster size */
        case 2: put16(disk + 0x16, 3); break;           /* FAT too small */
        case 3: disk[layout_fat(l, 0) * SECTOR] = 0xF9; break;
        case 4: disk[layout_fat(l, 1) * SECTOR] = 0xF9; break;
        case 5: memset(disk + layout_fat(l, 0) * SECTOR, 0, 9 * SECTOR); break;
        }
        mock_reset();
        mock_insert(0, DRIVE_1440K, G1440, disk);
        remove(img);
        CHECK(run("", "read", "a:", img, "--allocated", NULL) == EXIT_ERROR);
        CHECK(!exists(img));
        CHECK(has(err, "cannot be imaged by allocation"));
        CHECK(has(err, "Use --raw"));
        CHECK(run("", "read", "a:", img, "--raw", NULL) == EXIT_OK);
        CHECK(file_is(img, disk, BYTES(G1440)));
        CHECK(run("", "verify", "a:", img, "--allocated", NULL) ==
              EXIT_ERROR);
        CHECK(has(err, "Nothing was compared"));
        CHECK(run("", "info", "a:", NULL) == EXIT_OK);
        CHECK(has(out, "none that --allocated can use"));
    }

    /* a boot sector that names more sectors than the disk has */
    memcpy(disk, good, BYTES(G1440));
    put16(disk + 0x13, 2881);
    put16(disk + 0x18, 0);      /* and no geometry, to get to the plan */
    mock_reset();
    mock_insert(0, DRIVE_1440K, G1440, disk);
    remove(img);
    CHECK(run("", "read", "a:", img, "--allocated", NULL) == EXIT_ERROR);
    CHECK(has(err, "more sectors than the disk has"));
    CHECK(!exists(img));

    /* An unreadable sector of the second FAT.  Without --recover no
     * cluster's state is assumed. */
    mock_reset();
    mock_insert(0, DRIVE_1440K, G1440, good);
    mock.drive[0].read_fault[layout_fat(l, 1)] = ST_CRC;
    CHECK(run("", "read", "a:", img, "--allocated", NULL) == EXIT_ERROR);
    CHECK(has(err, "FAT could not be read"));
    CHECK(!exists(img));
    /* With it, the clusters that sector describes (2 to 341) are read,
     * the rest of the free ones skipped, and the sector filled. */
    CHECK(run("", "read", "a:", img, "--allocated", "--recover", NULL) ==
          EXIT_UNREADABLE);
    CHECK(fdimg_stats.unreadable == 1);
    CHECK(fdimg_stats.skipped == 2847 - 340);
    CHECK(fdimg_stats.done == 2880 - 1 - (2847 - 340));

    free(good);
    free(disk);
}

/* Unreadable sectors: never replaced quietly. */
static void test_unreadable(void)
{
    unsigned char *disk = patterned(G1440);
    unsigned char *image;
    unsigned lba, same = 0;
    size_t len;

    mock_reset();
    mock_insert(0, DRIVE_1440K, G1440, disk);
    mock.drive[0].read_fault[100] = ST_CRC;
    for (lba = 200; lba < 206; lba++)
        mock.drive[0].read_fault[lba] = ST_ADDRESS_MARK;

    /* without --recover: no image at all */
    remove(img);
    CHECK(run("", "read", "a:", img, NULL) == EXIT_ERROR);
    CHECK(!exists(img));
    CHECK(has(out, "Unreadable: sector 100 (cylinder 2, head 1, sector 11): "
                   "data error (CRC) (BIOS status 10h)"));
    CHECK(has(err, "Use --recover"));
    CHECK(!has(out, "Sectors read"));

    /* with it: the image, a report, and its own exit status */
    CHECK(run("", "read", "a:", img, "--recover", NULL) == EXIT_UNREADABLE);
    CHECK(fdimg_stats.unreadable == 7 && fdimg_stats.done == 2873);
    CHECK(fdimg_stats.skipped == 0);
    CHECK(has(out, "Unreadable: sector 100 (cylinder 2, head 1, sector 11)"));
    CHECK(has(out, "Unreadable: sectors 200 to 205 (from cylinder 5, head 1, "
                   "sector 3): address mark not found (BIOS status 02h)"));
    CHECK(has(out, "Sectors unreadable:     7"));
    CHECK(has(out, "filled with 00h"));
    image = slurp(img, &len);
    CHECK(len == BYTES(G1440));
    for (lba = 0; lba < 2880; lba++) {
        if (mock.drive[0].read_fault[lba] != 0)
            same += sector_is(image, lba, 0x00);
        else
            same += sectors_same(image, disk, lba);
    }
    CHECK(same == 2880);
    free(image);

    /* --fill chooses the byte */
    CHECK(run("", "read", "a:", img, "--recover", "--fill=E5", "--overwrite",
              NULL) == EXIT_UNREADABLE);
    image = slurp(img, &len);
    CHECK(sector_is(image, 100, 0xE5) && sector_is(image, 205, 0xE5));
    CHECK(sectors_same(image, disk, 99) && sectors_same(image, disk, 206));
    CHECK(has(out, "filled with E5h"));
    free(image);

    /* VERIFY reports them, and is not a success */
    spit(img, disk, BYTES(G1440));
    CHECK(run("", "verify", "a:", img, NULL) == EXIT_ERROR);
    CHECK(fdimg_stats.unreadable == 7 && fdimg_stats.mismatched == 0);
    CHECK(has(out, "Unreadable: sectors 200 to 205"));

    /* a sector that fails twice and then reads: retries get it */
    mock_insert(0, DRIVE_1440K, G1440, disk);
    mock.drive[0].read_fault[300] = ST_CRC;
    mock.drive[0].read_fault_count[300] = 2;
    remove(img);
    CHECK(run("", "read", "a:", img, NULL) == EXIT_OK);
    CHECK(file_is(img, disk, BYTES(G1440)));
    /* ... and --retries=0 does not */
    mock.drive[0].read_fault[300] = ST_CRC;
    mock.drive[0].read_fault_count[300] = 2;
    remove(img);
    CHECK(run("", "read", "a:", img, "--retries=0", "--geometry=1.44M",
              NULL) == EXIT_ERROR);
    CHECK(!exists(img));
    /* a failure that outlasts the retries given */
    mock.drive[0].read_fault[300] = ST_CRC;
    mock.drive[0].read_fault_count[300] = 9;
    CHECK(run("", "read", "a:", img, "--retries=5", NULL) == EXIT_ERROR);
    mock.drive[0].read_fault[300] = ST_CRC;
    mock.drive[0].read_fault_count[300] = 9;
    CHECK(run("", "read", "a:", img, "--retries=9", NULL) == EXIT_OK);

    /* no disk in the drive */
    mock_reset();
    remove(img);
    CHECK(run("", "read", "a:", img, NULL) == EXIT_ERROR);
    CHECK(has(err, "not ready") && !exists(img));
    CHECK(run("", "read", "a:", img, "--geometry=1.44M", "--recover", NULL) ==
          EXIT_ERROR);
    CHECK(has(err, "not ready") && !exists(img));
    CHECK(mock.drive[0].reads <= 2);
    CHECK(run("", "info", "a:", NULL) == EXIT_ERROR);

    /* A failure of the drive or controller is not a bad sector: an
     * empty drive gives one on some machines.  It ends the command,
     * --recover or not, rather than fill the disk a retry at a time. */
    mock_insert(0, DRIVE_1440K, G1440, disk);
    mock.drive[0].read_fault[0] = ST_CONTROLLER;
    CHECK(run("", "read", "a:", img, NULL) == EXIT_ERROR);
    CHECK(has(err, "failed (controller failure)"));
    mock.drive[0].reads = 0;
    CHECK(run("", "read", "a:", img, "--geometry=1.44M", "--recover", NULL) ==
          EXIT_ERROR);
    CHECK(has(err, "failed (controller failure)") && !exists(img));
    CHECK(mock.drive[0].reads <= 6 && fdimg_stats.unreadable == 0);
    /* ... wherever it happens */
    mock.drive[0].read_fault[0] = 0;
    mock.drive[0].read_fault[1000] = ST_SEEK;
    CHECK(run("", "read", "a:", img, "--recover", NULL) == EXIT_ERROR);
    CHECK(has(err, "failed (seek failure)") && !exists(img));
    spit(img, disk, BYTES(G1440));
    CHECK(run("", "verify", "a:", img, NULL) == EXIT_ERROR);
    CHECK(has(err, "failed (seek failure)"));
    CHECK(has(err, "The comparison was not finished"));
    remove(img);

    /* a disk just put in, read without looking for its format */
    mock_insert(0, DRIVE_1440K, G1440, disk);
    mock.drive[0].changed = 1;
    CHECK(run("", "read", "a:", img, "--geometry=1.44M", "--retries=0",
              NULL) == EXIT_OK);
    CHECK(file_is(img, disk, BYTES(G1440)));
    free(disk);
}

/* A cluster marked bad in the FAT is kept, so it is read; when it
 * cannot be, that is said. */
static void test_bad_cluster(void)
{
    static const unsigned used[] = { 2 };
    const struct layout *l = &layout_1440;
    unsigned char *disk = mkfat(l, used, 1);
    unsigned bad = layout_cluster(l, 50);

    fat_set(disk + layout_fat(l, 0) * SECTOR, 50, 0xFF7);
    fat_set(disk + layout_fat(l, 1) * SECTOR, 50, 0xFF7);
    mock_reset();
    mock_insert(0, DRIVE_1440K, G1440, disk);
    remove(img);
    CHECK(run("", "read", "a:", img, "--allocated", NULL) == EXIT_OK);
    CHECK(has(out, "1 marked bad"));
    CHECK(fdimg_stats.done == 33 + 2);

    mock.drive[0].read_fault[bad] = ST_CRC;
    remove(img);
    CHECK(run("", "read", "a:", img, "--allocated", NULL) == EXIT_ERROR);
    CHECK(has(err, "marked bad in the FAT") && !exists(img));
    CHECK(run("", "read", "a:", img, "--allocated", "--recover", NULL) ==
          EXIT_UNREADABLE);
    CHECK(fdimg_stats.unreadable == 1 && fdimg_stats.done == 34);
    free(disk);
}

/* An image file is not replaced, or put where it cannot go. */
static void test_image_file(void)
{
    static const unsigned char old[] = "precious";
    unsigned char *disk = patterned(G1440);
    char missing[100];

    mock_reset();
    mock_insert(0, DRIVE_1440K, G1440, disk);
    spit(img, old, sizeof old);
    CHECK(run("", "read", "a:", img, NULL) == EXIT_ERROR);
    CHECK(has(err, "exists") && has(err, "--overwrite"));
    CHECK(file_is(img, old, sizeof old));
    CHECK(mock.drive[0].reads == 0);
    CHECK(run("", "read", "a:", img, "--overwrite", NULL) == EXIT_OK);
    CHECK(file_is(img, disk, BYTES(G1440)));

    /* on the disk being read, or on B: when that is the same drive */
    CHECK(run("", "read", "a:", "a:disk.img", NULL) == EXIT_ERROR);
    CHECK(has(err, "cannot be on the disk"));
    CHECK(run("", "write", "A:DISK.IMG", "a:", "-y", NULL) == EXIT_ERROR);
    CHECK(run("", "verify", "b:", "b:\\disk.img", NULL) == EXIT_ERROR);
    mock.floppies = 1;
    CHECK(run("", "read", "a:", "b:disk.img", NULL) == EXIT_ERROR);
    CHECK(has(err, "the same drive"));
    mock.floppies = 2;
    /* a relative name is on the current drive */
    mock.current_drive = 0;
    CHECK(run("", "read", "a:", "disk.img", NULL) == EXIT_ERROR);
    CHECK(has(err, "cannot be on the disk"));
    mock.current_drive = 2;

    /* Other names for the floppy.  E: is A: (SUBST E: A:\, or ASSIGN
     * E=A): refused before a sector is read or written, for an image
     * that exists and for one that does not. */
    mock.alias[4] = 1;
    mock.drive[0].reads = 0;
    CHECK(run("", "read", "a:", "e:disk.img", NULL) == EXIT_ERROR);
    CHECK(has(err, "cannot be on the disk"));
    CHECK(run("", "read", "a:", "E:\\SUB\\DISK.IMG", "--overwrite", NULL) ==
          EXIT_ERROR);
    CHECK(run("", "write", "e:disk.img", "a:", "-y", NULL) == EXIT_ERROR);
    CHECK(has(err, "cannot be on the disk"));
    CHECK(run("", "verify", "a:", "e:disk.img", NULL) == EXIT_ERROR);
    CHECK(has(err, "cannot be on the disk"));
    CHECK(mock.drive[0].reads == 0 && mock.drive[0].writes == 0);
    /* it is the other floppy's disk that is imaged: allowed, unless
     * there is only one drive */
    mock_insert(1, DRIVE_1440K, G1440, disk);
    CHECK(run("", "verify", "b:", "e:disk.img", NULL) == EXIT_ERROR);
    CHECK(has(err, "cannot open"));
    mock.floppies = 1;
    mock.alias[4] = 2;
    CHECK(run("", "verify", "a:", "e:disk.img", NULL) == EXIT_ERROR);
    CHECK(has(err, "the same drive"));
    mock.alias[4] = 1;
    mock.floppies = 2;
    /* the current drive is such a name */
    mock.current_drive = 4;
    CHECK(run("", "read", "a:", "disk.img", NULL) == EXIT_ERROR);
    CHECK(has(err, "cannot be on the disk"));
    mock.current_drive = 2;
    /* and A: itself may be somewhere else (ASSIGN A=C) */
    mock.alias[0] = 3;
    CHECK(run("", "verify", "a:", "a:nosuch.img", NULL) == EXIT_ERROR);
    CHECK(has(err, "cannot open"));
    mock.alias[0] = mock.alias[4] = 0;

    /* A directory that is the floppy (JOIN A: C:\FLOPPY): the image
     * that is there is not opened, truncated or removed. */
    mock.joined = "fdimg";
    mock.joined_to = 0;
    CHECK(strstr(img, mock.joined) != NULL);
    spit(img, old, sizeof old);
    mock.drive[0].reads = 0;
    CHECK(run("", "read", "a:", img, "--overwrite", NULL) == EXIT_ERROR);
    CHECK(has(err, "cannot be on the disk"));
    CHECK(file_is(img, old, sizeof old));
    CHECK(run("", "write", img, "a:", "-y", NULL) == EXIT_ERROR);
    CHECK(has(err, "cannot be on the disk"));
    CHECK(run("", "verify", "a:", img, NULL) == EXIT_ERROR);
    CHECK(has(err, "cannot be on the disk"));
    CHECK(file_is(img, old, sizeof old));
    CHECK(mock.drive[0].reads == 0 && mock.drive[0].writes == 0);
    mock.joined = NULL;

    /* DOS will not say where a path is: refused, since it may be A: */
    mock.truename_fails = 1;
    CHECK(run("", "read", "a:", img, "--overwrite", NULL) == EXIT_ERROR);
    CHECK(has(err, "cannot tell which drive"));
    CHECK(file_is(img, old, sizeof old));
    CHECK(run("", "write", img, "a:", "-y", NULL) == EXIT_ERROR);
    CHECK(has(err, "cannot tell which drive"));
    CHECK(run("", "verify", "a:", img, NULL) == EXIT_ERROR);
    CHECK(mock.drive[0].reads == 0 && mock.drive[0].writes == 0);
    mock.truename_fails = 0;
    /* a network path is no floppy */
    CHECK(run("", "verify", "a:", "\\\\server\\share\\x.img", NULL) ==
          EXIT_ERROR);
    CHECK(has(err, "cannot open"));
    mock_insert(0, DRIVE_1440K, G1440, disk);
    remove(img);
    spit(img, old, sizeof old);

    /* no room for it */
    remove(img);
    mock.free_bytes = 1474559UL;
    CHECK(run("", "read", "a:", img, NULL) == EXIT_ERROR);
    CHECK(has(err, "not enough room") && !exists(img));
    mock.free_bytes = 1474560UL;
    CHECK(run("", "read", "a:", img, NULL) == EXIT_OK);
    /* The file being replaced is not room: it stays until the new one
     * is whole, so there must be room for both. */
    spit(img, old, sizeof old);
    mock.free_bytes = 1474559UL;
    mockfile_reset();
    CHECK(run("", "read", "a:", img, "--overwrite", NULL) == EXIT_ERROR);
    CHECK(has(err, "not enough room") && has(err, "room for both"));
    CHECK(file_is(img, old, sizeof old) && mockfile.creates == 0);
    mock.free_bytes = 1474560UL;
    CHECK(run("", "read", "a:", img, "--overwrite", NULL) == EXIT_OK);
    CHECK(file_is(img, disk, BYTES(G1440)));
    mock.free_bytes = 0xFFFFFFFFUL;

    /* a directory that is not there */
    path(missing, "nosuch/disk.img");
    CHECK(run("", "read", "a:", missing, NULL) == EXIT_ERROR);
    CHECK(has(err, "cannot create"));
    CHECK(run("", "write", missing, "a:", "-y", NULL) == EXIT_ERROR);
    CHECK(has(err, "cannot open"));
    CHECK(run("", "verify", "a:", missing, NULL) == EXIT_ERROR);
    CHECK(mock.drive[0].writes == 0);
    free(disk);
}

/* WRITE: asks first, and writes only what fits what is there. */
static void test_write_safeguards(void)
{
    unsigned char *image = patterned(G1440);
    unsigned char *blank = zeros(G1440);
    unsigned char *blank720 = zeros(G720);
    struct mock_drive *a = &mock.drive[0];

    spit(img, image, BYTES(G1440));
    mock_reset();
    mock_insert(0, DRIVE_1440K, G1440, blank);

    /* the question: only Y writes */
    CHECK(run("", "write", img, "a:", NULL) == EXIT_ERROR);
    CHECK(has(out, "Continue (Y/N)?") && has(out, "Nothing was written"));
    CHECK(a->writes == 0);
    CHECK(run("n\n", "write", img, "a:", NULL) == EXIT_ERROR);
    CHECK(run("\n", "write", img, "a:", NULL) == EXIT_ERROR);
    CHECK(run("no, yes\n", "write", img, "a:", NULL) == EXIT_ERROR);
    CHECK(a->writes == 0 && memcmp(a->data, blank, BYTES(G1440)) == 0);
    CHECK(run("y\n", "write", img, "a:", NULL) == EXIT_OK);
    CHECK(memcmp(a->data, image, BYTES(G1440)) == 0);
    mock_insert(0, DRIVE_1440K, G1440, blank);
    CHECK(run("Y\n", "write", img, "a:", NULL) == EXIT_OK);
    CHECK(memcmp(a->data, image, BYTES(G1440)) == 0);

    /* a disk formatted otherwise */
    mock_insert(0, DRIVE_1440K, G720, blank720);
    CHECK(run("", "write", img, "a:", "-y", NULL) == EXIT_ERROR);
    CHECK(has(err, "is formatted 720K") && has(err, "1.44M image"));
    CHECK(has(err, "Nothing was written") && a->writes == 0);

    /* a drive that cannot take the image's format */
    mock_insert(1, DRIVE_1200K, &formats[5].geometry, blank);
    CHECK(run("", "write", img, "b:", "-y", NULL) == EXIT_ERROR);
    CHECK(has(err, "does not take 1.44M disks"));
    CHECK(run("", "write", img, "b:", "-y", "--geometry=1.44M", NULL) ==
          EXIT_ERROR);
    CHECK(mock.drive[1].writes == 0 && mock.drive[1].reads == 0);

    /* an image that is no floppy's size */
    spit(img, image, BYTES(G1440) - 1);
    mock_insert(0, DRIVE_1440K, G1440, blank);
    CHECK(run("", "write", img, "a:", "-y", NULL) == EXIT_ERROR);
    CHECK(has(err, "not the size of a standard floppy"));
    spit(img, image, BYTES(G1440) - SECTOR);
    CHECK(run("", "write", img, "a:", "-y", NULL) == EXIT_ERROR);
    spit(img, image, 0);
    CHECK(run("", "write", img, "a:", "-y", NULL) == EXIT_ERROR);
    /* ... or not the size of the --geometry given */
    spit(img, image, BYTES(G1440));
    CHECK(run("", "write", img, "a:", "-y", "--geometry=720K", NULL) ==
          EXIT_ERROR);
    CHECK(has(err, "not the size of the --geometry"));
    CHECK(a->writes == 0 && a->reads == 0);

    /* a disk whose format cannot be found: refused, unless told */
    a->read_fault[0] = ST_CRC;
    CHECK(run("", "write", img, "a:", "-y", NULL) == EXIT_ERROR);
    CHECK(has(err, "--geometry") && has(err, "Nothing was written"));
    CHECK(a->writes == 0);
    CHECK(run("", "write", img, "a:", "-y", "--geometry=1.44M", NULL) ==
          EXIT_OK);
    CHECK(memcmp(a->data, image, BYTES(G1440)) == 0);

    /* no disk */
    mock_reset();
    CHECK(run("", "write", img, "a:", "-y", NULL) == EXIT_ERROR);
    CHECK(has(err, "not ready") && has(err, "Nothing was written"));
    CHECK(run("", "write", img, "a:", "-y", "--geometry=1.44M", NULL) ==
          EXIT_ERROR);
    CHECK(has(err, "not ready") && has(err, "Nothing was written"));
    CHECK(mock.drive[0].writes == 0);
    CHECK(has(err, "not ready"));

    /* no such drive, and a fixed disk, whatever else is said */
    mock.floppies = 1;
    CHECK(run("", "write", img, "b:", "-y", NULL) == EXIT_ERROR);
    CHECK(has(err, "no floppy drive B:"));
    mock.floppies = 2;
    CHECK(run("", "write", img, "c:", "-y", "--geometry=1.44M", NULL) ==
          EXIT_ERROR);
    CHECK(has(err, "not a floppy drive"));
    CHECK(run("", "read", "C:", img, "--overwrite", NULL) == EXIT_ERROR);
    CHECK(run("", "verify", "d:", img, NULL) == EXIT_ERROR);
    CHECK(run("", "info", "z:", NULL) == EXIT_ERROR);
    CHECK(file_is(img, image, BYTES(G1440)));

    free(image);
    free(blank);
    free(blank720);
}

/* ------------------------------------------------------------------ */
/* READ's image file: nothing that goes wrong costs the image that was
 * there, and nothing of FDIMG's is left behind without being named */

static const unsigned char old_image[] = "the image that was there";
static char scratch0[80], scratch1[80], scratch2[80];

static void interrupt(void)
{
    raise(SIGINT);
}

static void appear(void)
{
    spit(img, old_image, sizeof old_image);
}

/* "fdimg read a: IMG --overwrite [option]" over the old image, which
 * must be as it was after a failure, with no temporary file left. */
static int replace(const unsigned char *disk, char *option)
{
    int status;

    remove(scratch0);
    remove(scratch1);
    spit(img, old_image, sizeof old_image);
    mock.drive[0].reads = 0;
    status = run("", "read", "a:", img, "--overwrite", option, NULL);
    if (status == EXIT_OK) {
        CHECK(file_is(img, disk, BYTES(G1440)));
    } else {
        CHECK(file_is(img, old_image, sizeof old_image));
        CHECK(has(err, "The existing image is unchanged") ||
              has(err, "It is unchanged"));
    }
    CHECK(!exists(scratch0) && !exists(scratch1));
    mockfile_reset();
    return status;
}

static void test_read_replace(void)
{
    static const unsigned char kept[] = "kept from an earlier failure";
    unsigned char *disk = patterned(G1440);
    unsigned char *other = zeros(G1440);
    struct mock_drive *a = &mock.drive[0];
    char name[80], leaf[16];
    unsigned i;

    path(scratch0, "~FDI000.$$$");
    path(scratch1, "~FDI001.$$$");
    path(scratch2, "~FDI002.$$$");
    mock_reset();
    mockfile_reset();
    mock_insert(0, DRIVE_1440K, G1440, disk);

    /* as it should go */
    CHECK(replace(disk, NULL) == EXIT_OK);

    /* the disk: a sector that cannot be read, the drive failing, the
     * disk changed, Ctrl-C */
    a->read_fault[1000] = ST_CRC;
    CHECK(replace(disk, NULL) == EXIT_ERROR);
    CHECK(has(err, "could not be read"));
    a->read_fault[1000] = ST_TIMEOUT;
    CHECK(replace(disk, "--recover") == EXIT_ERROR);
    CHECK(has(err, "not ready"));
    a->read_fault[1000] = 0;
    a->change_after = 40;
    a->swap = other;
    CHECK(replace(disk, NULL) == EXIT_ERROR);
    CHECK(has(err, "was changed"));
    mock_insert(0, DRIVE_1440K, G1440, disk);
    a->hook = interrupt;
    a->hook_after = 40;
    CHECK(replace(disk, NULL) == EXIT_ERROR);
    CHECK(has(err, "interrupted"));
    /* Ctrl-C with no image there before: none after */
    remove(img);
    a->reads = 0;
    a->hook_after = 40;
    CHECK(run("", "read", "a:", img, NULL) == EXIT_ERROR);
    CHECK(has(err, "interrupted") && !exists(img) && !exists(scratch0));
    a->hook = NULL;

    /* the image's drive: the file cannot be made, a write fails or
     * comes up short (a full disk), the close fails, or the file that
     * was written is not all there */
    mockfile.create.nth = 1;
    CHECK(replace(disk, NULL) == EXIT_ERROR);
    CHECK(has(err, "cannot create") && a->reads != 0);
    mockfile.write.nth = 1;
    CHECK(replace(disk, NULL) == EXIT_ERROR);
    CHECK(has(err, "cannot write"));
    mockfile.write.nth = 100;
    CHECK(replace(disk, NULL) == EXIT_ERROR);
    CHECK(has(err, "cannot write"));
    mockfile.write.nth = 77;
    mockfile.short_write = 1;
    CHECK(replace(disk, NULL) == EXIT_ERROR);
    CHECK(has(err, "the disk is full"));
    mockfile.close.nth = 1;
    CHECK(replace(disk, NULL) == EXIT_ERROR);
    CHECK(has(err, "cannot write"));
    mockfile.lost.nth = 160;
    CHECK(replace(disk, NULL) == EXIT_ERROR);
    CHECK(has(err, "not the whole image"));

    /* putting it in place: the old image cannot be renamed aside */
    mockfile.rename.nth = 1;
    CHECK(replace(disk, NULL) == EXIT_ERROR);
    CHECK(has(err, "cannot be renamed aside"));
    /* ... or the new one cannot be given the name, and the old one is
     * put back */
    mockfile.rename.nth = 2;
    CHECK(replace(disk, NULL) == EXIT_ERROR);
    CHECK(has(err, "cannot name the image"));
    /* ... and cannot be put back: both are kept, and named */
    spit(img, old_image, sizeof old_image);
    mockfile.rename.nth = 2;
    mockfile.rename.count = 2;
    CHECK(run("", "read", "a:", img, "--overwrite", NULL) == EXIT_ERROR);
    CHECK(has(err, "could not be put back") && !exists(img));
    CHECK(has(err, scratch1) && file_is(scratch1, old_image, sizeof old_image));
    CHECK(has(err, scratch0) && file_is(scratch0, disk, BYTES(G1440)));
    mockfile_reset();
    /* The old image cannot be deleted at the end: the new one is in
     * place, and the old one is named. */
    remove(scratch0);
    remove(scratch1);
    spit(img, old_image, sizeof old_image);
    mockfile.remove.nth = 1;
    CHECK(run("", "read", "a:", img, "--overwrite", NULL) == EXIT_OK);
    CHECK(file_is(img, disk, BYTES(G1440)));
    CHECK(has(err, "could not be removed") && has(err, scratch1));
    CHECK(file_is(scratch1, old_image, sizeof old_image));
    mockfile_reset();
    /* a temporary file that cannot be taken away is named too */
    remove(scratch1);
    spit(img, old_image, sizeof old_image);
    mockfile.write.nth = 3;
    mockfile.remove.nth = 1;
    CHECK(run("", "read", "a:", img, "--overwrite", NULL) == EXIT_ERROR);
    CHECK(has(err, "left on the disk") && has(err, scratch0));
    CHECK(file_is(img, old_image, sizeof old_image) && exists(scratch0));
    mockfile_reset();
    remove(scratch0);

    /* Names that are taken, by files kept from earlier failures: they
     * are passed over, for the temporary file and for the old image,
     * and not written to. */
    spit(scratch0, kept, sizeof kept);
    spit(scratch1, kept, sizeof kept);
    spit(img, old_image, sizeof old_image);
    CHECK(run("", "read", "a:", img, "--overwrite", NULL) == EXIT_OK);
    CHECK(file_is(img, disk, BYTES(G1440)));
    CHECK(file_is(scratch0, kept, sizeof kept));
    CHECK(file_is(scratch1, kept, sizeof kept));
    CHECK(!exists(scratch2));
    /* and a failure among them leaves them, and the old image */
    spit(img, old_image, sizeof old_image);
    mockfile.rename.nth = 2;
    CHECK(run("", "read", "a:", img, "--overwrite", NULL) == EXIT_ERROR);
    CHECK(file_is(img, old_image, sizeof old_image));
    CHECK(file_is(scratch0, kept, sizeof kept));
    CHECK(file_is(scratch1, kept, sizeof kept));
    CHECK(!exists(scratch2));
    mockfile_reset();
    /* every name taken */
    strcpy(leaf, "~FDI000.$$$");
    for (i = 2; i < 1000; i++) {
        leaf[4] = (char)('0' + i / 100);
        leaf[5] = (char)('0' + i / 10 % 10);
        leaf[6] = (char)('0' + i % 10);
        path(name, leaf);
        spit(name, kept, 1);
    }
    CHECK(run("", "read", "a:", img, "--overwrite", NULL) == EXIT_ERROR);
    CHECK(has(err, "no name is free"));
    CHECK(file_is(img, old_image, sizeof old_image));
    CHECK(file_is(scratch0, kept, sizeof kept));
    for (i = 0; i < 1000; i++) {
        leaf[4] = (char)('0' + i / 100);
        leaf[5] = (char)('0' + i / 10 % 10);
        leaf[6] = (char)('0' + i % 10);
        path(name, leaf);
        remove(name);
    }

    /* Without --overwrite an image is not replaced, whenever it came
     * to be there: before FDIMG looked, or while it read the disk. */
    remove(img);
    a->reads = 0;
    a->hook = appear;
    a->hook_after = 100;
    CHECK(run("", "read", "a:", img, NULL) == EXIT_ERROR);
    CHECK(has(err, "exists") && has(err, "--overwrite"));
    CHECK(file_is(img, old_image, sizeof old_image) && !exists(scratch0));
    a->hook = NULL;

    remove(img);
    free(disk);
    free(other);
}

/* Puts a blank disk of format `disk` (an index in formats[]) in drive
 * A:, of type `type`, and writes an image of format `image` to it with
 * --geometry naming the image's format.  Returns the exit status;
 * *writes is the BIOS writes made. */
static int write_as(int type, int disk, int image, unsigned long *writes)
{
    const struct geometry *dg = &formats[disk].geometry;
    const struct geometry *ig = &formats[image].geometry;
    unsigned char *d = zeros(dg);
    unsigned char *i = patterned(ig);
    char option[32];
    int status;

    strcpy(option, "--geometry=");
    strcat(option, formats[image].name);
    spit(img, i, BYTES(ig));
    mock_insert(0, type, dg, d);
    status = run("", "write", img, "a:", "-y", option, NULL);
    *writes = mock.drive[0].writes;
    if (status == EXIT_OK)
        CHECK(memcmp(mock.drive[0].data, i, BYTES(ig)) == 0);
    else
        CHECK(memcmp(mock.drive[0].data, d, BYTES(dg)) == 0);
    free(d);
    free(i);
    return status;
}

/* Puts a blank disk laid out as *dg in drive A:, of type `type`, and
 * writes an image of c cylinders (with the disk's heads and sectors) to
 * it with --geometry saying so.  Returns the exit status; *writes is
 * the BIOS writes made. */
static int write_cylinders(int type, const struct geometry *dg, unsigned c,
                           unsigned long *writes)
{
    struct geometry ig = *dg;
    unsigned char *d = zeros(dg);
    unsigned char *i;
    char option[32];
    int status;

    ig.cylinders = (unsigned char)c;
    i = patterned(&ig);
    sprintf(option, "--geometry=%u/%u/%u", c, (unsigned)ig.heads,
            (unsigned)ig.sectors);
    spit(img, i, BYTES(&ig));
    mock_insert(0, type, dg, d);
    status = run("", "write", img, "a:", "-y", option, NULL);
    *writes = mock.drive[0].writes;
    if (status == EXIT_OK)
        CHECK(memcmp(mock.drive[0].data, i, BYTES(&ig)) == 0);
    else
        CHECK(memcmp(mock.drive[0].data, d, BYTES(dg)) == 0);
    free(d);
    free(i);
    return status;
}

/* --geometry with fewer cylinders than the disk has: the write would
 * replace the first of them and leave the rest.  Refused wherever the
 * drive is known to have the cylinder after the layout's last. */
static void test_write_fewer_cylinders(void)
{
    static const struct geometry g60 = { 60, 2, 18 };
    static const struct geometry g30 = { 30, 2, 9 };
    static const struct geometry g60hd = { 60, 2, 15 };
    static const struct geometry g42 = { 42, 2, 9 };
    static const struct geometry *G360 = &formats[3].geometry;
    static const struct geometry *G1200 = &formats[5].geometry;
    struct mock_drive *a = &mock.drive[0];
    unsigned long writes;

    mock_reset();

    CHECK(write_cylinders(DRIVE_1440K, G1440, 60, &writes) == EXIT_ERROR);
    CHECK(has(err, "formatted for more than --geometry says"));
    CHECK(has(err, "Nothing was written") && writes == 0);
    CHECK(a->highest_cylinder == 60);
    CHECK(write_cylinders(DRIVE_1440K, G1440, 79, &writes) == EXIT_ERROR);
    CHECK(writes == 0);
    CHECK(write_cylinders(DRIVE_1440K, G1440, 41, &writes) == EXIT_ERROR);
    CHECK(writes == 0);
    CHECK(write_cylinders(DRIVE_2880K, G1440, 60, &writes) == EXIT_ERROR);
    CHECK(writes == 0);
    CHECK(write_cylinders(DRIVE_720K, G720, 60, &writes) == EXIT_ERROR);
    CHECK(writes == 0);
    CHECK(write_cylinders(DRIVE_1200K, G1200, 60, &writes) == EXIT_ERROR);
    CHECK(writes == 0);
    CHECK(write_cylinders(DRIVE_360K, G360, 30, &writes) == EXIT_ERROR);
    CHECK(writes == 0);
    CHECK(write_cylinders(DRIVE_360K, G360, 39, &writes) == EXIT_ERROR);
    CHECK(writes == 0);
    /* a 40-track disk in a 1.2M drive, which may step twice */
    CHECK(write_cylinders(DRIVE_1200K, G360, 30, &writes) == EXIT_ERROR);
    CHECK(writes == 0 && a->highest_cylinder < 80);

    /* one sector of the next cylinder that cannot be read is not the
     * end of the disk */
    {
        unsigned char *d = zeros(G1440);
        unsigned char *i = patterned(&g60);

        spit(img, i, BYTES(&g60));
        mock_insert(0, DRIVE_1440K, G1440, d);
        a->read_fault[60 * 36] = ST_CRC;
        CHECK(run("", "write", img, "a:", "-y", "--geometry=60/2/18",
                  NULL) == EXIT_ERROR);
        CHECK(has(err, "formatted for more than") && a->writes == 0);
        free(d);
        free(i);
    }

    /* a disk that has the cylinders --geometry says and no more */
    CHECK(write_cylinders(DRIVE_1440K, &g60, 60, &writes) == EXIT_OK);
    CHECK(writes != 0);
    CHECK(write_cylinders(DRIVE_1200K, &g60hd, 60, &writes) == EXIT_OK);
    CHECK(write_cylinders(DRIVE_360K, &g30, 30, &writes) == EXIT_OK);
    CHECK(write_cylinders(DRIVE_1200K, &g30, 30, &writes) == EXIT_OK);

    /* Where the drive's cylinders are not known, none past the layout
     * is read: the count is --geometry's word, as before. */
    CHECK(write_cylinders(DRIVE_UNKNOWN, G360, 30, &writes) == EXIT_OK);
    CHECK(a->highest_cylinder == 29);
    /* Nor is cylinder 80 of a 1.2M drive, where a 40-track layout's
     * cylinder 40 would be if the drive steps twice: 40 of 42 go on. */
    CHECK(write_cylinders(DRIVE_1200K, &g42, 40, &writes) == EXIT_OK);
    CHECK(a->highest_cylinder == 79);
    /* nor a cylinder the drive does not have */
    CHECK(write_cylinders(DRIVE_360K, G360, 40, &writes) == EXIT_OK);
    CHECK(a->highest_cylinder == 39);
    CHECK(write_cylinders(DRIVE_1440K, G1440, 80, &writes) == EXIT_OK);
    CHECK(a->highest_cylinder == 79);
}

/* --geometry says what a disk is when that cannot be found.  It does
 * not get a disk written that plainly is something else. */
static void test_write_geometry(void)
{
    static const unsigned used[] = { 2 };
    static const struct geometry g82 = { 82, 2, 18 };
    unsigned char *image = patterned(G1440);
    unsigned char *disk, *odd;
    struct mock_drive *a = &mock.drive[0];
    unsigned long writes;
    int i;

    mock_reset();

    /* a smaller image on a larger disk: part of it would be replaced */
    CHECK(write_as(DRIVE_1440K, 6, 4, &writes) == EXIT_ERROR);  /* 720K */
    CHECK(has(err, "formatted for more than --geometry says"));
    CHECK(has(err, "replace only part") && has(err, "Nothing was written"));
    CHECK(writes == 0);
    CHECK(write_as(DRIVE_2880K, 7, 6, &writes) == EXIT_ERROR && writes == 0);
    CHECK(write_as(DRIVE_2880K, 7, 4, &writes) == EXIT_ERROR && writes == 0);
    CHECK(write_as(DRIVE_1200K, 5, 3, &writes) == EXIT_ERROR && writes == 0);
    CHECK(write_as(DRIVE_360K, 3, 2, &writes) == EXIT_ERROR && writes == 0);
    CHECK(write_as(DRIVE_360K, 3, 1, &writes) == EXIT_ERROR && writes == 0);
    CHECK(write_as(DRIVE_360K, 3, 0, &writes) == EXIT_ERROR && writes == 0);
    CHECK(write_as(DRIVE_360K, 1, 0, &writes) == EXIT_ERROR && writes == 0);
    CHECK(write_as(DRIVE_1200K, 3, 2, &writes) == EXIT_ERROR && writes == 0);

    /* a larger image on a smaller disk: it would run off the tracks */
    CHECK(write_as(DRIVE_1440K, 4, 6, &writes) == EXIT_ERROR);
    CHECK(has(err, "is not formatted as --geometry says"));
    CHECK(has(err, "Nothing was written") && writes == 0);
    CHECK(write_as(DRIVE_2880K, 6, 7, &writes) == EXIT_ERROR && writes == 0);
    CHECK(write_as(DRIVE_2880K, 4, 7, &writes) == EXIT_ERROR && writes == 0);
    CHECK(write_as(DRIVE_1200K, 3, 5, &writes) == EXIT_ERROR && writes == 0);
    CHECK(write_as(DRIVE_360K, 2, 3, &writes) == EXIT_ERROR && writes == 0);
    CHECK(write_as(DRIVE_360K, 1, 3, &writes) == EXIT_ERROR && writes == 0);
    CHECK(write_as(DRIVE_360K, 0, 3, &writes) == EXIT_ERROR && writes == 0);
    CHECK(write_as(DRIVE_360K, 0, 1, &writes) == EXIT_ERROR && writes == 0);

    /* the format the disk has, in every drive that takes it */
    for (i = 0; i < FORMATS; i++) {
        CHECK(write_as(drive_for(i), i, i, &writes) == EXIT_OK);
        CHECK(writes != 0);
    }
    CHECK(write_as(DRIVE_1200K, 3, 3, &writes) == EXIT_OK);
    CHECK(write_as(DRIVE_1440K, 4, 4, &writes) == EXIT_OK);
    /* ... and in one the BIOS cannot describe, where the cylinders are
     * --geometry's word alone */
    CHECK(write_as(DRIVE_UNKNOWN, 3, 3, &writes) == EXIT_OK);
    CHECK(write_as(DRIVE_UNKNOWN, 4, 4, &writes) == EXIT_OK);
    CHECK(write_as(DRIVE_UNKNOWN, 3, 2, &writes) == EXIT_ERROR && writes == 0);
    mock_insert(0, DRIVE_UNKNOWN, &formats[3].geometry, image);
    spit(img, image, BYTES(&formats[3].geometry));
    CHECK(run("", "write", img, "a:", "-y", "--geometry=360K", NULL) ==
          EXIT_OK);
    CHECK(a->highest_cylinder == 39);

    /* What --geometry is for.  A 1.44M disk whose boot sector says
     * 720K: refused without it, written as 1.44M with it, and still
     * not as 720K. */
    disk = mkfat(&layout_1440, used, 1);
    put16(disk + 0x13, 1440);
    put16(disk + 0x18, 9);
    spit(img, image, BYTES(G1440));
    mock_insert(0, DRIVE_1440K, G1440, disk);
    CHECK(run("", "write", img, "a:", "-y", NULL) == EXIT_ERROR);
    CHECK(has(err, "boot sector says 720K") && a->writes == 0);
    CHECK(run("", "write", img, "a:", "-y", "--geometry=1.44M", NULL) ==
          EXIT_OK);
    CHECK(memcmp(a->data, image, BYTES(G1440)) == 0);
    mock_insert(0, DRIVE_1440K, G1440, disk);
    spit(img, image, BYTES(G720));
    CHECK(run("", "write", img, "a:", "-y", "--geometry=720K", NULL) ==
          EXIT_ERROR);
    CHECK(has(err, "formatted for more") && a->writes == 0);

    /* a bad sector 18 on the first track, which reads as 1.2M */
    spit(img, image, BYTES(G1440));
    mock_insert(0, DRIVE_1440K, G1440, disk);
    a->read_fault[17] = ST_CRC;
    CHECK(run("", "write", img, "a:", "-y", NULL) == EXIT_ERROR);
    CHECK(a->writes == 0);
    CHECK(run("", "write", img, "a:", "-y", "--geometry=1.44M", NULL) ==
          EXIT_OK);
    CHECK(memcmp(a->data, image, BYTES(G1440)) == 0);
    /* ... but with that sector unreadable on every track probed, the
     * disk is one of fewer sectors */
    mock_insert(0, DRIVE_1440K, G1440, disk);
    a->read_fault[17] = a->read_fault[36 + 17] = a->read_fault[72 + 17] =
        ST_NOT_FOUND;
    CHECK(run("", "write", img, "a:", "-y", "--geometry=1.44M", NULL) ==
          EXIT_ERROR);
    CHECK(has(err, "is not formatted as --geometry says") && a->writes == 0);
    free(disk);

    /* a layout that is no standard one: only on a disk that has it */
    odd = patterned(&g82);
    spit(img, odd, BYTES(&g82));
    mock_insert(0, DRIVE_1440K, G1440, image);
    CHECK(run("", "write", img, "a:", "-y", "--geometry=82/2/18", NULL) ==
          EXIT_ERROR);
    CHECK(has(err, "is not formatted as --geometry says") && a->writes == 0);
    mock_insert(0, DRIVE_1440K, &g82, odd);
    memset(a->data, 0, BYTES(&g82));
    CHECK(run("", "write", img, "a:", "-y", "--geometry=82/2/18", NULL) ==
          EXIT_OK);
    CHECK(memcmp(a->data, odd, BYTES(&g82)) == 0);
    /* cylinders past 79 are not looked for: a standard image goes on */
    spit(img, image, BYTES(G1440));
    mock_insert(0, DRIVE_1440K, &g82, odd);
    CHECK(run("", "write", img, "a:", "-y", "--geometry=1.44M", NULL) ==
          EXIT_OK);
    free(odd);
    free(image);
}

static void test_write_failures(void)
{
    unsigned char *image = patterned(G1440);
    unsigned char *blank = zeros(G1440);
    struct mock_drive *a = &mock.drive[0];

    spit(img, image, BYTES(G1440));
    mock_reset();

    mock_insert(0, DRIVE_1440K, G1440, blank);
    a->write_protect = 1;
    CHECK(run("", "write", img, "a:", "-y", NULL) == EXIT_ERROR);
    CHECK(has(err, "write-protected") && has(err, "Nothing was written"));
    CHECK(a->writes == 1);
    CHECK(memcmp(a->data, blank, BYTES(G1440)) == 0);

    /* a sector that cannot be written: stops there, and says how far */
    mock_insert(0, DRIVE_1440K, G1440, blank);
    a->write_fault[500] = ST_CRC;
    CHECK(run("", "write", img, "a:", "-y", NULL) == EXIT_ERROR);
    CHECK(has(out, "Write failed: sectors 486 to 503 (from cylinder 13, "
                   "head 1, sector 1): data error (CRC)"));
    CHECK(has(err, "may now hold part of the image: 486 of 2880 sectors "
                   "are known to be written"));
    CHECK(fdimg_stats.done == 486);
    CHECK(!has(out, "Sectors written"));
    /* four tries of that track, by default */
    CHECK(a->writes == 27 + 4);

    /* The first write fails at its sixth sector, after the BIOS has
     * written five: nothing is known to be written, and FDIMG must not
     * say that nothing was. */
    mock_insert(0, DRIVE_1440K, G1440, blank);
    a->write_fault[5] = ST_CRC;
    CHECK(run("", "write", img, "a:", "-y", NULL) == EXIT_ERROR);
    CHECK(fdimg_stats.done == 0);
    CHECK(memcmp(a->data, image, 5 * SECTOR) == 0);
    CHECK(memcmp(a->data, blank, BYTES(G1440)) != 0);
    CHECK(!has(err, "Nothing was written") && !has(out, "Nothing was"));
    CHECK(has(err, "may now hold part of the image: 0 of 2880 sectors "
                   "are known to be written"));
    CHECK(has(err, "may have changed more"));
    /* The same when the try after that finds the disk write-protected:
     * that try wrote nothing, but the one before it did. */
    mock_insert(0, DRIVE_1440K, G1440, blank);
    a->write_fault[5] = ST_CRC;
    a->protect_after = 1;
    CHECK(run("", "write", img, "a:", "-y", NULL) == EXIT_ERROR);
    CHECK(a->writes == 2);
    CHECK(has(err, "is write-protected"));
    CHECK(memcmp(a->data, image, 5 * SECTOR) == 0);
    CHECK(!has(err, "Nothing was written") && !has(out, "Nothing was"));
    CHECK(has(err, "may now hold part of the image: 0 of 2880 sectors "
                   "are known to be written"));
    /* ... and after whole tracks were written, as it always was */
    mock_insert(0, DRIVE_1440K, G1440, blank);
    a->protect_after = 3;
    CHECK(run("", "write", img, "a:", "-y", NULL) == EXIT_ERROR);
    CHECK(has(err, "is write-protected") && !has(err, "Nothing was written"));
    CHECK(has(err, "54 of 2880 sectors are known to be written"));
    /* the same when the drive stops answering at the first write */
    mock_insert(0, DRIVE_1440K, G1440, blank);
    a->write_fault[0] = ST_TIMEOUT;
    CHECK(run("", "write", img, "a:", "-y", NULL) == EXIT_ERROR);
    CHECK(!has(err, "Nothing was written"));
    CHECK(has(err, "may now hold part of the image: 0 of 2880"));

    /* a write that goes wrong without an error: --verify finds it */
    mock_insert(0, DRIVE_1440K, G1440, blank);
    a->write_corrupt[77] = 1;
    CHECK(run("", "write", img, "a:", "-y", NULL) == EXIT_OK);
    mock_insert(0, DRIVE_1440K, G1440, blank);
    a->write_corrupt[77] = 1;
    CHECK(run("", "write", img, "a:", "-y", "--verify", NULL) ==
          EXIT_MISMATCH);
    CHECK(fdimg_stats.mismatched == 1);
    CHECK(has(out, "Different: sector 77 (cylinder 2, head 0, sector 6): "
                   "byte 0 is"));
    CHECK(has(out, "Sectors different:      1"));
    CHECK(has(err, "does not read back as written"));

    /* ... and a sector that cannot be read back */
    mock_insert(0, DRIVE_1440K, G1440, blank);
    a->read_fault[1234] = ST_CRC;
    CHECK(run("", "write", img, "a:", "-y", "--verify", "--geometry=1.44M",
              NULL) == EXIT_ERROR);
    CHECK(fdimg_stats.unreadable == 1);
    CHECK(has(out, "Unreadable: sector 1234"));
    free(image);
    free(blank);
}

static void test_verify(void)
{
    unsigned char *disk = patterned(G1440);
    unsigned char *image = patterned(G1440);
    unsigned lba;

    mock_reset();
    mock_insert(0, DRIVE_1440K, G1440, disk);

    /* one byte */
    image[7 * SECTOR + 300] ^= 0x01;
    spit(img, image, BYTES(G1440));
    CHECK(run("", "verify", "a:", img, NULL) == EXIT_MISMATCH);
    CHECK(fdimg_stats.mismatched == 1 && fdimg_stats.done == 2880);
    CHECK(has(out, "Different: sector 7 (cylinder 0, head 0, sector 8): "
                   "byte 300 is "));
    CHECK(has(out, "h on the disk, "));
    CHECK(has(out, "Sectors different:      1"));
    CHECK(has(out, "are different") && !has(out, "are the same"));

    /* many: the first ten are described, the rest counted */
    for (lba = 1000; lba < 1012; lba++)
        image[(size_t)lba * SECTOR + 511] ^= 0xFF;
    spit(img, image, BYTES(G1440));
    CHECK(run("", "verify", "a:", img, NULL) == EXIT_MISMATCH);
    CHECK(fdimg_stats.mismatched == 13);
    CHECK(has(out, "Different: sector 1008 "));
    CHECK(!has(out, "Different: sector 1009 "));
    CHECK(has(out, "Different: 3 more sectors"));

    /* an image of another size is not compared at all */
    spit(img, image, BYTES(G720));
    CHECK(run("", "verify", "a:", img, NULL) == EXIT_ERROR);
    CHECK(has(err, "the disk is 1.44M") && has(err, "720K image"));
    CHECK(has(err, "Nothing was compared"));
    spit(img, image, 1000);
    CHECK(run("", "verify", "a:", img, NULL) == EXIT_ERROR);
    CHECK(has(err, "Nothing was compared"));
    CHECK(mock.drive[0].writes == 0);
    free(disk);
    free(image);
}

/* The disk is taken out and another put in after `after` BIOS calls of
 * "fdimg ARGS" on a 360K disk; with or without a change line.  Returns
 * the exit status.  The command must end there: the image, if any, is
 * of one disk, and the new disk is never written. */
static unsigned long calls_made;

static int changed_run(const unsigned char *disk, const unsigned char *other,
                       unsigned long after, int change_line,
                       char *a1, char *a2, char *a3, char *a4, char *a5)
{
    const struct geometry *g = &layout_360.geometry;
    struct mock_drive *a = &mock.drive[0];
    int status;

    mock_insert(0, DRIVE_1200K, g, disk);
    a->change_line = change_line;
    a->change_after = after;
    a->swap = other;
    status = run("", a1, a2, a3, a4, a5, NULL);
    calls_made = a->reads + a->writes;
    if (a->swapped) {
        /* nothing was written to the new disk, and nothing read from it
         * was taken for the old one's */
        CHECK(a->swap_writes == 0);
        CHECK(memcmp(a->data, other, BYTES(g)) == 0);
        CHECK(fdimg_stats.unreadable == 0);
    }
    return status;
}

static void test_media_change(void)
{
    static const unsigned used[] = { 2, 3, 40, 41, 200 };
    static const unsigned others[] = { 2, 100, 101 };
    const struct geometry *g = &layout_360.geometry;
    unsigned char *disk = mkfat(&layout_360, used, 5);
    unsigned char *other = mkfat(&layout_360, others, 3);
    unsigned char *blank = zeros(g);
    char image2[80];
    unsigned long total, k;
    int line, mode;

    path(image2, "new.img");
    other[5000] ^= 0x55;        /* the two differ outside the FAT too */
    mock_reset();

    for (line = 0; line < 2; line++) {
        /* READ, raw and allocated, with and without --recover: a change
         * at any call after the first leaves no image, and is never
         * made into filled sectors */
        for (mode = 0; mode < 4; mode++) {
            char *m = mode & 1 ? "--allocated" : "--raw";
            char *r = mode & 2 ? "--recover" : "--quiet";

            remove(img);
            CHECK(changed_run(disk, other, 0, line, "read", "a:", img, m, r)
                  == EXIT_OK);
            total = calls_made;
            CHECK(total > 10);
            for (k = 1; k < total; k++) {
                remove(img);
                CHECK(changed_run(disk, other, k, line, "read", "a:", img,
                                  m, r) == EXIT_ERROR);
                CHECK(has(err, "was changed while FDIMG was using it"));
                CHECK(!exists(img));
                CHECK(calls_made <= k + 1);
            }
        }
        /* a disk put in before the first call is the disk */
        remove(img);
        mock_insert(0, DRIVE_1200K, g, disk);
        mock.drive[0].change_line = line;
        mock.drive[0].changed = 1;
        CHECK(run("", "read", "a:", img, NULL) == EXIT_OK);
        CHECK(file_is(img, disk, BYTES(g)));

        /* VERIFY, raw and allocated */
        for (mode = 0; mode < 2; mode++) {
            char *m = mode ? "--allocated" : "--raw";

            spit(img, disk, BYTES(g));
            CHECK(changed_run(disk, other, 0, line, "verify", "a:", img, m,
                              "-q") == EXIT_OK);
            total = calls_made;
            for (k = 1; k < total; k++) {
                CHECK(changed_run(disk, other, k, line, "verify", "a:", img,
                                  m, "-q") == EXIT_ERROR);
                CHECK(has(err, "was changed while FDIMG was using it"));
                CHECK(fdimg_stats.mismatched == 0);
                CHECK(calls_made <= k + 1);
            }
        }

        /* WRITE, plain, with --verify, and with --geometry: whenever the
         * change comes, not one sector goes to the new disk (which
         * changed_run checks) */
        spit(image2, disk, BYTES(g));
        for (mode = 0; mode < 3; mode++) {
            char *m = mode == 1 ? "--verify" : mode == 2 ? "--geometry=360K" :
                      "--quiet";

            CHECK(changed_run(blank, other, 0, line, "write", image2, "a:",
                              "-y", m) == EXIT_OK);
            CHECK(memcmp(mock.drive[0].data, disk, BYTES(g)) == 0);
            total = calls_made;
            for (k = 1; k < total; k++) {
                CHECK(changed_run(blank, other, k, line, "write", image2,
                                  "a:", "-y", m) == EXIT_ERROR);
                CHECK(has(err, "was changed while FDIMG was using it"));
                CHECK(calls_made <= k + 1);
            }
        }
        /* changed while the question waits for its answer: the change
         * comes with the call after the last of the preflight's */
        CHECK(changed_run(blank, other, 0, line, "write", image2, "a:", "-y",
                          "-q") == EXIT_OK);
        k = mock.drive[0].reads;
        CHECK(changed_run(blank, other, k, line, "write", image2, "a:", "-q",
                          "-q") == EXIT_ERROR);
        CHECK(has(out, "Continue (Y/N)?"));
    }
    remove(image2);
    free(disk);
    free(other);
    free(blank);
}

/* Disks whose format the probe gets wrong, or cannot find. */
static void test_geometry(void)
{
    static const unsigned used[] = { 2 };
    unsigned char *disk = mkfat(&layout_1440, used, 1);
    unsigned char *odd;
    static const struct geometry g82 = { 82, 2, 18 };

    /* bad sector 18: reads as 1.2M, and the boot sector says 1.44M */
    mock_reset();
    mock_insert(0, DRIVE_1440K, G1440, disk);
    mock.drive[0].read_fault[17] = ST_CRC;
    remove(img);
    CHECK(run("", "read", "a:", img, "--recover", NULL) == EXIT_ERROR);
    CHECK(has(err, "reads as 1.2M") && has(err, "boot sector says 1.44M"));
    CHECK(has(err, "--geometry") && !exists(img));
    CHECK(run("", "info", "a:", NULL) == EXIT_ERROR);
    CHECK(run("", "read", "a:", img, "--recover", "--geometry=1.44M", NULL) ==
          EXIT_UNREADABLE);
    CHECK(fdimg_stats.unreadable == 1 && fdimg_stats.total == 2880);
    CHECK(run("", "info", "a:", "--geometry=80/2/18", NULL) == EXIT_OK);
    CHECK(has(out, "as --geometry says"));

    /* a geometry the drive cannot have */
    CHECK(run("", "read", "a:", img, "--overwrite", "--geometry=1.2M",
              NULL) == EXIT_ERROR);
    CHECK(has(err, "does not take 1.2M disks"));
    free(disk);

    /* A drive the BIOS cannot describe (a PC's or XT's), with a 720K
     * disk whose boot sector says so: FDIMG does not go to cylinder 79
     * on the boot sector's word, and does on --geometry's. */
    {
        static const struct layout l720 =
            { { 80, 2, 9 }, 2, 1, 2, 112, 3, 0xF9 };
        unsigned char *d720 = mkfat(&l720, used, 1);

        mock_reset();
        mock_insert(0, DRIVE_UNKNOWN, G720, d720);
        remove(img);
        CHECK(run("", "read", "a:", img, NULL) == EXIT_ERROR);
        CHECK(has(err, "may have 40 or 80 cylinders"));
        CHECK(has(err, "--geometry") && !exists(img));
        CHECK(mock.drive[0].highest_cylinder == 0);
        CHECK(run("", "info", "a:", NULL) == EXIT_ERROR);
        CHECK(mock.drive[0].highest_cylinder == 0);
        CHECK(run("", "read", "a:", img, "--geometry=720K", NULL) == EXIT_OK);
        CHECK(file_is(img, d720, BYTES(G720)));
        CHECK(mock.drive[0].highest_cylinder == 79);
        free(d720);
    }

    /* 82 tracks: read whole only when told */
    odd = patterned(&g82);
    mock_insert(0, DRIVE_1440K, &g82, odd);
    remove(img);
    CHECK(run("", "read", "a:", img, "--geometry=82/2/18", NULL) == EXIT_OK);
    CHECK(file_is(img, odd, BYTES(&g82)));
    CHECK(fdimg_stats.total == 2952);
    CHECK(has(out, "82 cylinders, 2 heads, 18 sectors per track"));
    mock_insert(1, DRIVE_1440K, &g82, odd);
    memset(mock.drive[1].data, 0, BYTES(&g82));
    CHECK(run("", "write", img, "b:", "-y", NULL) == EXIT_ERROR);
    CHECK(run("", "write", img, "b:", "-y", "--geometry=82/2/18", NULL) ==
          EXIT_OK);
    CHECK(memcmp(mock.drive[1].data, odd, BYTES(&g82)) == 0);
    free(odd);
}

static void test_info(void)
{
    static const unsigned used[] = { 2, 3, 4 };
    unsigned char *disk = mkfat(&layout_360, used, 3);
    unsigned char *raw = patterned(G1440);

    mock_reset();
    mock_insert(0, DRIVE_360K, &layout_360.geometry, disk);
    CHECK(run("", "info", "a:", NULL) == EXIT_OK);
    CHECK(has(out, "Drive A:      360K 5.25\"\n"));
    CHECK(has(out, "Disk          360K (40 cylinders, 2 heads, 9 sectors per "
                   "track)\n"));
    CHECK(has(out, "Size          720 sectors, 368640 bytes\n"));
    CHECK(has(out, "Filesystem    FAT12, 354 clusters of 2 sectors: "
                   "351 free\n"));
    CHECK(has(out, "OEM name      FDIMG16 \n"));
    CHECK(has(out, "Layout        1 reserved, 2 FATs of 2, 7 root directory "
                   "sectors; media byte FDh\n"));
    CHECK(has(out, "Allocated     18 sectors to read, 702 to skip\n"));
    CHECK(mock.drive[0].writes == 0);

    mock_insert(1, DRIVE_1440K, G1440, raw);
    CHECK(run("", "INFO", "B:", NULL) == EXIT_OK);
    CHECK(has(out, "Drive B:      1.44M 3.5\"\n"));
    CHECK(has(out, "Size          2880 sectors, 1474560 bytes\n"));
    CHECK(has(out, "Filesystem    none that --allocated can use: "));
    CHECK(!has(out, "Allocated "));
    free(disk);
    free(raw);
}

static void test_usage(void)
{
    unsigned char *disk = patterned(G1440);

    mock_reset();
    mock_insert(0, DRIVE_1440K, G1440, disk);
    remove(img);

    CHECK(run("", "--help", NULL) == EXIT_OK);
    CHECK(has(out, "Usage: FDIMG READ drive: image"));
    CHECK(run("", "-h", NULL) == EXIT_OK && has(out, "Usage:"));
    CHECK(run("", "-?", NULL) == EXIT_OK && has(out, "Usage:"));
    CHECK(run("", "/?", NULL) == EXIT_OK && has(out, "Usage:"));
    CHECK(run("", "read", "a:", img, "--help", NULL) == EXIT_OK);
    CHECK(has(out, "Usage:") && !exists(img));
    CHECK(run("", "--version", NULL) == EXIT_OK);
    CHECK(strcmp(out, "fdimg (dos-fdimg16) " VERSION "\n") == 0);

#define USAGE(...) \
    do { \
        CHECK(run("", __VA_ARGS__, NULL) == EXIT_USAGE); \
        CHECK(out[0] == '\0' && has(err, "Try 'fdimg --help'")); \
    } while (0)
    CHECK(run("", NULL) == EXIT_USAGE);
    CHECK(has(err, "missing command"));
    USAGE("copy", "a:", img);
    USAGE("read");
    USAGE("read", "a:");
    USAGE("read", "a:", img, "extra");
    USAGE("read", img, "a:");           /* the wrong way round */
    USAGE("write", "a:", img);
    USAGE("write", img);
    USAGE("verify", img, "a:");
    USAGE("info");
    USAGE("info", "a:", img);
    USAGE("read", "a:", "b:");          /* a drive is not an image */
    USAGE("read", "a:", img, "--bogus");
    USAGE("read", "a:", img, "-x");
    USAGE("read", "a:", img, "--raw", "--allocated");
    USAGE("read", "a:", img, "--retries");
    USAGE("read", "a:", img, "--retries=");
    USAGE("read", "a:", img, "--retries=x");
    USAGE("read", "a:", img, "--retries=101");
    USAGE("read", "a:", img, "--geometry=1.45M");
    USAGE("read", "a:", img, "--geometry=80/2");
    USAGE("read", "a:", img, "--recover", "--fill=");
    USAGE("read", "a:", img, "--recover", "--fill=100");
    USAGE("read", "a:", img, "--recover", "--fill=zz");
    USAGE("read", "a:", img, "--fill=E5");      /* without --recover */
    USAGE("read", "a:", img, "--verify");
    USAGE("read", "a:", img, "--yes");
    USAGE("write", img, "a:", "--allocated");
    USAGE("write", img, "a:", "--recover");
    USAGE("write", img, "a:", "--overwrite");
    USAGE("verify", "a:", img, "--recover");
    USAGE("verify", "a:", img, "--overwrite");
    USAGE("verify", "a:", img, "--verify");
    USAGE("info", "a:", "--allocated");
    USAGE("info", "a:", "--raw");
#undef USAGE
    /* not a drive: an image file, which is not there */
    CHECK(run("", "info", "a", NULL) == EXIT_ERROR);
    CHECK(has(err, "cannot open a"));
    CHECK(!exists(img));
    CHECK(mock.drive[0].reads == 0 && mock.drive[0].writes == 0);

    /* options in any case and any place; --fill with an h */
    CHECK(run("", "--QUIET", "Read", "--Geometry=1440K", "A:", "--RECOVER",
              img, "--fill=f6h", NULL) == EXIT_OK);
    CHECK(file_is(img, disk, BYTES(G1440)));
    CHECK(!has(out, "Reading") && has(out, "Sectors read:        2880"));
    free(disk);
}

int main(void)
{
    char template[] = "/tmp/fdimgtest.XXXXXX";
    char p[80];
    const char *tmp = getenv("TMPDIR");

    if (tmp != NULL && strlen(tmp) < 40) {
        strcpy(dir, tmp);
        strcat(dir, "/fdimgtest.XXXXXX");
    } else {
        strcpy(dir, template);
    }
    if (mkdtemp(dir) == NULL) {
        perror(dir);
        return 2;
    }
    path(img, "disk.img");

    test_round_trips();
    test_allocated();
    test_corrupt();
    test_unreadable();
    test_bad_cluster();
    test_image_file();
    test_write_safeguards();
    test_read_replace();
    test_write_geometry();
    test_write_fewer_cylinders();
    test_write_failures();
    test_verify();
    test_geometry();
    test_media_change();
    test_info();
    test_usage();

    mock_reset();
    remove(img);
    path(p, "stdin");
    remove(p);
    path(p, "stdout");
    remove(p);
    path(p, "stderr");
    remove(p);
    rmdir(dir);
    return UNIT_DONE();
}
