/*
 * test_geom.c - formats, --geometry and finding a disk's format
 * (src/geom.c), on the pretend drives of mockdisk.c
 */

#include <stdlib.h>
#include <string.h>

#include "geom.h"
#include "mockdisk.h"
#include "unit.h"

static int is(const struct geometry *g, unsigned c, unsigned h, unsigned s)
{
    return g->cylinders == c && g->heads == h && g->sectors == s;
}

static void test_formats(void)
{
    struct geometry g;
    int i;

    CHECK(format_of_size(163840UL) == &formats[0]);
    CHECK(format_of_size(184320UL) == &formats[1]);
    CHECK(format_of_size(327680UL) == &formats[2]);
    CHECK(format_of_size(368640UL) == &formats[3]);
    CHECK(format_of_size(737280UL) == &formats[4]);
    CHECK(format_of_size(1228800UL) == &formats[5]);
    CHECK(format_of_size(1474560UL) == &formats[6]);
    CHECK(format_of_size(2949120UL) == &formats[7]);
    CHECK(format_of_size(0) == NULL);
    CHECK(format_of_size(1474559UL) == NULL);
    CHECK(format_of_size(1474561UL) == NULL);
    for (i = 0; i < FORMATS; i++) {
        CHECK(format_of(&formats[i].geometry) == &formats[i]);
        CHECK((unsigned long)GEOMETRY_SECTORS(&formats[i].geometry) * SECTOR ==
              (unsigned long)formats[i].kb * 1024);
    }
    g.cylinders = 80;
    g.heads = 1;
    g.sectors = 9;
    CHECK(format_of(&g) == NULL);
}

static void test_parse(void)
{
    struct geometry g;

    CHECK(geometry_parse("1.44M", &g) && is(&g, 80, 2, 18));
    CHECK(geometry_parse("1.44m", &g) && is(&g, 80, 2, 18));
    CHECK(geometry_parse("1440K", &g) && is(&g, 80, 2, 18));
    CHECK(geometry_parse("1440k", &g) && is(&g, 80, 2, 18));
    CHECK(geometry_parse("1440", &g) && is(&g, 80, 2, 18));
    CHECK(geometry_parse("160K", &g) && is(&g, 40, 1, 8));
    CHECK(geometry_parse("180", &g) && is(&g, 40, 1, 9));
    CHECK(geometry_parse("320k", &g) && is(&g, 40, 2, 8));
    CHECK(geometry_parse("360K", &g) && is(&g, 40, 2, 9));
    CHECK(geometry_parse("720", &g) && is(&g, 80, 2, 9));
    CHECK(geometry_parse("1.2M", &g) && is(&g, 80, 2, 15));
    CHECK(geometry_parse("1200K", &g) && is(&g, 80, 2, 15));
    CHECK(geometry_parse("2.88M", &g) && is(&g, 80, 2, 36));
    CHECK(geometry_parse("2880", &g) && is(&g, 80, 2, 36));

    CHECK(geometry_parse("80/2/18", &g) && is(&g, 80, 2, 18));
    CHECK(geometry_parse("40/1/8", &g) && is(&g, 40, 1, 8));
    CHECK(geometry_parse("82/2/10", &g) && is(&g, 82, 2, 10));
    CHECK(geometry_parse("85/2/36", &g) && is(&g, 85, 2, 36));

    CHECK(!geometry_parse("", &g));
    CHECK(!geometry_parse("1.44", &g));
    CHECK(!geometry_parse("1440M", &g));
    CHECK(!geometry_parse("1441", &g));
    CHECK(!geometry_parse("K", &g));
    CHECK(!geometry_parse("80/2", &g));
    CHECK(!geometry_parse("80/2/18/1", &g));
    CHECK(!geometry_parse("80/2/18 ", &g));
    CHECK(!geometry_parse("0/2/18", &g));
    CHECK(!geometry_parse("80/0/18", &g));
    CHECK(!geometry_parse("80/2/0", &g));
    CHECK(!geometry_parse("86/2/18", &g));
    CHECK(!geometry_parse("80/3/18", &g));
    CHECK(!geometry_parse("80/2/37", &g));
    CHECK(!geometry_parse("80/2/99999999999", &g));
    CHECK(!geometry_parse("80-2-18", &g));
}

static void test_drives(void)
{
    static const struct {
        int type;
        const char *takes;      /* for each of formats[], y or n */
    } table[] = {
        { DRIVE_360K,    "yyyynnnn" },
        { DRIVE_1200K,   "yyyyyynn" },
        { DRIVE_720K,    "nnnnynnn" },
        { DRIVE_1440K,   "nnnnynyn" },
        { DRIVE_2880K,   "nnnnynyy" },
        { DRIVE_UNKNOWN, "yyyyynnn" }
    };
    unsigned t;
    int i;

    for (t = 0; t < sizeof table / sizeof table[0]; t++) {
        for (i = 0; i < FORMATS; i++)
            CHECK(drive_takes(table[t].type, &formats[i].geometry) ==
                  (table[t].takes[i] == 'y'));
    }
}

/* A blank (all zero) disk of format f in drive 0, of type `type`. */
static unsigned char *blank(int type, const struct format *f)
{
    size_t bytes = (size_t)GEOMETRY_SECTORS(&f->geometry) * SECTOR;
    unsigned char *v = calloc(1, bytes);

    if (v == NULL)
        abort();
    mock_insert(0, type, &f->geometry, v);
    return v;
}

/* Gives the disk in drive 0 a boot sector that names format f. */
static void boot_names(const struct format *f)
{
    unsigned char *b = mock.drive[0].data;
    unsigned total = GEOMETRY_SECTORS(&f->geometry);

    memset(b, 0, SECTOR);
    b[0] = 0xEB;
    b[0x0B] = 0x00;
    b[0x0C] = 0x02;
    b[0x0D] = 1;
    b[0x0E] = 1;
    b[0x10] = 2;
    b[0x11] = 112;
    b[0x13] = (unsigned char)total;
    b[0x14] = (unsigned char)(total >> 8);
    b[0x15] = 0xF0;
    b[0x16] = 9;
    b[0x18] = f->geometry.sectors;
    b[0x1A] = f->geometry.heads;
}

static void test_detect(void)
{
    /* every format, in every drive that takes it and can tell */
    static const struct {
        int type;
        int format;             /* index in formats[] */
    } found[] = {
        { DRIVE_360K, 0 }, { DRIVE_360K, 1 }, { DRIVE_360K, 2 },
        { DRIVE_360K, 3 },
        { DRIVE_1200K, 0 }, { DRIVE_1200K, 1 }, { DRIVE_1200K, 2 },
        { DRIVE_1200K, 3 }, { DRIVE_1200K, 5 },
        { DRIVE_720K, 4 },
        { DRIVE_1440K, 4 }, { DRIVE_1440K, 6 },
        { DRIVE_2880K, 4 }, { DRIVE_2880K, 6 }, { DRIVE_2880K, 7 },
        { DRIVE_UNKNOWN, 0 }, { DRIVE_UNKNOWN, 1 }, { DRIVE_UNKNOWN, 2 },
        { DRIVE_UNKNOWN, 3 }
    };
    struct detected d;
    struct geometry named;
    unsigned char *v;
    unsigned i;

    for (i = 0; i < sizeof found / sizeof found[0]; i++) {
        const struct format *f = &formats[found[i].format];

        /* A blank disk.  In a drive the BIOS cannot describe, how many
         * cylinders it has is not found, and not looked for. */
        mock_reset();
        v = blank(found[i].type, f);
        if (found[i].type == DRIVE_UNKNOWN) {
            CHECK(geometry_detect(0, 3, &d, &named) == DETECT_AMBIGUOUS);
            CHECK(d.geometry.sectors == f->geometry.sectors &&
                  d.geometry.heads == f->geometry.heads);
        } else {
            CHECK(geometry_detect(0, 3, &d, &named) == DETECT_OK);
            CHECK(format_of(&d.geometry) == f);
        }
        CHECK(d.drive_type == found[i].type && !d.boot_valid);
        if (found[i].type == DRIVE_UNKNOWN || found[i].type == DRIVE_360K)
            CHECK(mock.drive[0].highest_cylinder == 0);
        free(v);

        /* the same with a boot sector that agrees */
        v = blank(found[i].type, f);
        boot_names(f);
        CHECK(geometry_detect(0, 3, &d, &named) == DETECT_OK);
        CHECK(format_of(&d.geometry) == f && d.boot_valid);
        free(v);
    }

    /* An emulator's BIOS, which gives the image's geometry as the
     * drive's and reads any sector the numbers reach: the smaller
     * formats are still found, since nothing beyond what the BIOS
     * gives is asked for.  The type is what such a BIOS says of a
     * 40-track image, when it says anything. */
    for (i = 0; i < FORMATS; i++) {
        static const int says[FORMATS] = {
            DRIVE_360K, DRIVE_360K, DRIVE_360K, DRIVE_360K, DRIVE_720K,
            DRIVE_1200K, DRIVE_1440K, DRIVE_2880K
        };
        int known;

        for (known = 0; known < 2; known++) {
            mock_reset();
            v = blank(known ? says[i] : DRIVE_UNKNOWN, &formats[i]);
            mock.drive[0].emulated = 1;
            boot_names(&formats[i]);
            CHECK(geometry_detect(0, 3, &d, &named) == DETECT_OK);
            CHECK(format_of(&d.geometry) == &formats[i]);
            free(v);
        }
    }

    /* an empty drive */
    mock_reset();
    CHECK(geometry_detect(0, 3, &d, &named) == DETECT_NO_DISK);
    CHECK(mock.drive[0].reads == 1);

    /* a disk just put in: the change is not an error, even with no
     * retries asked for */
    v = blank(DRIVE_1440K, &formats[6]);
    mock.drive[0].changed = 1;
    CHECK(geometry_detect(0, 0, &d, &named) == DETECT_OK);
    CHECK(format_of(&d.geometry) == &formats[6]);

    /* the first sector unreadable */
    mock.drive[0].read_fault[0] = ST_CRC;
    CHECK(geometry_detect(0, 3, &d, &named) == DETECT_UNREADABLE);
    CHECK(d.status == ST_CRC);
    /* ... but only twice: a retry gets it */
    mock.drive[0].read_fault_count[0] = 2;
    CHECK(geometry_detect(0, 3, &d, &named) == DETECT_OK);
    free(v);

    /* A bad sector 18 on a 1.44M disk makes it read as 15 sectors a
     * track.  With no boot sector to say otherwise that is believed... */
    v = blank(DRIVE_1440K, &formats[6]);
    mock.drive[0].read_fault[17] = ST_CRC;
    CHECK(geometry_detect(0, 3, &d, &named) == DETECT_OK);
    CHECK(format_of(&d.geometry) == &formats[5]);
    /* ... and with one that names 1.44M, the disk is refused, with both */
    boot_names(&formats[6]);
    CHECK(geometry_detect(0, 3, &d, &named) == DETECT_DISAGREE);
    CHECK(format_of(&d.geometry) == &formats[5]);
    CHECK(format_of(&named) == &formats[6]);
    free(v);

    /* a damaged boot sector that names another format: refused too */
    v = blank(DRIVE_1440K, &formats[6]);
    boot_names(&formats[4]);
    CHECK(geometry_detect(0, 3, &d, &named) == DETECT_DISAGREE);
    CHECK(format_of(&d.geometry) == &formats[6]);
    CHECK(format_of(&named) == &formats[4]);
    /* a boot sector whose numbers name no standard format is ignored */
    mock.drive[0].data[0x13] = 0x34;
    mock.drive[0].data[0x14] = 0x12;
    CHECK(geometry_detect(0, 3, &d, &named) == DETECT_OK);
    CHECK(format_of(&d.geometry) == &formats[6] && d.boot_valid);
    free(v);

    /* 80 tracks of 9 sectors on one side: no standard format */
    {
        static const struct geometry odd = { 80, 1, 9 };
        unsigned char *z = calloc(720, SECTOR);

        if (z == NULL)
            abort();
        mock_insert(0, DRIVE_720K, &odd, z);
        CHECK(geometry_detect(0, 3, &d, &named) == DETECT_UNKNOWN);
        free(z);
    }

    /* A drive the BIOS cannot describe, with a 720K disk in it (an
     * 80-track drive behind a driver).  Nothing says how many
     * cylinders: ambiguous, with no boot sector... */
    v = blank(DRIVE_UNKNOWN, &formats[4]);
    CHECK(geometry_detect(0, 3, &d, &named) == DETECT_AMBIGUOUS);
    /* ... and with one that says 720K, which is not enough to send a
     * drive that may have 40 tracks to cylinder 79 */
    boot_names(&formats[4]);
    CHECK(geometry_detect(0, 3, &d, &named) == DETECT_AMBIGUOUS);
    CHECK(mock.drive[0].highest_cylinder == 0);
    free(v);
    /* The same boot sector, misleading, on a 360K disk in a 40-track
     * drive: no cylinder past the first is asked for. */
    v = blank(DRIVE_UNKNOWN, &formats[3]);
    boot_names(&formats[4]);
    CHECK(geometry_detect(0, 3, &d, &named) == DETECT_AMBIGUOUS);
    CHECK(mock.drive[0].highest_cylinder == 0);
    /* 40 cylinders are taken when the boot sector says 40 too */
    boot_names(&formats[3]);
    CHECK(geometry_detect(0, 3, &d, &named) == DETECT_OK);
    CHECK(format_of(&d.geometry) == &formats[3]);
    CHECK(mock.drive[0].highest_cylinder == 0);
    /* ... but not when it says another 40-cylinder format */
    boot_names(&formats[2]);
    CHECK(geometry_detect(0, 3, &d, &named) == DETECT_AMBIGUOUS);
    free(v);
    mock_reset();
}

int main(void)
{
    test_formats();
    test_parse();
    test_drives();
    test_detect();
    return UNIT_DONE();
}
