; fault.asm - FAULT.COM: runs a program with BIOS disk calls made to fail
;
; A test helper, never part of FDIMG.  FDIMG.EXE is the one that is
; released, with nothing in it for the tests: what is tested is how it
; takes what INT 13h really gives it, and this is how INT 13h is made
; to give it errors that no emulator's disk does.
;
;   FAULT ACTION DRIVE FN C H S SKIP COUNT STATUS PROGRAM [ARGUMENTS]
;
; All numbers are decimal.  FAULT takes INT 13h, runs PROGRAM (a full
; path: there is no search), gives the vector back, checks that it has,
; and exits with PROGRAM's exit status.  PROGRAM's standard error is
; its standard output, so that a batch file's > has both.
;
; A call is matched if it is for DRIVE (0 for A:), its function is FN
; (2 read, 3 write, 22 change line), and, unless S is 0, it is on
; cylinder C and head H and sector S is among the sectors it reads or
; writes.  With S 0 any call of FN for DRIVE is matched.  The first
; SKIP matched calls go to the BIOS untouched; the next COUNT (65535
; for all of them) are treated as ACTION says; the rest are untouched.
;
;   e   the call is not made: it fails with STATUS (16 CRC, 4 sector
;       not found, 6 disk changed, 128 not ready, 3 write-protected)
;   p   a partial write: the sectors before S are written, and then the
;       call fails with STATUS.  S must not be 0.
;   w   as p for the matched calls, and every matched call after them
;       fails as write-protected (status 3) and writes nothing: a disk
;       that a write changed and a later try will not touch.  S must
;       not be 0.
;   k   Ctrl-C is typed (put in the BIOS keyboard buffer, with DOS's
;       BREAK on so that the next DOS call sees it), and the call is
;       made.  STATUS is not used.
;   c   DRIVE has a change line, whatever the BIOS says: function 21
;       (15h) answers 2, and function 22 (16h) answers "not changed"
;       except for the matched calls, which fail with STATUS (6).  FN
;       must be 22.
;
; With COUNT 0 nothing is done but to run PROGRAM with one output.
;
; At the end FAULT writes one line to standard output:
;
;   fault: fired N reads R writes W resets Z first AX=hhhh CX=hhhh
;   DX=hhhh, vector restored
;
; N is the calls ACTION was applied to; R, W and Z are DRIVE's reads,
; writes and resets as the program asked for them, failed ones too; and
; the registers are those of the first call ACTION was applied to.
;
; Build: nasm -f bin -o fault.com fault.asm

        cpu 8086
        org 100h

start:
        mov sp, stack_top
        mov si, 81h
        mov bl, [80h]
        xor bh, bh
        mov byte [si+bx], 0
        call skipsp
        lodsb
        or al, 20h
        mov [action], al
        mov di, params
        mov cx, 8
.num:   call number
        jnc .numok
        jmp usage
.numok: stosw
        loop .num
        call skipsp
        cmp byte [si], 0
        jne .prog
        jmp usage
.prog:  mov di, progname
.pn:    lodsb
        cmp al, ' '
        je .pnend
        or al, al
        jz .pnend
        stosb
        jmp .pn
.pnend: mov byte [di], 0
        dec si                  ; the blank or the end
        mov di, tail + 1
        xor cx, cx
.tl:    lodsb
        or al, al
        jz .tlend
        stosb
        inc cx
        jmp .tl
.tlend: mov byte [di], 13
        mov [tail], cl

        ; give DOS back the memory past this program, for PROGRAM
        mov bx, (prog_end - $$ + 100h + 15) >> 4
        mov ah, 4Ah
        int 21h

        ; PROGRAM's standard error is our standard output
        mov ah, 46h
        mov bx, 1
        mov cx, 2
        int 21h

        cmp byte [action], 'k'
        jne .nobrk
        mov ax, 3300h
        int 21h
        mov [break_was], dl
        mov ax, 3301h
        mov dl, 1
        int 21h
.nobrk:
        mov ax, 3513h
        int 21h
        mov [old13], bx
        mov [old13 + 2], es
        push cs
        pop es
        mov ax, 2513h
        mov dx, new13
        int 21h

        mov [pb + 4], cs
        mov [pb + 8], cs
        mov [pb + 12], cs
        mov [save_sp], sp
        mov dx, progname
        mov bx, pb
        mov ax, 4B00h
        int 21h
        ; DOS 2 keeps nothing but CS:IP across EXEC
        cli
        mov ax, cs
        mov ss, ax
        mov sp, [cs:save_sp]
        sti
        push cs
        pop ds
        push cs
        pop es
        jnc .ran
        mov byte [failed], 1
.ran:   mov ah, 4Dh
        int 21h
        mov [code], al

        ; the vector goes back, and is looked at to see that it has
        push ds
        lds dx, [old13]
        mov ax, 2513h
        int 21h
        pop ds
        mov ax, 3513h
        int 21h
        mov ax, es
        push cs
        pop es
        cmp bx, [old13]
        jne .kept
        cmp ax, [old13 + 2]
        jne .kept
        mov byte [restored], 1
.kept:
        cmp byte [action], 'k'
        jne .nokey
        mov ax, 3301h
        mov dl, [break_was]
        int 21h
        ; a Ctrl-C nobody took must not reach the batch file
        push ds
        mov ax, 40h
        mov ds, ax
        cli
        mov ax, [1Ah]
        mov [1Ch], ax
        sti
        pop ds
.nokey:
        cmp byte [failed], 0
        je .report
        mov si, m_cannot
        call puts
        mov si, progname
        call puts
        mov si, m_crlf
        call puts
        mov ax, 4CFFh
        int 21h

.report:
        mov si, m_fired
        call puts
        mov ax, [fired]
        call putdec
        mov si, m_reads
        call puts
        mov ax, [reads]
        call putdec
        mov si, m_writes
        call puts
        mov ax, [writes]
        call putdec
        mov si, m_resets
        call puts
        mov ax, [resets]
        call putdec
        mov si, m_first
        call puts
        mov ax, [first_ax]
        call puthex
        mov si, m_cx
        call puts
        mov ax, [first_cx]
        call puthex
        mov si, m_dx
        call puts
        mov ax, [first_dx]
        call puthex
        mov si, m_restored
        cmp byte [restored], 0
        jne .said
        mov si, m_kept
.said:  call puts
        mov al, [code]
        mov ah, 4Ch
        int 21h

usage:
        mov si, m_usage
        call puts
        mov ax, 4CFEh
        int 21h

; ---- INT 13h while PROGRAM runs ----

new13:
        cmp dl, [cs:p_drive]
        jne .chain
        cmp byte [cs:action], 'c'
        jne .count
        cmp ah, 15h
        jne .count
        mov ah, 2
        jmp short .good
.count: or ah, ah
        jnz .n0
        inc word [cs:resets]
.n0:    cmp ah, 2
        jne .n2
        inc word [cs:reads]
.n2:    cmp ah, 3
        jne .n3
        inc word [cs:writes]
.n3:    cmp ah, [cs:p_fn]
        jne .pass
        cmp byte [cs:p_s], 0
        je .match
        cmp ch, [cs:p_c]
        jne .pass
        cmp dh, [cs:p_h]
        jne .pass
        push ax
        push bx
        mov bl, cl
        and bl, 3Fh             ; the first sector of the call
        mov bh, [cs:p_s]
        cmp bh, bl
        jb .nomatch
        add bl, al              ; one past its last
        cmp bh, bl
        jae .nomatch
        pop bx
        pop ax
        jmp short .match
.nomatch:
        pop bx
        pop ax
.pass:  cmp byte [cs:action], 'c'
        jne .chain
        cmp ah, 16h
        jne .chain
        mov ah, 0               ; the change line says: the same disk
.good:  sti
        clc
        retf 2
.chain: jmp far [cs:old13]

.match: cmp word [cs:p_skip], 0
        je .noskip
        dec word [cs:p_skip]
        jmp .pass
.noskip:
        cmp word [cs:p_count], 0
        je .spent
        cmp word [cs:p_count], 65535
        je .all
        dec word [cs:p_count]
.all:   cmp word [cs:fired], 0
        jne .notfirst
        mov [cs:first_ax], ax
        mov [cs:first_cx], cx
        mov [cs:first_dx], dx
.notfirst:
        inc word [cs:fired]
        cmp byte [cs:action], 'k'
        je .key
        cmp byte [cs:action], 'p'
        je .part
        cmp byte [cs:action], 'w'
        jne .error
.part:  ; the sectors before S really are written
        push ax
        push cx
        mov al, [cs:p_s]
        and cl, 3Fh
        sub al, cl
        pop cx
        jz .none
        pushf
        call far [cs:old13]
.none:  pop ax
.error: mov ah, [cs:p_status]
.fail:  mov al, 0
        sti
        stc
        retf 2

.spent: cmp byte [cs:action], 'w'
        jne .pass
        mov ah, 3
        jmp .fail

.key:   push ax
        push bx
        push ds
        mov ax, 40h
        mov ds, ax
        mov bx, [1Ch]
        mov word [bx], 2E03h    ; the C key, with Ctrl
        add bx, 2
        cmp bx, 3Eh
        jb .k1
        mov bx, 1Eh
.k1:    mov [1Ch], bx
        pop ds
        pop bx
        pop ax
        jmp .pass

; ---- helpers ----

skipsp: cmp byte [si], ' '
        jne .done
        inc si
        jmp skipsp
.done:  ret

; a decimal number at SI into AX; carry if there is none
number: push cx
        call skipsp
        xor bx, bx
        xor cx, cx
.d:     mov al, [si]
        sub al, '0'
        cmp al, 9
        ja .done
        inc si
        inc cx
        cbw
        push ax
        mov ax, 10
        mul bx
        mov bx, ax
        pop ax
        add bx, ax
        jmp .d
.done:  mov ax, bx
        cmp cx, 1
        pop cx
        ret

putc:   mov [onechar], al
        mov ah, 40h
        mov bx, 1
        mov cx, 1
        mov dx, onechar
        int 21h
        ret

puts:   lodsb
        or al, al
        jz .done
        push si
        call putc
        pop si
        jmp puts
.done:  ret

putdec: xor cx, cx
        mov bx, 10
.div:   xor dx, dx
        div bx
        push dx
        inc cx
        or ax, ax
        jnz .div
.out:   pop ax
        add al, '0'
        push cx
        call putc
        pop cx
        loop .out
        ret

puthex: mov cx, 4
.digit: push cx
        mov cl, 4
        rol ax, cl
        push ax
        and al, 0Fh
        add al, '0'
        cmp al, '9'
        jbe .put
        add al, 7
.put:   call putc
        pop ax
        pop cx
        loop .digit
        ret

; ---- data ----

m_usage    db 'usage: fault ACTION DRIVE FN C H S SKIP COUNT STATUS '
           db 'PROGRAM [ARGUMENTS]', 13, 10, 0
m_cannot   db 'fault: cannot run ', 0
m_crlf     db 13, 10, 0
m_fired    db 'fault: fired ', 0
m_reads    db ' reads ', 0
m_writes   db ' writes ', 0
m_resets   db ' resets ', 0
m_first    db ' first AX=', 0
m_cx       db ' CX=', 0
m_dx       db ' DX=', 0
m_restored db ', vector restored', 13, 10, 0
m_kept     db ', VECTOR NOT RESTORED', 13, 10, 0

action     db 0
failed     db 0
restored   db 0
break_was  db 0
code       db 0
onechar    db 0

params:
p_drive    dw 0
p_fn       dw 0
p_c        dw 0
p_h        dw 0
p_s        dw 0
p_skip     dw 0
p_count    dw 0
p_status   dw 0

fired      dw 0
reads      dw 0
writes     dw 0
resets     dw 0
first_ax   dw 0
first_cx   dw 0
first_dx   dw 0
old13      dw 0, 0
save_sp    dw 0

; EXEC's parameters: the parent's environment, the command tail, and
; the two file control blocks of this program's own PSP
pb         dw 0
           dw tail, 0
           dw 5Ch, 0
           dw 6Ch, 0

progname   times 80 db 0
tail       times 130 db 0

           times 256 db 0
stack_top:
prog_end:
