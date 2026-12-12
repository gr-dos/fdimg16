; mbr.asm - a master boot record for the GR-DOS tests' hard disk image
;
; A test helper, never part of FDIMG.  tests/grdos.sh makes a hard disk
; image with mkfs.fat, which writes a partition table but no code to
; boot from it; this is that code, so that GR-DOS can be booted from
; the hard disk with no floppy drive attached.
;
; It does what a DOS MBR does: moves itself out of the way to 0:0600h,
; finds the active partition, reads that partition's first sector (by
; its CHS address in the table) to 0:7C00h, and jumps there with DL the
; boot drive and DS:SI the partition's entry.  With no active partition,
; or a sector that cannot be read, it gives up to INT 18h.
;
; Build: nasm -f bin -o mbr.bin mbr.asm (446 bytes, the table's place
; and the signature left to the image).

        cpu 8086
        org 600h

start:
        cli
        xor ax, ax
        mov ss, ax
        mov sp, 7C00h
        mov ds, ax
        mov es, ax
        sti
        cld
        mov si, 7C00h
        mov di, 600h
        mov cx, 256
        rep movsw
        jmp 0:moved

moved:
        mov si, 600h + 1BEh
        mov cx, 4
.find:  cmp byte [si], 80h
        je .found
        add si, 16
        loop .find
        int 18h

.found: mov di, 5                       ; tries
.read:  mov bx, 7C00h
        mov ax, 0201h
        mov dh, [si + 1]
        mov cx, [si + 2]
        push si
        push di
        int 13h
        pop di
        pop si
        jnc .read_ok
        xor ax, ax
        int 13h
        dec di
        jnz .read
        int 18h

.read_ok:
        cmp word [7DFEh], 0AA55h
        jne .fail
        jmp 0:7C00h
.fail:  int 18h

        times 446 - ($ - $$) db 0
