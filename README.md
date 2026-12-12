# fdimg16

`FDIMG.EXE` reads, writes and verifies raw floppy disk images on 16-bit
MS-DOS. It runs on the machine that has the floppy drive, with no serial
link and no second computer, and the images it makes are the plain
sector-by-sector files that emulators, Gotek/FlashFloppy drives and
Linux tools use.

It also lists and extracts the files in such an image, on a machine with
no floppy drive at all: an image copied to the hard disk is read as a
file, with no drive letter, driver or TSR, and nothing is written to it.

It is built with Open Watcom and
[libc16](https://github.com/gr-dos/libc16) from the
[hello16](https://github.com/gr-dos/hello16) template, and is a
small-model, real-mode 8086 executable (about 40 KB on disk, and 86 KB
of conventional memory while it runs) for any DOS 2.0 or later, from an
original PC or NEC V20 up. It uses BIOS INT 13h for the disk, ordinary
DOS file calls for image files, fixed buffers of conventional memory,
and no EMS or XMS.

FDIMG is its own program under the MIT license. It is not a port of,
and shares no code with, FreeDOS DISKCOPY or the DISKCOPY of
[gr-dos](https://github.com/gr-dos/gr-dos).

## Usage

    FDIMG READ drive: image [options]
    FDIMG WRITE image drive: [options]
    FDIMG VERIFY drive: image [options]
    FDIMG INFO drive: [options]
    FDIMG INFO image
    FDIMG LIST image [directory] [--recursive]
    FDIMG EXTRACT image name... [-C dir] [--overwrite] [--quiet]
    FDIMG EXTRACT image --all [-C dir] [--overwrite] [--quiet]

The operands are in the order the data moves: from, then to. `drive:`
is `A:` or `B:`.

| Command | What it does |
| --- | --- |
| `READ` | copies the disk in a floppy drive to an image file |
| `WRITE` | copies an image file to the disk in a floppy drive |
| `VERIFY` | compares the disk in a floppy drive with an image file |
| `INFO` | describes the disk in a floppy drive, or an image file |
| `LIST` | lists the files in an image file's FAT12 filesystem |
| `EXTRACT` | copies files and directories out of an image file |

| Option | Meaning |
| --- | --- |
| `--raw` | every sector of the disk (the default) |
| `--allocated` | `READ`, `VERIFY`: skip the free clusters of a FAT12 disk; `READ` writes them as zeros |
| `--recover` | `READ`: fill unreadable sectors, report them, and go on |
| `--fill=HH` | the byte they are filled with, in hexadecimal (default `00`) |
| `--retries=N` | tries after a failed read or write, 0 to 100 (default 3) |
| `--geometry=G` | the disk's format, instead of finding it: `160K`, `180K`, `320K`, `360K`, `720K`, `1.2M`, `1.44M`, `2.88M`, or `cylinders/heads/sectors` |
| `--verify` | `WRITE`: read back and compare what was written |
| `-y`, `--yes` | `WRITE`: do not ask before replacing the disk |
| `--overwrite` | `READ`: replace an image file that exists; `EXTRACT`: replace files that exist |
| `-r`, `--recursive` | `LIST`: the directories within, and theirs, too |
| `--all` | `EXTRACT`: every file and directory in the image |
| `-C dir`, `--directory=dir` | `EXTRACT`: into this directory, which must exist (default: the current one) |
| `-q`, `--quiet` | show no progress; `EXTRACT`: do not name each file |
| `-h`, `-?`, `/?`, `--help` | show help |
| `--version` | show version |

Commands and options are case-insensitive and options may be anywhere
on the line. An option that does not apply to the command (`WRITE
--allocated`, `VERIFY --recover`, `LIST --geometry=1.44M`) is an error,
not ignored. `INFO` takes a drive if its operand is a drive letter and
a colon, and an image file otherwise.

### Examples

    C:\>fdimg info a:
    Drive A:      1.44M 3.5"
    Disk          1.44M (80 cylinders, 2 heads, 18 sectors per track)
    Size          2880 sectors, 1474560 bytes
    Filesystem    FAT12, 2847 clusters of 1 sector: 2807 free
    OEM name      MSDOS5.0
    Layout        1 reserved, 2 FATs of 9, 14 root directory sectors; media byte F0h
    Allocated     73 sectors to read, 2807 to skip

    C:\>fdimg read a: disk1.img --allocated
    Reading A: 1.44M (80 cylinders, 2 heads, 18 sectors per track) to disk1.img
    Allocated sectors only: FAT12, 2847 clusters of 1 sector: 2807 free
    Reading sector 2880 of 2880 (100%)
    Sectors read:          73
    Sectors skipped:     2807
    Sectors unreadable:     0

    C:\>fdimg write disk1.img b: --verify
    Everything on the disk in drive B: will be replaced with disk1.img.
    Continue (Y/N)? y
    Writing disk1.img to B: 1.44M (80 cylinders, 2 heads, 18 sectors per track)
    Writing and verifying sector 2880 of 2880 (100%)
    Sectors written:     2880
    Sectors verified:    2880
    Sectors different:      0
    Sectors unreadable:     0

    C:\>fdimg verify b: disk1.img
    Comparing B: 1.44M (80 cylinders, 2 heads, 18 sectors per track) with disk1.img
    Comparing sector 2880 of 2880 (100%)
    Sectors compared:    2880
    Sectors skipped:        0
    Sectors unreadable:     0
    Sectors different:      0
    The disk and the image are the same.

    C:\>fdimg list disk1.img --recursive
    Volume label  DISK 1
    Directory     \
    1994-03-05 12:34:56  ----A      1234  README.TXT
    1994-03-05 12:30:00  D----     <DIR>  GAMES
    1994-03-05 12:30:00  D----     <DIR>  GAMES\SAVES
    1994-03-05 12:35:00  ----A     81920  GAMES\FOO.EXE
    1994-03-05 12:34:56  -R--A      1234  GAMES\FOO.CFG
    Files         3, 84388 bytes
    Directories   2

    C:\>fdimg extract disk1.img --all -C c:\foo
    Extracting from disk1.img to c:\foo
    README.TXT
    GAMES\
    GAMES\SAVES\
    GAMES\FOO.EXE
    GAMES\FOO.CFG
    Files extracted:          3
    Bytes extracted:      84388
    Directories made:         2
    Not extracted:            0

### Exit status

| Status | Meaning |
| --- | --- |
| 0 | done, and everything asked for was read, written, listed, extracted or the same |
| 1 | failed: a refusal, an I/O error, a disk that could not all be read, or an image whose files could not all be listed or extracted |
| 2 | bad command line |
| 3 | `READ --recover` made an image in which unreadable sectors are filled |
| 4 | `VERIFY`, or `WRITE --verify`, found the disk and the image different |

## Images

An image is every sector of the disk, in order from cylinder 0, head 0,
sector 1, 512 bytes each, with no header. It is always the full size of
the disk in both modes, `--allocated` included:

| Format | Cylinders/heads/sectors | Image size |
| --- | --- | --- |
| 160K | 40/1/8 | 163,840 |
| 180K | 40/1/9 | 184,320 |
| 320K | 40/2/8 | 327,680 |
| 360K | 40/2/9 | 368,640 |
| 720K | 80/2/9 | 737,280 |
| 1.2M | 80/2/15 | 1,228,800 |
| 1.44M | 80/2/18 | 1,474,560 |
| 2.88M | 80/2/36 | 2,949,120 |

Which of these a machine can read and write is up to its drives and
BIOS. Other layouts of 512-byte sectors (82 tracks, 10 sectors) can be
read and written with `--geometry=82/2/10`, up to 85 cylinders, 2 heads
and 36 sectors.

## Reading

### Raw mode

`--raw`, the default, reads every sector and needs no filesystem: a
disk of any system, or of none, is copied the same way.

### Allocated mode

`--allocated` does not read the free clusters of a FAT12 disk, which
saves most of the time on a disk that is mostly empty. The image is
still a whole, standard raw image: the skipped sectors are written as
zeros. The rules are those of
[Sprocket](https://github.com/plicease/sprocket)'s allocated-only
imaging (its `docs/imaging.md`):

- No cluster chain or directory is followed. A cluster is free only if
  its entry is zero in **every** copy of the FAT; anything else is
  kept. So are lost chains, clusters marked reserved, and clusters
  marked bad (which are read like any other, and reported if they
  cannot be).
- Everything that is not a cluster is kept: the boot and other reserved
  sectors, every copy of the FAT, the root directory, the sectors after
  the last whole cluster, and the rest of a disk whose volume is
  smaller than it.
- The data of deleted files is in free clusters, so it is not in the
  image. Use raw mode to keep it.

Before anything is skipped, the boot sector and FATs are checked: a
jump at the start, 512-byte sectors, a power-of-two cluster size,
reserved sectors, one or two FATs, whole sectors of root directory
entries, a valid media byte, a volume no larger than the disk, a data
area inside the volume, no more clusters than FAT12 allows, a FAT large
enough for them, and in each copy of the FAT a first entry that matches
the media byte and a second that ends a chain. If any of this fails,
or a sector of a FAT cannot be read, FDIMG reads nothing, says why, and
says to use `--raw`. It never falls back by itself.

`VERIFY --allocated` compares the same sectors `READ --allocated` reads
and leaves the free clusters alone, so it is how to check an allocated
image against its disk. A raw `VERIFY` of such an image reports the
free clusters that are not zeros on the disk as different, which they
are.

### Unreadable sectors

A read that fails is tried again after a drive reset, `--retries` times
(3 by default): first the whole track, then sector by sector, so that
one bad sector costs only itself. The summary counts sectors read,
skipped and unreadable separately.

Without `--recover`, `READ` stops at the first sector it cannot read,
reports it and exits with status 1, leaving no image (and any image
that was to be replaced as it was: see The image file).
FDIMG never puts anything in an image in place of a sector that it was
asked for and could not read, unless told to:

    C:\>fdimg read a: disk1.img --recover
    Reading A: 1.44M (80 cylinders, 2 heads, 18 sectors per track) to disk1.img
    Unreadable: sector 100 (cylinder 2, head 1, sector 11): data error (CRC) (BIOS status 10h)
    Unreadable: sectors 200 to 205 (from cylinder 5, head 1, sector 3): address mark not found (BIOS status 02h)
    Sectors read:        2873
    Sectors skipped:        0
    Sectors unreadable:     7
    Unreadable sectors are filled with 00h in the image, which is not a whole copy of the disk.

With `--recover`, each unreadable sector is filled with the `--fill`
byte (`00` unless given), and each run of them is reported on standard
output with its sector numbers, where it is on the disk, and the BIOS's
status; redirect the output to keep the report. The exit status is 3,
not 0, so a batch file can tell a recovered image from a clean one.
With `--allocated --recover`, an unreadable sector of a FAT keeps every
cluster it describes.

A failure of the drive rather than of a sector (not ready, controller
failure, seek failure: what an empty drive or an open door gives,
depending on the BIOS) ends any command with status 1, `--recover` or
not. It is not treated as 2,880 unreadable sectors.

### The image file

`READ` writes to a temporary file, `~FDInnn.$$$`, in the directory the
image is to be in, and gives it the image's name only when the whole
disk has been read, the file is closed, and DOS reports it to be
exactly the image's length. Until then nothing has the image's name
that did not before. If the read fails, is refused, or is stopped with
Ctrl-C, the temporary file is removed and there is no image.

An image file that exists is not replaced without `--overwrite`,
whether it was there when FDIMG began or appeared while it read: the
temporary file is created as a new file and renamed to a name no file
has, never onto one. With `--overwrite` the existing image is left
alone until the new one is whole. It is then renamed aside to another
`~FDInnn.$$$`, the new image is renamed into place, and the old one is
deleted last. If the new image cannot be put in place the old one is
renamed back, so every failure, at any point, leaves the existing image
as it was. Because both exist until the end, the drive needs room for
the whole new image without counting the old one.

If DOS refuses a rename or a delete on the way back, FDIMG cannot
finish tidying and says exactly which file is where: an old image that
could not be put back, or deleted, is named with its `~FDInnn.$$$`
name. A `~FDInnn.$$$` file that is already in the directory (one such,
or one left when the machine was switched off part way) is never
opened or written over; the next free number is used. Such files can
be deleted, or renamed if they are an image worth keeping.

### A disk changed part way

Every command first settles which disk it is about: it resets the drive
and reads the first sector, and a disk change reported there is only
the disk that was just put in. After that, a change ends the command
with status 1, in every mode. FDIMG asks the drive's change line before
each track where the BIOS has one (INT 13h functions 15h and 16h), and
treats BIOS status 06h from a read or write the same way; neither is
retried, since the retry would go to the other disk. So an image is
never made from two disks, an allocation plan is never used on a disk
it was not made from, a changed disk is never reported as unreadable
sectors and filled, and `WRITE` writes nothing to a disk put in after
its question was asked. A PC, an XT and most 360K drives have no change
line: there FDIMG cannot know, so leave the disk in until it is done.

### Progress

On the console, a line shows the sectors done, the total and the
percentage. It shows 100% only when the whole command has succeeded:
until then it stays at 99% at most, and a command that fails leaves the
line where it stopped. Nothing of it is written when standard output is
redirected, or with `--quiet`; the summary always is.

Ctrl-C, when DOS passes it on (it looks for it while writing to the
console, and during file I/O with `BREAK ON`), stops a command at the
end of the track: `READ` removes its partial image, and `WRITE` says
how much of the disk it had written.

## Writing

`WRITE` replaces the whole disk, so it is careful about what it is
given:

- It asks first, naming the drive and the image, and writes only on
  `Y`. `--yes` skips the question (for batch files).
- The drive must be `A:` or `B:` and exist. Any other drive letter is
  refused before anything else is looked at: FDIMG has no code path
  that writes to, or reads, a fixed disk.
- The image must be exactly the size of a standard floppy format, or of
  the `--geometry` given.
- The drive must be able to take that format (a 1.44M image is not
  written in a 1.2M or 720K drive).
- The disk in the drive must already be formatted in that format.
  FDIMG does not format; a 1.44M image is not written to a disk
  formatted 720K. `--geometry` settles it where FDIMG cannot (a first
  sector that is unreadable or foreign, a boot sector that is wrong, a
  layout that is no standard one), but it is not leave to write a disk
  that plainly has another format: before asking, FDIMG reads a few
  sectors where the layout given ends. If the last sector of a track,
  the second side or the last cylinder cannot be read anywhere it
  looks, the disk lacks that layout; if a sector past the end of a
  track, or a side or cylinder the layout does not have, can be read,
  the disk has more than the image would replace: `--geometry=60/2/18`
  is refused on a disk of 80 cylinders, of which it would replace 60.
  Either way nothing is written. The cylinder after the layout's last
  is read only where the drive is known to have one.
- The image file cannot be on the disk being written.

Every sector of the image is written, in both modes: an image made with
`--allocated` puts its zeros on the disk too. Writing only the
allocated sectors is not supported.

A write that fails is retried like a read. If it still fails, `WRITE`
stops, reports the sectors and the BIOS's status, and says how many
sectors are known to be written: the disk is then part old and part
new. That count is of the writes that succeeded; a write of a whole
track that failed may have changed some of its sectors too, so FDIMG
says "Nothing was written" only when it never asked the BIOS to write,
or the first write it asked for was refused as write-protected. A disk
found write-protected at a later try, after a write that failed some
other way, gets the warning: the earlier write may have changed it.

`--verify` reads back each track after writing it and compares it with
the image, reporting differences as `VERIFY` does. The exit status is 4
if what was read back is different and 1 if it could not be read.

## Verifying

`VERIFY` reads the disk and the image and compares them sector by
sector. It never writes. The first ten sectors that differ are
described, the rest counted:

    Different: sector 1000 (cylinder 27, head 1, sector 11): byte 17 is 4Ah on the disk, B5h in the image
    Sectors compared:    2880
    Sectors skipped:        0
    Sectors unreadable:     0
    Sectors different:      1
    The disk and the image are different.

An image that is not the disk's size is not compared at all (status 1).
Sectors of the disk that cannot be read are reported and counted; the
disk was then not all compared, and the status is 1 even if nothing
that was compared differs.

## The files in an image

`INFO`, `LIST` and `EXTRACT` of an image file read only that file, with
ordinary DOS file calls, a sector or a track's worth at a time; nothing
is loaded whole but the first copy of the FAT (6 KB at most). They make
no BIOS disk call and never look for a floppy drive, so they work on a
machine that has none: copy the image to the hard disk (or a RAM disk,
or anywhere else DOS can read a file) and work there. The image is
opened read-only and is never written, whatever is asked.

The image must be a raw image of a FAT12 volume: any of the formats in
Images, or another layout of 512-byte sectors whose boot sector says
what it is (`mkfs.fat`'s one-FAT or larger-cluster volumes, say). It is
checked as `--allocated` checks a disk (see Allocated mode): a boot
sector with a usable BIOS parameter block, a volume no larger than the
image (a truncated image is refused, not read as far as it goes), no
more clusters than FAT12 has, and a FAT that begins with the media byte.
Whatever follows the volume, in an image larger than it, is not looked
at.

DOS 1 disks have no parameter block in their boot sector, only a media
byte in the FAT that stands for one of a few layouts. FDIMG does not
guess the layout from that byte and the image's size: such an image is
refused ("before DOS 2"). FAT16 and FAT32 volumes, and hard disk images
with a partition table, are refused too.

### INFO

    C:\>fdimg info disk1.img
    Image         disk1.img
    Disk          1.44M (80 cylinders, 2 heads, 18 sectors per track), by its size
    Size          2880 sectors, 1474560 bytes
    Filesystem    FAT12, 2847 clusters of 1 sector: 2679 free
    OEM name      MSDOS5.0
    Layout        1 reserved, 2 FATs of 9, 14 root directory sectors; media byte F0h
    Boot sector   2880 sectors, 18 per track, 2 heads
    FAT copies    the same
    Volume label  DISK 1

`Disk` is the format the image's size is, if it is one; `Boot sector`
is what the boot sector says. An image whose filesystem cannot be read
is still described, with the reason (`Filesystem    none that FDIMG
can read: ...`), and the status is 0, as for a drive.

### LIST

`LIST` lists the root directory, or the directory named after the
image; `--recursive` lists the directories in it, and theirs, too, with
each entry's path from the directory listed. Each line is the date and
time the entry has, its attributes (`D` directory, `R` read-only, `H`
hidden, `S` system, `A` archive, or `-`), its size or `<DIR>`, and its
name. The volume label, deleted entries, the parts of long names (whose
files are listed under their short names, as DOS shows them), `.` and
`..` are not listed. A summary counts the files, their bytes and the
directories.

`LIST` also checks what it lists, from the FAT alone, without reading
the files: every file's chain must be sound, and every directory it
lists sound and without a name twice (see Damage). An entry that is not
is listed with the reason after it, a directory that cannot be listed
says so, the reasons are on standard error too, and a `Damaged` line
counts them; the status is then 1.

### EXTRACT

`EXTRACT` copies out what it is asked for, into the current directory
or the one `-C` names. That directory must exist: it is not made, so
that a mistyped name is an error and not a new directory. Inside it,
each file goes where it is in the image: `GAMES\FOO.EXE` is extracted
as `GAMES\FOO.EXE`, and `GAMES` is made if it is not there. What to
extract is given as:

- **A name**, such as `README.TXT` or `GAMES\FOO.EXE`: that file. If it
  is a directory (`GAMES`), the directory and everything in it, its
  empty directories too. `\` is the root: everything.
- **A wildcard**, `*` and `?` as DOS has them, in the last part only:
  `*.EXE`, `GAMES\F?O.*`. It matches the files of that one directory,
  hidden and system ones too, and no directories, as `COPY` does: to
  extract a directory's tree, name the directory. As in DOS, `*` alone
  matches only names with no extension, and `*.*` every name.
- **`--all`**: every file and directory in the image, empty
  directories too. No names may be given with it.

Several may be given, and what two of them ask for is extracted once.
Names are DOS's 8.3 names, in any case, with `\` or `/` between the
parts (a leading one is allowed). A part that is not an 8.3 name, `.` or
`..`, a drive letter, or a wildcard before the last part is a bad
command line (status 2). Every name and wildcard must find something:
if one does not, FDIMG says which and extracts nothing at all.

Each file gets the date and time its entry has, and its read-only,
hidden, system and archive attributes. The directories made get the
time they were made: DOS has no call to set a directory's. Volume labels
are not extracted.

A file that exists is not replaced without `--overwrite`, and is never
replaced if it is read-only, hidden or system, if it is a directory, or
if it is the image being read (DOS's `TRUENAME` is asked; where DOS
cannot say, before DOS 3.0, an existing file is not replaced at all).
A directory that exists is used as it is. Each file is made as `READ`
makes an image (see The image file): under a temporary name,
`~FDInnn.$$$`, in its directory, and given its own name only when it is
whole, closed and of its size; with `--overwrite` the old file is kept
until then. A failure, or Ctrl-C, never leaves part of a file under its
name, nor harms a file that was there.

What cannot be extracted (damage in the image, a name DOS cannot have,
a file in the way, a directory that cannot be made) is reported with
the reason, passed over and counted as `Not extracted`; everything else
is extracted, and the status is 1. A failure to create or write a file
(a full or write-protected disk), or Ctrl-C, ends the command: the
summary says what was extracted before it, and `The extraction was not
finished.` What was extracted before a failure is kept.

### Damage

Nothing in an image is trusted. A file is extracted only if:

- its name is one DOS can have: characters DOS allows in names, in
  upper case, with no space inside it, and not a device's (`CON`,
  `PRN`, `AUX`, `NUL`, `CLOCK$`, `COM1` to `COM9`, `LPT1` to `LPT9`,
  with any extension). A name in an image therefore cannot reach
  outside the directory it is extracted to.
- its name is ASCII. Characters from 80h are the code page's, and so is
  their case: DOS folds a name to upper case by the country's table
  when it opens or makes a file, so two names that differ only there
  (`ü` and `Ü` in code page 437, 81h and 9Ah) may be the same file to
  the DOS that extracts them, and one would replace the other. The
  image does not say which code page it was written in, so such names
  are listed but not extracted, files and directories alike, and
  names and wildcards on the command line are matched by ASCII case
  alone. Within ASCII no two valid names are one file: a name in an
  image is valid only in upper case.
- its chain of clusters is sound: each step is to a cluster of the
  volume, never to one the FAT marks free, bad (FF7h) or reserved
  (FF0h to FF6h, which are reserved values before they are cluster
  numbers: a volume of more than 4,078 clusters, near FAT12's limit,
  cannot use the clusters numbered so, and a chain to one, or a file
  or directory that begins at one, is refused), and
  the chain ends exactly where the file's size says it does: not before
  (a chain cut short) and not after (lost clusters, or a loop). An
  empty file has no cluster.
- every copy of the FAT says the same of each cluster in its chain.
  The first copy is followed; a cluster the copies disagree on is part
  of no chain, so no file through it is extracted. `INFO` says how many
  clusters the copies disagree on.

A directory is followed only if its whole chain is sound in the same
way, to its end and not only as far as the entry that ends its entries
(the clusters after that are its own too, and a loop or a bad cluster
there is damage all the same); it has no cluster that another
directory has (a loop back to a directory above it, or a cross-link);
it is no deeper than DOS's paths allow (32 levels); and its paths are
not too long for DOS. One in which two entries have the same name is
not listed or extracted at all, and a name or path given on the
command line through such a name is refused: which entry is meant
cannot be told, and one would replace the other. Two files that share
clusters (a cross-link between files) are not detected; each is
extracted with what its chain holds.

## How the format of a disk is found

The BIOS says what kind of drive it is, not what disk is in it, so
FDIMG reads the disk to find out: the last sector of the first track
for each number of sectors per track the drive can have (36, 18, 15, 9,
8), then the second side, and in a 1.2M drive with a 9- or 8-sector
disk, cylinder 79, to tell an 80-track disk from a 40-track one. The
result must be one of the standard formats above.

The boot sector's own numbers are not used to decide, because a boot
sector can be damaged, foreign, or copied from another disk. They are
only compared with what was found:

- If the boot sector names a different standard format, FDIMG stops
  and reports both. Either a bad sector fooled the probe (a 1.44M disk
  whose sector 18 is bad reads as 1.2M) or the boot sector is wrong,
  and FDIMG does not guess which.
- If the disk reads as no standard format, FDIMG stops.

In both cases `--geometry` says what the disk is. `READ` and `VERIFY`
then probe nothing; `WRITE` still refuses a disk that plainly has
another format (see Writing). `INFO` shows what would be used.

FDIMG reads no cylinder past the first unless the BIOS has said the
drive has it. On a PC or XT, whose BIOS has no way to describe its
drives, that leaves the number of cylinders unknown: stepping a
40-track drive to cylinder 79 to find out can drive its head into the
stop. There a disk is taken to have 40 cylinders only when its boot
sector says so as well. With no boot sector to say (a DOS 1 disk, a
foreign one), or one that says 80 (a 720K drive behind `DRIVER.SYS`, or
a boot sector that is wrong), FDIMG stops and asks for `--geometry`
rather than believe it.

`--geometry` is taken at its word about the drive: FDIMG steps it to
every cylinder named and reads or writes every sector. Giving 80
cylinders asserts that the drive has them. On a PC or XT, `WRITE`'s
check of the disk cannot look at the cylinders for the same reason,
and there the count is `--geometry`'s word alone.

## Limits

- Floppy drives `A:` and `B:` only. Fixed disks and partitions are out
  of scope.
- 512-byte sectors, and FAT12 for `--allocated` and for the files in an
  image. FDIMG does not change images: it does not add or delete files,
  format images, or recover deleted files, and it is not a driver that
  gives an image a drive letter.
- FDIMG does not format disks.
- The image file needs a drive with room for the whole image, which is
  checked before the disk is read. With one floppy drive, `A:` and `B:`
  are the same drive, so the image must be on a hard disk or RAM disk.
- The image file cannot be on the disk being imaged, under any name:
  FDIMG asks DOS where the path really is (INT 21h function 60h,
  `TRUENAME`), so a drive made with `SUBST` or `ASSIGN`, or a directory
  made with `JOIN`, that is the floppy is refused like the floppy's own
  letter, before the image is opened or created and before any sector
  is read or written. For an image that does not exist yet, DOS is
  asked about the directory it would be made in. If DOS gives no
  answer, FDIMG refuses rather than assume the image is elsewhere.
  Two things are not seen: before DOS 3.0 there is no such function
  (nor `SUBST` or `JOIN`), and only the path's drive letter is
  compared, so an `ASSIGN` there goes unnoticed; and a second drive
  letter given to a floppy drive by `DRIVER.SYS` is a drive of its own
  to DOS, which names no other.

## Building

Everything is built and tested on a Linux host, driven by GNU make, as
in [hello16](https://github.com/gr-dos/hello16):

    make                 # builds fdimg.exe
    make test            # host unit tests, then DOS tests under DOSBox-X
    make test-sanitize   # host unit tests under ASan and UBSan
    make test-grdos      # DOS tests on GR-DOS, booted in QEMU
    make clean

`make` runs `scripts/fetch-libc16`, which downloads the libc16 release
pinned in that script, checks its SHA-256 and unpacks it into
`build/libc16`; the release's `tools/fetch-watcom` then fetches the Open
Watcom snapshot libc16 was built with. This needs `curl`, `unzip`,
`sha256sum` and `xz`. To build against a libc16 checkout instead:

    make LIBC16_ROOT=../libc16

The build is reproducible: the same sources and toolchain give the same
`fdimg.exe`, which CI checks.

## Tests

There are several layers, because no single one can show everything:

- **Host unit tests** (`make unit`, part of `make test`). Everything
  except `src/biosdisk.c` is compiled for the host and run against
  `tests/mockdisk.c`, pretend drives that behave as a BIOS does and
  fail to order, and `tests/mockfile.c`, which makes each call on the
  image file fail to order. `tests/test_fat.c` checks boot-sector validation and
  the allocation plan; `tests/test_geom.c` the formats and the probe,
  for every format in every drive type; `tests/test_image.c` runs whole
  command lines and checks the exit status, the output, the image file
  and the disk: round trips of every format, allocated mode sector by
  sector, corrupt metadata, unreadable sectors with and without
  `--recover`, retries, write failures, write protection, verification
  mismatches, geometry mismatches and every safeguard.
  `tests/test_extract.c` builds FAT12 images entry by entry for `INFO`,
  `LIST` and `EXTRACT` of an image: every format, clusters larger than
  FDIMG's buffer, nested, empty and fragmented files and directories,
  names and wildcards, dates, times and attributes, every kind of
  broken chain, bad names and devices' names, directories that loop or
  have a name twice, FAT copies that disagree, truncated and foreign
  images, existing files, the image itself as a file to replace, failed
  writes, renames and directories, and Ctrl-C. Each checks that the
  image is unchanged and that no floppy drive was asked anything.
- **mtools** (`make test-mtools`, part of `make test`; needs `mtools`
  and `dosfstools`). FDIMG built for the host lists and extracts images
  that mtools and `mkfs.fat` made, in every format and three other
  layouts, and what it lists and extracts must be what `mcopy` extracts:
  the same files and bytes, sizes, dates and times, and directories.
- **DOSBox-X** (`make dostest`, part of `make test`; needs `dosbox-x`
  and `mtools`). The real `FDIMG.EXE` on floppy images mounted as `A:`
  and `B:`, for all eight formats, with the results compared on the
  host with the images and with what mtools says is allocated; and
  `INFO`, `LIST` and `EXTRACT` of images on `C:`, with no floppy image
  mounted, compared with what mtools extracts.
  `make dostest DOSBOX=$PWD/tests/dosbox-8086` runs it on an emulated
  8086, where a later CPU's instruction is an illegal opcode.
- **GR-DOS in QEMU** (`make test-grdos`; needs `qemu-system-i386`,
  `mtools`, `dosfstools`, `nasm` and `curl`). MS-DOS 4.00's kernel and a PC
  BIOS driving an emulated floppy controller, for the 360K, 720K, 1.2M,
  1.44M and 2.88M formats: a 720K disk in a 1.44M drive and a 360K disk
  in a 1.2M drive are found by reads that really fail, a 1.44M image is
  refused for a 720K disk, a write-protected disk refuses writes, and
  an empty drive fails without hanging `--recover`. An image on a
  `SUBST`, `JOIN` or `ASSIGN` name for the floppy is refused. Then
  GR-DOS is booted from the hard disk (made bootable by its own `SYS`,
  and `tests/mbr.asm`) with no floppy drive attached, and `INFO`,
  `LIST` and `EXTRACT` of images on `C:` are compared with mtools;
  `FAULT.COM` counts their BIOS calls on `A:` and `B:`, which must be
  none.
- **BIOS failures on GR-DOS** (part of `make test-grdos`). Neither
  emulator can produce a bad sector: DOSBox-X's BIOS never fails a
  read, and QEMU's controller ignores read errors. So
  `tests/fault.asm` is `FAULT.COM`, a test-only program that takes
  INT 13h, runs the real `FDIMG.EXE`, and makes the calls it is told to
  fail: a CRC error or a missing sector at a given cylinder, head and
  sector, once or every time; a disk change, from a read or write or
  from a change line; a drive that stops answering; a write that
  writes part of a track and then fails, and one that is then refused
  as write-protected; and Ctrl-C, typed into the
  BIOS keyboard buffer at a given call. The tests check the exit
  status, the messages (`FAULT` sends standard error to the output
  file), the image byte for byte with the one sector filled, the
  number of retries and resets FDIMG really made, the registers of the
  call that failed, that an existing image survives Ctrl-C, and that
  after a partial write or Ctrl-C the disk holds exactly as much of
  the image as FDIMG said. `FAULT` reports how many calls it failed,
  so a fault that never fired fails the test, and that it gave the
  vector back. `FDIMG.EXE` has no test code in it: it is the released
  program that is run.

- **Sprocket** (`make test-sprocket`; needs `cargo`, and fetches
  Sprocket). `--allocated` is meant to keep exactly what Sprocket's
  allocated-only imaging keeps, so the two are compared.
  `tests/xfixtures.c` makes FAT12 floppies that are the same every
  time: files on every format, an empty and a full disk, a sector after
  the last whole cluster, reserved sectors, one FAT, FAT copies that
  disagree, bad and reserved clusters and chains no directory names,
  file slack, and FAT, directory and data sectors that cannot be read.
  Each is imaged by FDIMG's own code (`tests/allocimg.c`, a host build)
  and by Sprocket's planner at a pinned commit (`tests/sprocket`), and
  the two whole images must be the same byte for byte. Malformed disks
  (a dozen kinds of bad boot sector, and one that cannot be read) must
  be refused by both. One disk is refused by FDIMG alone, by design: a
  FAT16 volume. Sectors that cannot be read are zeros in both images;
  that is this test's convention for comparing what is kept, not a
  statement of what Sprocket writes for them. This is a development
  and CI check: `FDIMG.EXE` contains nothing of Sprocket.

Emulators have no marginal disks, worn drives or PC/XT BIOS: FDIMG has
not yet been run on physical machines, nor timed on XT-class hardware.

## Releases

`VERSION` holds the version, MS-DOS style (`0.01`, `0.02`, ...), which
is compiled in and printed by `--version`. `main` only changes by
merging a pull request, and `.github/workflows/release.yml` tags and
publishes a release with `fdimg.exe`, its SHA-256 and `FDIMG.txt` when
a merge changes `VERSION`.

## Files

- `src/main.c`: the command line
- `src/image.c`: the `READ`, `WRITE`, `VERIFY` and `INFO` commands
- `src/extract.c`: the `LIST` and `EXTRACT` commands
- `src/fsimg.c`: the FAT12 filesystem in an image file: directories,
  chains and names
- `src/outfile.c`: making a file under a temporary name, for `READ`
  and `EXTRACT`
- `src/geom.c`: floppy formats, and finding the format of a disk
- `src/fat.c`: FAT12 boot sectors and the allocated-only plan
- `src/biosdisk.c`: INT 13h and the DOS calls, the only code that
  touches the machine (`src/disk.h` is its interface)
- `src/file.c`: the calls on DOS for the files FDIMG makes
  (`src/file.h`)
- `src/out.c`: writing text and numbers
- `help/FDIMG.txt`: the `HELP FDIMG` topic for GR-DOS
- `tests/`: the tests described above
- `scripts/fetch-libc16`: fetch the pinned libc16

## License

MIT. See `LICENSE`.
