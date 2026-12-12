/*
 * test_extract.c - LIST, EXTRACT and INFO of image files, end to end:
 * fdimg_main() is called with a command line, on FAT12 images built
 * here entry by entry, so that every kind of damage can be made to
 * order; and its exit status, its output, the files it made and the
 * image (which must not change) are checked.  The pretend drives of
 * mockdisk.c count every call on them: these commands make none.
 */

#include <fcntl.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "fdimg.h"
#include "fat.h"
#include "geom.h"
#include "mkfat.h"
#include "mockdisk.h"
#include "mockfile.h"
#include "unit.h"

static char dir[64];
static char img[96];            /* dir/disk.img */
static char outdir[96];         /* dir/out */
static char out[65536];         /* what the last run wrote to stdout */
static char err[16384];         /* ... and to stderr */

/* ------------------------------------------------------------------ */
/* running FDIMG */

static void path(char *buf, const char *name)
{
    strcpy(buf, dir);
    strcat(buf, "/");
    strcat(buf, name);
}

static void slurp_text(const char *name, char *buf, size_t size)
{
    char p[128];
    FILE *fp;
    size_t n;

    path(p, name);
    fp = fopen(p, "r");
    n = fp != NULL ? fread(buf, 1, size - 1, fp) : 0;
    buf[n] = '\0';
    if (fp != NULL)
        fclose(fp);
}

/* Runs "fdimg ARGS..." (ended by a null pointer) and returns its exit
 * status. */
static int run(const char *first, ...)
{
    char *argv[80];
    char out_path[128], err_path[128];
    int argc = 0;
    int saved[2], fd, status;
    va_list ap;

    argv[argc++] = "fdimg";
    argv[argc] = (char *)first;
    va_start(ap, first);
    while (argv[argc] != NULL)
        argv[++argc] = va_arg(ap, char *);
    va_end(ap);

    path(out_path, "stdout");
    path(err_path, "stderr");
    fflush(stdout);
    fflush(stderr);
    for (fd = 0; fd < 2; fd++)
        saved[fd] = dup(fd + 1);
    if (freopen(out_path, "w", stdout) == NULL ||
        freopen(err_path, "w", stderr) == NULL)
        abort();

    status = fdimg_main(argc, argv);

    fflush(stdout);
    fflush(stderr);
    for (fd = 0; fd < 2; fd++) {
        dup2(saved[fd], fd + 1);
        close(saved[fd]);
    }
    slurp_text("stdout", out, sizeof out);
    slurp_text("stderr", err, sizeof err);
    return status;
}

static int has(const char *text, const char *what)
{
    return strstr(text, what) != NULL;
}

static int exists(const char *p)
{
    return access(p, F_OK) == 0;
}

static unsigned char *slurp(const char *p, size_t *len)
{
    FILE *fp = fopen(p, "rb");
    unsigned char *v;
    long size;

    *len = 0;
    if (fp == NULL)
        return NULL;
    fseek(fp, 0, SEEK_END);
    size = ftell(fp);
    fseek(fp, 0, SEEK_SET);
    v = malloc((size_t)size + 1);
    if (v == NULL || fread(v, 1, (size_t)size, fp) != (size_t)size)
        abort();
    fclose(fp);
    *len = (size_t)size;
    return v;
}

static void spit(const char *p, const unsigned char *v, size_t len)
{
    FILE *fp = fopen(p, "wb");

    if (fp == NULL || fwrite(v, 1, len, fp) != len)
        abort();
    fclose(fp);
}

static int file_is(const char *p, const unsigned char *v, size_t len)
{
    size_t got;
    unsigned char *f = slurp(p, &got);
    int same = f != NULL && got == len && (len == 0 || memcmp(f, v, len) == 0);

    free(f);
    return same;
}

/* outdir/name */
static const char *o_(const char *name)
{
    static char buf[4][256];
    static int n;
    char *p = buf[n++ & 3];

    strcpy(p, outdir);
    strcat(p, "/");
    strcat(p, name);
    return p;
}

static int is_dir(const char *p)
{
    struct stat st;

    return stat(p, &st) == 0 && S_ISDIR(st.st_mode);
}

/* Empties and removes a directory tree. */
static void rm_tree(const char *p)
{
    char cmd[300];

    snprintf(cmd, sizeof cmd, "chmod -R u+w '%s' 2>/dev/null; rm -rf '%s'",
             p, p);
    if (system(cmd) != 0)
        abort();
}

static void fresh_outdir(void)
{
    rm_tree(outdir);
    if (mkdir(outdir, 0777) != 0)
        abort();
}

/* The files in a directory tree, not counting directories. */
static int count_files(const char *p)
{
    char cmd[300];
    FILE *fp;
    int n = -1;

    snprintf(cmd, sizeof cmd, "find '%s' -type f | wc -l", p);
    fp = popen(cmd, "r");
    if (fp == NULL || fscanf(fp, "%d", &n) != 1)
        abort();
    pclose(fp);
    return n;
}

/* No ~FDInnn.$$$ is left anywhere in the tree. */
static int no_temp(const char *p)
{
    char cmd[300];
    FILE *fp;
    int n = -1;

    snprintf(cmd, sizeof cmd, "find '%s' -name '~FDI*' | wc -l", p);
    fp = popen(cmd, "r");
    if (fp == NULL || fscanf(fp, "%d", &n) != 1)
        abort();
    pclose(fp);
    return n == 0;
}

/* ------------------------------------------------------------------ */
/* building FAT12 filesystems */

/* DOS's layouts for the eight formats, in formats[] order */
static const struct layout layouts[FORMATS] = {
    { { 40, 1, 8 },  1, 1, 2, 64,  1, 0xFE },
    { { 40, 1, 9 },  1, 1, 2, 64,  2, 0xFC },
    { { 40, 2, 8 },  2, 1, 2, 112, 1, 0xFF },
    { { 40, 2, 9 },  2, 1, 2, 112, 2, 0xFD },
    { { 80, 2, 9 },  2, 1, 2, 112, 3, 0xF9 },
    { { 80, 2, 15 }, 1, 1, 2, 224, 7, 0xF9 },
    { { 80, 2, 18 }, 1, 1, 2, 224, 9, 0xF0 },
    { { 80, 2, 36 }, 2, 1, 2, 240, 9, 0xF0 },
};

/* 2001-02-03 04:05:06, as DOS packs it */
#define DATE ((21u << 9) | (2u << 5) | 3u)
#define TIME ((4u << 11) | (5u << 5) | 3u)

struct fs {
    struct layout l;
    unsigned char *v;
    unsigned next;              /* the next cluster to give out */
    size_t bytes;
};

static void fs_new(struct fs *f, const struct layout *l)
{
    f->l = *l;
    f->v = mkfat(l, NULL, 0);
    f->next = 2;
    f->bytes = (size_t)GEOMETRY_SECTORS(&l->geometry) * SECTOR;
}

static size_t cbytes(const struct fs *f)
{
    return (size_t)f->l.spc * SECTOR;
}

static unsigned char *cl(struct fs *f, unsigned n)
{
    return f->v + (size_t)layout_cluster(&f->l, n) * SECTOR;
}

/* Sets cluster n's entry in every copy of the FAT, or in one. */
static void fs_set(struct fs *f, unsigned n, unsigned value)
{
    unsigned copy;

    for (copy = 0; copy < f->l.fats; copy++)
        fat_set(f->v + (size_t)layout_fat(&f->l, copy) * SECTOR, n, value);
}

static void fs_set_copy(struct fs *f, unsigned copy, unsigned n,
                        unsigned value)
{
    fat_set(f->v + (size_t)layout_fat(&f->l, copy) * SECTOR, n, value);
}

static unsigned fs_get(struct fs *f, unsigned n)
{
    return fat12_entry(f->v + (size_t)layout_fat(&f->l, 0) * SECTOR, n);
}

/* n clusters from the next free one, with `gap` left free after each:
 * a chain, ended, in list.  Returns the first. */
static unsigned fs_take(struct fs *f, unsigned n, unsigned gap,
                        unsigned *list)
{
    unsigned i;

    for (i = 0; i < n; i++) {
        list[i] = f->next;
        f->next += 1 + gap;
    }
    for (i = 0; i + 1 < n; i++)
        fs_set(f, list[i], list[i + 1]);
    if (n > 0)
        fs_set(f, list[n - 1], 0xFFF);
    return n > 0 ? list[0] : 0;
}

/* A free entry of the directory at first (0 for the root). */
static unsigned char *fs_slot(struct fs *f, unsigned first)
{
    unsigned i;

    if (first == 0) {
        unsigned char *root = f->v + (size_t)(f->l.reserved +
                                              f->l.fats * f->l.fat_sectors) *
                                     SECTOR;

        for (i = 0; i < f->l.root_entries; i++) {
            if (root[i * 32] == 0)
                return root + i * 32;
        }
        abort();
    }
    for (;;) {
        unsigned char *c = cl(f, first);

        for (i = 0; i < cbytes(f) / 32; i++) {
            if (c[i * 32] == 0)
                return c + i * 32;
        }
        first = fs_get(f, first);
        if (first >= 0xFF8)
            abort();
    }
}

static unsigned char *fs_put(struct fs *f, unsigned parent, const char *raw,
                             unsigned char attr, unsigned first,
                             unsigned long size)
{
    unsigned char *e = fs_slot(f, parent);

    memset(e, 0, 32);
    memcpy(e, raw, 11);
    e[11] = attr;
    put16(e + 22, TIME);
    put16(e + 24, DATE);
    put16(e + 26, first);
    put16(e + 28, (unsigned)(size & 0xFFFF));
    put16(e + 30, (unsigned)(size >> 16));
    return e;
}

/* Bytes that differ from file to file and from offset to offset. */
static unsigned char *data(unsigned long size, unsigned seed)
{
    unsigned char *v = malloc(size + 1);
    unsigned long i;
    unsigned x = seed * 2654435761u + 1;

    if (v == NULL)
        abort();
    for (i = 0; i < size; i++) {
        x = x * 1103515245u + 12345u;
        v[i] = (unsigned char)(x >> 16);
    }
    return v;
}

/* A file of `size` bytes of data(size, seed), its clusters `gap` apart.
 * Returns its first cluster. */
static unsigned fs_file(struct fs *f, unsigned parent, const char *raw,
                        unsigned long size, unsigned seed, unsigned gap)
{
    static unsigned list[6000];
    unsigned n = (unsigned)((size + cbytes(f) - 1) / cbytes(f));
    unsigned first = fs_take(f, n, gap, list);
    unsigned char *v = data(size, seed);
    unsigned i;

    for (i = 0; i < n; i++) {
        size_t at = (size_t)i * cbytes(f);
        size_t len = size - at < cbytes(f) ? size - at : cbytes(f);

        memcpy(cl(f, list[i]), v + at, len);
    }
    free(v);
    fs_put(f, parent, raw, 0x20, first, size);
    return first;
}

/* A directory of n clusters, with its . and .. entries.  Returns its
 * first cluster. */
static unsigned fs_dir(struct fs *f, unsigned parent, const char *raw,
                       unsigned n)
{
    unsigned list[8];
    unsigned first = fs_take(f, n, 0, list);
    unsigned i;

    for (i = 0; i < n; i++)
        memset(cl(f, list[i]), 0, cbytes(f));
    fs_put(f, first, ".          ", 0x10, first, 0);
    fs_put(f, first, "..         ", 0x10, parent, 0);
    fs_put(f, parent, raw, 0x10, first, 0);
    return first;
}

static void fs_save(struct fs *f)
{
    spit(img, f->v, f->bytes);
}

static void fs_free(struct fs *f)
{
    free(f->v);
}

/* Whether the image file is still what was built. */
static int image_unchanged(struct fs *f)
{
    return file_is(img, f->v, f->bytes);
}

/* Whether path holds the bytes of data(size, seed). */
static int holds(const char *p, unsigned long size, unsigned seed)
{
    unsigned char *v = data(size, seed);
    int same = file_is(p, v, size);

    free(v);
    return same;
}

/* Whether path has the time TIME on DATE, local time. */
static int dated(const char *p)
{
    struct stat st;
    struct tm tm = { 0 };

    tm.tm_year = 101;
    tm.tm_mon = 1;
    tm.tm_mday = 3;
    tm.tm_hour = 4;
    tm.tm_min = 5;
    tm.tm_sec = 6;
    tm.tm_isdst = -1;
    return stat(p, &st) == 0 && st.st_mtime == mktime(&tm);
}

/* The standard tree, on any layout:
 *
 *   README.TXT     3 clusters and a bit, contiguous
 *   EMPTY.DAT      0 bytes
 *   FRAG.BIN       5 clusters, each one apart from the next
 *   EXACT          exactly 2 clusters, no extension
 *   GAMES\         a directory of 2 clusters
 *     FOO.EXE
 *     BAR.EXE      fragmented
 *     SAVE\        empty
 *     DEEP\
 *       X.TXT
 *   NOTHING\       empty
 *   (a deleted file, a long name's entry and a volume label too)
 */
#define S_README(f) (3 * cbytes(f) + 100)
#define S_FRAG(f)   (5 * cbytes(f) - 7)
#define S_EXACT(f)  (2 * cbytes(f))
#define S_FOO 1234UL
#define S_BAR(f)    (3 * cbytes(f) + 1)
#define S_X 1UL

static void fs_standard(struct fs *f, const struct layout *l)
{
    unsigned games, deep;
    unsigned char *e;

    fs_new(f, l);
    e = fs_put(f, 0, "MY DISK    ", 0x08, 0, 0);
    (void)e;
    fs_file(f, 0, "README  TXT", S_README(f), 1, 0);
    fs_put(f, 0, "EMPTY   DAT", 0x20, 0, 0);
    e = fs_put(f, 0, "\x41\x66\0o\0o\0.\0\x0f\0", 0x0F, 0, 0);    /* LFN */
    fs_file(f, 0, "FRAG    BIN", S_FRAG(f), 2, 1);
    e = fs_put(f, 0, "GONE    TXT", 0x20, 0, 0);
    e[0] = 0xE5;                                    /* deleted */
    fs_file(f, 0, "EXACT      ", S_EXACT(f), 3, 0);
    games = fs_dir(f, 0, "GAMES      ", 2);
    fs_file(f, games, "FOO     EXE", S_FOO, 4, 0);
    fs_file(f, games, "BAR     EXE", S_BAR(f), 5, 2);
    fs_dir(f, games, "SAVE       ", 1);
    deep = fs_dir(f, games, "DEEP       ", 1);
    fs_file(f, deep, "X       TXT", S_X, 6, 0);
    fs_dir(f, 0, "NOTHING    ", 1);
}

/* The whole standard tree is in outdir. */
static int standard_extracted(struct fs *f)
{
    return holds(o_("README.TXT"), S_README(f), 1) &&
           file_is(o_("EMPTY.DAT"), NULL, 0) &&
           holds(o_("FRAG.BIN"), S_FRAG(f), 2) &&
           holds(o_("EXACT"), S_EXACT(f), 3) &&
           holds(o_("GAMES/FOO.EXE"), S_FOO, 4) &&
           holds(o_("GAMES/BAR.EXE"), S_BAR(f), 5) &&
           is_dir(o_("GAMES/SAVE")) &&
           holds(o_("GAMES/DEEP/X.TXT"), S_X, 6) &&
           is_dir(o_("NOTHING")) &&
           count_files(outdir) == 7;
}

/* ------------------------------------------------------------------ */

/* Every format: INFO, LIST, LIST --recursive and EXTRACT --all, none
 * of which touches a drive or changes the image. */
static void test_formats(void)
{
    int i;

    for (i = 0; i < FORMATS; i++) {
        struct fs f;
        char line[128];

        fs_standard(&f, &layouts[i]);
        fs_save(&f);
        mock_reset();

        CHECK(run("info", img, NULL) == EXIT_OK);
        snprintf(line, sizeof line, "Disk          %s (", formats[i].name);
        CHECK(has(out, line));
        CHECK(has(out, "Filesystem    FAT12, "));
        CHECK(has(out, "FAT copies    the same\n"));
        CHECK(has(out, "Volume label  MY DISK\n"));
        CHECK(has(out, "OEM name      FDIMG16 \n"));

        CHECK(run("list", img, NULL) == EXIT_OK);
        CHECK(has(out, "Volume label  MY DISK\nDirectory     \\\n"));
        snprintf(line, sizeof line, "2001-02-03 04:05:06  ----A%10lu  "
                 "README.TXT\n", (unsigned long)S_README(&f));
        CHECK(has(out, line));
        CHECK(has(out, "2001-02-03 04:05:06  ----A         0  EMPTY.DAT\n"));
        CHECK(has(out, "2001-02-03 04:05:06  D----     <DIR>  GAMES\n"));
        CHECK(!has(out, "FOO.EXE") && !has(out, "GONE") &&
              !has(out, "MY DISK  "));
        CHECK(has(out, "Files         4, "));
        CHECK(has(out, "Directories   2\n"));
        CHECK(err[0] == '\0');

        CHECK(run("list", img, "--recursive", NULL) == EXIT_OK);
        CHECK(has(out, "  GAMES\\FOO.EXE\n"));
        CHECK(has(out, "  D----     <DIR>  GAMES\\SAVE\n"));
        CHECK(has(out, "  GAMES\\DEEP\\X.TXT\n"));
        CHECK(has(out, "Files         7, "));
        CHECK(has(out, "Directories   4\n"));

        CHECK(run("list", img, "games", NULL) == EXIT_OK);
        CHECK(has(out, "Directory     \\GAMES\n"));
        CHECK(has(out, "  FOO.EXE\n") && has(out, "  DEEP\n"));
        CHECK(!has(out, "README"));

        fresh_outdir();
        CHECK(run("extract", img, "--all", "-C", outdir, NULL) == EXIT_OK);
        CHECK(standard_extracted(&f));
        CHECK(dated(o_("README.TXT")) && dated(o_("GAMES/DEEP/X.TXT")) &&
              dated(o_("EMPTY.DAT")));
        CHECK(has(out, "Files extracted:          7\n"));
        CHECK(has(out, "Directories made:         4\n"));
        CHECK(has(out, "Not extracted:            0\n"));
        CHECK(has(out, "\nGAMES\\DEEP\\X.TXT\n"));
        CHECK(no_temp(outdir));

        CHECK(image_unchanged(&f));
        CHECK(mock.bios_calls == 0);
        fs_free(&f);
    }
}

/* Clusters larger than FDIMG's buffer, and a file of many of them. */
static void test_large_clusters(void)
{
    static const struct layout big = { { 80, 2, 18 }, 32, 1, 2, 224, 1, 0xF0 };
    struct fs f;

    fs_new(&f, &big);
    fs_file(&f, 0, "BIG     BIN", 3 * cbytes(&f) + 5, 7, 0);
    fs_file(&f, 0, "FRAG    BIN", 2 * cbytes(&f), 8, 1);
    fs_save(&f);
    mock_reset();
    fresh_outdir();
    CHECK(run("extract", img, "--all", "-C", outdir, "-q", NULL) == EXIT_OK);
    CHECK(holds(o_("BIG.BIN"), 3 * cbytes(&f) + 5, 7));
    CHECK(holds(o_("FRAG.BIN"), 2 * cbytes(&f), 8));
    CHECK(!has(out, "BIG.BIN"));        /* --quiet */
    CHECK(has(out, "Files extracted:          2\n"));
    CHECK(image_unchanged(&f));
    fs_free(&f);
}

/* Names, wildcards and directories on the command line. */
static void test_selectors(void)
{
    struct fs f;
    char cwd[256];

    fs_standard(&f, &layouts[6]);
    fs_save(&f);
    mock_reset();

    /* one file in a directory: the directory is made for it, empty of
     * anything else */
    fresh_outdir();
    CHECK(run("extract", img, "games\\deep/x.txt", "-C", outdir, NULL) ==
          EXIT_OK);
    CHECK(holds(o_("GAMES/DEEP/X.TXT"), S_X, 6));
    CHECK(count_files(outdir) == 1 && !exists(o_("GAMES/SAVE")));
    CHECK(has(out, "Directories made:         2\n"));

    /* a wildcard: the files of one directory, none of its directories */
    fresh_outdir();
    CHECK(run("extract", img, "*.*", "-C", outdir, NULL) == EXIT_OK);
    CHECK(holds(o_("README.TXT"), S_README(&f), 1));
    CHECK(holds(o_("EXACT"), S_EXACT(&f), 3));
    CHECK(count_files(outdir) == 4 && !exists(o_("GAMES")) &&
          !exists(o_("NOTHING")));

    /* "*" is a name with no extension, as in DOS */
    fresh_outdir();
    CHECK(run("extract", img, "*", "-C", outdir, NULL) == EXIT_OK);
    CHECK(count_files(outdir) == 1 && exists(o_("EXACT")));

    fresh_outdir();
    CHECK(run("extract", img, "\\GAMES\\?A?.EXE", "R*.T?T", "-C", outdir,
              NULL) == EXIT_OK);
    CHECK(count_files(outdir) == 2 && exists(o_("GAMES/BAR.EXE")) &&
          exists(o_("README.TXT")));

    /* a directory: everything in it, empty directories too */
    fresh_outdir();
    CHECK(run("extract", img, "GAMES", "-C", outdir, NULL) == EXIT_OK);
    CHECK(count_files(outdir) == 3 && is_dir(o_("GAMES/SAVE")) &&
          holds(o_("GAMES/DEEP/X.TXT"), S_X, 6) && !exists(o_("README.TXT")));
    fresh_outdir();
    CHECK(run("extract", img, "nothing", "-C", outdir, NULL) == EXIT_OK);
    CHECK(is_dir(o_("NOTHING")) && count_files(outdir) == 0);
    fresh_outdir();
    CHECK(run("extract", img, "\\", "-C", outdir, NULL) == EXIT_OK);
    CHECK(standard_extracted(&f));

    /* asked for twice: extracted once */
    fresh_outdir();
    CHECK(run("extract", img, "README.TXT", "*.TXT", "readme.txt", "-C",
              outdir, NULL) == EXIT_OK);
    CHECK(count_files(outdir) == 1);
    CHECK(has(out, "Files extracted:          1\n"));
    fresh_outdir();
    CHECK(run("extract", img, "GAMES", "GAMES\\FOO.EXE", "games\\*.*", "-C",
              outdir, NULL) == EXIT_OK);
    CHECK(count_files(outdir) == 3);

    /* into the current directory, with no -C */
    fresh_outdir();
    if (getcwd(cwd, sizeof cwd) == NULL || chdir(outdir) != 0)
        abort();
    CHECK(run("EXTRACT", img, "EXACT", NULL) == EXIT_OK);
    CHECK(has(out, "to the current directory"));
    if (chdir(cwd) != 0)
        abort();
    CHECK(holds(o_("EXACT"), S_EXACT(&f), 3));

    /* -C with a slash after it */
    fresh_outdir();
    {
        char slashed[128];

        strcpy(slashed, outdir);
        strcat(slashed, "/");
        CHECK(run("extract", img, "EXACT", "-c", slashed, NULL) == EXIT_OK);
        CHECK(holds(o_("EXACT"), S_EXACT(&f), 3));
        CHECK(run("extract", img, "EMPTY.DAT", "--directory=x", NULL) ==
              EXIT_ERROR);
        CHECK(has(err, "x is not a directory"));
    }

    /* what is not there: nothing at all is extracted */
    fresh_outdir();
    CHECK(run("extract", img, "README.TXT", "NOSUCH.TXT", "-C", outdir,
              NULL) == EXIT_ERROR);
    CHECK(has(err, "NOSUCH.TXT is not in "));
    CHECK(has(err, "Nothing was extracted."));
    CHECK(count_files(outdir) == 0);
    CHECK(run("extract", img, "*.XYZ", "-C", outdir, NULL) == EXIT_ERROR);
    CHECK(has(err, "no file matches *.XYZ in "));
    CHECK(run("extract", img, "GAMES\\SAVE\\*.*", "-C", outdir, NULL) ==
          EXIT_ERROR);
    CHECK(run("extract", img, "NOSUCH\\*.*", "-C", outdir, NULL) ==
          EXIT_ERROR);
    CHECK(run("extract", img, "README.TXT\\X", "-C", outdir, NULL) ==
          EXIT_ERROR);
    CHECK(run("extract", img, "SAVE", "-C", outdir, NULL) == EXIT_ERROR);
    CHECK(count_files(outdir) == 0 && !exists(o_("GAMES")));
    /* a -C that is not there, or not a directory */
    CHECK(run("extract", img, "--all", "-C", o_("none"), NULL) == EXIT_ERROR);
    CHECK(has(err, "is not a directory"));
    CHECK(run("extract", img, "--all", "-C", img, NULL) == EXIT_ERROR);
    CHECK(run("list", img, "NOSUCH", NULL) == EXIT_ERROR);
    CHECK(has(err, "NOSUCH is not in "));
    CHECK(run("list", img, "README.TXT", NULL) == EXIT_ERROR);
    CHECK(has(err, "README.TXT is not a directory in "));
    CHECK(count_files(outdir) == 0);

    CHECK(image_unchanged(&f));
    CHECK(mock.bios_calls == 0);
    fs_free(&f);
}

/* Files that are there already. */
static void test_existing(void)
{
    struct fs f;
    unsigned char old[] = "old";
    char aside[256];

    fs_standard(&f, &layouts[6]);
    fs_save(&f);
    mock_reset();

    fresh_outdir();
    spit(o_("README.TXT"), old, 3);
    CHECK(run("extract", img, "--all", "-C", outdir, NULL) == EXIT_ERROR);
    CHECK(has(err, "README.TXT exists; give --overwrite to replace it"));
    CHECK(file_is(o_("README.TXT"), old, 3));
    CHECK(holds(o_("GAMES/DEEP/X.TXT"), S_X, 6));      /* the rest are */
    CHECK(has(out, "Files extracted:          6\n"));
    CHECK(has(out, "Not extracted:            1\n"));
    CHECK(has(err, "not everything asked for was extracted"));
    CHECK(no_temp(outdir));

    /* --overwrite replaces it, and the directories made are merged */
    CHECK(run("extract", img, "--all", "-C", outdir, "--overwrite", NULL) ==
          EXIT_OK);
    CHECK(standard_extracted(&f));
    CHECK(has(out, "Directories made:         0\n"));
    CHECK(no_temp(outdir));

    /* not a read-only file, though, nor a directory in the way */
    chmod(o_("README.TXT"), 0444);
    CHECK(run("extract", img, "README.TXT", "-C", outdir, "--overwrite",
              NULL) == EXIT_ERROR);
    CHECK(has(err, "is read-only, hidden or system, and is not replaced"));
    chmod(o_("README.TXT"), 0644);
    rm_tree(o_("EXACT"));
    mkdir(o_("EXACT"), 0777);
    CHECK(run("extract", img, "EXACT", "-C", outdir, "--overwrite", NULL) ==
          EXIT_ERROR);
    CHECK(has(err, "cannot extract EXACT: a directory has its name"));
    CHECK(is_dir(o_("EXACT")));
    /* a file where a directory goes: nothing in that directory */
    rm_tree(o_("GAMES"));
    spit(o_("GAMES"), old, 3);
    CHECK(run("extract", img, "GAMES", "-C", outdir, NULL) == EXIT_ERROR);
    CHECK(has(err, "cannot extract GAMES: a file has the name its directory "
                   "needs"));
    CHECK(file_is(o_("GAMES"), old, 3));
    CHECK(has(out, "Not extracted:            1\n"));
    CHECK(run("extract", img, "GAMES\\DEEP\\X.TXT", "GAMES\\FOO.EXE", "-C",
              outdir, NULL) == EXIT_ERROR);
    CHECK(has(out, "Not extracted:            1\n"));

    /* the image itself, under the name of a file in it */
    fresh_outdir();
    path(aside, "README.TXT");
    rename(img, aside);
    CHECK(run("extract", aside, "README.TXT", "-C", dir, "--overwrite",
              NULL) == EXIT_ERROR);
    CHECK(has(err, "is the image being read, and is not replaced"));
    CHECK(file_is(aside, f.v, f.bytes));
    /* where DOS cannot say whether it is, it is not replaced either */
    mock.truename_fails = 1;
    CHECK(run("extract", aside, "README.TXT", "-C", dir, "--overwrite",
              NULL) == EXIT_ERROR);
    CHECK(has(err, "cannot tell whether it is the image being read"));
    CHECK(file_is(aside, f.v, f.bytes));
    mock.truename_fails = 0;
    rename(aside, img);
    CHECK(no_temp(dir));

    CHECK(image_unchanged(&f));
    CHECK(mock.bios_calls == 0);
    fs_free(&f);
}

/* Attributes: read-only, hidden and system are given to the file, and
 * the archive bit is as the entry has it. */
static void test_attributes(void)
{
    struct fs f;
    unsigned char *e;
    struct stat st;

    fs_new(&f, &layouts[6]);
    fs_file(&f, 0, "RO      TXT", 10, 1, 0);
    e = fs_slot(&f, 0) - 32;
    e[11] = 0x01 | 0x02 | 0x04 | 0x20;
    fs_file(&f, 0, "PLAIN   TXT", 10, 2, 0);
    e = fs_slot(&f, 0) - 32;
    e[11] = 0x00;
    fs_save(&f);
    mock_reset();
    mockfile_reset();
    fresh_outdir();

    CHECK(run("list", img, NULL) == EXIT_OK);
    CHECK(has(out, "  -RHSA        10  RO.TXT\n"));
    CHECK(has(out, "  -----        10  PLAIN.TXT\n"));
    CHECK(run("extract", img, "RO.TXT", "-C", outdir, NULL) == EXIT_OK);
    CHECK(mockfile.attr_sets == 1 && mockfile.last_attr == 0x27);
    CHECK(stat(o_("RO.TXT"), &st) == 0 && (st.st_mode & 0222) == 0);
    CHECK(run("extract", img, "PLAIN.TXT", "-C", outdir, NULL) == EXIT_OK);
    CHECK(mockfile.attr_sets == 2 && mockfile.last_attr == 0x00);
    CHECK(dated(o_("PLAIN.TXT")));

    /* when they cannot be set, the file is there and it is said */
    rm_tree(o_("PLAIN.TXT"));
    mockfile.set_attr.nth = 1;
    CHECK(run("extract", img, "PLAIN.TXT", "-C", outdir, NULL) == EXIT_ERROR);
    CHECK(has(err, "extracted PLAIN.TXT, but its attributes could not be "
                   "set"));
    CHECK(holds(o_("PLAIN.TXT"), 10, 2));
    CHECK(has(out, "Not extracted:            0\n"));
    rm_tree(o_("PLAIN.TXT"));
    mockfile.set_time.nth = 1;
    CHECK(run("extract", img, "PLAIN.TXT", "-C", outdir, NULL) == EXIT_ERROR);
    CHECK(has(err, "but its date and time could not be set"));
    CHECK(holds(o_("PLAIN.TXT"), 10, 2));
    mockfile_reset();
    fs_free(&f);
}

/* What is wrong with a file is reported, the file is not extracted,
 * and the rest are. */
struct damage {
    const char *name;           /* what LIST shows */
    const char *why;
};

static void check_damaged(struct fs *f, const struct damage *d, unsigned n,
                          int good_files)
{
    unsigned i;

    fs_save(f);
    mock_reset();
    CHECK(run("list", img, "-r", NULL) == EXIT_ERROR);
    for (i = 0; i < n; i++) {
        char line[200];

        snprintf(line, sizeof line, "%s: %s", d[i].name, d[i].why);
        if (!has(err, line))
            printf("  list: missing '%s' in:\n%s", line, err);
        CHECK(has(err, line));
    }
    CHECK(has(out, "Damaged       "));
    CHECK(has(out, "GOOD.TXT\n"));

    fresh_outdir();
    CHECK(run("extract", img, "--all", "-C", outdir, NULL) == EXIT_ERROR);
    for (i = 0; i < n; i++) {
        char line[200];

        snprintf(line, sizeof line, "cannot extract %s: %s", d[i].name,
                 d[i].why);
        if (!has(err, line))
            printf("  extract: missing '%s' in:\n%s", line, err);
        CHECK(has(err, line));
    }
    CHECK(holds(o_("GOOD.TXT"), 100, 9));
    CHECK(count_files(outdir) == good_files);
    CHECK(no_temp(outdir));
    CHECK(image_unchanged(f));
    CHECK(mock.bios_calls == 0);
}

static void test_damaged_files(void)
{
    struct fs f;
    unsigned list[8];
    unsigned c;
    unsigned char *e;

    /* chains that are not the file's */
    fs_new(&f, &layouts[6]);
    fs_file(&f, 0, "GOOD    TXT", 100, 9, 0);
    c = fs_file(&f, 0, "SHORT   TXT", 3 * SECTOR, 1, 0);
    fs_set(&f, c + 1, 0xFFF);                       /* ends after 2 */
    c = fs_file(&f, 0, "LONG    TXT", 2 * SECTOR, 2, 0);
    fs_set(&f, c + 1, f.next);                      /* goes on */
    fs_set(&f, f.next++, 0xFFF);
    c = fs_file(&f, 0, "FREE    TXT", 3 * SECTOR, 3, 0);
    fs_set(&f, c + 1, 0);
    c = fs_file(&f, 0, "BAD     TXT", 3 * SECTOR, 4, 0);
    fs_set(&f, c + 1, 0xFF7);
    c = fs_file(&f, 0, "RESERVEDTXT", 3 * SECTOR, 5, 0);
    fs_set(&f, c + 1, 0xFF2);
    c = fs_file(&f, 0, "OFF     TXT", 3 * SECTOR, 6, 0);
    fs_set(&f, c, 3000);                            /* no such cluster */
    c = fs_file(&f, 0, "LOOP    TXT", 4 * SECTOR, 7, 0);
    fs_set(&f, c + 1, c);
    c = fs_file(&f, 0, "ONE     TXT", 1, 8, 0);
    fs_set(&f, c, 1);                               /* cluster 1 */
    e = fs_put(&f, 0, "ZERO    TXT", 0x20, fs_take(&f, 1, 0, list), 0);
    e = fs_put(&f, 0, "NOWHERE TXT", 0x20, 0, 10);
    e = fs_put(&f, 0, "FAR     TXT", 0x20, 4000, 10);
    e = fs_put(&f, 0, "HUGE    TXT", 0x20, fs_take(&f, 1, 0, list),
               3000000UL);
    (void)e;
    {
        static const struct damage d[] = {
            { "SHORT.TXT", "its chain ends before its size" },
            { "LONG.TXT", "its chain is longer than its size" },
            { "FREE.TXT", "the FAT marks a cluster of it free" },
            { "BAD.TXT", "the FAT marks a cluster of it bad" },
            { "RESERVED.TXT", "the FAT marks a cluster of it reserved" },
            { "OFF.TXT", "its chain leads off the volume" },
            { "LOOP.TXT", "its chain is longer than its size" },
            { "ONE.TXT", "its chain leads off the volume" },
            { "ZERO.TXT", "it is empty, and yet has a cluster" },
            { "NOWHERE.TXT", "its first cluster is not on the volume" },
            { "FAR.TXT", "its first cluster is not on the volume" },
            { "HUGE.TXT", "it is larger than the volume" },
        };

        check_damaged(&f, d, sizeof d / sizeof d[0], 1);
        CHECK(has(err, "FREE.TXT: the FAT marks a cluster of it free "
                       "(cluster "));
        CHECK(has(out, "Not extracted:           12\n"));
        CHECK(run("list", img, NULL) == EXIT_ERROR);
        CHECK(has(out, "  SHORT.TXT  (its chain ends before its size)\n"));
    }
    fs_free(&f);

    /* names that DOS cannot have, or that are devices' */
    fs_new(&f, &layouts[6]);
    fs_file(&f, 0, "GOOD    TXT", 100, 9, 0);
    fs_file(&f, 0, "lower   txt", 10, 1, 0);
    fs_file(&f, 0, "CON     TXT", 10, 2, 0);
    fs_file(&f, 0, "LPT1       ", 10, 3, 0);
    fs_file(&f, 0, "A B     TXT", 10, 4, 0);
    fs_file(&f, 0, "BELL\a   TXT", 10, 5, 0);
    fs_file(&f, 0, "A*      TXT", 10, 6, 0);
    fs_file(&f, 0, "..      TXT", 10, 7, 0);
    fs_file(&f, 0, "        TXT", 10, 8, 0);
    /* valid names, listed, but not extracted: their case is the code
     * page's, so two of them may be one file's to DOS */
    fs_file(&f, 0, "\x05" "E5     TXT", 10, 10, 0);     /* E5h */
    fs_file(&f, 0, "\x8E" "NDERUNGTXT", 10, 11, 0);
    fs_file(&f, 0, "\x81" "       TXT", 10, 13, 0);     /* u umlaut, */
    fs_file(&f, 0, "\x9A" "       TXT", 10, 14, 0);     /* and upper */
    fs_dir(&f, 0, "\x84" "DIR       ", 1);
    fs_file(&f, 0, "COM0       ", 10, 12, 0);           /* no device */
    {
        static const struct damage d[] = {
            { "lower.txt", "its name is not one DOS allows" },
            { "CON.TXT", "its name is a DOS device's" },
            { "LPT1", "its name is a DOS device's" },
            { "A B.TXT", "its name is not one DOS allows" },
            { "BELL?.TXT", "its name is not one DOS allows" },
            { "A*.TXT", "its name is not one DOS allows" },
            { "...TXT", "its name is not one DOS allows" },
            { ".TXT", "it has no name" },
        };

        check_damaged(&f, d, sizeof d / sizeof d[0], 2);
        CHECK(holds(o_("COM0"), 10, 12));
        CHECK(has(err, "cannot extract \xE5" "E5.TXT: its name has a "
                       "character beyond ASCII"));
        CHECK(has(err, "cannot extract \x8E" "NDERUNG.TXT: its name has a "
                       "character beyond ASCII"));
        CHECK(has(err, "cannot extract \x84" "DIR: its name has a "
                       "character beyond ASCII"));
        CHECK(!exists(o_("\x84" "DIR")));
        /* --overwrite or not, neither of two such names replaces the
         * other */
        CHECK(run("extract", img, "\x81.TXT", "\x9A.TXT", "-C", outdir,
                  "--overwrite", NULL) == EXIT_ERROR);
        CHECK(has(out, "Files extracted:          0\n"));
        CHECK(has(out, "Not extracted:            2\n"));
        CHECK(count_files(outdir) == 2);
        /* LIST shows them, and finds nothing wrong with them */
        CHECK(run("list", img, "\x8E" "nderung.txt", NULL) == EXIT_ERROR);
        CHECK(has(err, "is not a directory"));
        CHECK(run("list", img, NULL) == EXIT_ERROR);
        CHECK(has(out, "  \x8E" "NDERUNG.TXT\n"));
        CHECK(!has(err, "NDERUNG"));
    }
    fs_free(&f);
}

/* Fills the rest of a directory's first cluster with deleted entries,
 * so that it is read on into its second. */
static void fill_deleted(struct fs *f, unsigned first)
{
    unsigned i;

    for (i = 2; i < cbytes(f) / 32; i++)
        fs_put(f, first, "DELETED    ", 0x20, 0, 0)[0] = 0xE5;
}

static void test_damaged_dirs(void)
{
    struct fs f;
    unsigned a, b, c;

    /* a directory whose chain is broken, one that loops, one that is
     * another's, one that points nowhere, and one with a name twice */
    fs_new(&f, &layouts[6]);
    fs_file(&f, 0, "GOOD    TXT", 100, 9, 0);
    a = fs_dir(&f, 0, "BROKEN     ", 2);
    fill_deleted(&f, a);
    fs_set(&f, a, 0);
    b = fs_dir(&f, 0, "LOOP       ", 1);
    fill_deleted(&f, b);
    fs_set(&f, b, b);
    c = fs_dir(&f, 0, "PARENT     ", 1);
    fs_dir(&f, c, "CHILD      ", 1);
    fs_put(&f, c, "BACK       ", 0x10, c, 0);           /* itself */
    fs_put(&f, 0, "NOWHERE    ", 0x10, 0, 0);
    a = fs_dir(&f, 0, "TWICE      ", 1);
    fs_file(&f, a, "SAME    TXT", 10, 1, 0);
    fs_file(&f, a, "SAME    TXT", 10, 2, 0);
    {
        static const struct damage d[] = {
            { "BROKEN", "the FAT marks a cluster of it free" },
            { "LOOP", "its chain goes round in a loop" },
            { "PARENT\\BACK", "its chain goes round in a loop" },
            { "NOWHERE", "its first cluster is not on the volume" },
            { "TWICE", "two of its entries have the same name" },
        };

        check_damaged(&f, d, sizeof d / sizeof d[0], 1);
        CHECK(!exists(o_("TWICE")));
        CHECK(is_dir(o_("PARENT/CHILD")));
        /* a name twice is not looked through, or taken for either */
        CHECK(run("list", img, "twice", NULL) == EXIT_ERROR);
        CHECK(has(err, "twice: two of its entries have the same name"));
        CHECK(run("extract", img, "TWICE\\SAME.TXT", "-C", outdir, NULL) ==
              EXIT_ERROR);
        CHECK(has(err, "two entries of its directory have its name"));
        CHECK(has(err, "Nothing was extracted."));
        CHECK(run("list", img, "nowhere", NULL) == EXIT_ERROR);
        CHECK(has(err, "cannot list nowhere: its first cluster is not on "
                       "the volume"));
        CHECK(run("list", img, "-r", NULL) == EXIT_ERROR);
        CHECK(has(out, "Cannot list   BROKEN: the FAT marks a cluster of "
                       "it free"));
    }
    fs_free(&f);

    /* the FAT's copies disagree: only about clusters no file uses, and
     * about one a file uses */
    fs_new(&f, &layouts[6]);
    fs_file(&f, 0, "GOOD    TXT", 100, 9, 0);
    a = fs_file(&f, 0, "DIFFER  TXT", 3 * SECTOR, 1, 0);
    fs_set_copy(&f, 1, a + 1, a + 7);
    fs_set_copy(&f, 1, 2000, 0xFFF);                /* free in the first */
    fs_set_copy(&f, 1, 2001, 0xFF7);
    {
        static const struct damage d[] = {
            { "DIFFER.TXT", "the copies of the FAT disagree about a cluster "
                            "of it" },
        };

        check_damaged(&f, d, 1, 1);
        CHECK(run("info", img, NULL) == EXIT_OK);
        CHECK(has(out, "FAT copies    different for 3 clusters, which no "
                       "file is read through\n"));
    }
    fs_free(&f);

    /* deeper than DOS's paths, and longer */
    fs_new(&f, &layouts[6]);
    fs_file(&f, 0, "GOOD    TXT", 100, 9, 0);
    a = 0;
    for (c = 0; c < 33; c++)            /* one more than FDIMG follows */
        a = fs_dir(&f, a, "D          ", 1);
    fs_file(&f, a, "BOTTOM  TXT", 10, 1, 0);
    a = 0;
    for (c = 0; c < 14; c++)
        a = fs_dir(&f, a, "LONGNAMEEXT", 1);
    fs_file(&f, a, "BOTTOM  TXT", 10, 1, 0);
    fs_save(&f);
    mock_reset();
    CHECK(run("list", img, "-r", NULL) == EXIT_ERROR);
    CHECK(has(err, "it is too deep to follow"));
    CHECK(has(err, "the paths in it are too long"));
    fresh_outdir();
    CHECK(run("extract", img, "--all", "-C", outdir, NULL) == EXIT_ERROR);
    CHECK(has(err, "too deep to follow"));
    CHECK(holds(o_("GOOD.TXT"), 100, 9));
    CHECK(image_unchanged(&f));
    fs_free(&f);
}

/* A directory's whole chain is checked, not only as far as its entries
 * go: an end marker in its first entry does not end the check. */
static void test_dir_chains(void)
{
    struct fs f;
    unsigned list[4], c;

    fs_new(&f, &layouts[6]);
    fs_file(&f, 0, "GOOD    TXT", 100, 9, 0);
    /* empty, with not even . and .., and a first cluster that is not
     * the directory's */
    c = fs_take(&f, 1, 0, list);
    memset(cl(&f, c), 0, SECTOR);
    fs_set(&f, c, 0);
    fs_put(&f, 0, "FREE       ", 0x10, c, 0);
    c = fs_take(&f, 1, 0, list);
    memset(cl(&f, c), 0, SECTOR);
    fs_set(&f, c, 0xFF7);
    fs_put(&f, 0, "BAD        ", 0x10, c, 0);
    c = fs_take(&f, 1, 0, list);
    memset(cl(&f, c), 0, SECTOR);
    fs_set(&f, c, 0xFF3);
    fs_put(&f, 0, "RESERVED   ", 0x10, c, 0);
    /* two clusters, its entries in the first: the copies disagree
     * about the last; and one whose second loops */
    c = fs_dir(&f, 0, "DIFFER     ", 2);
    fs_set_copy(&f, 1, c + 1, 0xFF8);
    c = fs_dir(&f, 0, "LOOP       ", 2);
    fs_set(&f, c + 1, c + 1);
    /* and one whose second cluster, after its entries, is another
     * directory's */
    c = fs_dir(&f, 0, "GOODDIR    ", 2);
    fs_set(&f, fs_dir(&f, 0, "CROSS      ", 2) + 1, c + 1);
    {
        static const struct damage d[] = {
            { "FREE", "the FAT marks a cluster of it free" },
            { "BAD", "the FAT marks a cluster of it bad" },
            { "RESERVED", "the FAT marks a cluster of it reserved" },
            { "DIFFER", "the copies of the FAT disagree about a cluster "
                        "of it" },
            { "LOOP", "its chain goes round in a loop" },
            { "CROSS", "its chain goes round in a loop, or into another "
                       "directory" },
        };

        check_damaged(&f, d, sizeof d / sizeof d[0], 1);
        CHECK(is_dir(o_("GOODDIR")));
        CHECK(!exists(o_("FREE")) && !exists(o_("DIFFER")) &&
              !exists(o_("LOOP")));
        CHECK(run("list", img, "differ", NULL) == EXIT_ERROR);
        CHECK(run("extract", img, "LOOP", "-C", outdir, NULL) == EXIT_ERROR);
    }
    fs_free(&f);
}

/* A volume of nearly as many clusters as FAT12 has: clusters FF0h and
 * up are FAT12's reserved values, not clusters to go to, even where
 * the volume has clusters of those numbers. */
static void test_reserved_numbers(void)
{
    static const struct layout near = { { 103, 2, 20 }, 1, 1, 2, 224, 12,
                                        0xF0 };
    struct fs f;
    unsigned c;

    fs_new(&f, &near);
    CHECK(layout_clusters(&near) == 4081);  /* clusters 2 to FF2h */
    fs_file(&f, 0, "GOOD    TXT", 100, 9, 0);
    f.next = 0xFEC;
    fs_file(&f, 0, "BELOW   TXT", 3 * SECTOR, 1, 0);   /* FECh to FEEh */
    fs_file(&f, 0, "INTO    TXT", 3 * SECTOR, 2, 0);   /* FEFh to FF1h */
    fs_put(&f, 0, "AT      TXT", 0x20, 0xFF1, 10);
    fs_set(&f, 0xFF1, 0xFFF);
    c = 0xFF2;
    memset(cl(&f, c), 0, SECTOR);
    fs_set(&f, c, 0xFFF);
    fs_put(&f, 0, "DIR        ", 0x10, c, 0);
    {
        static const struct damage d[] = {
            { "INTO.TXT", "the FAT marks a cluster of it reserved" },
            { "AT.TXT", "its first cluster has a number FAT12 reserves" },
            { "DIR", "its first cluster has a number FAT12 reserves" },
        };

        check_damaged(&f, d, sizeof d / sizeof d[0], 2);
        CHECK(holds(o_("BELOW.TXT"), 3 * SECTOR, 1));
        CHECK(run("info", img, NULL) == EXIT_OK);
        CHECK(has(out, "Filesystem    FAT12, 4081 clusters of 1 sector"));
    }
    fs_free(&f);
}

/* An image that cannot be read at all: nothing is listed or
 * extracted, and INFO says why. */
static void test_bad_images(void)
{
    struct fs f;
    char p[128];

    fs_standard(&f, &layouts[6]);
    mock_reset();

    /* cut short */
    spit(img, f.v, f.bytes - SECTOR);
    CHECK(run("list", img, NULL) == EXIT_ERROR);
    CHECK(has(err, "is not a FAT12 image FDIMG can read: the image is "
                   "shorter than the volume its boot sector describes"));
    fresh_outdir();
    CHECK(run("extract", img, "--all", "-C", outdir, NULL) == EXIT_ERROR);
    CHECK(count_files(outdir) == 0 && !exists(o_("GAMES")));
    CHECK(run("info", img, NULL) == EXIT_OK);
    CHECK(has(out, "Disk          not the size of a standard floppy\n"));
    CHECK(has(out, "Size          2879 sectors, 1474048 bytes\n"));
    CHECK(has(out, "Filesystem    none that FDIMG can read: the image is "
                   "shorter"));
    spit(img, f.v, 100);
    CHECK(run("list", img, NULL) == EXIT_ERROR);
    CHECK(has(err, "too short to hold a boot sector"));
    CHECK(run("info", img, NULL) == EXIT_OK);
    CHECK(has(out, "Size          100 bytes, not whole sectors\n"));

    /* longer than its volume: the rest is not looked at */
    {
        unsigned char *v = calloc(1, f.bytes + 1000);

        memcpy(v, f.v, f.bytes);
        spit(img, v, f.bytes + 1000);
        free(v);
        fresh_outdir();
        CHECK(run("extract", img, "--all", "-C", outdir, NULL) == EXIT_OK);
        CHECK(standard_extracted(&f));
    }

    /* a DOS 1 disk: no BPB to go by, and its layout is not guessed */
    f.v[0] = 0xF0;
    fs_save(&f);
    CHECK(run("list", img, NULL) == EXIT_ERROR);
    CHECK(has(err, "before DOS 2"));
    f.v[0] = 0xEB;
    /* a FAT whose first entry is not the media byte */
    f.v[SECTOR] = 0x00;
    fs_save(&f);
    CHECK(run("list", img, NULL) == EXIT_ERROR);
    CHECK(has(err, "media byte"));
    fs_free(&f);

    path(p, "nosuch.img");
    CHECK(run("list", p, NULL) == EXIT_ERROR);
    CHECK(has(err, "cannot open "));
    CHECK(run("info", p, NULL) == EXIT_ERROR);
    CHECK(has(err, "cannot open "));
    CHECK(mock.bios_calls == 0);
}

/* Writing that fails: the file is not left under its name, and the
 * command ends; a rename that fails is only that file. */
static int interrupted_once;

static void interrupt(void)
{
    interrupted_once = 1;
    raise(SIGINT);
}

static void test_write_failures(void)
{
    struct fs f;

    fs_standard(&f, &layouts[6]);
    fs_save(&f);
    mock_reset();

    /* the disk fills during the second file */
    fresh_outdir();
    mockfile_reset();
    mockfile.write.nth = 2;
    mockfile.short_write = 1;
    CHECK(run("extract", img, "--all", "-C", outdir, NULL) == EXIT_ERROR);
    CHECK(has(err, "the disk is full, or the write failed"));
    CHECK(has(err, "The extraction was not finished."));
    CHECK(has(out, "Files extracted:          2\n"));
    CHECK(count_files(outdir) == 2 && no_temp(outdir));

    /* a file that cannot be created */
    fresh_outdir();
    mockfile_reset();
    mockfile.create.nth = 1;
    CHECK(run("extract", img, "--all", "-C", outdir, NULL) == EXIT_ERROR);
    CHECK(has(err, "cannot create "));
    CHECK(count_files(outdir) == 0);

    /* a close that fails, and a write that goes missing */
    fresh_outdir();
    mockfile_reset();
    mockfile.close.nth = 1;
    CHECK(run("extract", img, "README.TXT", "-C", outdir, NULL) ==
          EXIT_ERROR);
    CHECK(!exists(o_("README.TXT")) && no_temp(outdir));
    mockfile_reset();
    mockfile.lost.nth = 1;
    CHECK(run("extract", img, "README.TXT", "-C", outdir, NULL) ==
          EXIT_ERROR);
    CHECK(has(err, "the file written is not the whole file"));
    CHECK(!exists(o_("README.TXT")) && no_temp(outdir));

    /* a directory that cannot be made: nothing in it */
    fresh_outdir();
    mockfile_reset();
    mockfile.mkdir.nth = 1;
    CHECK(run("extract", img, "GAMES", "-C", outdir, NULL) == EXIT_ERROR);
    CHECK(has(err, "cannot extract GAMES: its directory cannot be made"));
    CHECK(has(out, "Not extracted:            1\n"));
    CHECK(mockfile.mkdirs == 1);

    /* the new file cannot be given its name: the rest go on */
    fresh_outdir();
    mockfile_reset();
    mockfile.rename.nth = 1;
    CHECK(run("extract", img, "--all", "-C", outdir, NULL) == EXIT_ERROR);
    CHECK(has(err, "cannot name the file "));
    CHECK(has(out, "Files extracted:          6\n"));
    CHECK(!exists(o_("README.TXT")) && no_temp(outdir));

    /* --overwrite, and the rename into place fails: the old file is
     * put back */
    fresh_outdir();
    mockfile_reset();
    spit(o_("README.TXT"), (const unsigned char *)"old", 3);
    mockfile.rename.nth = 2;
    CHECK(run("extract", img, "README.TXT", "-C", outdir, "--overwrite",
              NULL) == EXIT_ERROR);
    CHECK(has(err, "The existing file is unchanged."));
    CHECK(file_is(o_("README.TXT"), (const unsigned char *)"old", 3));
    CHECK(no_temp(outdir));

    /* Ctrl-C part way: the file being made is taken away */
    fresh_outdir();
    mockfile_reset();
    interrupted_once = 0;
    mockfile.write_hook = interrupt;
    mockfile.write_hook_after = 1;
    CHECK(run("extract", img, "--all", "-C", outdir, NULL) == EXIT_ERROR);
    CHECK(interrupted_once);
    CHECK(has(err, "fdimg: interrupted"));
    CHECK(has(err, "The extraction was not finished."));
    CHECK(count_files(outdir) == 2 && no_temp(outdir));
    signal(SIGINT, SIG_DFL);

    mockfile_reset();
    CHECK(image_unchanged(&f));
    CHECK(mock.bios_calls == 0);
    fs_free(&f);
}

static void test_usage(void)
{
    struct fs f;

    fs_standard(&f, &layouts[6]);
    fs_save(&f);
    mock_reset();
    fresh_outdir();

#define USAGE(...) \
    do { \
        CHECK(run(__VA_ARGS__, NULL) == EXIT_USAGE); \
        CHECK(out[0] == '\0' && has(err, "Try 'fdimg --help'")); \
    } while (0)
    USAGE("list");
    USAGE("extract");
    USAGE("extract", img);                          /* nothing asked for */
    USAGE("extract", img, "--all", "README.TXT");
    USAGE("extract", img, "GAMES", "-C");
    USAGE("extract", img, "GAMES", "-C", outdir, "-C", outdir);
    USAGE("extract", img, "*\\FOO.EXE");           /* a wildcard part way */
    USAGE("extract", img, "GAMES\\..\\README.TXT");
    USAGE("extract", img, "c:README.TXT");
    USAGE("extract", img, "TOOLONGNAME.TXT");
    USAGE("extract", img, "README.TEXT");
    USAGE("extract", img, "A.B.C");
    USAGE("extract", img, "A*B.TXT");
    USAGE("extract", img, "--recursive", "--all");
    USAGE("list", img, "dir", "extra");
    USAGE("list", img, "--all");
    USAGE("list", img, "-C", outdir);
    USAGE("list", img, "--overwrite");
    USAGE("info", img, "--overwrite");
    USAGE("info", img, "--recursive");
    USAGE("list", "a:");
    USAGE("extract", "b:", "--all");
    USAGE("list", img, "--geometry=1.44M");
    USAGE("list", img, "--retries=1");
    USAGE("extract", img, "--all", "--raw");
    USAGE("extract", img, "--all", "--allocated");
    USAGE("extract", img, "--all", "--yes");
    USAGE("info", img, "--geometry=1.44M");
    USAGE("read", "a:", img, "--all");
    USAGE("read", "a:", img, "-r");
#undef USAGE
    CHECK(count_files(outdir) == 0);
    CHECK(run("--help", NULL) == EXIT_OK);
    CHECK(has(out, "FDIMG LIST image [directory] [--recursive]"));
    CHECK(has(out, "FDIMG EXTRACT image name... | --all"));
    CHECK(image_unchanged(&f));
    CHECK(mock.bios_calls == 0);
    fs_free(&f);
}

int main(void)
{
    char template[] = "/tmp/fdimgxtest.XXXXXX";
    char p[128];
    const char *tmp = getenv("TMPDIR");

    if (tmp != NULL && strlen(tmp) < 40) {
        strcpy(dir, tmp);
        strcat(dir, "/fdimgxtest.XXXXXX");
    } else {
        strcpy(dir, template);
    }
    if (mkdtemp(dir) == NULL) {
        perror(dir);
        return 2;
    }
    path(img, "disk.img");
    path(outdir, "out");

    test_formats();
    test_large_clusters();
    test_selectors();
    test_existing();
    test_attributes();
    test_damaged_files();
    test_damaged_dirs();
    test_dir_chains();
    test_reserved_numbers();
    test_bad_images();
    test_write_failures();
    test_usage();

    mock_reset();
    rm_tree(outdir);
    remove(img);
    path(p, "stdout");
    remove(p);
    path(p, "stderr");
    remove(p);
    rmdir(dir);
    return UNIT_DONE();
}
