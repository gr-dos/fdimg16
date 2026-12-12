#!/bin/sh
#
# LIST, EXTRACT and INFO of image files against mtools, on the host.
#
# The unit tests (tests/test_extract.c) build their images entry by
# entry, to have every kind of damage to order.  This takes images that
# other tools made, for every standard format and some that are not
# DOS's own layouts (one FAT, larger clusters, a small root, made by
# mkfs.fat): files and directories put on with mtools, fragmented, empty,
# of exactly whole clusters, read-only, hidden and system, with a long
# name and a volume label.  FDIMG's host build (tests/hostmain.c, the
# same code as FDIMG.EXE's but for the drives, which it never asks
# anything) lists and extracts them, and what it gives must be what
# mtools gives: the same files, the same bytes, the same dates and times,
# the same directories, empty ones too.  The image must not change.
#
# Usage: tests/mtools.sh path/to/fdimg-host
# Environment: KEEP=1 to keep the work directory.

set -u

fdimg=$(cd "$(dirname "$1")" && pwd)/$(basename "$1")
for t in mformat mcopy mdir mdel mmd mattrib mlabel mkfs.fat; do
    command -v "$t" >/dev/null || { echo "$t not found" >&2; exit 2; }
done
[ -x "$fdimg" ] || { echo "$fdimg not found" >&2; exit 2; }

work=$(mktemp -d "${TMPDIR:-/tmp}/mtoolsfdimg.XXXXXX")
pass=0
fail=0
LC_ALL=C
TZ=UTC
export LC_ALL TZ
MTOOLS_NO_VFAT=0
export MTOOLS_NO_VFAT

ok()     { pass=$((pass + 1)); }
not_ok() { echo "FAIL: $*"; fail=$((fail + 1)); }

# check NAME COMMAND...
check() {
    name=$1
    shift
    if "$@"; then ok; else not_ok "$name"; fi
}

cd "$work" || exit 2

# host files, with times DOS can hold (even seconds)
mkfile() {      # NAME BYTES TIME
    head -c "$2" /dev/urandom > "$1"
    touch -d "$3" "$1"
}
mkfile a.dat 30000 '1999-12-31 23:59:58'
mkfile zero.dat 0 '1980-01-01 00:00:00'
mkfile f1.dat 10000 '2000-02-29 12:00:00'
mkfile f2.dat 10000 '2001-01-01 01:01:02'
mkfile f3.dat 5000 '2010-06-15 18:30:44'
mkfile big.dat 25000 '2020-10-10 10:10:10'
# (not past February 2100: mtools takes 2100 for a leap year, and
# gives the day after for a later date)
mkfile exact.dat 6144 '2099-12-31 23:59:58'
mkfile hid.dat 700 '1995-05-05 05:05:04'
mkfile sys.dat 513 '1990-01-01 00:00:02'
mkfile long.dat 1500 '2005-05-05 05:05:06'

# fill IMAGE: the tree every image gets
fill() {
    i="-i $1"
    mlabel $i ::TESTDISK &&
    mcopy -m $i a.dat ::A.DAT &&
    mcopy -m $i zero.dat ::ZERO.DAT &&
    mmd $i ::DIR1 ::DIR1/SUB ::DIR1/SUB/DEEPER ::EMPTY ::DIR1/NONE &&
    # F2's clusters freed between F1's and F3's: BIG goes into the gap
    # and on after F3, in two pieces
    mcopy -m $i f1.dat ::F1.DAT &&
    mcopy -m $i f2.dat ::F2.DAT &&
    mcopy -m $i f3.dat ::F3.DAT &&
    mdel $i ::F2.DAT &&
    mcopy -m $i big.dat ::DIR1/BIG.DAT &&
    mcopy -m $i exact.dat ::DIR1/SUB/EXACT.DAT &&
    mcopy -m $i hid.dat ::DIR1/HID.DAT &&
    mcopy -m $i sys.dat ::SYS.DAT &&
    mcopy -m $i long.dat "::Long Name.txt" &&
    mattrib $i +r ::A.DAT && mattrib $i +h ::DIR1/HID.DAT &&
    mattrib $i +s ::SYS.DAT || exit 2
    # enough entries that DIR1\SUB takes more than one cluster
    n=0
    while [ $n -lt 40 ]; do
        printf 'file %d\n' $n > s.dat
        touch -d '2002-02-02 02:02:02' s.dat
        mcopy -m $i s.dat "::DIR1/SUB/S$n.DAT" || exit 2
        n=$((n + 1))
    done
}

# "path size date time" for the files of a tree, sorted
tree_files() {
    (cd "$1" && find . -type f -printf '%P %s %TY-%Tm-%Td %TT\n' |
        sed 's/\.[0-9]* *$//; s|/|\\|g' | sort)
}
tree_dirs() {
    (cd "$1" && find . -mindepth 1 -type d -printf '%P\n' |
        sed 's|/|\\|g' | sort)
}

# one image, made by $2 (a shell command with IMG in it)
one() {
    s=$1
    mkdir $s
    img=$work/$s/disk.img
    eval "$(echo "$2" | sed "s|IMG|$img|g")" >/dev/null 2>&1 || {
        not_ok "$s: cannot make the image"
        return
    }
    fill "$img"
    sum=$(sha256sum < "$img")

    # mtools' tree, with the long name under its short one
    mkdir $s/ref
    mcopy -s -m -n -i "$img" '::*' $s/ref/ 2>/dev/null
    mv "$s/ref/Long Name.txt" $s/ref/LONGNA~1.TXT
    chmod -R u+w $s/ref

    "$fdimg" info "$img" > $s/info.txt
    check "$s: INFO" [ $? -eq 0 ]
    check "$s: INFO label" grep -q '^Volume label  TESTDISK$' $s/info.txt
    check "$s: INFO filesystem" grep -q '^Filesystem    FAT12, ' $s/info.txt

    "$fdimg" list "$img" --recursive > $s/list.txt
    check "$s: LIST status" [ $? -eq 0 ]
    # LIST's files: "path size date time"
    sed -n 's/^\([0-9-]*\) \([0-9:]*\)  [-RHSA]\{5\} *\([0-9][0-9]*\)  \(.*\)$/\4 \3 \1 \2/p' \
        $s/list.txt | sort > $s/listed-files.txt
    sed -n 's/^.*  D----     <DIR>  \(.*\)$/\1/p' $s/list.txt | sort \
        > $s/listed-dirs.txt
    tree_files $s/ref > $s/ref-files.txt
    tree_dirs $s/ref > $s/ref-dirs.txt
    check "$s: LIST has mtools' files, sizes and times" \
        cmp -s $s/listed-files.txt $s/ref-files.txt
    check "$s: LIST has mtools' directories" \
        cmp -s $s/listed-dirs.txt $s/ref-dirs.txt
    check "$s: LIST shows the attributes" \
        sh -c "grep -q '  -R--A .*  A.DAT\$' $s/list.txt &&
               grep -q '  --H-A .*  DIR1.HID.DAT\$' $s/list.txt &&
               grep -q '  ---SA .*  SYS.DAT\$' $s/list.txt"

    mkdir $s/out
    "$fdimg" extract "$img" --all -C $s/out > $s/extract.txt
    check "$s: EXTRACT status" [ $? -eq 0 ]
    check "$s: EXTRACT made what mtools did, byte for byte" \
        diff -r $s/out $s/ref
    tree_files $s/out > $s/out-files.txt
    check "$s: EXTRACT kept the dates and times" \
        cmp -s $s/out-files.txt $s/ref-files.txt
    tree_dirs $s/out > $s/out-dirs.txt
    check "$s: EXTRACT made the directories, empty ones too" \
        cmp -s $s/out-dirs.txt $s/ref-dirs.txt
    check "$s: A.DAT is read-only" [ ! -w $s/out/A.DAT ]
    check "$s: no temporary file left" \
        [ -z "$(find $s/out -name '~FDI*')" ]

    # names and wildcards: one directory's files, case as typed
    mkdir $s/some
    "$fdimg" extract "$img" 'dir1/sub/s1?.dat' 'f*.*' -C $s/some \
        > $s/some.txt
    check "$s: EXTRACT by wildcard" [ $? -eq 0 ]
    check "$s: wildcards matched" \
        [ "$(find $s/some -type f | wc -l)" -eq 13 ]
    check "$s: wildcards' files" \
        sh -c "cmp -s $s/some/DIR1/SUB/S15.DAT $s/ref/DIR1/SUB/S15.DAT &&
               cmp -s $s/some/F3.DAT f3.dat"

    check "$s: the image is unchanged" \
        [ "$(sha256sum < "$img")" = "$sum" ]
}

for kb in 160 180 320 360 720 1200 1440 2880; do
    one f$kb "mformat -C -f $kb -i IMG ::"
done
# not DOS's own layouts
one onefat "mkfs.fat -C -f 1 IMG 1440"
one big "mkfs.fat -C -s 4 IMG 1440"
one smallroot "mkfs.fat -C -r 64 -s 2 IMG 720"

echo "$pass passed, $fail failed"
if [ "$fail" -ne 0 ] || [ "${KEEP:-0}" = 1 ]; then
    echo "work directory: $work"
else
    rm -rf "$work"
fi
[ "$fail" -eq 0 ]
