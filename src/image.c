/*
 * image.c - the READ, WRITE, VERIFY and INFO commands
 *
 * A disk is handled a chunk at a time: the sectors of one track, or
 * half of a 2.88M track (CHUNK_SECTORS).  The disk's side of a chunk is
 * the transfer buffer of disk.h and the image file's side is filebuf,
 * so memory use does not depend on the disk's size.
 *
 * Sectors are counted as what happened to them: read (or written),
 * skipped as free clusters in allocated mode, or unreadable.  An
 * unreadable sector is never quietly replaced: READ stops at the first
 * one unless --recover is given, which reports each and fills it with
 * the --fill byte.
 */

#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <string.h>

#ifdef __WATCOMC__
#include <io.h>
#else
#include <unistd.h>
#ifndef O_BINARY
#define O_BINARY 0
#endif
#endif

#include "disk.h"
#include "fat.h"
#include "file.h"
#include "geom.h"
#include "out.h"

struct stats fdimg_stats;

static unsigned char filebuf[CHUNK_BYTES];
static unsigned char fatbuf[FAT12_MAX_SECTORS * SECTOR];
static struct plan plan;

/* Differences VERIFY describes before it only counts them. */
#define MISMATCHES_SHOWN 10

/* ------------------------------------------------------------------ */
/* Ctrl-C */

static volatile sig_atomic_t interrupted;

#ifdef __WATCOMC__
static void __cdecl on_interrupt(int sig)
#else
static void on_interrupt(int sig)
#endif
{
    (void)sig;
    interrupted = 1;
}

/* ------------------------------------------------------------------ */
/* small helpers */

static char drive_letter(const struct options *o)
{
    return (char)('A' + o->drive);
}

static void out_drive(FILE *fp, const struct options *o)
{
    fputc(drive_letter(o), fp);
    fputc(':', fp);
}

static void out_chs(FILE *fp, const struct geometry *g, unsigned lba)
{
    out_str(fp, "cylinder ");
    out_num(fp, lba / g->sectors / g->heads);
    out_str(fp, ", head ");
    out_num(fp, lba / g->sectors % g->heads);
    out_str(fp, ", sector ");
    out_num(fp, lba % g->sectors + 1);
}

static void out_status(FILE *fp, unsigned char status)
{
    out_str(fp, status_text(status));
    out_str(fp, " (BIOS status ");
    out_hex2(fp, status);
    out_str(fp, "h)");
}

/* "1.44M (80 cylinders, 2 heads, 18 sectors per track)" */
static void out_geometry(FILE *fp, const struct geometry *g)
{
    const struct format *f = format_of(g);

    if (f != NULL) {
        out_str(fp, f->name);
        out_str(fp, " (");
    }
    out_num(fp, g->cylinders);
    out_str(fp, " cylinders, ");
    out_num(fp, g->heads);
    out_str(fp, g->heads == 1 ? " head, " : " heads, ");
    out_num(fp, g->sectors);
    out_str(fp, " sectors per track");
    if (f != NULL)
        out_str(fp, ")");
}

static const char *format_name(const struct geometry *g)
{
    const struct format *f = format_of(g);

    return f != NULL ? f->name : "nonstandard";
}

static long file_size(int fd)
{
    long size = lseek(fd, 0L, SEEK_END);

    if (size < 0 || lseek(fd, 0L, SEEK_SET) < 0)
        return -1;
    return size;
}

/* ------------------------------------------------------------------ */
/* progress: one line rewritten in place, only on a console */

static int progress_on;
static int progress_shown;
static const char *progress_verb;

static void progress_begin(const struct options *o, const char *verb)
{
    progress_on = !o->quiet && isatty(1);
    progress_shown = 0;
    progress_verb = verb;
}

/* 100% is only ever written by progress_end(1), when the whole command
 * has succeeded. */
static void progress_line(unsigned done, unsigned total, int complete)
{
    unsigned percent = (unsigned)((unsigned long)done * 100 / total);

    if (!complete && percent > 99)
        percent = 99;
    fputc('\r', stdout);
    out_str(stdout, progress_verb);
    out_str(stdout, " sector ");
    out_numw(stdout, done, 4);
    out_str(stdout, " of ");
    out_num(stdout, total);
    out_str(stdout, " (");
    out_numw(stdout, percent, 3);
    out_str(stdout, "%)");
    fflush(stdout);
    progress_shown = 1;
}

static void progress(unsigned done, unsigned total)
{
    if (progress_on)
        progress_line(done, total, 0);
}

/* Moves off the progress line, so that a message starts a line. */
static void progress_break(void)
{
    if (progress_shown) {
        fputc('\n', stdout);
        fflush(stdout);
        progress_shown = 0;
    }
}

static void progress_end(unsigned total, int complete)
{
    if (progress_on && complete)
        progress_line(total, total, 1);
    progress_break();
}

/* ------------------------------------------------------------------ */
/* unreadable sectors: reported as runs with the same status */

static unsigned bad_first, bad_count;
static unsigned char bad_status;
static const struct geometry *bad_geometry;

static void unreadable_flush(void)
{
    if (bad_count == 0)
        return;
    progress_break();
    out_str(stdout, bad_count == 1 ? "Unreadable: sector " :
                                     "Unreadable: sectors ");
    out_num(stdout, bad_first);
    if (bad_count > 1) {
        out_str(stdout, " to ");
        out_num(stdout, bad_first + bad_count - 1);
        out_str(stdout, " (from ");
    } else {
        out_str(stdout, " (");
    }
    out_chs(stdout, bad_geometry, bad_first);
    out_str(stdout, "): ");
    out_status(stdout, bad_status);
    fputc('\n', stdout);
    bad_count = 0;
}

static void unreadable(const struct geometry *g, unsigned lba,
                       unsigned char status)
{
    fdimg_stats.unreadable++;
    if (bad_count != 0 &&
        (lba != bad_first + bad_count || status != bad_status))
        unreadable_flush();
    if (bad_count == 0) {
        bad_first = lba;
        bad_status = status;
        bad_geometry = g;
    }
    bad_count++;
}

/* ------------------------------------------------------------------ */
/* sectors */

/* One BIOS call, tried up to `tries` times with a reset in between.
 * Not ready and write-protected are not tried again.  Nor is a disk
 * change: by the time a command reads or writes, disk_geometry has
 * settled which disk it is about, so a change means another disk, and
 * trying again would read or write that one.  *first, if not null, is
 * given the status of the first try: the last may not be the only
 * thing that happened. */
static unsigned char io_tries(unsigned char op, const struct options *o,
                              const struct geometry *g, unsigned lba,
                              unsigned count, unsigned char *buf,
                              unsigned tries, unsigned char *first)
{
    unsigned char status = ST_OK;
    int tried = 0;

    while (tries > 0) {
        status = disk_io(op, o->drive, lba / g->sectors / g->heads,
                         (unsigned char)(lba / g->sectors % g->heads),
                         (unsigned char)(lba % g->sectors + 1),
                         (unsigned char)count, buf);
        if (!tried && first != NULL)
            *first = status;
        tried = 1;
        if (status == ST_OK)
            return ST_OK;
        disk_reset(o->drive);
        if (status == ST_TIMEOUT || status == ST_WRITE_PROTECT ||
            status == ST_CHANGED)
            break;
        tries--;
    }
    return status;
}

/* Whether a status is the drive's or controller's failure, not a
 * sector's.  An empty drive gives one of these, which one depending on
 * the BIOS, and so does a drive that is broken or not connected.  They
 * end a command: filling a whole disk's sectors one retry at a time is
 * not recovery. */
static int drive_failure(unsigned char status)
{
    return status == ST_TIMEOUT || status == ST_CONTROLLER ||
           status == ST_SEEK;
}

/* Whether a status ends a command whatever its options: the drive's
 * failure, or another disk in it.  Neither is a sector to retry, to
 * report as unreadable or to fill. */
static int fatal_status(unsigned char status)
{
    return drive_failure(status) || status == ST_CHANGED;
}

static void not_ready(const struct options *o, unsigned char status)
{
    char name[3];

    name[0] = drive_letter(o);
    name[1] = ':';
    name[2] = '\0';
    progress_break();
    if (status == ST_CHANGED)
        out_error("the disk in ", name, " was changed while FDIMG was "
                  "using it", (char *)NULL);
    else if (status == ST_TIMEOUT)
        out_error("drive ", name, " is not ready: is there a disk in it?",
                  (char *)NULL);
    else
        out_error("drive ", name, " failed (", status_text(status),
                  "): is there a disk in it?", (char *)NULL);
}

/* Reads sectors lba to lba + count - 1, which are in one track, to buf
 * in the transfer buffer.  The run is tried whole, twice at most, and
 * then sector by sector, each with every retry.  status[i] is ST_OK or
 * why sector lba + i could not be read.  Returns 0, or -1 if the drive
 * is not ready or fails, or the disk was changed, which has been
 * reported and ends the command. */
static int read_run(const struct options *o, const struct geometry *g,
                    unsigned lba, unsigned count, unsigned char *buf,
                    unsigned char *status)
{
    unsigned char st;
    unsigned i;

    st = io_tries(DISK_READ, o, g, lba, count, buf,
                  count == 1 ? o->retries + 1 : o->retries ? 2 : 1, NULL);
    if (st == ST_OK) {
        memset(status, ST_OK, count);
        return 0;
    }
    for (i = 0; i < count && !fatal_status(st); i++) {
        if (count > 1)
            st = io_tries(DISK_READ, o, g, lba + i, 1, buf + i * SECTOR,
                          o->retries + 1, NULL);
        status[i] = st;
    }
    if (fatal_status(st)) {
        not_ready(o, st);
        return -1;
    }
    return 0;
}

/* Asks the drive's change line, where there is one, whether the disk is
 * still the one the command began with.  Returns 1, or 0 after
 * reporting that it is not.  Called before each chunk, so that a change
 * is met before the next read or write and not by it. */
static int same_disk(const struct options *o)
{
    if (disk_changed(o->drive) != 1)
        return 1;
    not_ready(o, ST_CHANGED);
    return 0;
}

/* The sectors of the chunk that starts at lba: to the end of its track,
 * and CHUNK_SECTORS at most. */
static unsigned chunk_sectors(const struct geometry *g, unsigned lba)
{
    unsigned n = g->sectors - lba % g->sectors;

    return n > CHUNK_SECTORS ? CHUNK_SECTORS : n;
}

/* ------------------------------------------------------------------ */
/* the drive, its disk and the image */

static int image_drive(const char *path)
{
    if (path[0] != '\0' && path[1] == ':') {
        if (path[0] >= 'a' && path[0] <= 'z')
            return path[0] - 'a';
        return path[0] - 'A';
    }
    return sys_current_drive();
}

/* The image must not be on the disk being read or written, and with one
 * floppy drive DOS makes B: the same drive as A:.  Which drive the
 * image is on is DOS's to say, not the path's letter: SUBST, JOIN and
 * ASSIGN give a floppy other names.  If DOS does not say, the command
 * is refused: it is not known that the image is somewhere else. */
static int check_image_drive(const struct options *o)
{
    int d = sys_path_drive(o->image);

    if (d == PATH_UNKNOWN) {
        out_error("cannot tell which drive ", o->image, " is on, and so "
                  "whether it is the disk being imaged", (char *)NULL);
        return 0;
    }
    if (d == o->drive) {
        out_error("the image file cannot be on the disk in the drive "
                  "being imaged", (char *)NULL);
        return 0;
    }
    if ((d == 0 || d == 1) && disk_floppies() < 2) {
        out_error("with one floppy drive, A: and B: are the same drive: "
                  "put the image file on another drive", (char *)NULL);
        return 0;
    }
    return 1;
}

static int check_drive(const struct options *o)
{
    char name[3];

    if ((int)o->drive < disk_floppies())
        return 1;
    name[0] = drive_letter(o);
    name[1] = ':';
    name[2] = '\0';
    out_error("there is no floppy drive ", name, (char *)NULL);
    return 0;
}

static void suggest_geometry(void)
{
    out_str(stderr, "Say what the disk is with --geometry, for example "
                    "--geometry=1.44M or\n--geometry=80/2/18.\n");
}

/* The geometry of the disk in the drive: --geometry's, or found by
 * reading the disk.  *det is filled in either way.  Returns 0 after
 * reporting why not. */
static int disk_geometry(const struct options *o, struct geometry *g,
                         struct detected *det)
{
    struct geometry named;
    struct geometry max;
    char name[3];

    name[0] = drive_letter(o);
    name[1] = ':';
    name[2] = '\0';

    if (o->have_geometry) {
        memset(det, 0, sizeof *det);
        det->drive_type = disk_drive_type(o->drive, &max);
        det->geometry = o->geometry;
        *g = o->geometry;
        if (!drive_takes(det->drive_type, g)) {
            out_error("drive ", name, " (", drive_type_name(det->drive_type),
                      ") does not take ", format_name(g), " disks",
                      (char *)NULL);
            return 0;
        }
        /* Not looked at, but made ready: this is the disk from here on */
        det->status = geometry_settle(o->drive, o->retries);
        if (fatal_status(det->status)) {
            not_ready(o, det->status);
            return 0;
        }
        return 1;
    }

    switch (geometry_detect(o->drive, o->retries, det, &named)) {
    case DETECT_OK:
        *g = det->geometry;
        return 1;
    case DETECT_NO_DISK:
        not_ready(o, det->status);
        return 0;
    case DETECT_CHANGED:
        not_ready(o, ST_CHANGED);
        return 0;
    case DETECT_UNREADABLE:
        out_error("the first sector of the disk in ", name,
                  " could not be read: ", status_text(det->status),
                  (char *)NULL);
        out_str(stderr, "Its format cannot be found by reading it.\n");
        break;
    case DETECT_UNKNOWN:
        out_error("the disk in ", name, " is not in a standard format, or "
                  "is not formatted", (char *)NULL);
        break;
    case DETECT_AMBIGUOUS:
        out_error("the disk in ", name, " may have 40 or 80 cylinders: the "
                  "BIOS does not say", (char *)NULL);
        out_str(stderr, "what the drive is, and reading cylinder 79 of a "
                        "40-track drive to find out is\nnot safe.  With "
                        "--geometry, FDIMG steps the drive to every "
                        "cylinder given.\n");
        break;
    case DETECT_DISAGREE:
        out_error("the disk in ", name, " reads as ",
                  format_name(&det->geometry), ", and its boot sector says ",
                  format_name(&named), (char *)NULL);
        out_str(stderr, "A bad sector can fool the first, and a damaged "
                        "boot sector the second.\n");
        break;
    }
    suggest_geometry();
    return 0;
}

/* Reads sectors lba to lba + count - 1 to dest, for the plan.  An
 * unreadable sector is filled with FFh, which keeps its clusters, and
 * counted in *bad.  Returns 0, or -1 if the drive is not ready. */
static int read_for_plan(const struct options *o, const struct geometry *g,
                         unsigned lba, unsigned count, unsigned char *dest,
                         unsigned *bad, int *first_readable)
{
    unsigned char status[CHUNK_SECTORS];
    unsigned char *buf = disk_buffer();
    unsigned done = 0;

    *bad = 0;
    *first_readable = 1;
    while (done < count) {
        unsigned n = chunk_sectors(g, lba + done);
        unsigned i;

        if (n > count - done)
            n = count - done;
        if (!same_disk(o) || read_run(o, g, lba + done, n, buf, status) != 0)
            return -1;
        for (i = 0; i < n; i++) {
            if (status[i] == ST_OK) {
                memcpy(dest + (done + i) * SECTOR, buf + i * SECTOR, SECTOR);
            } else {
                memset(dest + (done + i) * SECTOR, 0xFF, SECTOR);
                (*bad)++;
                if (done + i == 0)
                    *first_readable = 0;
            }
        }
        done += n;
    }
    return 0;
}

/* Plans an allocated-only image of the disk.  Returns a null pointer,
 * or why it cannot be done; *fatal is set if the drive is not ready,
 * which has been reported. */
static const char *make_plan(const struct options *o,
                             const struct geometry *g, int *fatal)
{
    const char *why;
    unsigned bad;
    int readable;
    unsigned copy;

    *fatal = 0;
    if (read_for_plan(o, g, 0, 1, fatbuf, &bad, &readable) != 0) {
        *fatal = 1;
        return "the drive is not ready";
    }
    if (bad != 0)
        return "the boot sector could not be read";
    why = plan_begin(&plan, fatbuf, GEOMETRY_SECTORS(g));
    if (why != NULL)
        return why;
    for (copy = 0; copy < plan.bpb.fats; copy++) {
        if (read_for_plan(o, g, plan.bpb.reserved + copy * plan.bpb.fat_sectors,
                          plan.fat_sectors, fatbuf, &bad, &readable) != 0) {
            *fatal = 1;
            return "the drive is not ready";
        }
        /* Under --recover an unreadable part of a FAT keeps every
         * cluster it describes; without it nothing is assumed. */
        if (bad != 0 && !o->recover)
            return "a sector of the FAT could not be read";
        why = plan_add_fat(&plan, fatbuf, readable);
        if (why != NULL)
            return why;
    }
    return NULL;
}

static void out_plan(FILE *fp)
{
    out_str(fp, "FAT12, ");
    out_num(fp, plan.clusters);
    out_str(fp, " clusters of ");
    out_num(fp, plan.bpb.spc);
    out_str(fp, plan.bpb.spc == 1 ? " sector: " : " sectors: ");
    out_num(fp, plan.free_clusters);
    out_str(fp, " free");
    if (plan.bad_clusters != 0) {
        out_str(fp, ", ");
        out_num(fp, plan.bad_clusters);
        out_str(fp, " marked bad");
    }
    fputc('\n', fp);
}

static void out_count(const char *what, unsigned n)
{
    out_str(stdout, what);
    out_numw(stdout, n, 5);
    fputc('\n', stdout);
}

static int was_interrupted(void)
{
    if (!interrupted)
        return 0;
    progress_break();
    out_error("interrupted", (char *)NULL);
    return 1;
}

/* ------------------------------------------------------------------ */
/* READ */

/* ------------------------------------------------------------------
 * READ's image file
 *
 * An image is written to a temporary file in the directory it is to
 * be in (~FDInnn.$$$), and only when that is whole, closed and of the
 * right length is it given the image's name.  An image that is
 * already there (--overwrite) is not touched until then: it is renamed
 * aside to another ~FDInnn.$$$, the new one is renamed into place, and
 * the old one is deleted last.  If a step fails the ones before it
 * are undone, and a file that cannot be removed or renamed back stays
 * under its ~FDInnn.$$$ name, which the user is told.  The temporary
 * file is created as a new file, so one kept from an earlier failure
 * is never written over.  (GR-Tree and GR-DOS's MOVE replace a file
 * the same way.)
 */

#define SCRATCH_NAMES 1000
#define PATH_BYTES 144          /* a command line's 127, and a name */

/* The nth name ~FDInnn.$$$ in the directory of the path. */
static void scratch_at(const char *path, char *out, unsigned n)
{
    unsigned dir = strlen(path);

    while (dir > 0 && path[dir - 1] != '\\' && path[dir - 1] != '/' &&
           path[dir - 1] != ':')
        dir--;
    memcpy(out, path, dir);
    strcpy(out + dir, "~FDI000.$$$");
    out[dir + 4] = (char)('0' + n / 100);
    out[dir + 5] = (char)('0' + n / 10 % 10);
    out[dir + 6] = (char)('0' + n % 10);
}

/* Removes a file this command made. */
static void discard(const char *path)
{
    if (file_remove(path) != 0 && file_exists(path)) {
        out_str(stderr, "This file could not be removed and is left on "
                        "the disk: ");
        out_str(stderr, path);
        fputc('\n', stderr);
    }
}

/* Gives the finished temporary file the image's name.  Returns 1, or 0
 * after reporting why not; the image that was there, if any, is then
 * as it was, or the user has been told what it is called now. */
static int publish(const struct options *o, const char *temp)
{
    static char aside[PATH_BYTES];
    unsigned i;
    int e;

    aside[0] = '\0';
    if (file_exists(o->image)) {
        if (!o->overwrite) {
            /* made by something else since FDIMG looked */
            out_error(o->image, " exists; give --overwrite to replace it",
                      (char *)NULL);
            discard(temp);
            return 0;
        }
        for (i = 0; i < SCRATCH_NAMES; i++) {
            scratch_at(o->image, aside, i);
            if (file_exists(aside))
                continue;
            if (file_rename(o->image, aside) == 0)
                break;
            if (!file_exists(aside))
                i = SCRATCH_NAMES;      /* not for the name being taken */
        }
        if (i >= SCRATCH_NAMES) {
            out_error("cannot replace ", o->image, ": the existing file "
                      "cannot be renamed aside", (char *)NULL);
            out_str(stderr, "It is unchanged.\n");
            discard(temp);
            return 0;
        }
    }
    /* Never onto a file: file_rename fails if one has the name now. */
    if (file_rename(temp, o->image) != 0) {
        e = errno;
        out_error("cannot name the image ", o->image, ": ", strerror(e),
                  (char *)NULL);
        if (aside[0] == '\0') {
            discard(temp);
        } else if (file_rename(aside, o->image) == 0) {
            out_str(stderr, "The existing image is unchanged.\n");
            discard(temp);
        } else {
            /* both are whole, under other names: keep both */
            out_str(stderr, "The existing image could not be put back.  "
                            "It is kept as: ");
            out_str(stderr, aside);
            out_str(stderr, "\nThe new image is kept as: ");
            out_str(stderr, temp);
            fputc('\n', stderr);
        }
        return 0;
    }
    if (aside[0] != '\0' && file_remove(aside) != 0 && file_exists(aside)) {
        out_str(stderr, "fdimg: the image was replaced, but the old one "
                        "could not be removed and is kept as: ");
        out_str(stderr, aside);
        fputc('\n', stderr);
    }
    return 1;
}

int cmd_read(const struct options *o)
{
    static char temp[PATH_BYTES];
    struct geometry g;
    struct detected det;
    unsigned char status[CHUNK_SECTORS];
    unsigned char *buf = disk_buffer();
    unsigned total, lba;
    unsigned long bytes, room;
    unsigned i;
    int fd = -1;
    int existed;

    memset(&fdimg_stats, 0, sizeof fdimg_stats);
    if (!check_drive(o) || !check_image_drive(o))
        return EXIT_ERROR;

    if (strlen(o->image) + sizeof "~FDI000.$$$" > sizeof temp) {
        out_error("the image's name is too long", (char *)NULL);
        return EXIT_ERROR;
    }
    /* Said now, before the disk is read; publish() is what enforces it. */
    existed = file_exists(o->image);
    if (existed && !o->overwrite) {
        out_error(o->image, " exists; give --overwrite to replace it",
                  (char *)NULL);
        return EXIT_ERROR;
    }
    if (existed && file_length(o->image) < 0) {
        out_error("cannot replace ", o->image, ": it is not a file that "
                  "can be opened", (char *)NULL);
        return EXIT_ERROR;
    }

    if (!disk_geometry(o, &g, &det))
        return EXIT_ERROR;
    total = GEOMETRY_SECTORS(&g);
    bytes = (unsigned long)total * SECTOR;
    fdimg_stats.total = total;

    if (o->allocated) {
        int fatal;
        const char *why = make_plan(o, &g, &fatal);

        if (why != NULL) {
            if (!fatal) {
                out_error("the disk cannot be imaged by allocation: ", why,
                          (char *)NULL);
                out_str(stderr, "Nothing was read.  Use --raw, which needs "
                                "no filesystem.\n");
            }
            return EXIT_ERROR;
        }
    }

    /* Room for the image.  The file it replaces is not room: that one
     * stays until the new one is whole. */
    room = sys_disk_free(image_drive(o->image));
    if (room < bytes) {
        out_error("not enough room for ", o->image, ": the image is ",
                  format_name(&g), " and the drive has less free",
                  (char *)NULL);
        if (existed)
            out_str(stderr, "The existing image is kept until the new one "
                            "is whole, so there must be room for both.\n");
        return EXIT_ERROR;
    }

    /* From here a file of this command's is on the disk, and Ctrl-C is
     * only noted, so that it is taken away again. */
    interrupted = 0;
    signal(SIGINT, on_interrupt);
    for (i = 0; i < SCRATCH_NAMES; i++) {
        scratch_at(o->image, temp, i);
        fd = file_create(temp);
        if (fd >= 0 || errno != EEXIST)
            break;
    }
    if (fd < 0) {
        signal(SIGINT, SIG_DFL);
        if (i >= SCRATCH_NAMES)
            out_error("cannot create ", o->image, ": no name is free for a "
                      "temporary file (~FDInnn.$$$)", (char *)NULL);
        else
            out_error("cannot create ", o->image, ": ", strerror(errno),
                      (char *)NULL);
        if (existed)
            out_str(stderr, "The existing image is unchanged.\n");
        return EXIT_ERROR;
    }

    if (!o->quiet) {
        out_str(stdout, "Reading ");
        out_drive(stdout, o);
        out_str(stdout, " ");
        out_geometry(stdout, &g);
        out_str(stdout, " to ");
        out_str(stdout, o->image);
        fputc('\n', stdout);
        if (o->allocated) {
            out_str(stdout, "Allocated sectors only: ");
            out_plan(stdout);
        }
    }

    progress_begin(o, "Reading");

    for (lba = 0; lba < total; ) {
        unsigned n = chunk_sectors(&g, lba);
        unsigned i = 0;

        if (!same_disk(o))
            goto fail;
        while (i < n) {
            unsigned j, k;

            if (o->allocated && plan_skips(&plan, lba + i)) {
                memset(buf + i * SECTOR, 0, SECTOR);
                fdimg_stats.skipped++;
                i++;
                continue;
            }
            for (j = i + 1; j < n; j++) {
                if (o->allocated && plan_skips(&plan, lba + j))
                    break;
            }
            if (read_run(o, &g, lba + i, j - i, buf + i * SECTOR,
                         status + i) != 0)
                goto fail;
            for (k = i; k < j; k++) {
                if (status[k] == ST_OK) {
                    fdimg_stats.done++;
                    continue;
                }
                unreadable(&g, lba + k, status[k]);
                if (!o->recover) {
                    unsigned cluster = o->allocated ?
                                       plan_cluster(&plan, lba + k) : 0;

                    unreadable_flush();
                    out_error("a sector could not be read, so there is no "
                              "image", (char *)NULL);
                    if (cluster != 0 &&
                        fat12_entry(fatbuf, cluster) == 0xFF7)
                        out_str(stderr, "Its cluster is marked bad in the "
                                        "FAT.\n");
                    out_str(stderr, "Use --recover to fill unreadable "
                                    "sectors and go on.\n");
                    goto fail;
                }
                memset(buf + k * SECTOR, o->fill, SECTOR);
            }
            i = j;
        }

        if (file_write(fd, buf, n * SECTOR) != (int)(n * SECTOR)) {
            progress_break();
            out_error("cannot write ", o->image,
                      ": the disk is full, or the write failed",
                      (char *)NULL);
            goto fail;
        }
        lba += n;
        if (was_interrupted())
            goto fail;
        if (lba < total)
            progress(lba, total);
    }

    i = file_close(fd) != 0;
    fd = -1;
    if (i) {
        progress_break();
        out_error("cannot write ", o->image, ": ", strerror(errno),
                  (char *)NULL);
        goto fail;
    }
    /* What DOS has of it, not what was handed to DOS. */
    if (file_length(temp) < 0 || (unsigned long)file_length(temp) != bytes) {
        progress_break();
        out_error("cannot write ", o->image, ": the file written is not "
                  "the whole image", (char *)NULL);
        goto fail;
    }
    unreadable_flush();
    if (!publish(o, temp)) {
        signal(SIGINT, SIG_DFL);
        progress_break();
        return EXIT_ERROR;
    }
    signal(SIGINT, SIG_DFL);
    progress_end(total, 1);

    out_count("Sectors read:       ", fdimg_stats.done);
    out_count("Sectors skipped:    ", fdimg_stats.skipped);
    out_count("Sectors unreadable: ", fdimg_stats.unreadable);
    if (fdimg_stats.unreadable != 0) {
        out_str(stdout, "Unreadable sectors are filled with ");
        out_hex2(stdout, o->fill);
        out_str(stdout, "h in the image, which is not a whole copy "
                        "of the disk.\n");
        return EXIT_UNREADABLE;
    }
    return EXIT_OK;

fail:
    signal(SIGINT, SIG_DFL);
    unreadable_flush();
    progress_break();
    if (fd >= 0)
        file_close(fd);
    discard(temp);
    if (existed)
        out_str(stderr, "The existing image is unchanged.\n");
    return EXIT_ERROR;
}

/* ------------------------------------------------------------------ */
/* WRITE */

/* Asks before a disk is overwritten.  Anything but Y is no, as is the
 * end of redirected input. */
static int confirm(const struct options *o)
{
    char line[16];

    out_str(stdout, "Everything on the disk in drive ");
    out_drive(stdout, o);
    out_str(stdout, " will be replaced with ");
    out_str(stdout, o->image);
    out_str(stdout, ".\nContinue (Y/N)? ");
    fflush(stdout);
    if (fgets(line, sizeof line, stdin) == NULL)
        return 0;
    return line[0] == 'Y' || line[0] == 'y';
}

/* Opens the image for WRITE or VERIFY.  Returns its handle and size, or
 * -1 after reporting why not. */
static int open_image(const struct options *o, unsigned long *bytes)
{
    int fd = open(o->image, O_RDONLY | O_BINARY);
    long size;

    if (fd < 0) {
        out_error("cannot open ", o->image, ": ", strerror(errno),
                  (char *)NULL);
        return -1;
    }
    size = file_size(fd);
    if (size < 0) {
        out_error("cannot read ", o->image, ": ", strerror(errno),
                  (char *)NULL);
        close(fd);
        return -1;
    }
    *bytes = (unsigned long)size;
    return fd;
}

/* Reads the next n sectors of the image to filebuf. */
static int read_image(const struct options *o, int fd, unsigned n)
{
    if (read(fd, filebuf, n * SECTOR) == (int)(n * SECTOR))
        return 1;
    progress_break();
    out_error("cannot read ", o->image, (char *)NULL);
    return 0;
}

/* Compares the n sectors read from the disk at lba with filebuf.
 * status[i] says which were read. */
static void compare(const struct geometry *g, unsigned lba, unsigned n,
                    const unsigned char *disk, const unsigned char *status)
{
    unsigned i, at;

    for (i = 0; i < n; i++) {
        const unsigned char *d = disk + i * SECTOR;
        const unsigned char *f = filebuf + i * SECTOR;

        if (status[i] != ST_OK) {
            unreadable(g, lba + i, status[i]);
            continue;
        }
        fdimg_stats.done++;
        if (memcmp(d, f, SECTOR) == 0)
            continue;
        if (fdimg_stats.mismatched++ >= MISMATCHES_SHOWN)
            continue;
        for (at = 0; d[at] == f[at]; at++)
            ;
        unreadable_flush();
        progress_break();
        out_str(stdout, "Different: sector ");
        out_num(stdout, lba + i);
        out_str(stdout, " (");
        out_chs(stdout, g, lba + i);
        out_str(stdout, "): byte ");
        out_num(stdout, at);
        out_str(stdout, " is ");
        out_hex2(stdout, d[at]);
        out_str(stdout, "h on the disk, ");
        out_hex2(stdout, f[at]);
        out_str(stdout, "h in the image\n");
    }
}

static void out_more_mismatches(void)
{
    if (fdimg_stats.mismatched > MISMATCHES_SHOWN) {
        out_str(stdout, "Different: ");
        out_num(stdout, fdimg_stats.mismatched - MISMATCHES_SHOWN);
        out_str(stdout, " more sectors, not listed\n");
    }
}

int cmd_write(const struct options *o)
{
    struct geometry g, max;
    struct detected det;
    const struct format *f;
    unsigned char status[CHUNK_SECTORS];
    unsigned char *buf = disk_buffer();
    unsigned long bytes;
    unsigned total, lba;
    unsigned written = 0;       /* sectors of writes that succeeded */
    int attempted = 0;          /* a write has been asked of the BIOS */
    unsigned char first = ST_OK;        /* how a chunk's first try went */
    char name[3];
    int type;
    int fd;

    memset(&fdimg_stats, 0, sizeof fdimg_stats);
    name[0] = drive_letter(o);
    name[1] = ':';
    name[2] = '\0';
    if (!check_drive(o) || !check_image_drive(o))
        return EXIT_ERROR;
    fd = open_image(o, &bytes);
    if (fd < 0)
        return EXIT_ERROR;

    /* The image decides the format; the drive and the disk must agree. */
    if (o->have_geometry) {
        g = o->geometry;
        if (bytes != (unsigned long)GEOMETRY_SECTORS(&g) * SECTOR) {
            out_error(o->image, " is not the size of the --geometry given",
                      (char *)NULL);
            goto refuse;
        }
    } else {
        f = format_of_size(bytes);
        if (f == NULL) {
            out_error(o->image, " is not the size of a standard floppy "
                      "(160K, 180K, 320K, 360K, 720K, 1.2M, 1.44M or 2.88M)",
                      (char *)NULL);
            out_str(stderr, "If it is a whole image of another format, "
                            "give its --geometry.\n");
            goto refuse;
        }
        g = f->geometry;
    }
    total = GEOMETRY_SECTORS(&g);
    fdimg_stats.total = total;

    type = disk_drive_type(o->drive, &max);
    if (!drive_takes(type, &g)) {
        out_error("drive ", name, " (", drive_type_name(type),
                  ") does not take ", format_name(&g), " disks, which ",
                  o->image, " is", (char *)NULL);
        goto refuse;
    }

    /* FDIMG does not format: the disk must already be laid out as the
     * image is.  --geometry says that it is, where that cannot be
     * found; it is still refused when the disk plainly is not. */
    if (o->have_geometry) {
        unsigned char st;
        int check = geometry_check(o->drive, o->retries, &g, &st);

        switch (check) {
        case CHECK_OK:
            break;
        case CHECK_NO_DISK:
            not_ready(o, st);
            break;
        case CHECK_CHANGED:
            not_ready(o, ST_CHANGED);
            break;
        case CHECK_ABSENT:
            out_error("the disk in ", name, " is not formatted as --geometry "
                      "says: it lacks sectors, a side or cylinders of that "
                      "layout", (char *)NULL);
            break;
        default:
            out_error("the disk in ", name, " is formatted for more than "
                      "--geometry says: it has more sectors per track, "
                      "sides or cylinders", (char *)NULL);
            out_str(stderr, "Writing the image would replace only part of "
                            "the disk.\n");
            break;
        }
        if (check != CHECK_OK) {
            out_str(stderr, "Nothing was written.");
            if (check == CHECK_ABSENT || check == CHECK_LARGER)
                out_str(stderr, "  FDIMG does not format disks: format the "
                                "disk to match first.");
            out_str(stderr, "\n");
            goto refuse;
        }
    } else {
        struct geometry on_disk;

        if (!disk_geometry(o, &on_disk, &det)) {
            out_str(stderr, "Nothing was written.  FDIMG does not format "
                            "disks: format the disk first.\n");
            goto refuse;
        }
        if (format_of(&det.geometry) != format_of(&g)) {
            out_error("the disk in ", name, " is formatted ",
                      format_name(&det.geometry), ", and ", o->image, " is a ",
                      format_name(&g), " image", (char *)NULL);
            out_str(stderr, "Nothing was written.  FDIMG does not format "
                            "disks: format the disk to match first.\n");
            goto refuse;
        }
    }

    if (!o->yes && !confirm(o)) {
        out_str(stdout, "Nothing was written.\n");
        goto refuse;
    }

    if (!o->quiet) {
        out_str(stdout, "Writing ");
        out_str(stdout, o->image);
        out_str(stdout, " to ");
        out_drive(stdout, o);
        out_str(stdout, " ");
        out_geometry(stdout, &g);
        fputc('\n', stdout);
    }

    interrupted = 0;
    signal(SIGINT, on_interrupt);
    progress_begin(o, o->verify ? "Writing and verifying" : "Writing");

    for (lba = 0; lba < total; ) {
        unsigned n = chunk_sectors(&g, lba);
        unsigned char st;

        /* before every write: the disk the question was asked about */
        if (!same_disk(o) || !read_image(o, fd, n))
            goto fail;
        memcpy(buf, filebuf, n * SECTOR);
        /* From here the disk may be changed, whatever the BIOS then
         * says: a write of several sectors that fails may have written
         * some of them.  Only a disk that was write-protected at the
         * very first try is known to have been left alone: a try that
         * failed otherwise may have written, whatever a later one
         * says. */
        attempted = 1;
        st = io_tries(DISK_WRITE, o, &g, lba, n, buf, o->retries + 1,
                      &first);
        if (st != ST_OK) {
            if (first == ST_WRITE_PROTECT && written == 0)
                attempted = 0;
            progress_break();
            if (fatal_status(st)) {
                not_ready(o, st);
            } else if (st == ST_WRITE_PROTECT) {
                out_error("the disk in ", name, " is write-protected",
                          (char *)NULL);
            } else {
                out_str(stdout, "Write failed: sectors ");
                out_num(stdout, lba);
                out_str(stdout, " to ");
                out_num(stdout, lba + n - 1);
                out_str(stdout, " (from ");
                out_chs(stdout, &g, lba);
                out_str(stdout, "): ");
                out_status(stdout, st);
                fputc('\n', stdout);
                out_error("the disk in ", name, " could not be written",
                          (char *)NULL);
            }
            goto fail;
        }
        written += n;
        if (o->verify) {
            if (read_run(o, &g, lba, n, buf, status) != 0)
                goto fail;
            compare(&g, lba, n, buf, status);
        }
        lba += n;
        if (was_interrupted())
            goto fail;
        if (lba < total)
            progress(lba, total);
    }

    signal(SIGINT, SIG_DFL);
    close(fd);
    unreadable_flush();
    out_more_mismatches();
    progress_end(total, fdimg_stats.unreadable == 0 &&
                        fdimg_stats.mismatched == 0);

    out_count("Sectors written:    ", written);
    if (o->verify) {
        out_count("Sectors verified:   ", fdimg_stats.done -
                                          fdimg_stats.mismatched);
        out_count("Sectors different:  ", fdimg_stats.mismatched);
        out_count("Sectors unreadable: ", fdimg_stats.unreadable);
    }
    fdimg_stats.done = written;
    if (fdimg_stats.unreadable != 0) {
        out_error("the disk in ", name, " could not be read back; it is "
                  "not a good copy", (char *)NULL);
        return EXIT_ERROR;
    }
    if (fdimg_stats.mismatched != 0) {
        out_error("the disk in ", name, " does not read back as written; "
                  "it is not a good copy", (char *)NULL);
        return EXIT_MISMATCH;
    }
    return EXIT_OK;

fail:
    signal(SIGINT, SIG_DFL);
    unreadable_flush();
    progress_break();
    close(fd);
    fdimg_stats.done = written;
    if (attempted) {
        out_str(stderr, "The disk may now hold part of the image: ");
        out_num(stderr, written);
        out_str(stderr, " of ");
        out_num(stderr, total);
        out_str(stderr, " sectors are known to be written,\nand a write "
                        "that failed may have changed more.\n");
    } else {
        out_str(stderr, "Nothing was written.\n");
    }
    return EXIT_ERROR;

refuse:
    close(fd);
    return EXIT_ERROR;
}

/* ------------------------------------------------------------------ */
/* VERIFY */

int cmd_verify(const struct options *o)
{
    struct geometry g;
    struct detected det;
    unsigned char status[CHUNK_SECTORS];
    unsigned char *buf = disk_buffer();
    unsigned long bytes;
    unsigned total, lba;
    int fd;

    memset(&fdimg_stats, 0, sizeof fdimg_stats);
    if (!check_drive(o) || !check_image_drive(o))
        return EXIT_ERROR;
    fd = open_image(o, &bytes);
    if (fd < 0)
        return EXIT_ERROR;
    if (!disk_geometry(o, &g, &det))
        goto refuse;
    total = GEOMETRY_SECTORS(&g);
    fdimg_stats.total = total;

    if (bytes != (unsigned long)total * SECTOR) {
        const struct format *f = format_of_size(bytes);

        out_error("the disk is ", format_name(&g), ", and ", o->image,
                  f != NULL ? " is the size of a " : " is not the size of ",
                  f != NULL ? f->name : "one", f != NULL ? " image" : "",
                  (char *)NULL);
        out_str(stderr, "Nothing was compared.\n");
        goto refuse;
    }

    if (o->allocated) {
        int fatal;
        const char *why = make_plan(o, &g, &fatal);

        if (why != NULL) {
            if (!fatal) {
                out_error("the disk cannot be verified by allocation: ", why,
                          (char *)NULL);
                out_str(stderr, "Nothing was compared.  Use --raw, which "
                                "needs no filesystem.\n");
            }
            goto refuse;
        }
    }

    if (!o->quiet) {
        out_str(stdout, "Comparing ");
        out_drive(stdout, o);
        out_str(stdout, " ");
        out_geometry(stdout, &g);
        out_str(stdout, " with ");
        out_str(stdout, o->image);
        fputc('\n', stdout);
        if (o->allocated) {
            out_str(stdout, "Allocated sectors only: ");
            out_plan(stdout);
        }
    }

    interrupted = 0;
    signal(SIGINT, on_interrupt);
    progress_begin(o, "Comparing");

    for (lba = 0; lba < total; ) {
        unsigned n = chunk_sectors(&g, lba);
        unsigned i = 0;

        if (!same_disk(o) || !read_image(o, fd, n))
            goto fail;
        while (i < n) {
            unsigned j;

            if (o->allocated && plan_skips(&plan, lba + i)) {
                /* Not read, and not compared: make it equal. */
                memcpy(buf + i * SECTOR, filebuf + i * SECTOR, SECTOR);
                status[i] = ST_OK;
                fdimg_stats.skipped++;
                fdimg_stats.done--;     /* compare() counts it */
                i++;
                continue;
            }
            for (j = i + 1; j < n; j++) {
                if (o->allocated && plan_skips(&plan, lba + j))
                    break;
            }
            if (read_run(o, &g, lba + i, j - i, buf + i * SECTOR,
                         status + i) != 0)
                goto fail;
            i = j;
        }
        compare(&g, lba, n, buf, status);
        lba += n;
        if (was_interrupted())
            goto fail;
        if (lba < total)
            progress(lba, total);
    }

    signal(SIGINT, SIG_DFL);
    close(fd);
    unreadable_flush();
    out_more_mismatches();
    progress_end(total, fdimg_stats.unreadable == 0);

    out_count("Sectors compared:   ", fdimg_stats.done);
    out_count("Sectors skipped:    ", fdimg_stats.skipped);
    out_count("Sectors unreadable: ", fdimg_stats.unreadable);
    out_count("Sectors different:  ", fdimg_stats.mismatched);
    if (fdimg_stats.unreadable != 0) {
        out_error("the disk could not all be read, so it was not all "
                  "compared", (char *)NULL);
        return EXIT_ERROR;
    }
    if (fdimg_stats.mismatched != 0) {
        out_str(stdout, "The disk and the image are different.\n");
        return EXIT_MISMATCH;
    }
    out_str(stdout, "The disk and the image are the same.\n");
    return EXIT_OK;

fail:
    signal(SIGINT, SIG_DFL);
    unreadable_flush();
    progress_break();
    out_str(stderr, "The comparison was not finished.\n");
refuse:
    close(fd);
    return EXIT_ERROR;
}

/* ------------------------------------------------------------------ */
/* INFO */

int cmd_info(const struct options *o)
{
    struct geometry g, max;
    struct detected det;
    const char *why;
    unsigned total;
    int fatal;
    int i;

    memset(&fdimg_stats, 0, sizeof fdimg_stats);
    if (!check_drive(o))
        return EXIT_ERROR;

    out_str(stdout, "Drive ");
    out_drive(stdout, o);
    out_str(stdout, "      ");
    out_str(stdout, drive_type_name(disk_drive_type(o->drive, &max)));
    fputc('\n', stdout);

    if (!disk_geometry(o, &g, &det))
        return EXIT_ERROR;
    total = GEOMETRY_SECTORS(&g);
    fdimg_stats.total = total;

    out_str(stdout, "Disk          ");
    out_geometry(stdout, &g);
    if (o->have_geometry)
        out_str(stdout, ", as --geometry says");
    fputc('\n', stdout);
    out_str(stdout, "Size          ");
    out_num(stdout, total);
    out_str(stdout, " sectors, ");
    out_num(stdout, (unsigned long)total * SECTOR);
    out_str(stdout, " bytes\n");

    why = make_plan(o, &g, &fatal);
    if (fatal)
        return EXIT_ERROR;
    out_str(stdout, "Filesystem    ");
    if (why != NULL) {
        out_str(stdout, "none that --allocated can use: ");
        out_str(stdout, why);
        fputc('\n', stdout);
        return EXIT_OK;
    }
    out_plan(stdout);

    /* make_plan left the last copy of the FAT in fatbuf, not the boot
     * sector: read that again for its name. */
    {
        unsigned bad;
        int readable;

        if (read_for_plan(o, &g, 0, 1, fatbuf, &bad, &readable) != 0)
            return EXIT_ERROR;
        if (bad == 0) {
            out_str(stdout, "OEM name      ");
            for (i = 3; i < 11; i++)
                fputc(fatbuf[i] >= 0x20 && fatbuf[i] < 0x7F ? fatbuf[i] : '.',
                      stdout);
            fputc('\n', stdout);
        }
    }
    out_str(stdout, "Layout        ");
    out_num(stdout, plan.bpb.reserved);
    out_str(stdout, " reserved, ");
    out_num(stdout, plan.bpb.fats);
    out_str(stdout, plan.bpb.fats == 1 ? " FAT of " : " FATs of ");
    out_num(stdout, plan.bpb.fat_sectors);
    out_str(stdout, ", ");
    out_num(stdout, plan.bpb.root_sectors);
    out_str(stdout, " root directory sectors; media byte ");
    out_hex2(stdout, plan.bpb.media);
    out_str(stdout, "h\n");
    out_str(stdout, "Allocated     ");
    out_num(stdout, total - plan_skipped(&plan));
    out_str(stdout, " sectors to read, ");
    out_num(stdout, plan_skipped(&plan));
    out_str(stdout, " to skip\n");
    return EXIT_OK;
}
