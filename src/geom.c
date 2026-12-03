/*
 * geom.c - floppy formats, and finding the format of the disk in a
 * drive (see geom.h)
 */

#include <string.h>

#include "disk.h"
#include "fat.h"
#include "geom.h"

const struct format formats[FORMATS] = {
    { "160K",   160, { 40, 1,  8 } },
    { "180K",   180, { 40, 1,  9 } },
    { "320K",   320, { 40, 2,  8 } },
    { "360K",   360, { 40, 2,  9 } },
    { "720K",   720, { 80, 2,  9 } },
    { "1.2M",  1200, { 80, 2, 15 } },
    { "1.44M", 1440, { 80, 2, 18 } },
    { "2.88M", 2880, { 80, 2, 36 } }
};

const struct format *format_of(const struct geometry *g)
{
    int i;

    for (i = 0; i < FORMATS; i++) {
        const struct geometry *f = &formats[i].geometry;

        if (f->cylinders == g->cylinders && f->heads == g->heads &&
            f->sectors == g->sectors)
            return &formats[i];
    }
    return NULL;
}

const struct format *format_of_size(unsigned long bytes)
{
    int i;

    for (i = 0; i < FORMATS; i++) {
        if ((unsigned long)formats[i].kb * 1024 == bytes)
            return &formats[i];
    }
    return NULL;
}

static int upper(int c)
{
    return c >= 'a' && c <= 'z' ? c - 'a' + 'A' : c;
}

static int same_nocase(const char *a, const char *b)
{
    while (*a != '\0' && upper((unsigned char)*a) == upper((unsigned char)*b)) {
        a++;
        b++;
    }
    return *a == '\0' && *b == '\0';
}

/* Reads a decimal number of at most `max` at *s, and moves *s past it.
 * Returns 0 if there is none. */
static int number(const char **s, unsigned max, unsigned *value)
{
    const char *p = *s;
    unsigned long n = 0;

    if (*p < '0' || *p > '9')
        return 0;
    while (*p >= '0' && *p <= '9') {
        n = n * 10 + (unsigned)(*p - '0');
        if (n > max)
            return 0;
        p++;
    }
    *s = p;
    *value = (unsigned)n;
    return 1;
}

int geometry_parse(const char *s, struct geometry *g)
{
    int i;
    unsigned c, h, n;
    const char *p = s;

    for (i = 0; i < FORMATS; i++) {
        char kb[8];
        char *q = kb + sizeof kb;
        unsigned v = formats[i].kb;

        /* "1440" and "1440K" */
        *--q = '\0';
        *--q = 'K';
        do {
            *--q = (char)('0' + v % 10);
            v /= 10;
        } while (v != 0);
        if (same_nocase(s, formats[i].name) || same_nocase(s, q)) {
            *g = formats[i].geometry;
            return 1;
        }
        kb[sizeof kb - 2] = '\0';
        if (same_nocase(s, q)) {
            *g = formats[i].geometry;
            return 1;
        }
    }

    /* cylinders/heads/sectors, within what INT 13h can address on a
     * floppy and what the transfer buffer and the FAT code allow */
    if (!number(&p, 85, &c) || c == 0 || *p++ != '/' ||
        !number(&p, 2, &h) || h == 0 || *p++ != '/' ||
        !number(&p, 36, &n) || n == 0 || *p != '\0')
        return 0;
    g->cylinders = c;
    g->heads = (unsigned char)h;
    g->sectors = (unsigned char)n;
    return 1;
}

int drive_takes(int type, const struct geometry *g)
{
    switch (type) {
    case DRIVE_1200K:
        /* 80 tracks, and 40 by stepping twice */
        return g->sectors <= 15;
    case DRIVE_720K:
        return g->sectors <= 9 && g->cylinders > 42;
    /* 15 sectors is the 1.2M format, which a 3.5" drive cannot read:
     * it turns at another speed. */
    case DRIVE_1440K:
        return g->sectors <= 18 && g->sectors != 15 && g->cylinders > 42;
    case DRIVE_2880K:
        return g->sectors != 15 && g->cylinders > 42;
    case DRIVE_360K:
        return g->sectors <= 9 && g->cylinders <= 42;
    }
    /* A PC or XT: 360K, or 720K with a driver the BIOS knows nothing
     * about. */
    return g->sectors <= 9;
}

const char *drive_type_name(int type)
{
    switch (type) {
    case DRIVE_360K:  return "360K 5.25\"";
    case DRIVE_1200K: return "1.2M 5.25\"";
    case DRIVE_720K:  return "720K 3.5\"";
    case DRIVE_1440K: return "1.44M 3.5\"";
    case DRIVE_2880K: return "2.88M 3.5\"";
    }
    return "not known to the BIOS";
}

const char *status_text(unsigned char status)
{
    switch (status) {
    case ST_BAD_COMMAND:   return "bad command";
    case ST_ADDRESS_MARK:  return "address mark not found";
    case ST_WRITE_PROTECT: return "disk is write-protected";
    case ST_NOT_FOUND:     return "sector not found";
    case ST_CHANGED:       return "disk changed";
    case ST_OVERRUN:       return "DMA overrun";
    case ST_DMA_BOUNDARY:  return "DMA across a 64K boundary";
    case ST_MEDIA_TYPE:    return "media type not supported";
    case ST_CRC:           return "data error (CRC)";
    case ST_CONTROLLER:    return "controller failure";
    case ST_SEEK:          return "seek failure";
    case ST_TIMEOUT:       return "drive not ready";
    }
    return "disk error";
}

/* A probe found the disk changed. */
static int changed;

/* Reads one sector into the transfer buffer, trying again after a
 * reset: the motor may be starting.  A disk change is not tried again:
 * what was learned so far was of another disk. */
static unsigned char probe(unsigned char drive, unsigned retries,
                           unsigned cylinder, unsigned char head,
                           unsigned char sector)
{
    unsigned char status = ST_OK;
    unsigned attempt;

    for (attempt = 0; attempt <= retries && !changed; attempt++) {
        status = disk_io(DISK_READ, drive, cylinder, head, sector, 1,
                         disk_buffer());
        if (status == ST_OK)
            return ST_OK;
        disk_reset(drive);
        if (status == ST_CHANGED)
            changed = 1;
        if (status == ST_TIMEOUT)
            break;
    }
    return changed ? ST_CHANGED : status;
}

unsigned char geometry_settle(unsigned char drive, unsigned retries)
{
    unsigned char status = ST_OK;
    unsigned attempt;
    unsigned changes = 0;

    /* At least three tries, whatever --retries says: the motor may
     * still be starting.  A change is not one of them; a BIOS reports
     * it once, and three times is a drive that reports nothing else. */
    if (retries < 2)
        retries = 2;
    disk_reset(drive);
    for (attempt = 0; attempt <= retries; ) {
        status = disk_io(DISK_READ, drive, 0, 0, 1, 1, disk_buffer());
        if (status == ST_OK)
            break;
        disk_reset(drive);
        if (status == ST_TIMEOUT)
            break;
        if (status == ST_CHANGED && changes++ < 3)
            continue;
        attempt++;
    }
    changed = 0;
    return status;
}

/* The most sectors a track can have in a drive of this type, whose
 * BIOS gave `max`. */
static unsigned char most_sectors(int type, const struct geometry *max)
{
    unsigned char most;

    switch (type) {
    case DRIVE_2880K: most = 36; break;
    case DRIVE_1440K: most = 18; break;
    case DRIVE_1200K: most = 15; break;
    default:          most = 9;  break;
    }
    /* Nothing is asked of a drive that its BIOS says it cannot do.  A
     * PC's BIOS gives the largest disk the drive takes, so this changes
     * nothing there.  An emulator's may give the disk image's own
     * geometry and then read whatever sector the numbers work out to,
     * so that on a 320K image "sector 9" is the next track's first:
     * there this is what keeps the probe honest. */
    if (max->sectors != 0 && (max->sectors < most || type == DRIVE_UNKNOWN))
        most = max->sectors;
    return most;
}

/* The cylinders a drive of this type has, whose BIOS gave `max`: 0 if
 * neither says.  As in most_sectors, never more than the BIOS gives. */
static unsigned drive_cylinders(int type, const struct geometry *max)
{
    unsigned most;

    switch (type) {
    case DRIVE_UNKNOWN: most = 0;  break;
    case DRIVE_360K:    most = 40; break;
    default:            most = 80; break;
    }
    if (max->cylinders != 0 && (max->cylinders < most || most == 0))
        most = max->cylinders;
    return most;
}

static int detect(unsigned char drive, unsigned retries, struct detected *d,
                  struct geometry *named);

int geometry_detect(unsigned char drive, unsigned retries, struct detected *d,
                    struct geometry *named)
{
    int result = detect(drive, retries, d, named);

    /* Whatever the probes made of it, they were not all of one disk. */
    return changed ? DETECT_CHANGED : result;
}

static int detect(unsigned char drive, unsigned retries, struct detected *d,
                  struct geometry *named)
{
    static const unsigned char track_sectors[] = { 36, 18, 15, 9, 8 };
    struct geometry max;
    struct bpb bpb;
    unsigned char most;
    unsigned i;

    memset(d, 0, sizeof *d);
    d->drive_type = disk_drive_type(drive, &max);
    most = most_sectors(d->drive_type, &max);
    d->status = geometry_settle(drive, retries);
    if (d->status == ST_TIMEOUT || d->status == ST_CONTROLLER ||
        d->status == ST_SEEK)
        return DETECT_NO_DISK;  /* the drive's failure, not a sector's */
    if (d->status != ST_OK)
        return DETECT_UNREADABLE;
    d->boot_valid = bpb_parse(disk_buffer(), &bpb) == NULL;

    for (i = 0; i < sizeof track_sectors; i++) {
        if (track_sectors[i] <= most &&
            probe(drive, retries, 0, 0, track_sectors[i]) == ST_OK)
            break;
    }
    if (i == sizeof track_sectors)
        return DETECT_UNKNOWN;
    d->geometry.sectors = track_sectors[i];
    d->geometry.heads =
        max.heads != 1 && probe(drive, retries, 0, 1, 1) == ST_OK ? 2 : 1;

    if (d->geometry.sectors > 9) {
        d->geometry.cylinders = 80;
    } else if (max.cylinders != 0 && max.cylinders <= 42) {
        d->geometry.cylinders = 40;
    } else if (max.cylinders != 0 && d->drive_type == DRIVE_UNKNOWN) {
        d->geometry.cylinders = 80;
    } else {
        switch (d->drive_type) {
        case DRIVE_360K:
            d->geometry.cylinders = 40;
            break;
        case DRIVE_1200K:
            /* Usually a 40-track disk, whose sectors say cylinder 39
             * where the drive's cylinder 79 is. */
            d->geometry.cylinders =
                probe(drive, retries, 79, 0, 1) == ST_OK ? 80 : 40;
            break;
        case DRIVE_UNKNOWN:
            /* The BIOS does not say how many tracks the drive has, and
             * stepping a 40-track drive to cylinder 79 to find out is
             * not safe.  40 is what such a BIOS was made for, and is
             * taken when the boot sector says 40 as well; anything else
             * (no boot sector to say, or one that says 80, for a 720K
             * drive behind a driver, or wrongly) is for --geometry. */
            if (!(d->boot_valid &&
                  bpb.track_sectors == d->geometry.sectors &&
                  bpb.heads == d->geometry.heads &&
                  bpb.total == 40UL * bpb.heads * bpb.track_sectors))
                return DETECT_AMBIGUOUS;
            d->geometry.cylinders = 40;
            break;
        default:
            d->geometry.cylinders = 80;
            break;
        }
    }
    if (format_of(&d->geometry) == NULL)
        return DETECT_UNKNOWN;

    /* Does the boot sector name a standard format, and another one? */
    if (d->boot_valid && bpb.heads >= 1 && bpb.heads <= 2 &&
        bpb.track_sectors >= 1 && bpb.track_sectors <= 36) {
        named->heads = (unsigned char)bpb.heads;
        named->sectors = (unsigned char)bpb.track_sectors;
        for (named->cylinders = 40; named->cylinders <= 80;
             named->cylinders += 40) {
            if (bpb.total == GEOMETRY_SECTORS(named) &&
                format_of(named) != NULL &&
                format_of(named) != format_of(&d->geometry))
                return DETECT_DISAGREE;
        }
    }
    return DETECT_OK;
}

/* Whether any of up to three sectors can be read: one bad sector does
 * not make a layout absent, and three in the places a layout ends are
 * not chance. */
static int any_readable(unsigned char drive, unsigned retries,
                        unsigned where[3][3], unsigned n)
{
    unsigned i;

    for (i = 0; i < n && !changed; i++) {
        if (probe(drive, retries, where[i][0], (unsigned char)where[i][1],
                  (unsigned char)where[i][2]) == ST_OK)
            return 1;
    }
    return 0;
}

int geometry_check(unsigned char drive, unsigned retries,
                   const struct geometry *g, unsigned char *status)
{
    struct geometry max;
    unsigned where[3][3];
    int type = disk_drive_type(drive, &max);
    unsigned s = g->sectors;
    unsigned last = g->cylinders - 1;
    unsigned next;
    unsigned i;
    int cylinders_known = type != DRIVE_UNKNOWN || max.cylinders != 0;

    *status = geometry_settle(drive, retries);
    if (*status == ST_TIMEOUT || *status == ST_CONTROLLER ||
        *status == ST_SEEK)
        return CHECK_NO_DISK;
    /* An unreadable first sector is no evidence either way. */

    /* The last sector of a track, on the first three cylinders. */
    for (i = 0; i < 3; i++) {
        where[i][0] = i < g->cylinders ? i : 0;
        where[i][1] = 0;
        where[i][2] = s;
    }
    if (!any_readable(drive, retries, where, 3))
        return changed ? CHECK_CHANGED : CHECK_ABSENT;
    /* ... and no sector after it. */
    if (s < most_sectors(type, &max) &&
        probe(drive, retries, 0, 0, (unsigned char)(s + 1)) == ST_OK)
        return CHECK_LARGER;

    /* The second side, or none. */
    for (i = 0; i < 3; i++) {
        where[i][1] = 1;
        where[i][2] = 1;
    }
    if (g->heads == 2) {
        if (!any_readable(drive, retries, where, 3))
            return changed ? CHECK_CHANGED : CHECK_ABSENT;
    } else if (max.heads != 1 && any_readable(drive, retries, where, 1)) {
        return CHECK_LARGER;
    }

    /* The last cylinder, and none at 79 for a 40-track layout in a
     * drive that steps twice for one.  Only where the BIOS has said
     * what the drive is: see geometry_detect. */
    if (cylinders_known) {
        for (i = 0; i < 3; i++) {
            where[i][0] = last;
            where[i][1] = i == 2 ? g->heads - 1u : 0;
            where[i][2] = i == 1 && s > 1 ? 2 : 1;
        }
        if (last > 2 && !any_readable(drive, retries, where, 3))
            return changed ? CHECK_CHANGED : CHECK_ABSENT;
        if (g->cylinders <= 42 && type == DRIVE_1200K &&
            probe(drive, retries, 79, 0, 1) == ST_OK)
            return CHECK_LARGER;
        /* No cylinder after the last: 60 cylinders written to a disk
         * of 80 would leave 20 of the old disk.  The cylinder after
         * the layout's is read only where the drive has one: never
         * past what the BIOS gives or the drive's type has, and in a
         * 1.2M drive, which may step twice for a layout of 42 or fewer,
         * only where twice the cylinder is on the drive too. */
        next = g->cylinders;
        if (next < drive_cylinders(type, &max) &&
            !(type == DRIVE_1200K && next <= 42 && next * 2 >= 80)) {
            for (i = 0; i < 3; i++)
                where[i][0] = next;
            if (any_readable(drive, retries, where, 3))
                return CHECK_LARGER;
        }
    }
    return changed ? CHECK_CHANGED : CHECK_OK;
}
