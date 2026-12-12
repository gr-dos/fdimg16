#!/bin/sh
#
# Test fdimg.exe on GR-DOS itself (MS-DOS 4.00's kernel and COMMAND.COM),
# booted from its release's 1.44 MB floppy in headless QEMU.
#
# Unlike DOSBox-X, whose INT 13h reads a disk image directly and never
# fails, this is a PC BIOS (SeaBIOS) driving an emulated floppy
# controller under a real DOS kernel: the drive has a type of its own, a
# disk of a smaller format is found by reads that really fail (a 720K
# disk in a 1.44M drive, a 360K one in a 1.2M drive), a write-protected
# disk refuses writes, and an empty drive fails every call.
#
# Drives: A: is a copy of the GR-DOS floppy, with fdimg and the batch
# files; B: the floppy under test; C: a hard disk image, for the image
# files and the results.  AUTOEXEC.BAT runs the steps, then OFF.COM ends
# QEMU through its isa-debug-exit port.  Each kind of disk in B: is a
# boot of its own.
#
# The GR-DOS release is downloaded once into build/grdos and checked
# against the SHA-256 below.
#
# Last, LIST, EXTRACT and INFO of image files are run on GR-DOS booted
# from the hard disk, with no floppy drive attached at all.
#
# Usage: tests/grdos.sh [path/to/fdimg.exe [path/to/fault.com
#                       [path/to/mbr.bin]]]
# Environment: QEMU (default qemu-system-i386), KEEP=1 to keep the work
#              directory.

set -u

GRDOS_VERSION=0.06
GRDOS_IMAGE=gr-dos-$GRDOS_VERSION-1440k.img
GRDOS_SHA256=b584530434fedbbdf006ef621b24fc244923fa06966999f4f4786ae35cf1ce79
GRDOS_URL=https://github.com/gr-dos/gr-dos/releases/download/v$GRDOS_VERSION/$GRDOS_IMAGE

top=$(cd "$(dirname "$0")/.." && pwd)
exe=${1:-$top/fdimg.exe}
fault=${2:-$top/build/fault.com}
mbr=${3:-$top/build/mbr.bin}
QEMU=${QEMU:-qemu-system-i386}

for t in "$QEMU" curl mformat mcopy mdir mdel mmd mlabel mattrib mkfs.fat; do
    command -v "$t" >/dev/null || { echo "$t not found" >&2; exit 2; }
done
[ -f "$exe" ] || { echo "$exe not found" >&2; exit 2; }
[ -f "$fault" ] || { echo "$fault not found (make build/fault.com)" >&2; exit 2; }
[ -f "$mbr" ] || { echo "$mbr not found (make build/mbr.bin)" >&2; exit 2; }

cache=$top/build/grdos
mkdir -p "$cache"
if ! echo "$GRDOS_SHA256  $cache/$GRDOS_IMAGE" | sha256sum -c --status 2>/dev/null; then
    curl -fsSL -o "$cache/$GRDOS_IMAGE.tmp" "$GRDOS_URL" || exit 2
    echo "$GRDOS_SHA256  $cache/$GRDOS_IMAGE.tmp" | sha256sum -c --quiet || exit 2
    mv "$cache/$GRDOS_IMAGE.tmp" "$cache/$GRDOS_IMAGE"
fi

work=$(mktemp -d "${TMPDIR:-/tmp}/grdosfdimg.XXXXXX")
pass=0
fail=0
LC_ALL=C
# DOS's times are local; mtools takes the host's zone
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

# rc STEP EXPECTED-STATUS, in the boot's directory $s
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

# ------------------------------------------------------------------
# fixtures

HD_CYLINDERS=65
HD_HEADS=16
HD_SECTORS=63
HD_OFFSET=$((HD_SECTORS * 512))

# bytes N VALUE: VALUE as N little-endian bytes, as printf escapes
bytes() {
    n=$1 v=$2 r=
    while [ "$n" -gt 0 ]; do
        r="$r\\$(printf '%03o' $((v % 256)))"
        v=$((v / 256))
        n=$((n - 1))
    done
    printf '%s' "$r"
}

# mkhdd IMAGE: a 32 MB hard disk image with one active FAT16 primary
# partition filling it
mkhdd() {
    rm -f "$1"
    total=$((HD_CYLINDERS * HD_HEADS * HD_SECTORS))
    size=$((total - HD_SECTORS))
    last=$((HD_CYLINDERS - 1))
    truncate -s $((total * 512)) "$1"
    # the partition entry: active, CHS 0/1/1 to the last cylinder's last
    # sector, type 6 (FAT16 over 32 MB), LBA start and length
    entry="\\200\\001\\001\\000\\006$(bytes 1 $((HD_HEADS - 1)))"
    entry="$entry$(bytes 1 $((HD_SECTORS | (last / 256) * 64)))$(bytes 1 $((last % 256)))"
    entry="$entry$(bytes 4 $HD_SECTORS)$(bytes 4 $size)"
    # shellcheck disable=SC2059
    printf "$entry" | dd of="$1" bs=1 seek=446 conv=notrunc 2>/dev/null
    printf '\125\252' | dd of="$1" bs=1 seek=510 conv=notrunc 2>/dev/null
    # one reserved sector and no alignment, as DOS FORMAT lays it out:
    # MS-DOS 4.00 hangs reading the root directory of mkfs.fat's
    # default, aligned layout (4 reserved sectors)
    mkfs.fat -F 16 -s 4 -a -R 1 -g $HD_HEADS/$HD_SECTORS -h $HD_SECTORS \
        -n FDIMGTEST --offset $HD_SECTORS "$1" $((size / 2)) >/dev/null
    # MS-DOS 4.00's IO.SYS (SETHARD) believes a hard disk's boot sector
    # only if its OEM name starts with MSDOS, IBM or OS2
    printf 'MSDOS5.0' | dd of="$1" bs=1 seek=$((HD_OFFSET + 3)) conv=notrunc 2>/dev/null
}

# mkdisk IMAGE KB: a floppy of KB with random bytes in every sector,
# then formatted, with two files and the clusters of a deleted third
mkdisk() {
    head -c $(($2 * 1024)) /dev/urandom > "$1"
    mformat -f "$2" -i "$1" :: &&
    mcopy -i "$1" one.dat ::ONE.DAT &&
    mcopy -i "$1" gone.dat ::GONE.DAT &&
    mcopy -i "$1" two.dat ::TWO.DAT &&
    mdel -i "$1" ::GONE.DAT || exit 2
}

# free_sectors IMAGE: sectors in free clusters, by mtools
free_sectors() {
    b=$(mdir -i "$1" :: | sed -n 's/^ *\([0-9 ]*\) bytes free.*/\1/p' |
        tr -d ' ')
    echo $((b / 512))
}

# crlf < text > text with DOS line ends
crlf() { sed 's/$/\r/'; }

rc_bat() {
    cat <<'EOS'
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

# boot DIR B-ARGS...: boot GR-DOS with DIR/steps.txt as its steps and
# DIR/hd.img as C:, the rest being QEMU's arguments for drive B:; then
# fetch the results and the images FDIMG made into DIR
boot() {
    d=$1
    shift
    cp "$cache/$GRDOS_IMAGE" "$d/boot.img"
    chmod u+w "$d/boot.img"
    rc_bat | crlf > "$d/rc.bat"
    crlf > "$d/steps.bat" < "$d/steps.txt"
    printf '@echo off\r\npath a:\\\r\ncall steps.bat\r\noff\r\n' > "$d/autoexec.bat"
    # mov al,0; out 0f4h,al: QEMU exits with status 1; int 20h if not
    printf '\260\000\346\364\315\040' > "$d/off.com"
    mcopy -o -i "$d/boot.img" "$exe" ::FDIMG.EXE
    mcopy -o -i "$d/boot.img" "$fault" ::FAULT.COM
    mcopy -o -i "$d/boot.img" "$d/rc.bat" "$d/steps.bat" "$d/autoexec.bat" \
        "$d/off.com" ::
    timeout 300 "$QEMU" -display none -no-reboot -m 4 \
        -device isa-debug-exit,iobase=0xf4,iosize=0x01 \
        -drive "file=$d/boot.img,if=floppy,index=0,format=raw" \
        "$@" \
        -drive "file=$d/hd.img,if=none,format=raw,id=hd0" \
        -device "ide-hd,drive=hd0,bus=ide.0,unit=0,cyls=$HD_CYLINDERS,heads=$HD_HEADS,secs=$HD_SECTORS" \
        -boot a >"$d/qemu.log" 2>&1
    status=$?
    # 1 is OFF.COM's exit; anything else is a hang (124) or a crash
    if [ "$status" -ne 1 ]; then
        not_ok "$d: QEMU exit status $status, expected 1 (OFF.COM)"
    fi
    mcopy -n -i "$d/hd.img@@$HD_OFFSET" '::R*.TXT' '::O*.TXT' "$d/" 2>/dev/null
    mcopy -n -i "$d/hd.img@@$HD_OFFSET" '::*.IMG' "$d/" 2>/dev/null
}

cd "$work" || exit 2
head -c 30000 /dev/urandom > one.dat
head -c 5000 /dev/urandom > two.dat
head -c 70000 /dev/urandom > gone.dat
mkhdd hd0.img

# ------------------------------------------------------------------
# A disk of each format QEMU has a drive for: found, read in both
# modes, compared, and written over with another image.  QEMU gives a
# 720K disk a 1.44M drive and a 360K disk a 1.2M one, so those two are
# found by reads that fail.

for kb in 360 720 1200 1440 2880; do
    s=g$kb
    mkdir $s
    sectors=$((kb * 2))
    case $kb in
        1200) name=1.2M ;;
        1440) name=1.44M ;;
        2880) name=2.88M ;;
        *)    name=${kb}K ;;
    esac

    mkdisk src.img $kb
    free=$(free_sectors src.img)
    cp src.img $s/b.img
    # NEW.IMG on C: another disk of the format, to write over B:
    mkdisk new.img $kb
    cp hd0.img $s/hd.img
    mcopy -i "$s/hd.img@@$HD_OFFSET" new.img ::NEW.IMG || exit 2

    cat > $s/steps.txt <<'EOS'
fdimg info b: >c:\o1.txt
call rc 1
fdimg read b: c:\raw.img >c:\o2.txt
call rc 2
fdimg read b: c:\alloc.img --allocated >c:\o3.txt
call rc 3
fdimg verify b: c:\raw.img >c:\o4.txt
call rc 4
fdimg verify b: c:\alloc.img >c:\o5.txt
call rc 5
fdimg verify b: c:\alloc.img --allocated >c:\o6.txt
call rc 6
fdimg read b: c:\raw.img >c:\o7.txt
call rc 7
fdimg read b: b:\x.img >c:\o8.txt
call rc 8
fdimg write c:\new.img b: --yes --verify >c:\o9.txt
call rc 9
fdimg verify b: c:\new.img >c:\o10.txt
call rc 10
EOS
    boot $s -drive "file=$s/b.img,if=floppy,index=1,format=raw"

    rc 1 0
    says 1 "Disk          $name ("
    says 1 "Size          $sectors sectors, $((kb * 1024)) bytes"
    says 1 "Allocated     $((sectors - free)) sectors to read, $free to skip"
    rc 2 0
    count 2 "Sectors read:" $sectors
    count 2 "Sectors unreadable:" 0
    check "$s: raw image is the disk" cmp -s $s/RAW.IMG src.img
    rc 3 0
    count 3 "Sectors read:" $((sectors - free))
    count 3 "Sectors skipped:" $free
    check "$s: allocated image is whole" \
        [ "$(wc -c < $s/ALLOC.IMG)" -eq $((kb * 1024)) ]
    rm -f got1.dat got2.dat
    mcopy -i $s/ALLOC.IMG ::ONE.DAT got1.dat 2>/dev/null
    mcopy -i $s/ALLOC.IMG ::TWO.DAT got2.dat 2>/dev/null
    check "$s: allocated image keeps ONE.DAT" cmp -s got1.dat one.dat
    check "$s: allocated image keeps TWO.DAT" cmp -s got2.dat two.dat
    zero=$(od -An -v -tx1 -w512 $s/ALLOC.IMG | grep -c -v '[1-9a-f]')
    check "$s: $zero zero sectors in the allocated image, $free free" \
        [ "$zero" -ge "$free" ]
    rc 4 0
    says 4 "The disk and the image are the same."
    rc 5 4
    count 5 "Sectors different:" $free
    rc 6 0
    count 6 "Sectors skipped:" $free
    rc 7 1                      # RAW.IMG exists
    rc 8 1                      # the image on the disk being read
    rc 9 0
    count 9 "Sectors written:" $sectors
    count 9 "Sectors verified:" $sectors
    check "$s: written disk is the image" cmp -s $s/b.img new.img
    rc 10 0
done

# ------------------------------------------------------------------
# What a real controller refuses: a 1.44M image for the 720K disk in a
# 1.44M drive; a write-protected disk; an empty drive.
#
# (Not tried here: reading a disk as a format it is not in.  QEMU's
# controller, asked for 18 sectors of a 9-sector track, carries on into
# the next track without an error, as no real one does; only a read
# that starts beyond the track fails.  The unit tests have that.)

s=gbad
mkdir $s
mkdisk src.img 720
cp src.img $s/b.img
mkdisk big.img 1440
cp hd0.img $s/hd.img
mcopy -i "$s/hd.img@@$HD_OFFSET" big.img ::BIG.IMG || exit 2
cat > $s/steps.txt <<'EOS'
fdimg write c:\big.img b: --yes >c:\o1.txt
call rc 1
fdimg verify b: c:\big.img >c:\o2.txt
call rc 2
fdimg write c:\big.img b: --yes --geometry=1.44M >c:\o3.txt
call rc 3
EOS
boot $s -drive "file=$s/b.img,if=floppy,index=1,format=raw"
rc 1 1
rc 2 1
# --geometry does not get an image written to a disk that is plainly
# of another format
rc 3 1
check "$s: the disk was not written" cmp -s $s/b.img src.img

# ... nor a smaller image to part of a larger disk
s=gpart
mkdir $s
mkdisk src.img 1440
cp src.img $s/b.img
mkdisk small.img 720
cp hd0.img $s/hd.img
mcopy -i "$s/hd.img@@$HD_OFFSET" small.img ::SMALL.IMG || exit 2
head -c $((60 * 2 * 18 * 512)) src.img > sixty.img
mcopy -i "$s/hd.img@@$HD_OFFSET" sixty.img ::SIXTY.IMG || exit 2
cat > $s/steps.txt <<'EOS'
fdimg write c:\small.img b: --yes >c:\o1.txt
call rc 1
fdimg write c:\small.img b: --yes --geometry=720K >c:\o2.txt
call rc 2
fdimg write c:\sixty.img b: --yes --geometry=60/2/18 >c:\o3.txt
call rc 3
EOS
boot $s -drive "file=$s/b.img,if=floppy,index=1,format=raw"
rc 1 1
rc 2 1
# 3: sixty of the disk's eighty cylinders
rc 3 1
check "$s: the disk was not written" cmp -s $s/b.img src.img

# Other names for the floppy: SUBST, JOIN and ASSIGN.  The image is
# refused wherever DOS says the path is really on the disk in B:, and
# nothing is created on, or written to, that disk.  FAULT.COM (see
# below) is here only to put what FDIMG says on standard error in the
# output file, which COMMAND.COM cannot.  With C: assigned to B: nothing
# may be redirected to C:, so that step's results go to A:.
s=galias
mkdir $s
mkdisk src.img 1440
mcopy -i src.img two.dat ::OLD.IMG || exit 2
cp src.img $s/b.img
cp hd0.img $s/hd.img
cat > $s/steps.txt <<'EOS'
subst e: b:\
dir e:\old.img >c:\o1.txt
a:\fault e 1 0 0 0 0 0 0 0 a:\fdimg.exe read b: e:\new.img >c:\o2.txt
call rc 2
fdimg read b: e:new.img --overwrite >c:\o3.txt
call rc 3
fdimg read b: e:\old.img --overwrite >c:\o4.txt
call rc 4
a:\fault e 1 0 0 0 0 0 0 0 a:\fdimg.exe verify b: e:\old.img >c:\o5.txt
call rc 5
a:\fault e 1 0 0 0 0 0 0 0 a:\fdimg.exe write e:\old.img b: --yes >c:\o6.txt
call rc 6
e:
fdimg read b: rel.img >c:\o7.txt
call rc 7
a:
subst e: /d
subst e: c:\
fdimg read b: e:\viac.img >c:\o8.txt
call rc 8
subst e: /d
join b: c:\flop
dir c:\flop\old.img >c:\o9.txt
a:\fault e 1 0 0 0 0 0 0 0 a:\fdimg.exe read b: c:\flop\new.img >c:\o10.txt
call rc 10
fdimg verify b: c:\flop\old.img >c:\o11.txt
call rc 11
join b: /d
assign c=b
dir c:old.img >a:\o12.txt
fdimg read b: c:\new.img >a:\o13.txt
if errorlevel 2 goto a2
if errorlevel 1 goto a1
echo rc0 >a:\r13.txt
goto a9
:a1
echo rc1 >a:\r13.txt
goto a9
:a2
echo rc2 >a:\r13.txt
:a9
assign
copy a:\o12.txt c:\ >nul
copy a:\r13.txt c:\ >nul
fdimg read b: c:\plain.img >c:\o14.txt
call rc 14
EOS
boot $s -drive "file=$s/b.img,if=floppy,index=1,format=raw"
check "$s: SUBST E: is B:" grep -qi 'OLD *IMG' $s/O1.TXT
rc 2 1
says 2 "the image file cannot be on the disk in the drive being imaged"
rc 3 1
rc 4 1
rc 5 1
says 5 "the image file cannot be on the disk in the drive being imaged"
rc 6 1
says 6 "the image file cannot be on the disk in the drive being imaged"
rc 7 1
rc 8 0
check "$s step 8: through SUBST to C: is allowed" cmp -s $s/VIAC.IMG src.img
check "$s: JOIN puts B: in C:\\FLOP" grep -qi 'OLD *IMG' $s/O9.TXT
rc 10 1
says 10 "the image file cannot be on the disk in the drive being imaged"
rc 11 1
check "$s: ASSIGN C=B" grep -qi 'OLD *IMG' $s/O12.TXT
rc 13 1
rc 14 0
check "$s step 14: read without another name" cmp -s $s/PLAIN.IMG src.img
check "$s: nothing was made on, or written to, the disk" cmp -s $s/b.img src.img

# ------------------------------------------------------------------
# What no emulator's disk does: BIOS errors.  FAULT.COM (tests/fault.asm)
# takes INT 13h around the real FDIMG.EXE and fails the calls it is
# told to, so that this is FDIMG's own INT 13h code meeting CRC errors,
# missing sectors, retries, a changed disk, a drive that stops, a write
# that fails part way, and Ctrl-C.  FAULT also sends FDIMG's standard
# error to the output file, says how many calls it failed (a fault
# that never fired proves nothing), and that it gave the vector back.
#
# The bad sector is cylinder 5, head 1, sector 7 of a 1.44M disk:
bad=$(((5 * 2 + 1) * 18 + 6))

# with_sector IMAGE LBA OCTAL: IMAGE with that sector filled with the
# byte, on stdout
with_sector() {
    head -c $(($2 * 512)) "$1"
    head -c 512 /dev/zero | tr '\0' "\\$3"
    tail -c +$((($2 + 1) * 512 + 1)) "$1"
}

# field STEP WORD: the number after WORD in FAULT's report
field() {
    tr -d '\r' < "$s/O$1.TXT" | sed -n "s/^fault: .*$2 \([0-9]*\).*/\1/p"
}

s=gfault
mkdir $s
mkdisk src.img 1440
cp src.img $s/b.img
mkdisk new.img 1440
cp hd0.img $s/hd.img
mcopy -i "$s/hd.img@@$HD_OFFSET" src.img ::SRC.IMG || exit 2
mcopy -i "$s/hd.img@@$HD_OFFSET" new.img ::NEW.IMG || exit 2
mcopy -i "$s/hd.img@@$HD_OFFSET" two.dat ::KEEP.IMG || exit 2
cat > $s/steps.txt <<'EOS'
a:\fault e 1 2 5 1 7 0 65535 16 a:\fdimg.exe read b: c:\t1.img >c:\o1.txt
call rc 1
a:\fault e 1 2 5 1 7 0 65535 16 a:\fdimg.exe read b: c:\t2.img --recover --fill=e5 >c:\o2.txt
call rc 2
a:\fault e 1 2 5 1 7 0 65535 4 a:\fdimg.exe read b: c:\t3.img --recover --retries=0 >c:\o3.txt
call rc 3
a:\fault e 1 2 5 1 7 0 1 16 a:\fdimg.exe read b: c:\t4.img >c:\o4.txt
call rc 4
a:\fault e 1 2 0 0 0 20 1 6 a:\fdimg.exe read b: c:\t5.img >c:\o5.txt
call rc 5
a:\fault e 1 2 0 0 0 20 65535 128 a:\fdimg.exe read b: c:\t6.img --recover >c:\o6.txt
call rc 6
a:\fault c 1 22 0 0 0 5 1 6 a:\fdimg.exe read b: c:\t7.img >c:\o7.txt
call rc 7
a:\fault e 1 2 5 1 7 0 65535 16 a:\fdimg.exe verify b: c:\src.img >c:\o8.txt
call rc 8
a:\fault k 1 2 0 0 0 30 1 0 a:\fdimg.exe read b: c:\keep.img --overwrite >c:\o9.txt
call rc 9
a:\fault e 1 3 0 0 0 0 65535 3 a:\fdimg.exe write c:\new.img b: --yes >c:\o10.txt
call rc 10
a:\fault e 1 2 5 1 7 0 65535 16 a:\fdimg.exe read b: c:\t11.img --allocated >c:\o11.txt
call rc 11
dir c:\ >c:\o12.txt
fdimg verify b: c:\src.img >c:\o13.txt
call rc 13
a:\fault p 1 3 0 0 6 0 65535 16 a:\fdimg.exe write c:\new.img b: --yes >c:\o14.txt
call rc 14
a:\fault w 1 3 0 0 6 0 1 16 a:\fdimg.exe write c:\new.img b: --yes >c:\o15.txt
call rc 15
EOS
boot $s -drive "file=$s/b.img,if=floppy,index=1,format=raw"
for n in 1 2 3 4 5 6 7 8 9 10 11 14 15; do
    says $n "vector restored"
done
# 1: a sector with a CRC error.  The track is read twice and the sector
# four times (--retries=3), each followed by a reset, and with no
# --recover there is no image.  The first failed call was for 18
# sectors from sector 1 of cylinder 5, head 1, drive 1.
rc 1 1
says 1 "sector 204 (cylinder 5, head 1, sector 7): data error (CRC)"
says 1 "so there is no image"
says 1 "first AX=0212 CX=0501 DX=0101"
check "$s step 1: six failed reads" [ "$(field 1 fired)" = 6 ]
check "$s step 1: a reset after each" [ "$(field 1 resets)" = 7 ]
check "$s step 1: no image" [ ! -e $s/T1.IMG ]
# 2: with --recover the sector is filled and the rest is the disk's
rc 2 3
says 2 "Sectors read:        2879"
says 2 "Sectors unreadable:     1"
with_sector src.img $bad 345 > want.img
check "$s step 2: the image is the disk with one sector filled" \
    cmp -s $s/T2.IMG want.img
# 3: a sector that is not found, with no retries: once in the track,
# once alone
rc 3 3
says 3 "sector not found (BIOS status 04h)"
check "$s step 3: two failed reads" [ "$(field 3 fired)" = 2 ]
with_sector src.img $bad 000 > want.img
check "$s step 3: the image is the disk with one sector zeroed" \
    cmp -s $s/T3.IMG want.img
# 4: an error that does not come again: the retry reads the track
rc 4 0
check "$s step 4: one failed read" [ "$(field 4 fired)" = 1 ]
says 4 "Sectors unreadable:     0"
check "$s step 4: the image is the disk" cmp -s $s/T4.IMG src.img
# 5: the disk is changed at the 21st read: that is the last read, the
# change is not a sector to fill, and there is no image
rc 5 1
says 5 "was changed while FDIMG was using it"
check "$s step 5: no read after the change" [ "$(field 5 reads)" = 21 ]
check "$s step 5: no image" [ ! -e $s/T5.IMG ]
# 6: the drive stops answering, with --recover: not 2,500 sectors to fill
rc 6 1
says 6 "is not ready"
check "$s step 6: no read after it" [ "$(field 6 reads)" = 21 ]
check "$s step 6: no image" [ ! -e $s/T6.IMG ]
# 7: a drive with a change line, which says "changed" when asked the
# sixth time: no read is made after that
rc 7 1
says 7 "was changed while FDIMG was using it"
check "$s step 7: the change line was asked" [ "$(field 7 fired)" = 1 ]
check "$s step 7: read only before the change" [ "$(field 7 reads)" -lt 21 ]
check "$s step 7: no image" [ ! -e $s/T7.IMG ]
# 8: VERIFY of a disk with a sector it cannot read is not a match
rc 8 1
says 8 "Sectors unreadable:     1"
says 8 "it was not all compared"
# 9: Ctrl-C during READ --overwrite: the image that was there stays,
# and no temporary file does
rc 9 1
says 9 "interrupted"
says 9 "The existing image is unchanged."
check "$s step 9: the existing image is as it was" cmp -s $s/KEEP.IMG two.dat
check "$s step 9: no temporary file left" sh -c "! grep -q '~FDI' $s/O12.TXT"
# 10: write-protected at the first write, which is not tried again
rc 10 1
says 10 "is write-protected"
says 10 "Nothing was written."
check "$s step 10: one write, not retried" [ "$(field 10 writes)" = 1 ]
# 11: the bad sector is in a free cluster: --allocated never reads it
rc 11 0
check "$s step 11: the bad sector was not read" [ "$(field 11 fired)" = 0 ]
says 11 "Sectors unreadable:     0"
# 13: FDIMG alone again: INT 13h is the BIOS's, and nothing above wrote
rc 13 0
# 14: the first write fails at its sixth sector, after five are
# written, four times over.  FDIMG must not say nothing was written.
rc 14 1
says 14 "first AX=0312 CX=0001 DX=0001"
says 14 "0 of 2880 sectors are known to be written"
says 14 "may have changed more"
check "$s step 14: does not say nothing was written" \
    sh -c "! grep -q 'Nothing was written' $s/O14.TXT"
check "$s step 14: four writes tried" [ "$(field 14 fired)" = 4 ]
# 15: the first write fails at its sixth sector, after five are written,
# and the try after it finds the disk write-protected.  That is the
# error, and it is not tried again; but the try before it wrote.
rc 15 1
says 15 "is write-protected"
says 15 "0 of 2880 sectors are known to be written"
says 15 "may have changed more"
check "$s step 15: does not say nothing was written" \
    sh -c "! grep -q 'Nothing was written' $s/O15.TXT"
check "$s step 15: one partial write" [ "$(field 15 fired)" = 1 ]
check "$s step 15: and one refused" [ "$(field 15 writes)" = 2 ]
{ head -c $((5 * 512)) new.img; tail -c +$((5 * 512 + 1)) src.img; } > want.img
check "$s step 14: five sectors of the disk were written" \
    cmp -s $s/b.img want.img

# Writes that stop part way: a change line that says "changed", a write
# that reports the change, and Ctrl-C.  What the disk holds afterwards
# is what FDIMG said: that many sectors of the image, then the old disk.
s=gfaultw
mkdir $s
cp src.img $s/b.img
cp hd0.img $s/hd.img
mcopy -i "$s/hd.img@@$HD_OFFSET" new.img ::NEW.IMG || exit 2
cat > $s/steps.txt <<'EOS'
a:\fault c 1 22 0 0 0 3 1 6 a:\fdimg.exe write c:\new.img b: --yes >c:\o1.txt
call rc 1
a:\fault e 1 3 0 0 0 5 1 6 a:\fdimg.exe write c:\new.img b: --yes >c:\o2.txt
call rc 2
a:\fault k 1 3 0 0 0 10 1 0 a:\fdimg.exe write c:\new.img b: --yes >c:\o3.txt
call rc 3
EOS
boot $s -drive "file=$s/b.img,if=floppy,index=1,format=raw"
# known STEP: the sectors FDIMG said are known to be written
known() {
    tr -d '\r' < "$s/O$1.TXT" |
        sed -n 's/.*part of the image: \([0-9]*\) of 2880.*/\1/p'
}
rc 1 1
says 1 "was changed while FDIMG was using it"
says 1 "vector restored"
check "$s step 1: the change line was asked" [ "$(field 1 fired)" = 1 ]
check "$s step 1: no write after the change" \
    [ "$(known 1)" = $(($(field 1 writes) * 18)) ]
rc 2 1
says 2 "was changed while FDIMG was using it"
check "$s step 2: the sixth write was the last" [ "$(field 2 writes)" = 6 ]
check "$s step 2: five tracks are known written" [ "$(known 2)" = 90 ]
rc 3 1
says 3 "interrupted"
says 3 "vector restored"
n=$(known 3)
check "$s step 3: stopped part way" [ "${n:-0}" -ge 198 ]
check "$s step 3: and not at the end" [ "${n:-0}" -lt 2880 ]
{ head -c $((${n:-0} * 512)) new.img; tail -c +$((${n:-0} * 512 + 1)) src.img; } > want.img
check "$s step 3: the disk is that much of the image, then as it was" \
    cmp -s $s/b.img want.img

s=gprot
mkdir $s
mkdisk src.img 1440
cp src.img $s/b.img
mkdisk new.img 1440
cp hd0.img $s/hd.img
mcopy -i "$s/hd.img@@$HD_OFFSET" new.img ::NEW.IMG || exit 2
cat > $s/steps.txt <<'EOS'
fdimg write c:\new.img b: --yes >c:\o1.txt
call rc 1
fdimg verify b: c:\new.img >c:\o2.txt
call rc 2
EOS
boot $s -drive "file=$s/b.img,if=floppy,index=1,format=raw,readonly=on"
rc 1 1
check "$s step 1: nothing written" sh -c "! grep -q 'Sectors written' $s/O1.TXT"
rc 2 4
check "$s: the disk was not written" cmp -s $s/b.img src.img

s=gempty
mkdir $s
cp hd0.img $s/hd.img
mcopy -i "$s/hd.img@@$HD_OFFSET" two.dat ::KEEP.IMG || exit 2
cat > $s/steps.txt <<'EOS'
fdimg info b: >c:\o1.txt
call rc 1
fdimg read b: c:\none.img >c:\o2.txt
call rc 2
fdimg read b: c:\none.img --geometry=1.44M --recover >c:\o3.txt
call rc 3
fdimg read b: c:\keep.img --geometry=1.44M --recover --overwrite >c:\o4.txt
call rc 4
dir c:\ >c:\o5.txt
EOS
boot $s -device floppy,unit=1
rc 1 1
rc 2 1
rc 3 1
check "$s: no image of no disk" [ ! -e $s/NONE.IMG ]
# a READ that fails leaves the image that was to be replaced
rc 4 1
check "$s step 4: the existing image is as it was" cmp -s $s/KEEP.IMG two.dat
check "$s step 4: no temporary file left" sh -c "! grep -q '~FDI' $s/O5.TXT"
check "$s step 4: (the listing has the image)" grep -q 'KEEP' $s/O5.TXT

# ------------------------------------------------------------------
# The files in image files on the hard disk, with no floppy drive
# attached: GR-DOS is booted from C:, and INFO, LIST and EXTRACT read
# two images made with mtools.  What EXTRACT makes is compared with what
# mtools extracts, and FAULT.COM counts the BIOS's floppy calls, which
# must be none.
#
# The hard disk is made bootable by a first boot, from the GR-DOS
# floppy, which runs SYS C: (tests/mbr.asm is the master boot record
# that mkfs.fat does not write).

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

s=gfiles
mkdir $s
cp hd0.img $s/hd.img
hd="$s/hd.img@@$HD_OFFSET"
# SYS wants the root's first entries for the system files
mlabel -c -i "$hd" :: || exit 2
dd if="$mbr" of=$s/hd.img bs=446 count=1 conv=notrunc 2>/dev/null
mformat -C -f 1440 -i disk1.img :: && fill disk1.img
mformat -C -f 360 -i disk2.img :: && fill disk2.img
for n in 1 2; do
    rm -rf ref$n
    mkdir ref$n
    mcopy -s -m -n -i disk$n.img '::*' ref$n/ || exit 2
    chmod -R u+w ref$n
done

# the first boot: from the floppy, to make C: bootable
cat > $s/steps.txt <<'EOS'
a:\sys c: >c:\o1.txt
copy a:\command.com c:\ >c:\o2.txt
EOS
boot $s
mcopy -n -i "$hd" ::IO.SYS ::COMMAND.COM $s/ 2>/dev/null
check "$s: SYS made C: bootable" \
    sh -c "[ -f $s/IO.SYS ] && [ -f $s/COMMAND.COM ]"

# the second: from C:, with no floppy drive (QEMU's controller has none
# attached, and the BIOS's equipment word says so)
cat > $s/steps.txt <<'EOS'
fdimg info c:\disk1.img >c:\o1.txt
call rc 1
fdimg list c:\disk1.img --recursive >c:\o2.txt
call rc 2
mkdir c:\out1
fdimg extract c:\disk1.img --all -C c:\out1 >c:\o3.txt
call rc 3
mkdir c:\out2
fdimg extract c:\disk2.img --all -C c:\out2 >c:\o4.txt
call rc 4
mkdir c:\out3
fault e 0 2 0 0 0 0 0 0 c:\fdimg.exe extract c:\disk1.img --all -C c:\out3 >c:\o5.txt
call rc 5
fault e 1 2 0 0 0 0 0 0 c:\fdimg.exe list c:\disk2.img >c:\o6.txt
call rc 6
fault e 0 2 0 0 0 0 0 0 c:\fdimg.exe info a: >c:\o7.txt
call rc 7
fdimg extract c:\disk1.img one.dat -C c:\out1 >c:\o8.txt
call rc 8
mkdir c:\some
cd \some
fdimg extract c:\disk1.img dir\sub\frag.dat "*.dat" >c:\o9.txt
call rc 9
cd \
EOS
rc_bat | crlf > $s/rc.bat
crlf > $s/steps.bat < $s/steps.txt
printf '@echo off\r\npath c:\\\r\ncall steps.bat\r\noff\r\n' > $s/autoexec.bat
printf '\260\000\346\364\315\040' > $s/off.com
rm -f $s/R*.TXT $s/O*.TXT
mcopy -o -i "$hd" "$exe" ::FDIMG.EXE &&
mcopy -o -i "$hd" "$fault" ::FAULT.COM &&
mcopy -o -i "$hd" $s/rc.bat $s/steps.bat $s/autoexec.bat $s/off.com :: &&
mcopy -o -i "$hd" disk1.img ::DISK1.IMG &&
mcopy -o -i "$hd" disk2.img ::DISK2.IMG || exit 2
timeout 300 "$QEMU" -display none -no-reboot -m 4 \
    -device isa-debug-exit,iobase=0xf4,iosize=0x01 \
    -global isa-fdc.fdtypeA=none -global isa-fdc.fdtypeB=none \
    -drive "file=$s/hd.img,if=none,format=raw,id=hd0" \
    -device "ide-hd,drive=hd0,bus=ide.0,unit=0,cyls=$HD_CYLINDERS,heads=$HD_HEADS,secs=$HD_SECTORS" \
    -boot c >"$s/qemu.log" 2>&1
status=$?
check "$s: QEMU exit status $status, expected 1 (OFF.COM)" [ "$status" -eq 1 ]
mcopy -n -i "$hd" '::R*.TXT' '::O*.TXT' "$s/" 2>/dev/null
for d in OUT1 OUT2 SOME; do
    rm -rf "$s/$d"
    mcopy -s -m -n -i "$hd" "::$d" "$s/" 2>/dev/null
done

rc 1 0
says 1 "Disk          1.44M ("
says 1 "Volume label  FILES"
rc 2 0
says 2 "1999-12-31 23:59:58  ----A     30000  ONE.DAT"
says 2 "  DIR\\SUB\\FRAG.DAT"
says 2 "  D----     <DIR>  EMPTY"
rc 3 0
says 3 "Files extracted:          4"
says 3 "Directories made:         3"
rc 4 0
for n in 1 2; do
    check "$s: EXTRACT of disk$n is what mtools extracts" \
        diff -r $s/OUT$n ref$n
    tree $s/OUT$n > got$n.txt
    tree ref$n > want$n.txt
    check "$s: disk$n's files have their sizes and times" \
        cmp -s got$n.txt want$n.txt
done
mcopy -n -i "$hd" ::DISK1.IMG got1.img && mcopy -n -i "$hd" ::DISK2.IMG got2.img
check "$s: the images are unchanged" \
    sh -c "cmp -s got1.img disk1.img && cmp -s got2.img disk2.img"
# no floppy BIOS calls: A: and B: had no reads, writes or resets
rc 5 0
says 5 "fault: fired 0 reads 0 writes 0 resets 0 "
rc 6 0
says 6 "fault: fired 0 reads 0 writes 0 resets 0 "
# and there really is no floppy drive
rc 7 1
says 7 "there is no floppy drive A:"
rc 8 1                          # ONE.DAT is there
rc 9 0
says 9 "Files extracted:          3"
check "$s: names and wildcards" \
    sh -c "cmp -s $s/SOME/DIR/SUB/FRAG.DAT frag.dat && cmp -s $s/SOME/ONE.DAT one.dat"

# ------------------------------------------------------------------

echo "$pass passed, $fail failed"
if [ "$fail" -ne 0 ] || [ "${KEEP:-0}" = 1 ]; then
    echo "work directory: $work"
else
    rm -rf "$work"
fi
[ "$fail" -eq 0 ]
