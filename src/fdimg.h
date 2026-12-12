/*
 * fdimg.h - what the modules of FDIMG share
 */

#ifndef FDIMG_H
#define FDIMG_H

#ifndef VERSION
#define VERSION "unknown"
#endif

#define SECTOR 512

/* Most sectors in one BIOS call and one file read or write: half a
 * 2.88M track, a whole track of anything smaller. */
#define CHUNK_SECTORS 18
#define CHUNK_BYTES   (CHUNK_SECTORS * SECTOR)

/* Exit status */
#define EXIT_OK         0
#define EXIT_ERROR      1   /* failed: nothing to rely on */
#define EXIT_USAGE      2   /* bad command line */
#define EXIT_UNREADABLE 3   /* READ --recover finished, with filled sectors */
#define EXIT_MISMATCH   4   /* VERIFY, or WRITE --verify, found differences */

/* A floppy's layout.  Sectors are 512 bytes. */
struct geometry {
    unsigned cylinders;
    unsigned char heads;
    unsigned char sectors;      /* per track */
};

#define GEOMETRY_SECTORS(g) \
    ((unsigned)((g)->cylinders * (unsigned)(g)->heads * (unsigned)(g)->sectors))

enum command { CMD_NONE, CMD_READ, CMD_WRITE, CMD_VERIFY, CMD_INFO,
               CMD_LIST, CMD_EXTRACT };

struct options {
    enum command command;
    unsigned char drive;        /* BIOS drive: 0 is A:, 1 is B: */
    const char *image;          /* image file; null for INFO of a drive */
    int allocated;              /* --allocated rather than --raw */
    int recover;                /* --recover: fill unreadable sectors */
    unsigned char fill;         /* --fill: the byte they are filled with */
    unsigned retries;           /* --retries: tries after the first */
    int have_geometry;          /* --geometry given */
    struct geometry geometry;
    int verify;                 /* --verify: WRITE reads back what it wrote */
    int yes;                    /* --yes: WRITE does not ask */
    int overwrite;              /* --overwrite: READ, EXTRACT replace
                                   files */
    int quiet;                  /* --quiet: no progress */
    int recursive;              /* --recursive: LIST the whole tree */
    int all;                    /* --all: EXTRACT everything */
    const char *dest;           /* -C: EXTRACT's directory; null for the
                                   current one */
    const char *list_dir;       /* LIST's directory; null for the root */
    char **selectors;           /* EXTRACT's names and wildcards */
    unsigned nselectors;
};

/* What a command did, for its summary and for the tests. */
struct stats {
    unsigned total;             /* sectors of the disk */
    unsigned done;              /* read from, or written to, the disk */
    unsigned skipped;           /* free clusters' sectors, not read */
    unsigned unreadable;        /* could not be read */
    unsigned mismatched;        /* differ from the image */
};

extern struct stats fdimg_stats;

/* image.c: a chunk of an image file, a buffer the commands on image
 * files share */
extern unsigned char filebuf[CHUNK_BYTES];

/* main.c */
int fdimg_main(int argc, char **argv);

/* image.c */
int cmd_read(const struct options *o);
int cmd_write(const struct options *o);
int cmd_verify(const struct options *o);
int cmd_info(const struct options *o);

/* extract.c */
int cmd_list(const struct options *o);
int cmd_extract(const struct options *o);

#endif
