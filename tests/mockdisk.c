/*
 * mockdisk.c - the disk.h interface over floppies held in memory
 *
 * It behaves as a BIOS and drive do where FDIMG depends on it: a read
 * past the disk's sectors per track, on a side or cylinder the disk
 * does not have, finds no sector; a 1.2M drive reads a 40-track disk by
 * stepping twice; a call that meets a bad sector fails as a whole; an
 * empty drive times out.
 */

#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#include "mockdisk.h"

struct mock mock;

static unsigned char transfer[CHUNK_BYTES];

void mock_reset(void)
{
    int i;

    for (i = 0; i < MOCK_DRIVES; i++)
        free(mock.drive[i].data);
    memset(&mock, 0, sizeof mock);
    mock.floppies = 2;
    mock.drive[0].type = DRIVE_1440K;
    mock.drive[1].type = DRIVE_1200K;
    mock.current_drive = 2;
    mock.free_bytes = 0xFFFFFFFFUL;
}

void mock_insert(int drive, int type, const struct geometry *media,
                 const unsigned char *data)
{
    struct mock_drive *d = &mock.drive[drive];
    size_t bytes = (size_t)GEOMETRY_SECTORS(media) * SECTOR;

    free(d->data);
    memset(d, 0, sizeof *d);
    d->type = type;
    d->present = 1;
    d->media = *media;
    d->data = malloc(bytes);
    if (d->data == NULL)
        abort();
    memcpy(d->data, data, bytes);
}

/* The disk is changed, if its time has come. */
static void maybe_change(struct mock_drive *d)
{
    if (d->change_after == 0 || d->reads + d->writes < d->change_after)
        return;
    d->change_after = 0;
    d->changed = 1;
    d->swapped = 1;
    if (d->swap != NULL)
        memcpy(d->data, d->swap, (size_t)GEOMETRY_SECTORS(&d->media) * SECTOR);
}

int disk_changed(unsigned char drive)
{
    struct mock_drive *d;

    mock.bios_calls++;
    if (drive >= MOCK_DRIVES)
        abort();
    d = &mock.drive[drive];
    maybe_change(d);
    if (!d->change_line || !d->present)
        return -1;
    return d->changed;
}

unsigned char *disk_buffer(void)
{
    return transfer;
}

int disk_floppies(void)
{
    mock.bios_calls++;
    return mock.floppies;
}

int disk_drive_type(unsigned char drive, struct geometry *max)
{
    static const struct geometry by_type[] = {
        { 0, 0, 0 }, { 40, 2, 9 }, { 80, 2, 15 }, { 80, 2, 9 },
        { 80, 2, 18 }, { 80, 2, 36 }
    };

    mock.bios_calls++;
    if (drive >= MOCK_DRIVES)
        abort();
    *max = by_type[mock.drive[drive].type];
    if (mock.drive[drive].emulated && mock.drive[drive].present)
        *max = mock.drive[drive].media;
    return mock.drive[drive].type;
}

void disk_reset(unsigned char drive)
{
    mock.bios_calls++;
    if (drive >= MOCK_DRIVES)
        abort();
}

unsigned char disk_io(unsigned char op, unsigned char drive, unsigned cylinder,
                      unsigned char head, unsigned char sector,
                      unsigned char count, unsigned char *buf)
{
    struct mock_drive *d;
    unsigned lba, i;

    mock.bios_calls++;
    /* What FDIMG must never ask for. */
    if (drive >= MOCK_DRIVES || (op != DISK_READ && op != DISK_WRITE) ||
        count == 0 || count > CHUNK_SECTORS || sector == 0 ||
        buf < transfer || buf + count * SECTOR > transfer + sizeof transfer)
        abort();

    d = &mock.drive[drive];
    maybe_change(d);
    if (d->hook != NULL && d->hook_after != 0 &&
        d->reads + d->writes >= d->hook_after) {
        d->hook_after = 0;
        d->hook();
    }
    if (op == DISK_READ)
        d->reads++;
    else
        d->writes++;
    if (cylinder > d->highest_cylinder)
        d->highest_cylinder = cylinder;
    if (!d->present)
        return ST_TIMEOUT;
    if (d->changed) {
        d->changed = 0;
        return ST_CHANGED;
    }
    lba = (cylinder * d->media.heads + head) * d->media.sectors + sector - 1;
    if (d->emulated) {
        if (lba + count > GEOMETRY_SECTORS(&d->media))
            return ST_NOT_FOUND;
    } else if (cylinder >= d->media.cylinders || head >= d->media.heads ||
               (unsigned)sector + count - 1 > d->media.sectors) {
        return ST_NOT_FOUND;
    }
    if (op == DISK_WRITE &&
        (d->write_protect ||
         (d->protect_after != 0 && d->writes > d->protect_after)))
        return ST_WRITE_PROTECT;

    for (i = 0; i < count; i++) {
        unsigned char *where = d->data + (size_t)(lba + i) * SECTOR;

        if (op == DISK_READ) {
            unsigned char status = d->read_fault[lba + i];

            if (status != 0) {
                if (d->read_fault_count[lba + i] != 0 &&
                    --d->read_fault_count[lba + i] == 0)
                    d->read_fault[lba + i] = 0;
                return status;
            }
            memcpy(buf + i * SECTOR, where, SECTOR);
        } else {
            if (d->write_fault[lba + i] != 0)
                return d->write_fault[lba + i];
            if (d->swapped)
                d->swap_writes++;
            memcpy(where, buf + i * SECTOR, SECTOR);
            if (d->write_corrupt[lba + i])
                where[0] ^= 0xFF;
        }
    }
    return ST_OK;
}

int sys_current_drive(void)
{
    return mock.current_drive;
}

int sys_path_drive(const char *path)
{
    int d = mock.current_drive;

    if (mock.truename_fails)
        return PATH_UNKNOWN;
    if (path[0] == '\\' && path[1] == '\\')
        return PATH_REMOTE;
    if (mock.joined != NULL && strstr(path, mock.joined) != NULL)
        return mock.joined_to;
    if (path[0] != '\0' && path[1] == ':')
        d = (path[0] | 0x20) - 'a';
    if (d >= 0 && d < 26 && mock.alias[d] != 0)
        return mock.alias[d] - 1;
    return d;
}

int sys_same_file(const char *a, const char *b)
{
    struct stat sa, sb;

    if (mock.truename_fails)
        return -1;
    if (stat(a, &sa) != 0 || stat(b, &sb) != 0)
        return 0;
    return sa.st_dev == sb.st_dev && sa.st_ino == sb.st_ino;
}

unsigned long sys_disk_free(int drive)
{
    (void)drive;
    return mock.free_bytes;
}
