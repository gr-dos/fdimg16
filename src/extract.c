/*
 * extract.c - LIST and EXTRACT: the files in a FAT12 image file
 *
 * Both walk the image's directories with fsimg.c, a directory at a
 * time, depth first, with a level of state for each directory open:
 * memory does not depend on the image.  Neither touches a floppy
 * drive, and the image is only ever read.
 *
 * EXTRACT makes each file as READ makes an image (outfile.h): under a
 * temporary name, which becomes the file's only when it is whole, so a
 * failure never leaves part of a file under its name or harms a file
 * that was there.  A file or directory that cannot be extracted (a
 * broken chain, a name DOS cannot have, a file in the way) is reported
 * and passed over, and the rest are extracted; a failure to write ends
 * the command.  The summary says how many were not extracted.
 */

#include <errno.h>
#include <signal.h>
#include <stdio.h>
#include <string.h>

#include "disk.h"
#include "file.h"
#include "fsimg.h"
#include "out.h"
#include "outfile.h"

#ifdef __WATCOMC__
#define SEP '\\'
#else
#define SEP '/'                 /* the host's, where the tests run */
#endif

static struct vol vol;

/* The image path of what is being looked at ("GAMES\FOO.EXE"), and
 * where it goes. */
static char ipath[IPATH_BYTES];
static char opath[PATH_BYTES];
static char temp[PATH_BYTES];

/* A directory being walked. */
struct level {
    struct dir dir;
    unsigned ilen;              /* of its ipath, and of its opath */
    unsigned olen;
    unsigned char all;          /* everything in it is selected */
    unsigned char made;         /* its destination directory exists */
};

static struct level lv[DIR_DEPTH + 1];

/* What was done */
static unsigned long files, bytes;
static unsigned dirs_made, failed;
static unsigned warned;         /* extracted, but not quite as it was */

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
/* helpers */

static int bad_usage(const char *what, const char *arg)
{
    out_error(what, " '", arg, "'", (char *)NULL);
    fputs("Try 'fdimg --help' for more information.\n", stderr);
    return EXIT_USAGE;
}

/* Opens the image; returns 0 after saying why it cannot be read. */
static int open_vol(const struct options *o)
{
    int open_failed;
    const char *why = vol_open(&vol, o->image, &open_failed);

    if (why == NULL)
        return 1;
    if (open_failed)
        out_error("cannot open ", o->image, ": ", strerror(errno),
                  (char *)NULL);
    else
        out_error(o->image, " is not a FAT12 image FDIMG can read: ", why,
                  (char *)NULL);
    vol_close(&vol);
    return 0;
}

/* " (cluster N)" for a reason that is about a cluster */
static const char *cluster_note(char *buf)
{
    if (fsimg_cluster == 0)
        return "";
    strcpy(buf, " (cluster ");
    strcat(buf, num_text(fsimg_cluster));
    strcat(buf, ")");
    return buf;
}

/* ipath as it is shown: "\" for the root */
static const char *shown(const char *p)
{
    return p[0] == '\0' ? "\\" : p;
}

/* Adds a name to the paths at level d's directory.  Returns 0 if a path
 * would be too long. */
static int set_name(unsigned d, const char *name)
{
    unsigned il = lv[d].ilen, ol = lv[d].olen;
    unsigned n = strlen(name);

    if (il + 1 + n >= sizeof ipath || ol + 1 + n >= sizeof opath)
        return 0;
    if (il > 0)
        ipath[il++] = '\\';
    strcpy(ipath + il, name);
    if (ol > 0 && opath[ol - 1] != '\\' && opath[ol - 1] != '/' &&
        opath[ol - 1] != ':')
        opath[ol++] = SEP;
    strcpy(opath + ol, name);
    return 1;
}

/* ------------------------------------------------------------------ */
/* LIST */

static void out_entry(const struct entry *e, const char *path,
                      const char *trouble)
{
    unsigned date = e->date, time = e->time;

    out_numw(stdout, 1980 + (date >> 9), 4);
    fputc('-', stdout);
    out_num0(stdout, (date >> 5) & 15, 2);
    fputc('-', stdout);
    out_num0(stdout, date & 31, 2);
    fputc(' ', stdout);
    out_num0(stdout, time >> 11, 2);
    fputc(':', stdout);
    out_num0(stdout, (time >> 5) & 63, 2);
    fputc(':', stdout);
    out_num0(stdout, (time & 31) * 2, 2);
    out_str(stdout, "  ");
    fputc(e->attr & 0x10 ? 'D' : '-', stdout);
    fputc(e->attr & 0x01 ? 'R' : '-', stdout);
    fputc(e->attr & 0x02 ? 'H' : '-', stdout);
    fputc(e->attr & 0x04 ? 'S' : '-', stdout);
    fputc(e->attr & 0x20 ? 'A' : '-', stdout);
    if (e->attr & 0x10)
        out_str(stdout, "     <DIR>");
    else
        out_numw(stdout, e->size, 10);
    out_str(stdout, "  ");
    out_str(stdout, path);
    if (trouble != NULL) {
        out_str(stdout, "  (");
        out_str(stdout, trouble);
        out_str(stdout, ")");
    }
    fputc('\n', stdout);
}

/* Something in the image that cannot be trusted: on standard output,
 * which DOS can redirect, and on standard error. */
static void list_trouble(const char *path, const char *why, int show)
{
    char note[24];

    failed++;
    out_error(shown(path), ": ", why, cluster_note(note), (char *)NULL);
    if (show) {
        out_str(stdout, "Cannot list   ");
        out_str(stdout, shown(path));
        out_str(stdout, ": ");
        out_str(stdout, why);
        out_str(stdout, cluster_note(note));
        fputc('\n', stdout);
    }
}

int cmd_list(const struct options *o)
{
    struct entry e;
    const char *why;
    unsigned long nfiles = 0, nbytes = 0, ndirs = 0;
    int d = 0, r;

    files = bytes = 0;
    dirs_made = failed = 0;
    if (!open_vol(o))
        return EXIT_ERROR;

    lv[0].ilen = 0;
    lv[0].olen = 0;
    ipath[0] = '\0';
    opath[0] = '\0';
    r = vol_lookup(&vol, o->list_dir != NULL ? o->list_dir : "", &e, &why);
    if (r > 0 && e.bad != NULL) {
        why = e.bad;
        r = -1;
    }
    if (r <= 0 || !(e.attr & 0x10)) {
        if (r < 0)
            out_error("cannot list ", o->list_dir, ": ", why, (char *)NULL);
        else
            out_error(o->list_dir, r == 0 ? " is not in " :
                      " is not a directory in ", o->image, (char *)NULL);
        vol_close(&vol);
        return EXIT_ERROR;
    }

    if (vol.have_label) {
        out_str(stdout, "Volume label  ");
        out_str(stdout, vol.label);
        fputc('\n', stdout);
    }
    out_str(stdout, "Directory     ");
    if (o->list_dir == NULL) {
        out_str(stdout, "\\");
    } else {
        /* as it is in the image */
        const char *p = o->list_dir;

        while (*p == '\\' || *p == '/')
            p++;
        fputc('\\', stdout);
        for (; *p != '\0'; p++) {
            int c = (unsigned char)*p;

            fputc(c == '/' ? '\\' : c >= 'a' && c <= 'z' ? c - 32 : c,
                  stdout);
        }
    }
    fputc('\n', stdout);

    /* Paths are shown from the directory listed. */
    vol_walk(&vol);
    dir_begin(&lv[0].dir, e.first, 1);
    while (d >= 0) {
        r = dir_next(&vol, &lv[d].dir, &e, &why);
        if (r == 0) {
            d--;
            continue;
        }
        if (r < 0) {
            ipath[lv[d].ilen] = '\0';
            list_trouble(ipath, why, 1);
            d--;
            continue;
        }
        if (!set_name((unsigned)d, e.name)) {
            ipath[lv[d].ilen] = '\0';
            list_trouble(ipath, "the paths in it are too long", 1);
            d--;
            continue;
        }
        if (e.bad == NULL && !(e.attr & 0x10))
            e.bad = vol_chain_check(&vol, e.first, e.size);
        out_entry(&e, ipath, e.bad);
        if (e.bad != NULL) {
            list_trouble(ipath, e.bad, 0);
            continue;
        }
        if (!(e.attr & 0x10)) {
            nfiles++;
            nbytes += e.size;
            continue;
        }
        ndirs++;
        if (!o->recursive)
            continue;
        if (d >= DIR_DEPTH) {
            list_trouble(ipath, "it is too deep to follow", 1);
            continue;
        }
        d++;
        lv[d].ilen = strlen(ipath);
        lv[d].olen = 0;
        dir_begin(&lv[d].dir, e.first, 1);
    }
    vol_close(&vol);

    out_str(stdout, "Files         ");
    out_num(stdout, nfiles);
    out_str(stdout, ", ");
    out_num(stdout, nbytes);
    out_str(stdout, nbytes == 1 ? " byte\n" : " bytes\n");
    out_str(stdout, "Directories   ");
    out_num(stdout, ndirs);
    fputc('\n', stdout);
    if (failed != 0) {
        out_str(stdout, "Damaged       ");
        out_num(stdout, failed);
        out_str(stdout, ": entries or directories that cannot be "
                        "trusted\n");
        return EXIT_ERROR;
    }
    return EXIT_OK;
}

/* ------------------------------------------------------------------ */
/* EXTRACT: what is asked for */

#define SELECTORS 64

/* A name or wildcard from the command line, made canonical: the path
 * from the root in upper case, its parts as the image's entries show
 * them ("GAMES\README.TXT"), and for a wildcard the pattern apart. */
struct selector {
    const char *arg;
    const char *path;           /* the whole path, or a wildcard's
                                   directory */
    unsigned char pattern[11];
    int wild;
};

static struct selector sel[SELECTORS];
static unsigned nsel;
static char pool[IPATH_BYTES * 2];

/* Makes arg canonical.  Returns 0 if it is no image path. */
static int parse_selector(struct selector *s, const char *arg, unsigned *used)
{
    char *out = pool + *used;
    unsigned room = sizeof pool - *used;
    unsigned len = 0;
    const char *p = arg;

    s->arg = arg;
    s->wild = 0;
    if (strchr(arg, ':') != NULL)
        return 0;               /* a drive: not in an image */
    for (;;) {
        unsigned char raw[11];
        char name[13];
        unsigned n = 0, k;
        int wild;

        while (*p == '\\' || *p == '/')
            p++;
        if (*p == '\0')
            break;
        if (s->wild)
            return 0;           /* a wildcard is only for the last part */
        while (p[n] != '\0' && p[n] != '\\' && p[n] != '/')
            n++;
        if (!name_parse(p, n, raw, &wild))
            return 0;
        p += n;
        if (wild) {
            memcpy(s->pattern, raw, 11);
            s->wild = 1;
            continue;
        }
        name_format(raw, name);
        k = strlen(name);
        if (len + 1 + k + 1 > room || len + 1 + k >= IPATH_BYTES)
            return 0;
        if (len > 0)
            out[len++] = '\\';
        strcpy(out + len, name);
        len += k;
    }
    out[len] = '\0';
    s->path = out;
    *used += len + 1;
    return 1;
}

/* Whether the entry at ipath, in the directory dir_len characters of
 * it name, is asked for by name or wildcard. */
static int asked_for(const struct entry *e, unsigned dir_len)
{
    unsigned i;

    for (i = 0; i < nsel; i++) {
        if (!sel[i].wild) {
            if (strcmp(sel[i].path, ipath) == 0)
                return 1;
        } else if (!(e->attr & 0x10) &&
                   strlen(sel[i].path) == dir_len &&
                   strncmp(sel[i].path, ipath, dir_len) == 0 &&
                   name_match(sel[i].pattern, e->raw)) {
            return 1;
        }
    }
    return 0;
}

/* Whether something asked for is in the directory at ipath. */
static int leads_to(void)
{
    unsigned i, n = strlen(ipath);

    for (i = 0; i < nsel; i++) {
        const char *p = sel[i].path;

        if (strncmp(p, ipath, n) == 0 && (p[n] == '\0' || p[n] == '\\'))
            return 1;
    }
    return 0;
}

/* Checks that each selector names something in the image, before
 * anything is written.  Returns 1, or 0 after saying what is not. */
static int resolve(const struct options *o)
{
    struct entry e, f;
    struct dir dir;
    const char *why;
    unsigned i;
    int r, ok = 1;

    for (i = 0; i < nsel; i++) {
        r = vol_lookup(&vol, sel[i].path, &e, &why);
        if (r > 0 && sel[i].wild) {
            if (!(e.attr & 0x10)) {
                r = 0;
            } else if (e.bad != NULL) {
                why = e.bad;
                r = -1;
            } else {
                dir_begin(&dir, e.first, 0);
                while ((r = dir_next(&vol, &dir, &f, &why)) > 0) {
                    if (!(f.attr & 0x10) && name_match(sel[i].pattern, f.raw))
                        break;
                }
            }
        }
        if (r < 0) {
            char note[24];

            out_error("cannot look for ", sel[i].arg, " in ", o->image, ": ",
                      why, cluster_note(note), (char *)NULL);
            ok = 0;
        } else if (r == 0) {
            out_error(sel[i].wild ? "no file matches " : "",
                      sel[i].arg, sel[i].wild ? " in " : " is not in ",
                      o->image, (char *)NULL);
            ok = 0;
        }
    }
    return ok;
}

/* ------------------------------------------------------------------ */
/* EXTRACT: doing it */

static void not_extracted(const char *path, const char *why)
{
    char note[24];

    failed++;
    out_error("cannot extract ", shown(path), ": ", why, cluster_note(note),
              (char *)NULL);
}

/* Whether two entries of the directory at `first` have the same name,
 * which is a damaged directory: which one is meant cannot be told, and
 * extracted, one would replace the other.  Names are hashed into a
 * bitmap, and only a name whose bit is already set is looked for among
 * the entries before it.  Returns a null pointer, or why the directory
 * is not to be extracted. */
static const char *dir_unique(unsigned first)
{
    static unsigned char seen[512];
    struct dir a, b;
    struct entry e, f;
    const char *why;
    int r;

    memset(seen, 0, sizeof seen);
    dir_begin(&a, first, 0);
    while ((r = dir_next(&vol, &a, &e, &why)) > 0) {
        unsigned h = 0, i;

        for (i = 0; i < 11; i++)
            h = h * 31 + e.raw[i];
        h &= 4095;
        if (seen[h >> 3] & (1u << (h & 7))) {
            dir_begin(&b, first, 0);
            while ((r = dir_next(&vol, &b, &f, &why)) > 0 &&
                   b.index < a.index) {
                if (memcmp(f.raw, e.raw, 11) == 0) {
                    fsimg_cluster = 0;
                    return "two of its entries have the same name";
                }
            }
            if (r < 0)
                return why;
        }
        seen[h >> 3] |= (unsigned char)(1u << (h & 7));
    }
    return r < 0 ? why : NULL;
}

/* Makes the destination directories of levels 1 to d that are not yet
 * made.  Returns 0, or the level that could not be made, which has
 * been reported. */
static unsigned make_dirs(unsigned d, const struct options *o)
{
    unsigned k;

    for (k = 1; k <= d; k++) {
        char isave, osave;
        int attr;

        if (lv[k].made)
            continue;
        isave = ipath[lv[k].ilen];
        osave = opath[lv[k].olen];
        ipath[lv[k].ilen] = '\0';
        opath[lv[k].olen] = '\0';
        attr = file_attr(opath);
        if (attr < 0 && file_mkdir(opath) == 0) {
            dirs_made++;
            if (!o->quiet) {
                out_str(stdout, ipath);
                out_str(stdout, "\\\n");
            }
        } else if (attr < 0 || !(attr & FILE_DIR)) {
            fsimg_cluster = 0;
            not_extracted(ipath, attr < 0 ?
                          "its directory cannot be made" :
                          "a file has the name its directory needs");
            ipath[lv[k].ilen] = isave;
            opath[lv[k].olen] = osave;
            return k;
        }
        ipath[lv[k].ilen] = isave;
        opath[lv[k].olen] = osave;
        lv[k].made = 1;
    }
    return 0;
}

#define DONE   0
#define FAILED 1                /* this one; go on with the rest */
#define FATAL  2                /* the command ends */

/* Copies the file's clusters to fd: contiguous clusters a read at a
 * time, through filebuf. */
static int copy_out(const struct entry *e, int fd)
{
    unsigned long left = e->size;
    unsigned cur = e->first, next;
    unsigned n = 0;
    const char *why;

    while (left > 0) {
        unsigned long run = vol.cluster_bytes;
        unsigned long at = vol_cluster_at(&vol, cur);

        /* The chain has been checked: each step is to a cluster. */
        while (run < left && vol_next(&vol, cur, &next, &why) > 0 &&
               next == cur + 1) {
            cur = next;
            run += vol.cluster_bytes;
        }
        if (run > left)
            run = left;
        left -= run;
        while (run > 0) {
            unsigned take = CHUNK_BYTES - n;

            if (take > run)
                take = (unsigned)run;
            if (vol_read(&vol, at, filebuf + n, take) != 0) {
                out_error("cannot read ", vol.path, (char *)NULL);
                return FATAL;
            }
            at += take;
            run -= take;
            n += take;
            if (n == CHUNK_BYTES || (run == 0 && left == 0)) {
                if (file_write(fd, filebuf, n) != (int)n) {
                    out_error("cannot write ", opath, ": the disk is full, "
                              "or the write failed", (char *)NULL);
                    return FATAL;
                }
                n = 0;
                if (interrupted)
                    return FATAL;
            }
        }
        if (left > 0 && vol_next(&vol, cur, &next, &why) > 0)
            cur = next;
    }
    return DONE;
}

/* Whether a file asked for can be extracted, as far as the image
 * goes; says why not. */
static int file_ok(const struct entry *e)
{
    const char *why = e->bad;

    if (why == NULL)
        why = vol_chain_check(&vol, e->first, e->size);
    if (why == NULL) {
        fsimg_cluster = 0;
        if (outfile_fits(opath))
            return 1;
        why = "the path to extract it to is too long";
    }
    not_extracted(ipath, why);
    return 0;
}

/* Extracts a file that file_ok has passed, into a directory made. */
static int extract_file(const struct entry *e, const struct options *o)
{
    int attr, fd, r, timed;

    attr = file_attr(opath);
    if (attr >= 0) {
        int same;

        if (!o->overwrite) {
            failed++;
            out_error(opath, " exists; give --overwrite to replace it",
                      (char *)NULL);
            return FAILED;
        }
        if (attr & FILE_DIR) {
            not_extracted(ipath, "a directory has its name");
            return FAILED;
        }
        if (attr & (FILE_RDONLY | FILE_HIDDEN | FILE_SYSTEM)) {
            failed++;
            out_error(opath, " is read-only, hidden or system, and is not "
                      "replaced", (char *)NULL);
            return FAILED;
        }
        same = sys_same_file(opath, o->image);
        if (same != 0) {
            failed++;
            out_error(opath, same > 0 ? " is the image being read, and is "
                      "not replaced" : ": cannot tell whether it is the "
                      "image being read, so it is not replaced",
                      (char *)NULL);
            return FAILED;
        }
    }

    fd = outfile_create(opath, temp);
    if (fd < 0) {
        out_error("cannot create ", opath, ": ", errno == EEXIST ?
                  "no name is free for a temporary file (~FDInnn.$$$)" :
                  strerror(errno), (char *)NULL);
        return FATAL;
    }
    r = copy_out(e, fd);
    /* last, so that the close does not stamp the time of now */
    timed = r == DONE && file_set_time(fd, e->date, e->time) == 0;
    if (file_close(fd) != 0 && r == DONE) {
        out_error("cannot write ", opath, ": ", strerror(errno),
                  (char *)NULL);
        r = FATAL;
    }
    if (r == DONE && (file_length(temp) < 0 ||
                      (unsigned long)file_length(temp) != e->size)) {
        out_error("cannot write ", opath, ": the file written is not the "
                  "whole file", (char *)NULL);
        r = FATAL;
    }
    if (r != DONE) {
        outfile_discard(temp);
        failed++;
        return r;
    }
    if (!outfile_publish(opath, temp, o->overwrite, "file")) {
        failed++;
        return FAILED;
    }
    files++;
    bytes += e->size;
    if (!o->quiet) {
        out_str(stdout, ipath);
        fputc('\n', stdout);
    }
    if (!timed) {
        warned++;
        out_error("extracted ", ipath, ", but its date and time could not "
                  "be set", (char *)NULL);
    }
    if (file_set_attr(opath, e->attr & (FILE_RDONLY | FILE_HIDDEN |
                                        FILE_SYSTEM | FILE_ARCH)) != 0) {
        warned++;
        out_error("extracted ", ipath, ", but its attributes could not be "
                  "set", (char *)NULL);
    }
    return DONE;
}

/* The destination: -C's directory, which must exist, or the current
 * one.  Returns 0 after saying why not. */
static int set_dest(const struct options *o)
{
    unsigned n;
    int attr;

    opath[0] = '\0';
    if (o->dest == NULL)
        return 1;
    n = strlen(o->dest);
    if (n + 2 >= sizeof opath) {
        out_error("the directory's name is too long: ", o->dest,
                  (char *)NULL);
        return 0;
    }
    strcpy(opath, o->dest);
    /* "C:\OUT\" is C:\OUT; "C:\", "\" and "C:" are roots, which DOS
     * gives no attributes */
    while (n > 1 && (opath[n - 1] == '\\' || opath[n - 1] == '/') &&
           opath[n - 2] != ':')
        opath[--n] = '\0';
    if (n == 0 || (n == 1 && (opath[0] == '\\' || opath[0] == '/')) ||
        (n == 2 && opath[1] == ':') ||
        (n == 3 && opath[1] == ':' && (opath[2] == '\\' || opath[2] == '/')))
        return 1;
    attr = file_attr(opath);
    if (attr < 0 || !(attr & FILE_DIR)) {
        out_error(o->dest, " is not a directory: -C names one that exists",
                  (char *)NULL);
        return 0;
    }
    return 1;
}

static void out_count(const char *what, unsigned long n)
{
    out_str(stdout, what);
    out_numw(stdout, n, 8);
    fputc('\n', stdout);
}

int cmd_extract(const struct options *o)
{
    struct entry e;
    const char *why;
    unsigned used = 0, i;
    int d = 0, r, stop = 0;

    files = bytes = 0;
    dirs_made = failed = warned = 0;
    nsel = 0;
    for (i = 0; i < o->nselectors; i++) {
        if (nsel == SELECTORS)
            return bad_usage("too many names to extract, at", o->selectors[i]);
        if (!parse_selector(&sel[nsel], o->selectors[i], &used))
            return bad_usage("not a name or wildcard in an image",
                             o->selectors[i]);
        nsel++;
    }
    if (!set_dest(o) || !open_vol(o))
        return EXIT_ERROR;
    if (!resolve(o)) {
        vol_close(&vol);
        out_str(stderr, "Nothing was extracted.\n");
        return EXIT_ERROR;
    }

    if (!o->quiet) {
        out_str(stdout, "Extracting from ");
        out_str(stdout, o->image);
        out_str(stdout, " to ");
        out_str(stdout, o->dest != NULL ? o->dest : "the current directory");
        fputc('\n', stdout);
    }

    interrupted = 0;
    signal(SIGINT, on_interrupt);
    vol_walk(&vol);
    ipath[0] = '\0';
    lv[0].ilen = 0;
    lv[0].olen = strlen(opath);
    lv[0].made = 1;
    lv[0].all = (unsigned char)o->all;
    for (i = 0; i < nsel; i++) {
        if (!sel[i].wild && sel[i].path[0] == '\0')
            lv[0].all = 1;      /* "\": the root */
    }
    dir_begin(&lv[0].dir, 0, 1);
    why = dir_unique(0);
    if (why != NULL) {
        not_extracted("", why);
        d = -1;
    }

    while (d >= 0 && !stop) {
        if (interrupted)
            break;
        r = dir_next(&vol, &lv[d].dir, &e, &why);
        if (r == 0) {
            d--;
            continue;
        }
        if (r < 0) {
            ipath[lv[d].ilen] = '\0';
            not_extracted(ipath, why);
            d--;
            continue;
        }
        if (!set_name((unsigned)d, e.name)) {
            ipath[lv[d].ilen] = '\0';
            fsimg_cluster = 0;
            not_extracted(ipath, "the paths in it are too long");
            d--;
            continue;
        }

        if (!(e.attr & 0x10)) {
            unsigned k;

            if (!lv[d].all && !asked_for(&e, lv[d].ilen))
                continue;
            if (!file_ok(&e))
                continue;
            k = make_dirs((unsigned)d, o);
            if (k != 0) {
                d = (int)k - 1;         /* nothing in it can be made */
                continue;
            }
            if (extract_file(&e, o) == FATAL)
                stop = 1;
            continue;
        }

        /* a directory: into it if anything in it is asked for */
        {
            int all = lv[d].all || asked_for(&e, lv[d].ilen);
            unsigned k;

            if (!all && !leads_to())
                continue;
            if (e.bad != NULL) {
                not_extracted(ipath, e.bad);
                continue;
            }
            if (d >= DIR_DEPTH) {
                fsimg_cluster = 0;
                not_extracted(ipath, "it is too deep to follow");
                continue;
            }
            why = dir_unique(e.first);
            if (why != NULL) {
                not_extracted(ipath, why);
                continue;
            }
            d++;
            lv[d].ilen = strlen(ipath);
            lv[d].olen = strlen(opath);
            lv[d].all = (unsigned char)all;
            lv[d].made = 0;
            dir_begin(&lv[d].dir, e.first, 1);
            /* a directory asked for is made, if empty too */
            if (all && (k = make_dirs((unsigned)d, o)) != 0)
                d = (int)k - 1;
        }
    }
    signal(SIGINT, SIG_DFL);
    vol_close(&vol);

    if (interrupted) {
        out_error("interrupted", (char *)NULL);
        stop = 1;
    }
    out_count("Files extracted:   ", files);
    out_count("Bytes extracted:   ", bytes);
    out_count("Directories made:  ", dirs_made);
    out_count("Not extracted:     ", failed);
    if (stop) {
        out_str(stderr, "The extraction was not finished.\n");
        return EXIT_ERROR;
    }
    if (failed != 0) {
        out_error("not everything asked for was extracted", (char *)NULL);
        return EXIT_ERROR;
    }
    return warned != 0 ? EXIT_ERROR : EXIT_OK;
}
