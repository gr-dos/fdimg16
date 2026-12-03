/*
 * allocimg.c - allocimg IMAGE OUT [UNREADABLE-SECTOR...]
 *
 * The image "fdimg read a: OUT --allocated" makes of the floppy IMAGE,
 * for tests/sprocket.sh: FDIMG's own code, built for the host, reading
 * a pretend drive (tests/mockdisk.c) that holds IMAGE.  The sectors
 * listed cannot be read, and with any such, --recover is given.  The
 * disk's format is given with --geometry: what is compared with
 * Sprocket is which sectors are kept, not how FDIMG finds the format
 * of a disk whose sectors cannot all be read.  Exits with 1 if FDIMG
 * refuses the disk.
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "fdimg.h"
#include "geom.h"
#include "mockdisk.h"

int main(int argc, char **argv)
{
    char *args[9];
    char geometry[32];
    const struct format *f;
    unsigned char *data;
    long size;
    FILE *fp;
    int type, status, i, n = 0;

    if (argc < 3) {
        fputs("usage: allocimg IMAGE OUT [UNREADABLE-SECTOR...]\n", stderr);
        return 2;
    }
    fp = fopen(argv[1], "rb");
    if (fp == NULL || fseek(fp, 0L, SEEK_END) != 0 || (size = ftell(fp)) < 0) {
        perror(argv[1]);
        return 2;
    }
    rewind(fp);
    f = format_of_size((unsigned long)size);
    data = malloc((size_t)size + 1);
    if (f == NULL || data == NULL ||
        fread(data, 1, (size_t)size, fp) != (size_t)size) {
        fprintf(stderr, "%s: not a floppy image\n", argv[1]);
        return 2;
    }
    fclose(fp);

    switch (f->geometry.sectors) {
    case 36: type = DRIVE_2880K; break;
    case 18: type = DRIVE_1440K; break;
    case 15: type = DRIVE_1200K; break;
    default: type = f->geometry.cylinders > 42 ? DRIVE_720K : DRIVE_360K;
    }
    mock_reset();
    mock_insert(0, type, &f->geometry, data);
    for (i = 3; i < argc; i++)
        mock.drive[0].read_fault[atoi(argv[i])] = ST_CRC;

    remove(argv[2]);
    args[n++] = "fdimg";
    args[n++] = "read";
    args[n++] = "a:";
    args[n++] = argv[2];
    args[n++] = "--allocated";
    args[n++] = "--quiet";
    strcpy(geometry, "--geometry=");
    strcat(geometry, f->name);
    args[n++] = geometry;
    if (argc > 3)
        args[n++] = "--recover";
    args[n] = NULL;
    status = fdimg_main(n, args);
    return status == EXIT_OK || status == EXIT_UNREADABLE ? 0 : 1;
}
