#!/bin/sh
#
# Test fdimg.exe under DOSBox-X, on floppy images mounted as A: and B:,
# which DOSBox-X's BIOS serves through INT 13h.
#
# The host unit tests (make unit) check FDIMG's behaviour in detail, on
# pretend drives that can fail to order.  This checks that the real
# FDIMG.EXE does the same through a real INT 13h and DOS: every
# standard format is found, read, written and compared, byte for byte
# against the images the host made; allocated mode against what mtools
# says is free; and the safeguards.  DOSBox-X's drives never fail, so
# unreadable sectors are left to the unit tests.
#
# Each format gets a DOSBox-X session, with a disk of that format in A:
# (random bytes in every sector, then formatted and given files, so its
# free clusters are not zeros) and a blank formatted one in B:.  C: is
# the session's work directory, mounted from the host.  One batch file
# runs every DOS-side step, and the results are checked on the host
# afterwards.  Step N records fdimg's exit status in RN.TXT and its
# standard output in ON.TXT.  DOS cannot redirect standard error, so
# diagnostics are not checked here (the unit tests check them).
#
# To add a test: add a step to a steps file (command, then "call rc N")
# and the matching rc/check lines.
#
# Usage: tests/run.sh [path/to/fdimg.exe]
# Environment: DOSBOX (default dosbox-x), KEEP=1 to keep the work
#              directory.

set -u

top=$(cd "$(dirname "$0")/.." && pwd)
exe=${1:-$top/fdimg.exe}
DOSBOX=${DOSBOX:-dosbox-x}

for t in "$DOSBOX" mformat mcopy mdir mdel; do
    command -v "$t" >/dev/null || { echo "$t not found" >&2; exit 2; }
done
[ -f "$exe" ] || { echo "$exe not found" >&2; exit 2; }

work=$(mktemp -d "${TMPDIR:-/tmp}/dosfdimg.XXXXXX")
pass=0
fail=0
LC_ALL=C
# DOS's times are local; DOSBox-X and mtools take the host's zone
TZ=UTC
export LC_ALL TZ

ok()     { pass=$((pass + 1)); }
not_ok() { echo "FAIL: $*"; fail=$((fail + 1)); }

# check NAME COMMAND...
check() {
    name=$1
    shift
    if "$@"; then ok; else not_ok "$name"; fi
}

# rc STEP EXPECTED-STATUS, in the session directory $s
rc() {
    got=$(tr -d ' \r' < "$s/R$1.TXT" 2>/dev/null | sed 's/^rc//')
    if [ "$got" = "$2" ]; then
        ok
    else
        not_ok "$s step $1: exit status ${got:-missing}, expected $2"
    fi
}

# says STEP TEXT: step's output has a line containing TEXT
says() {
    if tr -d '\r' < "$s/O$1.TXT" 2>/dev/null | grep -qF -- "$2"; then
        ok
    else
        not_ok "$s step $1: output lacks '$2'"
        sed 's/^/    /' "$s/O$1.TXT" 2>/dev/null
    fi
}

# count STEP LABEL N: the summary line "LABEL N"
count() {
    got=$(tr -d '\r' < "$s/O$1.TXT" 2>/dev/null |
        sed -n "s/^$2 *\([0-9]*\)\$/\1/p")
    if [ "$got" = "$3" ]; then
        ok
    else
        not_ok "$s step $1: '$2' is ${got:-missing}, expected $3"
    fi
}

# mkdisk IMAGE FORMAT: a floppy of FORMAT (KB) with random bytes in
# every sector, then formatted
mkdisk() {
    head -c $(($2 * 1024)) /dev/urandom > "$1"
    mformat -f "$2" -i "$1" :: || exit 2
    [ "$(wc -c < "$1")" -eq $(($2 * 1024)) ] || {
        echo "mkdisk: $1 is not $2 KB" >&2
        exit 2
    }
}

# free_sectors IMAGE: sectors in free clusters, by mtools
free_sectors() {
    bytes=$(mdir -i "$1" :: | sed -n 's/^ *\([0-9 ]*\) bytes free.*/\1/p' |
        tr -d ' ')
    echo $((bytes / 512))
}

# rc_bat DIR: DIR/rc.bat, which records the exit status of step N
rc_bat() {
    cat > "$1/rc.bat" <<'EOS'
@echo off
if errorlevel 5 goto rc5
if errorlevel 4 goto rc4
if errorlevel 3 goto rc3
if errorlevel 2 goto rc2
if errorlevel 1 goto rc1
echo rc0 >c:\r%1.txt
goto end
:rc1
echo rc1 >c:\r%1.txt
goto end
:rc2
echo rc2 >c:\r%1.txt
goto end
:rc3
echo rc3 >c:\r%1.txt
goto end
:rc4
echo rc4 >c:\r%1.txt
goto end
:rc5
echo rc5 >c:\r%1.txt
:end
EOS
}

# session DIR A-IMAGE B-IMAGE: run DIR/steps.bat with the images as A:
# and B:.  The data rate limits are off: DOSBox-X otherwise takes as
# long as a real drive would.
session() {
    cp "$exe" "$1/fdimg.exe"
    rc_bat "$1"
    SDL_VIDEODRIVER=dummy SDL_AUDIODRIVER=dummy timeout 300 \
        "$DOSBOX" -defaultconf -silent -nogui -nomenu \
        -set "cpu cycles=max" \
        -set "dos floppy drive data rate limit=0" \
        -set "dos hard drive data rate limit=0" \
        -c "mount c \"$1\"" \
        -c "imgmount a \"$2\" -t floppy" \
        -c "imgmount b \"$3\" -t floppy" \
        -c "c:" -c "steps.bat" -c "exit" >"$1/dosbox.log" 2>&1
}

cd "$work" || exit 2
head -c 30000 /dev/urandom > one.dat
head -c 5000 /dev/urandom > two.dat
head -c 70000 /dev/urandom > gone.dat

# ------------------------------------------------------------------
# every format: INFO, READ in both modes, VERIFY, WRITE --verify

for kb in 160 180 320 360 720 1200 1440 2880; do
    s=f$kb
    mkdir $s
    sectors=$((kb * 2))
    case $kb in
        1200) name=1.2M ;;
        1440) name=1.44M ;;
        2880) name=2.88M ;;
        *)    name=${kb}K ;;
    esac

    # A: two files, and the clusters of a deleted third between them
    mkdisk src.img $kb
    mcopy -i src.img one.dat ::ONE.DAT &&
    mcopy -i src.img gone.dat ::GONE.DAT &&
    mcopy -i src.img two.dat ::TWO.DAT &&
    mdel -i src.img ::GONE.DAT || exit 2
    free=$(free_sectors src.img)
    cp src.img $s/src.img
    # B: formatted, and otherwise unlike A:
    mkdisk $s/dst.img $kb
    cp $s/dst.img dst0.img

    cat > $s/steps.bat <<'EOS'
@echo off
fdimg info a: >o1.txt
call rc 1
fdimg read a: raw.img >o2.txt
call rc 2
fdimg read a: alloc.img --allocated >o3.txt
call rc 3
fdimg verify a: raw.img >o4.txt
call rc 4
fdimg verify a: alloc.img >o5.txt
call rc 5
fdimg verify a: alloc.img --allocated >o6.txt
call rc 6
fdimg write raw.img b: --yes --verify >o7.txt
call rc 7
fdimg verify b: raw.img >o8.txt
call rc 8
EOS
    session "$work/$s" "$work/$s/src.img" "$work/$s/dst.img"

    rc 1 0
    says 1 "Disk          $name ("
    says 1 "Size          $sectors sectors, $((kb * 1024)) bytes"
    says 1 "Filesystem    FAT12, "
    says 1 "Allocated     $((sectors - free)) sectors to read, $free to skip"

    rc 2 0
    says 2 "Reading A: $name ("
    count 2 "Sectors read:" $sectors
    count 2 "Sectors skipped:" 0
    count 2 "Sectors unreadable:" 0
    check "$s: raw image is the disk" cmp -s $s/RAW.IMG src.img
    check "$s: READ left the disk alone" cmp -s $s/src.img src.img

    # the allocated image: whole, what is allocated the same (the
    # system area byte for byte, the files through mtools), and the
    # free clusters, which held random bytes, zeros
    rc 3 0
    count 3 "Sectors read:" $((sectors - free))
    count 3 "Sectors skipped:" $free
    count 3 "Sectors unreadable:" 0
    check "$s: allocated image is whole" \
        [ "$(wc -c < $s/ALLOC.IMG)" -eq $((kb * 1024)) ]
    system=$((sectors - free - 35000 / 512))    # an upper bound
    [ $system -gt 33 ] && system=33
    check "$s: allocated image keeps the system area" \
        cmp -s -n $((system * 512)) $s/ALLOC.IMG src.img
    check "$s: allocated image differs from the raw one" \
        sh -c "! cmp -s $s/ALLOC.IMG src.img"
    rm -f got1.dat got2.dat
    mcopy -i $s/ALLOC.IMG ::ONE.DAT got1.dat 2>/dev/null
    mcopy -i $s/ALLOC.IMG ::TWO.DAT got2.dat 2>/dev/null
    check "$s: allocated image keeps ONE.DAT" cmp -s got1.dat one.dat
    check "$s: allocated image keeps TWO.DAT" cmp -s got2.dat two.dat
    # zero sectors: all the free ones (random bytes are never 512 zeros)
    zero=$(od -An -v -tx1 -w512 $s/ALLOC.IMG | grep -c -v '[1-9a-f]')
    check "$s: $zero zero sectors in the allocated image, $free free" \
        [ "$zero" -ge "$free" ]
    zero=$(od -An -v -tx1 -w512 src.img | grep -c -v '[1-9a-f]')
    check "$s: the disk's free clusters are not zeros" [ "$zero" -lt "$free" ]

    rc 4 0
    says 4 "The disk and the image are the same."
    count 4 "Sectors compared:" $sectors
    rc 5 4
    says 5 "Different: sector "
    count 5 "Sectors different:" $free
    rc 6 0
    count 6 "Sectors compared:" $((sectors - free))
    count 6 "Sectors skipped:" $free

    rc 7 0
    count 7 "Sectors written:" $sectors
    count 7 "Sectors verified:" $sectors
    check "$s: written disk is the image" cmp -s $s/dst.img src.img
    check "$s: the disk was not that before" sh -c "! cmp -s dst0.img src.img"
    rc 8 0
done

# ------------------------------------------------------------------
# safeguards, on a 1.44M disk in A: and a 720K one in B:

s=safe
mkdir $s
mkdisk src.img 1440
mcopy -i src.img one.dat ::ONE.DAT || exit 2
cp src.img $s/src.img
mkdisk $s/dst.img 720
cp $s/dst.img dst0.img
cp src.img $s/same.img
printf 'precious' > $s/kept.img
cp $s/kept.img kept0.img
printf 'old' > $s/old.img
cp dst0.img $s/b720.img
# one byte of sector 1000 changed
cp src.img $s/changed.img
printf '\377\000' | dd of=$s/changed.img bs=1 seek=$((1000 * 512 + 17)) \
    count=1 conv=notrunc 2>/dev/null
[ "$(od -An -tx1 -j $((1000 * 512 + 17)) -N1 src.img | tr -d ' ')" = ff ] &&
    printf '\000' | dd of=$s/changed.img bs=1 seek=$((1000 * 512 + 17)) \
        count=1 conv=notrunc 2>/dev/null
head -c 1000 /dev/urandom > $s/short.img
printf 'n\r\n' > $s/no.txt
printf 'y\r\n' > $s/yes.txt

cat > $s/steps.bat <<'EOS'
@echo off
rem --- help, version, usage
fdimg --help >o1.txt
call rc 1
fdimg /? >o2.txt
call rc 2
fdimg --version >o3.txt
call rc 3
fdimg >o4.txt
call rc 4
fdimg read a: x.img --bogus >o5.txt
call rc 5
fdimg write a: same.img >o6.txt
call rc 6
rem --- an image file is not replaced unasked
fdimg read a: kept.img >o7.txt
call rc 7
fdimg READ A: OLD.IMG --OVERWRITE --QUIET >o8.txt
call rc 8
rem --- nor put on the disk being read
fdimg read a: a:\x.img >o9.txt
call rc 9
rem --- fixed disks
fdimg read c: x.img >o10.txt
call rc 10
fdimg write same.img c: --yes >o11.txt
call rc 11
fdimg info c: >o12.txt
call rc 12
rem --- WRITE: the image must fit the disk, and be a floppy's size
fdimg write same.img b: --yes >o13.txt
call rc 13
fdimg write short.img b: --yes >o14.txt
call rc 14
fdimg write same.img b: --yes --geometry=1.44M >o15.txt
call rc 15
rem --- WRITE asks, and writes only on Y
fdimg write b720.img b: <no.txt >o16.txt
call rc 16
fdimg verify b: b720.img >o17.txt
call rc 17
rem --- VERIFY: differences and sizes
fdimg verify a: changed.img >o18.txt
call rc 18
fdimg verify a: b720.img >o19.txt
call rc 19
fdimg verify a: nosuch.img >o20.txt
call rc 20
rem --- told the geometry, and one the drive cannot have
fdimg read a: geom.img --geometry=80/2/18 >o21.txt
call rc 21
fdimg read b: wrong.img --geometry=1.44M --recover >o22.txt
call rc 22
fdimg read b: opts.img --geometry=720k --retries=0 --recover --fill=e5 >o23.txt
call rc 23
rem --- and at last a write, answered Y
fdimg write b720.img b: <yes.txt >o24.txt
call rc 24
EOS
# what steps 13 to 23 must leave on B:
cp $s/dst.img b-before.img
session "$work/$s" "$work/$s/src.img" "$work/$s/dst.img"

rc 1 0
says 1 "Usage: FDIMG READ drive: image [options]"
rc 2 0
check "$s step 2: /? same as --help" cmp -s $s/O1.TXT $s/O2.TXT
rc 3 0
check "$s step 3: version" [ "$(tr -d '\r' < $s/O3.TXT)" = \
    "fdimg (dos-fdimg16) $(cat "$top/VERSION")" ]
rc 4 2
rc 5 2
check "$s step 5: no image" [ ! -e $s/X.IMG ]
rc 6 2

rc 7 1
check "$s step 7: image not replaced" cmp -s $s/kept.img kept0.img
rc 8 0
check "$s step 8: --quiet says nothing of progress" \
    sh -c "! grep -q Reading $s/O8.TXT"
count 8 "Sectors read:" 2880
# (the new file has the name as the command line gave it: DOSBox-X's C:
# is a directory of the host's, where OLD.IMG is not old.img)
check "$s step 8: image replaced" cmp -s $s/[Oo][Ll][Dd].[Ii][Mm][Gg] src.img
check "$s step 8: no temporary file left" \
    sh -c "! ls $s | grep -q '^~FDI'"
rc 9 1

rc 10 1
rc 11 1
rc 12 1
check "$s: no image of a fixed disk" [ ! -e $s/X.IMG ]

rc 13 1
rc 14 1
rc 15 1
rc 16 1
says 16 "Continue (Y/N)?"
says 16 "Nothing was written."
rc 17 0

rc 18 4
says 18 "Different: sector 1000 (cylinder 27, head 1, sector 11): byte 17 is "
count 18 "Sectors different:" 1
count 18 "Sectors compared:" 2880
rc 19 1
rc 20 1

rc 21 0
check "$s step 21: image by --geometry is the disk" cmp -s $s/GEOM.IMG src.img

# DOSBox-X makes B: a 720K drive for its 720K image, and a 720K drive
# does not take 1.44M disks.  (Reading a disk as a format it is not in,
# with --recover, is in the unit tests: DOSBox-X's BIOS would not fail.)
rc 22 1
check "$s step 22: no image" [ ! -e $s/WRONG.IMG ]
rc 23 0
count 23 "Sectors read:" 1440
count 23 "Sectors unreadable:" 0
check "$s step 23: image is the disk" cmp -s $s/OPTS.IMG b-before.img

rc 24 0
says 24 "Continue (Y/N)?"
count 24 "Sectors written:" 1440
check "$s: A: was never written" cmp -s $s/src.img src.img
check "$s: B: holds what was there before" cmp -s $s/dst.img b-before.img

# ------------------------------------------------------------------
# the files in images on C:, with no floppy drive mounted: INFO, LIST
# and EXTRACT of a 1.44M and a 360K image made with mtools, compared on
# the host with what mtools extracts from them

# fill IMAGE: nested, empty and fragmented, with times DOS can hold
fill() {
    touch -d '1999-12-31 23:59:58' one.dat
    touch -d '2001-02-03 04:05:06' two.dat
    touch -d '2010-10-10 10:10:10' gone.dat
    : > zero.dat
    touch -d '1980-01-01 00:00:00' zero.dat
    mlabel -i "$1" ::FILES &&
    mcopy -m -i "$1" one.dat ::ONE.DAT &&
    mcopy -m -i "$1" gone.dat ::GONE.DAT &&
    mcopy -m -i "$1" zero.dat ::ZERO.DAT &&
    mmd -i "$1" ::DIR ::DIR/SUB ::EMPTY &&
    mcopy -m -i "$1" two.dat ::DIR/TWO.DAT &&
    mdel -i "$1" ::GONE.DAT &&
    cat one.dat gone.dat > frag.dat && touch -d '2020-02-29 12:34:56' frag.dat &&
    mcopy -m -i "$1" frag.dat ::DIR/SUB/FRAG.DAT &&
    mattrib -i "$1" +r ::DIR/TWO.DAT || exit 2
}

# tree DIR: its files' "path size time", and its directories
tree() {
    (cd "$1" && find . -mindepth 1 -printf '%y %P %s %TY-%Tm-%Td %TT\n' |
        sed 's/\.[0-9]* *$//; s/^d \([^ ]*\) .*/d \1/' | sort)
}

s=files
mkdir $s
mformat -C -f 1440 -i $s/disk1.img :: && fill $s/disk1.img
mformat -C -f 360 -i $s/disk2.img :: && fill $s/disk2.img
cp $s/disk1.img disk1.img
cp $s/disk2.img disk2.img
for n in 1 2; do
    mkdir ref$n
    mcopy -s -m -n -i disk$n.img '::*' ref$n/ || exit 2
    chmod -R u+w ref$n
done
cat > $s/steps.bat <<'EOS'
@echo off
fdimg info disk1.img >o1.txt
call rc 1
fdimg list disk1.img --recursive >o2.txt
call rc 2
mkdir out1
fdimg extract disk1.img --all -C out1 >o3.txt
call rc 3
mkdir out2
fdimg EXTRACT DISK2.IMG --ALL -C C:\OUT2\ >o4.txt
call rc 4
fdimg extract disk1.img one.dat -C out1 >o5.txt
call rc 5
mkdir some
cd some
c:\fdimg extract ..\disk1.img dir\sub\frag.dat "*.dat" >..\o6.txt
call c:\rc 6
cd ..
fdimg extract disk1.img nosuch.dat -C some >o7.txt
call rc 7
fdimg list disk2.img dir >o8.txt
call rc 8
fdimg info disk2.img >o9.txt
call rc 9
fdimg extract disk1.img one.dat -C out1 --overwrite >o10.txt
call rc 10
EOS
# no imgmount: no floppy drive is used, nor needs to be there
cp "$exe" $s/fdimg.exe
rc_bat $s
SDL_VIDEODRIVER=dummy SDL_AUDIODRIVER=dummy timeout 300 \
    "$DOSBOX" -defaultconf -silent -nogui -nomenu \
    -set "cpu cycles=max" \
    -set "dos hard drive data rate limit=0" \
    -c "mount c \"$work/$s\"" \
    -c "c:" -c "steps.bat" -c "exit" >"$s/dosbox.log" 2>&1

rc 1 0
says 1 "Disk          1.44M ("
says 1 "Filesystem    FAT12, "
says 1 "Volume label  FILES"
rc 2 0
says 2 "  DIR\\SUB\\FRAG.DAT"
says 2 "1999-12-31 23:59:58  ----A     30000  ONE.DAT"
says 2 "  D----     <DIR>  EMPTY"
says 2 "Files         4, "
rc 3 0
says 3 "Files extracted:          4"
says 3 "Directories made:         3"
rc 4 0
for n in 1 2; do
    # DOS made the names; the host keeps them as DOS gave them
    check "$s: EXTRACT of disk$n is what mtools extracts" \
        diff -r $s/[Oo][Uu][Tt]$n ref$n
    tree $s/[Oo][Uu][Tt]$n | tr a-z A-Z > got$n.txt
    tree ref$n | tr a-z A-Z > want$n.txt
    check "$s: disk$n's files have their sizes and times" \
        cmp -s got$n.txt want$n.txt
done
check "$s: the images are unchanged" \
    sh -c "cmp -s $s/disk1.img disk1.img && cmp -s $s/disk2.img disk2.img"
rc 5 1                          # ONE.DAT is there
rc 6 0
says 6 "Files extracted:          3"
check "$s: names and wildcards" \
    sh -c "cmp -s $s/[Ss][Oo][Mm][Ee]/[Dd][Ii][Rr]/[Ss][Uu][Bb]/[Ff][Rr][Aa][Gg].[Dd][Aa][Tt] frag.dat &&
           cmp -s $s/[Ss][Oo][Mm][Ee]/[Oo][Nn][Ee].[Dd][Aa][Tt] one.dat"
rc 7 1
rc 8 0
says 8 "Directory     \\DIR"
says 8 "  TWO.DAT"
rc 9 0
says 9 "Disk          360K ("
rc 10 0

# ------------------------------------------------------------------

echo "$pass passed, $fail failed"
if [ "$fail" -ne 0 ] || [ "${KEEP:-0}" = 1 ]; then
    echo "work directory: $work"
else
    rm -rf "$work"
fi
[ "$fail" -eq 0 ]
