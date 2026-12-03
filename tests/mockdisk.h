/*
 * mockdisk.h - a pretend machine for the host tests: the disk.h
 * interface over floppies held in memory, with faults to order.
 */

#ifndef MOCKDISK_H
#define MOCKDISK_H

#include "disk.h"

#define MOCK_DRIVES  2
#define MOCK_SECTORS 5760

struct mock_drive {
    int type;                   /* DRIVE_* */
    int present;                /* a disk is in the drive */
    int changed;                /* the next call reports a disk change */
    int write_protect;
    /* As an emulator's BIOS may be: function 08h gives the disk's own
     * geometry, not the drive's, and a read is of whatever sector the
     * numbers work out to, with no check against the disk's layout. */
    int emulated;
    struct geometry media;      /* how the disk is formatted */
    unsigned char *data;        /* its sectors */
    /* Per sector: the status a read (or write) of it fails with, 0 for
     * none.  A fault with a nonzero count is transient: it happens
     * that many times and then goes away. */
    unsigned char read_fault[MOCK_SECTORS];
    unsigned char read_fault_count[MOCK_SECTORS];
    unsigned char write_fault[MOCK_SECTORS];
    /* Per sector: a write succeeds but stores the data with its first
     * byte changed. */
    unsigned char write_corrupt[MOCK_SECTORS];
    unsigned long reads, writes;        /* disk_io calls */
    unsigned highest_cylinder;          /* asked for, since the insert */
};

struct mock {
    int floppies;
    struct mock_drive drive[MOCK_DRIVES];
    int current_drive;          /* DOS's, 2 for C: */
    unsigned long free_bytes;   /* on every DOS drive */
};

extern struct mock mock;

/* Two drives, no disks, C: current with room for anything. */
void mock_reset(void);

/* Puts a disk in a drive: a copy of `data`, GEOMETRY_SECTORS(media)
 * sectors.  The drive's faults and counts are cleared. */
void mock_insert(int drive, int type, const struct geometry *media,
                 const unsigned char *data);

#endif
