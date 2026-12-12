/*
 * fdimg - read, write and verify raw floppy disk images, and list and
 * extract the files in them
 *
 * FDIMG.EXE for 16-bit MS-DOS (Open Watcom C with libc16).  This file
 * is the command line; the commands are in image.c and extract.c.
 */

#include <stdio.h>
#include <string.h>

#include "fdimg.h"
#include "geom.h"
#include "out.h"

static int upper(int c)
{
    return c >= 'a' && c <= 'z' ? c - 'a' + 'A' : c;
}

/* Whether a is b, whatever the case: DOS users type either. */
static int same(const char *a, const char *b)
{
    while (*a != '\0' && upper((unsigned char)*a) == upper((unsigned char)*b)) {
        a++;
        b++;
    }
    return *a == '\0' && *b == '\0';
}

/* If arg is the option `name` with a value ("--name=value"), returns
 * the value; otherwise a null pointer. */
static const char *value_of(const char *arg, const char *name)
{
    while (*name != '\0') {
        if (upper((unsigned char)*arg) != upper((unsigned char)*name))
            return NULL;
        arg++;
        name++;
    }
    return *arg == '=' ? arg + 1 : NULL;
}

static void usage(FILE *fp)
{
    fputs(
        "Usage: FDIMG READ drive: image [options]\n"
        "       FDIMG WRITE image drive: [options]\n"
        "       FDIMG VERIFY drive: image [options]\n"
        "       FDIMG INFO drive: [options]\n"
        "       FDIMG INFO image\n"
        "       FDIMG LIST image [directory] [--recursive]\n"
        "       FDIMG EXTRACT image name... | --all [-C dir] [--overwrite]\n"
        "Read, write and verify raw floppy disk images, and list and extract\n"
        "the files in them.\n"
        "\n"
        "  READ     copy the disk in a floppy drive to an image file\n"
        "  WRITE    copy an image file to the disk in a floppy drive\n"
        "  VERIFY   compare the disk in a floppy drive with an image file\n"
        "  INFO     describe the disk in a floppy drive, or an image file\n"
        "  LIST     list the files in an image file's FAT12 filesystem\n"
        "  EXTRACT  copy files out of it: names, wildcards (in the last\n"
        "           part only), directories with all in them, or --all\n"
        "\n"
        "      --raw          every sector of the disk (the default)\n"
        "      --allocated    READ, VERIFY: skip the free clusters of a\n"
        "                     FAT12 disk; READ writes them as zeros\n"
        "      --recover      READ: fill unreadable sectors and go on\n"
        "      --fill=HH      the byte they are filled with (default 00)\n"
        "      --retries=N    tries after a failed read or write (default 3)\n"
        "      --geometry=G   the disk's format, not looked for: 160K, 180K,\n"
        "                     320K, 360K, 720K, 1.2M, 1.44M, 2.88M or\n"
        "                     cylinders/heads/sectors\n"
        "      --verify       WRITE: read back and compare what was written\n"
        "  -y, --yes          WRITE: do not ask before replacing the disk\n"
        "      --overwrite    READ, EXTRACT: replace a file that exists\n"
        "  -r, --recursive    LIST: the directories in it too\n"
        "      --all          EXTRACT: every file and directory\n"
        "  -C dir             EXTRACT: into this directory, which exists\n"
        "  -q, --quiet        show no progress\n"
        "  -h, --help         display this help and exit\n"
        "      --version      output version information and exit\n"
        "\n"
        "Exit status: 0 done; 1 failed; 2 bad command line; 3 READ --recover\n"
        "filled unreadable sectors; 4 the disk and the image are different.\n",
        fp);
}

static int bad_usage(const char *what, const char *arg)
{
    if (arg != NULL)
        out_error(what, " '", arg, "'", (char *)NULL);
    else
        out_error(what, (char *)NULL);
    fputs("Try 'fdimg --help' for more information.\n", stderr);
    return EXIT_USAGE;
}

/* A decimal number of at most max, the whole of s. */
static int decimal(const char *s, unsigned max, unsigned *value)
{
    unsigned long n = 0;

    if (*s == '\0')
        return 0;
    for (; *s != '\0'; s++) {
        if (*s < '0' || *s > '9')
            return 0;
        n = n * 10 + (unsigned)(*s - '0');
        if (n > max)
            return 0;
    }
    *value = (unsigned)n;
    return 1;
}

/* One or two hexadecimal digits, with an optional h after them. */
static int hex_byte(const char *s, unsigned char *value)
{
    unsigned n = 0;
    int digits = 0;

    for (; *s != '\0'; s++, digits++) {
        int c = upper((unsigned char)*s);

        if (c >= '0' && c <= '9')
            n = n * 16 + (unsigned)(c - '0');
        else if (c >= 'A' && c <= 'F')
            n = n * 16 + (unsigned)(c - 'A' + 10);
        else
            break;
    }
    if (upper((unsigned char)*s) == 'H')
        s++;
    if (digits < 1 || digits > 2 || *s != '\0')
        return 0;
    *value = (unsigned char)n;
    return 1;
}

/* "A:" or "a:".  Returns 1 and the drive (0 for A:), or 0. */
static int drive_operand(const char *s, int *drive)
{
    int c = upper((unsigned char)s[0]);

    if (c < 'A' || c > 'Z' || s[1] != ':' || s[2] != '\0')
        return 0;
    *drive = c - 'A';
    return 1;
}

int fdimg_main(int argc, char **argv)
{
    struct options o;
    char *operand[64];
    const char *drive_arg, *v;
    int operands = 0;
    int raw = 0;
    int retries = 0;
    int drive;
    int i;

    memset(&o, 0, sizeof o);
    o.retries = 3;

    for (i = 1; i < argc; i++) {
        const char *a = argv[i];

        if (same(a, "--help") || same(a, "-h") || same(a, "-?") ||
            same(a, "/?")) {
            usage(stdout);
            return EXIT_OK;
        } else if (same(a, "--version")) {
            fputs("fdimg (dos-fdimg16) " VERSION "\n", stdout);
            return EXIT_OK;
        } else if (same(a, "--raw")) {
            raw = 1;
        } else if (same(a, "--allocated")) {
            o.allocated = 1;
        } else if (same(a, "--recover")) {
            o.recover = 1;
        } else if (same(a, "--verify")) {
            o.verify = 1;
        } else if (same(a, "--yes") || same(a, "-y")) {
            o.yes = 1;
        } else if (same(a, "--overwrite")) {
            o.overwrite = 1;
        } else if (same(a, "--quiet") || same(a, "-q")) {
            o.quiet = 1;
        } else if (same(a, "--recursive") || same(a, "-r")) {
            o.recursive = 1;
        } else if (same(a, "--all")) {
            o.all = 1;
        } else if (same(a, "-C") || value_of(a, "--directory") != NULL) {
            if (!same(a, "-C")) {
                v = value_of(a, "--directory");
            } else if (i + 1 < argc) {
                v = argv[++i];
            } else {
                return bad_usage("-C takes a directory", NULL);
            }
            if (*v == '\0' || o.dest != NULL)
                return bad_usage("-C takes one directory, not", v);
            o.dest = v;
        } else if ((v = value_of(a, "--fill")) != NULL) {
            if (!hex_byte(v, &o.fill))
                return bad_usage("--fill takes a byte in hexadecimal, not", v);
        } else if ((v = value_of(a, "--retries")) != NULL) {
            if (!decimal(v, 100, &o.retries))
                return bad_usage("--retries takes 0 to 100, not", v);
            retries = 1;
        } else if ((v = value_of(a, "--geometry")) != NULL) {
            if (!geometry_parse(v, &o.geometry))
                return bad_usage("--geometry takes a format such as 1.44M, "
                                 "or cylinders/heads/sectors, not", v);
            o.have_geometry = 1;
        } else if (a[0] == '-' && a[1] != '\0') {
            return bad_usage("unrecognized option", a);
        } else if (operands == sizeof operand / sizeof operand[0]) {
            return bad_usage("extra operand", a);
        } else {
            operand[operands++] = argv[i];
        }
    }

    if (operands == 0)
        return bad_usage("missing command: READ, WRITE, VERIFY, INFO, LIST "
                         "or EXTRACT", NULL);
    if (same(operand[0], "READ"))
        o.command = CMD_READ;
    else if (same(operand[0], "WRITE"))
        o.command = CMD_WRITE;
    else if (same(operand[0], "VERIFY"))
        o.command = CMD_VERIFY;
    else if (same(operand[0], "INFO"))
        o.command = CMD_INFO;
    else if (same(operand[0], "LIST"))
        o.command = CMD_LIST;
    else if (same(operand[0], "EXTRACT"))
        o.command = CMD_EXTRACT;
    else
        return bad_usage("unrecognized command", operand[0]);

    /* An option for another command is a mistake, not noise. */
    if (o.recursive && o.command != CMD_LIST)
        return bad_usage("--recursive is for LIST", NULL);
    if ((o.all || o.dest != NULL) && o.command != CMD_EXTRACT)
        return bad_usage("--all and -C are for EXTRACT", NULL);

    /* The commands on the files in an image: no drive at all. */
    if (o.command == CMD_LIST || o.command == CMD_EXTRACT ||
        (o.command == CMD_INFO && operands >= 2 &&
         !drive_operand(operand[1], &drive))) {
        if (operands < 2)
            return bad_usage(o.command == CMD_LIST ? "LIST takes an image file" :
                             "EXTRACT takes an image file", NULL);
        o.image = operand[1];
        if (drive_operand(o.image, &drive))
            return bad_usage("LIST and EXTRACT take an image file, not a "
                             "drive: READ the disk to one first", o.image);
        if (raw || o.allocated || o.recover || o.fill != 0 || retries ||
            o.have_geometry || o.verify || o.yes)
            return bad_usage(o.command == CMD_INFO ?
                             "INFO of an image file reads only the file: "
                             "the drive's options are not for it" :
                             "LIST and EXTRACT read only the image file: "
                             "the drive's options are not for them", NULL);
        if (o.overwrite && o.command != CMD_EXTRACT)
            return bad_usage("--overwrite is for READ and EXTRACT", NULL);
        switch (o.command) {
        case CMD_INFO:
            if (operands > 2)
                return bad_usage("extra operand", operand[2]);
            return cmd_info(&o);
        case CMD_LIST:
            if (operands > 3)
                return bad_usage("extra operand", operand[3]);
            if (operands == 3)
                o.list_dir = operand[2];
            return cmd_list(&o);
        default:
            if (o.all && operands > 2)
                return bad_usage("--all extracts everything: no names "
                                 "with it, not", operand[2]);
            if (!o.all && operands < 3)
                return bad_usage("EXTRACT takes the names of what to "
                                 "extract, or --all", NULL);
            o.selectors = operand + 2;
            o.nselectors = (unsigned)(operands - 2);
            return cmd_extract(&o);
        }
    }

    /* The operands, in the order data moves: from, then to. */
    if (o.command == CMD_INFO) {
        if (operands < 2)
            return bad_usage("INFO takes a drive or an image file", NULL);
        if (operands > 2)
            return bad_usage("extra operand", operand[2]);
        drive_arg = operand[1];
    } else {
        if (operands > 3)
            return bad_usage("extra operand", operand[3]);
        if (operands < 3)
            return bad_usage(o.command == CMD_WRITE ?
                             "WRITE takes an image file and a drive" :
                             "READ and VERIFY take a drive and an image file",
                             NULL);
        drive_arg = operand[o.command == CMD_WRITE ? 2 : 1];
        o.image = operand[o.command == CMD_WRITE ? 1 : 2];
    }
    if (!drive_operand(drive_arg, &drive))
        return bad_usage("not a drive (A: or B:)", drive_arg);
    if (o.image != NULL && drive_operand(o.image, &i))
        return bad_usage("not an image file", o.image);

    /* Options that do not apply are mistakes, not noise: someone who
     * gives WRITE --allocated expects what it does not do. */
    if (raw && o.allocated)
        return bad_usage("--raw and --allocated cannot both be given", NULL);
    if (o.allocated && o.command == CMD_WRITE)
        return bad_usage("WRITE writes every sector of the image; "
                         "--allocated is for READ and VERIFY", NULL);
    if ((raw || o.allocated) && o.command == CMD_INFO)
        return bad_usage("INFO takes neither --raw nor --allocated", NULL);
    if (o.recover && o.command != CMD_READ)
        return bad_usage("--recover is for READ", NULL);
    if (o.fill != 0 && !o.recover)
        return bad_usage("--fill needs --recover", NULL);
    if (o.overwrite && o.command != CMD_READ)
        return bad_usage("--overwrite is for READ and EXTRACT", NULL);
    if ((o.verify || o.yes) && o.command != CMD_WRITE)
        return bad_usage("--verify and --yes are for WRITE", NULL);

    /* Fixed disks are out of bounds, whatever is asked. */
    if (drive > 1) {
        out_error(drive_arg, " is not a floppy drive: FDIMG images the "
                  "disks in A: and B: only", (char *)NULL);
        return EXIT_ERROR;
    }
    o.drive = (unsigned char)drive;

    switch (o.command) {
    case CMD_READ:   return cmd_read(&o);
    case CMD_WRITE:  return cmd_write(&o);
    case CMD_VERIFY: return cmd_verify(&o);
    default:         return cmd_info(&o);
    }
}

#ifndef FDIMG_NO_MAIN
int main(int argc, char **argv)
{
    return fdimg_main(argc, argv);
}
#endif
