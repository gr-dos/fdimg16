/*
 * disk.h - the machine under FDIMG: BIOS floppy drives and a few DOS
 * calls.  src/biosdisk.c is the real one (INT 13h, INT 21h);
 * tests/mockdisk.c stands in for it in the host tests.
 */

#ifndef DISK_H
#define DISK_H

#include "fdimg.h"

/* INT 13h functions disk_io takes */
#define DISK_READ  0x02
#define DISK_WRITE 0x03

/* INT 13h status */
#define ST_OK            0x00
#define ST_BAD_COMMAND   0x01
#define ST_ADDRESS_MARK  0x02
#define ST_WRITE_PROTECT 0x03
#define ST_NOT_FOUND     0x04
#define ST_CHANGED       0x06
#define ST_OVERRUN       0x08
#define ST_DMA_BOUNDARY  0x09
#define ST_MEDIA_TYPE    0x0C
#define ST_CRC           0x10
#define ST_CONTROLLER    0x20
#define ST_SEEK          0x40
#define ST_TIMEOUT       0x80

/* Drive types, as INT 13h function 08h and the CMOS give them */
#define DRIVE_UNKNOWN 0     /* the BIOS cannot say: a PC or XT */
#define DRIVE_360K    1
#define DRIVE_1200K   2
#define DRIVE_720K    3
#define DRIVE_1440K   4
#define DRIVE_2880K   5     /* 6 is also a 2.88M drive */

/* Floppy drives installed (the equipment word), 0 to 4. */
int disk_floppies(void);

/* The type of floppy drive `drive`, DRIVE_UNKNOWN if the BIOS has no
 * function 08h or does not name it.  *max is the largest geometry the
 * drive takes; zeros when the BIOS does not give that either. */
int disk_drive_type(unsigned char drive, struct geometry *max);

/* INT 13h function 00h. */
void disk_reset(unsigned char drive);

/* Reads or writes `count` sectors (1 to CHUNK_SECTORS, within one
 * track) at buf, which must be within disk_buffer().  Returns the BIOS
 * status. */
unsigned char disk_io(unsigned char op, unsigned char drive, unsigned cylinder,
                      unsigned char head, unsigned char sector,
                      unsigned char count, unsigned char *buf);

/* Whether the disk in the drive has been changed since the last read or
 * write: 1 if the drive's change line says so, 0 if it says not, and -1
 * if the drive has no change line or the BIOS no way to ask (a PC, an
 * XT, a 360K drive), when only a read or write will tell (ST_CHANGED),
 * if anything does. */
int disk_changed(unsigned char drive);

/* CHUNK_BYTES that INT 13h can transfer to: they do not cross a 64 KB
 * physical boundary, which the floppy's DMA cannot. */
unsigned char *disk_buffer(void);

/* DOS's current drive, 0 for A:. */
int sys_current_drive(void);

/* The drive a path is really on (0 for A:), through SUBST, JOIN and
 * ASSIGN: DOS's own answer (INT 21h function 60h, TRUENAME), asked of
 * the path, or of its directory if DOS will not answer for a file that
 * does not exist yet.  PATH_REMOTE for a network path, which is no
 * drive of this machine; PATH_UNKNOWN if DOS gave no answer.  Before
 * DOS 3.0 there is no such function, nor SUBST or JOIN: the answer is
 * then the drive letter the path has, or the current drive. */
#define PATH_REMOTE  100
#define PATH_UNKNOWN (-1)
int sys_path_drive(const char *path);

/* Whether two paths name the same file, by DOS's own answer (TRUENAME)
 * for each: 1 if they do, 0 if not, and -1 if DOS cannot say (before
 * DOS 3.0, or for a path it will not answer for).  b must exist. */
int sys_same_file(const char *a, const char *b);

/* Bytes free on a DOS drive (0 for A:); 0xFFFFFFFF if DOS cannot say. */
unsigned long sys_disk_free(int drive);

#endif
