/*
 * geom.h - floppy formats, and finding the format of the disk in a drive
 */

#ifndef GEOM_H
#define GEOM_H

#include "fdimg.h"

/* A standard PC floppy format. */
struct format {
    const char *name;           /* "360K", "1.44M" */
    unsigned kb;                /* 360, 1440 */
    struct geometry geometry;
};

#define FORMATS 8
extern const struct format formats[FORMATS];

/* The standard format with this geometry, or of an image of this many
 * bytes; a null pointer if there is none. */
const struct format *format_of(const struct geometry *g);
const struct format *format_of_size(unsigned long bytes);

/* Reads --geometry's value: a format's name ("1.44M", "1440K", "1440",
 * in any case) or cylinders/heads/sectors ("80/2/18").  Returns 0 if it
 * is neither. */
int geometry_parse(const char *s, struct geometry *g);

/* Whether a drive of this type takes disks of geometry g.  An unknown
 * drive is taken to be a PC's or XT's, of 9 sectors a track at most. */
int drive_takes(int type, const struct geometry *g);

const char *drive_type_name(int type);

/* What INT 13h said, in words. */
const char *status_text(unsigned char status);

/* How the geometry of the disk in a drive was found. */
struct detected {
    struct geometry geometry;
    int drive_type;
    int from_boot;      /* the cylinders are the boot sector's (the
                           drive's type is unknown) */
    int boot_valid;     /* boot sector has a usable parameter block */
    unsigned char status;       /* INT 13h status, when a read failed */
};

/* geometry_detect's results */
#define DETECT_OK        0
#define DETECT_NO_DISK   1      /* the drive is not ready, or fails */
#define DETECT_UNREADABLE 2     /* the first sector could not be read */
#define DETECT_UNKNOWN   3      /* readable, but in no standard format */
#define DETECT_DISAGREE  4      /* the boot sector names another format */

/* Finds the format of the disk in `drive` by reading it: the last
 * sector of the first track for each number of sectors the drive takes,
 * the second side, and where it matters a sector of cylinder 79.  The
 * boot sector's own numbers are only compared with the result: if they
 * name another standard format, the disk is refused (DETECT_DISAGREE),
 * since either a bad sector fooled the probe or the boot sector is
 * wrong, and --geometry must say which.  On DETECT_DISAGREE d->geometry
 * is the probed one and *named the boot sector's. */
int geometry_detect(unsigned char drive, unsigned retries, struct detected *d,
                    struct geometry *named);

#endif
