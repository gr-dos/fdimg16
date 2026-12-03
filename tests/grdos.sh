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
# Usage: tests/grdos.sh [path/to/fdimg.exe]
# Environment: QEMU (default qemu-system-i386), KEEP=1 to keep the work
#              directory.

set -u

GRDOS_VERSION=0.06
GRDOS_IMAGE=gr-dos-$GRDOS_VERSION-1440k.img
GRDOS_SHA256=b584530434fedbbdf006ef621b24fc244923fa06966999f4f4786ae35cf1ce79
GRDOS_URL=https://github.com/gr-dos/gr-dos/releases/download/v$GRDOS_VERSION/$GRDOS_IMAGE

top=$(cd "$(dirname "$0")/.." && pwd)
exe=${1:-$top/fdimg.exe}
QEMU=${QEMU:-qemu-system-i386}

for t in "$QEMU" curl mformat mcopy mdir mdel mkfs.fat; do
    command -v "$t" >/dev/null || { echo "$t not found" >&2; exit 2; }
done
[ -f "$exe" ] || { echo "$exe not found" >&2; exit 2; }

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
export LC_ALL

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
cat > $s/steps.txt <<'EOS'
fdimg write c:\small.img b: --yes >c:\o1.txt
call rc 1
fdimg write c:\small.img b: --yes --geometry=720K >c:\o2.txt
call rc 2
EOS
boot $s -drive "file=$s/b.img,if=floppy,index=1,format=raw"
rc 1 1
rc 2 1
check "$s: the disk was not written" cmp -s $s/b.img src.img

# Other names for the floppy: SUBST, JOIN and ASSIGN.  The image is
# refused wherever DOS says the path is really on the disk in B:, and
# nothing is created on, or written to, that disk.  (What FDIMG says is
# on standard error, which COMMAND.COM cannot redirect: the exit status
# and the untouched disk are what is checked here.)  With C: assigned to
# B: nothing may be redirected to C:, so that step's results go to A:.
s=galias
mkdir $s
mkdisk src.img 1440
mcopy -i src.img two.dat ::OLD.IMG || exit 2
cp src.img $s/b.img
cp hd0.img $s/hd.img
cat > $s/steps.txt <<'EOS'
subst e: b:\
dir e:\old.img >c:\o1.txt
fdimg read b: e:\new.img >c:\o2.txt
call rc 2
fdimg read b: e:new.img --overwrite >c:\o3.txt
call rc 3
fdimg read b: e:\old.img --overwrite >c:\o4.txt
call rc 4
fdimg verify b: e:\old.img >c:\o5.txt
call rc 5
fdimg write e:\old.img b: --yes >c:\o6.txt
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
fdimg read b: c:\flop\new.img >c:\o10.txt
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
rc 3 1
rc 4 1
rc 5 1
rc 6 1
rc 7 1
rc 8 0
check "$s step 8: through SUBST to C: is allowed" cmp -s $s/VIAC.IMG src.img
check "$s: JOIN puts B: in C:\\FLOP" grep -qi 'OLD *IMG' $s/O9.TXT
rc 10 1
rc 11 1
check "$s: ASSIGN C=B" grep -qi 'OLD *IMG' $s/O12.TXT
rc 13 1
rc 14 0
check "$s step 14: read without another name" cmp -s $s/PLAIN.IMG src.img
check "$s: nothing was made on, or written to, the disk" cmp -s $s/b.img src.img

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

echo "$pass passed, $fail failed"
if [ "$fail" -ne 0 ] || [ "${KEEP:-0}" = 1 ]; then
    echo "work directory: $work"
else
    rm -rf "$work"
fi
[ "$fail" -eq 0 ]
