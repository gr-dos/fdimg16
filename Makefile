# Build fdimg.exe for 16-bit MS-DOS with Open Watcom and libc16.
#   make             fetch the pinned libc16 release into build/libc16,
#                    then build fdimg.exe
#   make LIBC16_ROOT=../libc16
#                    use a libc16 checkout built with its make
#   make test        host unit tests, LIST and EXTRACT against mtools,
#                    then DOS tests under DOSBox-X
#   make test-sanitize
#                    host unit tests under ASan and UBSan
#
# fdimg.exe is compiled and linked against libc16 only (its ABI is in
# libc16's docs/ABI.md), with the Open Watcom toolchain libc16 was built
# with: the libc16 tree's tools/fetch-watcom fetches it into build/tools.

LIBC16_ROOT ?= build/libc16
# A release tree, or a checkout, whose make stages the same layout in
# build/stage.
LIBC16_DIR  := $(if $(wildcard $(LIBC16_ROOT)/build/stage/VERSION),$(LIBC16_ROOT)/build/stage,$(LIBC16_ROOT))
LIBC16      := $(LIBC16_DIR)/lib/LIBC16.LIB
TOOLS_ENV   := build/tools.env
WATCOM_ENV   = . ./$(TOOLS_ENV) && PATH=$$WATCOM/binl64:$$PATH

VERSION := $(shell cat VERSION)

CC     = wcc
CFLAGS = -q -zq -zl -zld -x -ms -0 -os -s -bt=dos -wx -we \
         -I$(LIBC16_DIR)/include '-DVERSION="$(VERSION)"'

HOSTCC     ?= cc
HOSTCFLAGS ?= -std=c99 -pedantic -Wall -Wextra -Werror -O2 \
              -D_POSIX_C_SOURCE=200809L

SANITIZE  = -fsanitize=address,undefined
SANFLAGS ?= -std=c99 -pedantic -Wall -Wextra -Werror -O1 -g \
            -D_POSIX_C_SOURCE=200809L \
            -fno-omit-frame-pointer $(SANITIZE) -fno-sanitize-recover=all
SANENV    = ASAN_OPTIONS=detect_leaks=0:abort_on_error=0 \
            UBSAN_OPTIONS=print_stacktrace=1

# INT 13h runs on the caller's stack, with the BIOS's own use, the
# timer's and any resident program's on top of FDIMG's few hundred
# bytes: twice libc16's 2 KB.
STACK_BYTES = 4096

# Everything but the machine: built for DOS with biosdisk.c, and for the
# host tests with tests/mockdisk.c in its place.
CORE = src/main.c src/image.c src/extract.c src/fsimg.c src/outfile.c \
       src/geom.c src/fat.c src/out.c
SRCS = $(CORE) src/biosdisk.c src/file.c
HDRS = src/fdimg.h src/disk.h src/file.h src/geom.h src/fat.h src/out.h \
       src/fsimg.h src/outfile.h

OBJS = $(patsubst src/%.c,build/dos/%.obj,$(SRCS))

UNITS = test_fat test_geom test_image test_extract
UNIT  = $(addprefix build/,$(UNITS))

fdimg.exe: $(OBJS) $(LIBC16) $(TOOLS_ENV)
	$(WATCOM_ENV) && wlink option quiet, nodefaultlibs, stack=$(STACK_BYTES), \
	  map=build/fdimg.map \
	  format dos name $@ $(foreach o,$(OBJS),file $(o)) library $(LIBC16)

build/dos/%.obj: src/%.c $(HDRS) VERSION $(LIBC16) $(TOOLS_ENV)
	@mkdir -p build/dos
	$(WATCOM_ENV) && $(CC) $(CFLAGS) -fo=$@ $<

# The pinned libc16 release (scripts/fetch-libc16). A LIBC16_ROOT given
# on the command line must already be built.
ifeq ($(LIBC16_ROOT),build/libc16)
$(LIBC16): scripts/fetch-libc16
	scripts/fetch-libc16 $(LIBC16_ROOT)
endif

# The Open Watcom snapshot libc16 names, as shell assignments.
$(TOOLS_ENV): $(LIBC16)
	mkdir -p build
	watcom=$$(sh $(LIBC16_DIR)/tools/fetch-watcom $(CURDIR)/build/tools) \
	  && printf 'WATCOM=%s\nexport WATCOM\n' "$$watcom" > $@

# The host unit tests: each is its test and the sources it tests.
test_fat_SRCS   = tests/test_fat.c src/fat.c
test_geom_SRCS  = tests/test_geom.c tests/mockdisk.c src/geom.c src/fat.c
test_image_SRCS = tests/test_image.c tests/mockdisk.c tests/mockfile.c $(CORE)
test_extract_SRCS = tests/test_extract.c tests/mockdisk.c tests/mockfile.c $(CORE)

UNIT_HDRS = tests/unit.h tests/mockdisk.h tests/mockfile.h src/file.c

define unit_rules
build/$(1): $$($(1)_SRCS) $$(UNIT_HDRS) $$(HDRS)
	@mkdir -p build
	$$(HOSTCC) $$(HOSTCFLAGS) -DFDIMG_NO_MAIN -Isrc -Itests -o $$@ $$($(1)_SRCS)

build/sanitize/$(1): $$($(1)_SRCS) $$(UNIT_HDRS) $$(HDRS)
	@mkdir -p build/sanitize
	$$(HOSTCC) $$(SANFLAGS) -DFDIMG_NO_MAIN -Isrc -Itests -o $$@ $$($(1)_SRCS)
endef
$(foreach t,$(UNITS),$(eval $(call unit_rules,$(t))))

unit: $(UNIT)
	@for t in $(UNIT); do echo "$$t"; ./$$t || exit 1; done

test-sanitize: $(addprefix build/sanitize/,$(UNITS))
	@for t in $(addprefix build/sanitize/,$(UNITS)); do \
	  echo "$$t"; $(SANENV) ./$$t || exit 1; \
	done

dostest: fdimg.exe
	sh tests/run.sh $(CURDIR)/fdimg.exe

test: unit test-mtools dostest

# Not part of make test: it downloads a GR-DOS release and needs QEMU.
test-grdos: fdimg.exe build/fault.com build/mbr.bin
	sh tests/grdos.sh $(CURDIR)/fdimg.exe $(CURDIR)/build/fault.com \
	  $(CURDIR)/build/mbr.bin

# FAULT.COM, the tests' way of making INT 13h fail under the real
# fdimg.exe (tests/fault.asm).  It is never part of a release.
NASM ?= nasm
build/fault.com: tests/fault.asm
	@mkdir -p build
	$(NASM) -f bin -o $@ $<

# MBR.BIN, a master boot record for the GR-DOS tests' hard disk, which
# boots with no floppy drive (tests/mbr.asm).  Never part of a release.
build/mbr.bin: tests/mbr.asm
	@mkdir -p build
	$(NASM) -f bin -o $@ $<

# Not part of make test either: it needs cargo, and fetches Sprocket.
# FDIMG's allocated-only images against Sprocket's, byte for byte
# (tests/sprocket.sh).
CARGO ?= cargo
XCHECK = build/xcheck/release/fdimg-xcheck

build/xfixtures: tests/xfixtures.c tests/mkfat.h src/fdimg.h
	@mkdir -p build
	$(HOSTCC) $(HOSTCFLAGS) -Isrc -Itests -o $@ tests/xfixtures.c

# FDIMG for the host, its LIST, EXTRACT and INFO against mtools
# (tests/mtools.sh): part of make test.
build/fdimg-host: tests/hostmain.c tests/mockdisk.c src/file.c $(CORE) $(HDRS) tests/mockdisk.h
	@mkdir -p build
	$(HOSTCC) $(HOSTCFLAGS) -DFDIMG_NO_MAIN -Isrc -Itests -o $@ tests/hostmain.c tests/mockdisk.c src/file.c $(CORE)

test-mtools: build/fdimg-host
	sh tests/mtools.sh build/fdimg-host

build/allocimg: tests/allocimg.c tests/mockdisk.c tests/mockfile.c $(CORE) $(HDRS) $(UNIT_HDRS)
	@mkdir -p build
	$(HOSTCC) $(HOSTCFLAGS) -DFDIMG_NO_MAIN -Isrc -Itests -o $@ tests/allocimg.c tests/mockdisk.c tests/mockfile.c $(CORE)

$(XCHECK): tests/sprocket/Cargo.toml tests/sprocket/Cargo.lock tests/sprocket/src/main.rs
	$(CARGO) build --release --locked --manifest-path tests/sprocket/Cargo.toml \
	  --target-dir build/xcheck

test-sprocket: build/xfixtures build/allocimg $(XCHECK)
	sh tests/sprocket.sh build/xfixtures build/allocimg $(XCHECK)

# Keeps the fetched libc16, Open Watcom and GR-DOS (build/libc16,
# build/tools, build/grdos).
clean:
	rm -rf *.o *.obj *.err fdimg.exe \
	  $(filter-out build/libc16 build/libc16.zip build/tools build/grdos,$(wildcard build/*))

.PHONY: unit dostest test test-grdos test-mtools test-sprocket test-sanitize clean
