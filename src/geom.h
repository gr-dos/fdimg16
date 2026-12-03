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
    int boot_valid;     /* boot sector has a usable parameter block */
    unsigned char status;       /* INT 13h status, when a read failed */
};

/* geometry_detect's results */
#define DETECT_OK        0
#define DETECT_NO_DISK   1      /* the drive is not ready, or fails */
#define DETECT_UNREADABLE 2     /* the first sector could not be read */
#define DETECT_UNKNOWN   3      /* readable, but in no standard format */
#define DETECT_DISAGREE  4      /* the boot sector names another format */
#define DETECT_CHANGED   6      /* the disk was changed while it was read */
#define DETECT_AMBIGUOUS 5      /* 40 or 80 cylinders: the BIOS does not
                                   say, and it is not safe to find out */

/* Readies a drive for the disk now in it: resets it and reads the first
 * sector, taking a reported disk change as what a disk just put in
 * gives.  This is the only place a change is passed over: after it, the
 * disk is the one the command is about, and a change ends the command.
 * Returns the status of the read (the sector is in the transfer
 * buffer if it is ST_OK). */
unsigned char geometry_settle(unsigned char drive, unsigned retries);

/* Finds the format of the disk in `drive` by reading it: the last
 * sector of the first track for each number of sectors the drive takes,
 * the second side, and where it matters a sector of cylinder 79.  The
 * boot sector's own numbers are only compared with the result: if they
 * name another standard format, the disk is refused (DETECT_DISAGREE),
 * since either a bad sector fooled the probe or the boot sector is
 * wrong, and --geometry must say which.  On DETECT_DISAGREE d->geometry
 * is the probed one and *named the boot sector's.
 *
 * It begins with geometry_settle; a disk changed after that is
 * DETECT_CHANGED, and what was found is of no use.
 *
 * No cylinder past the first is read unless the BIOS has said the drive
 * has it.  A PC's or XT's BIOS says nothing of its drives, and stepping
 * a 40-track drive to cylinder 79 can drive its head into the stop; so
 * there a disk of 9 or 8 sectors a track is taken as 40 cylinders only
 * when its boot sector says so too, and is otherwise DETECT_AMBIGUOUS,
 * with d->geometry the sectors and heads found and no cylinders.  A
 * boot sector that says 80 is not believed: it would send the drive
 * to cylinders it may not have. */
int geometry_detect(unsigned char drive, unsigned retries, struct detected *d,
                    struct geometry *named);

#endif
