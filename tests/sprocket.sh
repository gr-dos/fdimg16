#!/bin/sh
#
# Cross-check FDIMG's allocated-only images against Sprocket's.
#
# FDIMG's --allocated is meant to keep exactly what Sprocket's
# `image --mode allocated` keeps (github.com/plicease/sprocket).  This
# makes a set of FAT12 floppies (tests/xfixtures.c), has each imaged by
# FDIMG's own code (tests/allocimg.c, a host build reading a pretend
# drive) and by Sprocket's planner (tests/sprocket, at the commit its
# Cargo.toml pins), and compares the two whole images byte for byte.
# Disks that should be refused must be refused by both.
#
# A development and CI check: FDIMG.EXE has no part of Sprocket in it.
#
# Usage: tests/sprocket.sh XFIXTURES ALLOCIMG XCHECK
#        (the three programs; make test-sprocket builds them)
# Environment: KEEP=1 to keep the work directory.

set -u

[ $# -eq 3 ] || { echo "usage: $0 XFIXTURES ALLOCIMG XCHECK" >&2; exit 2; }
xfixtures=$1
allocimg=$2
xcheck=$3

work=$(mktemp -d "${TMPDIR:-/tmp}/fdimgsprocket.XXXXXX")
pass=0
fail=0

ok()     { pass=$((pass + 1)); }
not_ok() { echo "FAIL: $*"; fail=$((fail + 1)); }

"$xfixtures" "$work" > "$work/manifest" || exit 2

while read -r name expect unreadable; do
    img=$work/$name.img
    # shellcheck disable=SC2086
    "$allocimg" "$img" "$work/$name.fdimg" $unreadable \
        > "$work/$name.fdimg.txt" 2>&1
    f=$?
    # shellcheck disable=SC2086
    "$xcheck" "$img" "$work/$name.sprocket" $unreadable \
        > "$work/$name.sprocket.txt" 2>&1
    s=$?
    if [ "$f" -gt 1 ] || [ "$s" -gt 1 ]; then
        not_ok "$name: a tool failed (allocimg $f, xcheck $s)"
        cat "$work/$name.fdimg.txt" "$work/$name.sprocket.txt"
        continue
    fi
    case $expect in
        same)
            if [ "$f" -ne 0 ] || [ "$s" -ne 0 ]; then
                not_ok "$name: refused (fdimg $f, sprocket $s)"
                cat "$work/$name.fdimg.txt" "$work/$name.sprocket.txt"
            elif ! cmp "$work/$name.fdimg" "$work/$name.sprocket"; then
                not_ok "$name: the images differ"
            elif cmp -s "$work/$name.fdimg" "$img" &&
                 [ "$name" != full ]; then
                not_ok "$name: nothing was skipped"
            else
                ok
            fi
            ;;
        refused)
            if [ "$f" -eq 1 ] && [ "$s" -eq 1 ]; then
                ok
            else
                not_ok "$name: not refused by both (fdimg $f, sprocket $s)"
            fi
            [ ! -e "$work/$name.fdimg" ] ||
                not_ok "$name: fdimg left an image of a disk it refused"
            ;;
        stricter)
            if [ "$f" -eq 1 ] && [ "$s" -eq 0 ]; then
                ok
            else
                not_ok "$name: expected fdimg to refuse and sprocket to" \
                       "image (fdimg $f, sprocket $s)"
            fi
            ;;
        *)
            not_ok "$name: unknown expectation $expect"
            ;;
    esac
done < "$work/manifest"

echo "$pass passed, $fail failed"
if [ "${KEEP:-0}" = 1 ]; then
    echo "work directory: $work"
else
    rm -rf "$work"
fi
[ "$fail" -eq 0 ]
