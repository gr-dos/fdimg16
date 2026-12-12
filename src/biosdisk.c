/*
 * biosdisk.c - BIOS floppy drives (INT 13h) and the DOS calls of disk.h
 *
 * INT 13h fails with status 09h when a transfer would cross a 64 KB
 * physical boundary, and where DOS loads the program decides where
 * those fall.  The transfer buffer is therefore twice CHUNK_BYTES: if a
 * boundary falls in its first half, the CHUNK_BYTES from the boundary
 * on fit in the rest, and otherwise the first half has none.
 */

#include <dos.h>
#include <string.h>

#include "disk.h"

static unsigned char transfer[2 * CHUNK_BYTES];

unsigned char *disk_buffer(void)
{
    struct SREGS s;
    unsigned long start;
    unsigned to_boundary;

    segread(&s);
    start = ((unsigned long)s.ds << 4) + (unsigned)transfer;
    /* bytes from the buffer's start to the next 64 KB boundary */
    to_boundary = (unsigned)(0x10000UL - (start & 0xFFFFUL));
    if (to_boundary == 0 || to_boundary >= CHUNK_BYTES)
        return transfer;
    return transfer + to_boundary;
}

int disk_floppies(void)
{
    union REGS r;

    int86(0x11, &r, &r);
    return (r.x.ax & 1) ? (int)((r.x.ax >> 6) & 3) + 1 : 0;
}

int disk_drive_type(unsigned char drive, struct geometry *max)
{
    union REGS r;
    struct SREGS s;

    max->cylinders = 0;
    max->heads = 0;
    max->sectors = 0;

    segread(&s);
    r.x.ax = 0x0800;
    r.x.bx = 0;
    r.x.cx = 0;
    r.x.dx = drive;
    r.x.di = 0;
    int86x(0x13, &r, &r, &s);
    if (r.x.cflag || (r.h.cl & 0x3F) == 0)
        return DRIVE_UNKNOWN;

    max->cylinders = (r.h.ch | ((unsigned)(r.h.cl & 0xC0) << 2)) + 1;
    max->heads = (unsigned char)(r.h.dh + 1);
    max->sectors = (unsigned char)(r.h.cl & 0x3F);

    if (r.h.bl >= DRIVE_360K && r.h.bl <= 6)
        return r.h.bl == 6 ? DRIVE_2880K : r.h.bl;
    /* No type in BL: go by the sectors per track. */
    switch (max->sectors) {
    case 36: return DRIVE_2880K;
    case 18: return DRIVE_1440K;
    case 15: return DRIVE_1200K;
    case 9:  return max->cylinders > 40 ? DRIVE_720K : DRIVE_360K;
    }
    return DRIVE_UNKNOWN;
}

void disk_reset(unsigned char drive)
{
    union REGS r;

    r.x.ax = 0;
    r.x.dx = drive;
    int86(0x13, &r, &r);
}

int disk_changed(unsigned char drive)
{
    union REGS r;

    /* Function 15h: 2 is a floppy drive with a change line.  A drive
     * without one answers function 16h "changed" every time. */
    r.x.ax = 0x1500;
    r.x.dx = drive;
    int86(0x13, &r, &r);
    if (r.x.cflag || r.h.ah != 2)
        return -1;
    r.x.ax = 0x1600;
    r.x.dx = drive;
    int86(0x13, &r, &r);
    if (r.h.ah == ST_CHANGED)
        return 1;
    return r.h.ah == 0 ? 0 : -1;
}

unsigned char disk_io(unsigned char op, unsigned char drive, unsigned cylinder,
                      unsigned char head, unsigned char sector,
                      unsigned char count, unsigned char *buf)
{
    union REGS r;
    struct SREGS s;

    segread(&s);
    s.es = s.ds;
    r.h.ah = op;
    r.h.al = count;
    r.x.bx = (unsigned)buf;
    r.h.ch = (unsigned char)cylinder;
    r.h.cl = (unsigned char)(sector | ((cylinder >> 2) & 0xC0));
    r.h.dh = head;
    r.h.dl = drive;
    int86x(0x13, &r, &r, &s);
    return r.x.cflag ? r.h.ah : ST_OK;
}

int sys_current_drive(void)
{
    return bdos(0x19, 0, 0) & 0xFF;
}

/* INT 21h function 60h: the path as DOS would use it, with the drive
 * and directory it is really on.  `out` is 128 bytes.  Returns 0 if DOS
 * would not say. */
static int truename(const char *path, char *out)
{
    union REGS r;
    struct SREGS s;

    segread(&s);
    s.es = s.ds;
    r.h.ah = 0x60;
    r.x.si = (unsigned)path;
    r.x.di = (unsigned)out;
    out[0] = '\0';
    intdosx(&r, &r, &s);
    return !r.x.cflag && out[0] != '\0';
}

static int dos_major(void)
{
    union REGS r;

    r.x.ax = 0x3000;
    intdos(&r, &r);
    return r.h.al;
}

int sys_path_drive(const char *path)
{
    static char full[128];
    static char dir[132];
    unsigned n;
    char c;

    if (dos_major() < 3) {
        if (path[0] != '\0' && path[1] == ':')
            return (path[0] | 0x20) - 'a';
        return sys_current_drive();
    }

    if (!truename(path, full)) {
        /* The directory the file would be made in: the path up to its
         * last \, / or :, or the current directory. */
        n = strlen(path);
        if (n >= 128)
            return PATH_UNKNOWN;
        while (n > 0 && path[n - 1] != '\\' && path[n - 1] != '/' &&
               path[n - 1] != ':')
            n--;
        memcpy(dir, path, n);
        /* "C:\DIR\" is not a name to DOS, "C:\DIR\." is; so are "C:."
         * and "." */
        dir[n] = '.';
        dir[n + 1] = '\0';
        if (!truename(dir, full))
            return PATH_UNKNOWN;
    }
    if (full[0] == '\\' && full[1] == '\\')
        return PATH_REMOTE;
    c = (char)(full[0] | 0x20);
    if (full[1] != ':' || c < 'a' || c > 'z')
        return PATH_UNKNOWN;
    return c - 'a';
}

int sys_same_file(const char *a, const char *b)
{
    static char full_a[128];
    static char full_b[128];
    unsigned i;

    if (dos_major() < 3 || !truename(a, full_a) || !truename(b, full_b))
        return -1;
    for (i = 0; full_a[i] != '\0' || full_b[i] != '\0'; i++) {
        char x = full_a[i], y = full_b[i];

        if (x >= 'a' && x <= 'z')
            x = (char)(x - 'a' + 'A');
        if (y >= 'a' && y <= 'z')
            y = (char)(y - 'a' + 'A');
        if (x != y)
            return 0;
    }
    return 1;
}

unsigned long sys_disk_free(int drive)
{
    union REGS r;

    r.h.ah = 0x36;
    r.h.dl = (unsigned char)(drive + 1);
    intdos(&r, &r);
    if (r.x.ax == 0xFFFF)
        return 0xFFFFFFFFUL;
    /* sectors per cluster * free clusters * bytes per sector; a drive
     * of 4 GB or more free does not happen where this runs */
    return (unsigned long)r.x.ax * r.x.bx * r.x.cx;
}
