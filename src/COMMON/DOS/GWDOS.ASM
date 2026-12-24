; GWDOS.COM - GPUWIN's GPU drivers for real mode: Windows 1.x and 2.x,
; Windows 3.x in real mode (WIN /R). Loaded before Windows; stays resident.
; SPDX-License-Identifier: GPL-2.0-or-later
;
; The resident part (about 2 KB below 640 KB) takes a call of the display
; driver (INT 2Fh AX=B57Eh BX=4757h gives the far entry; the functions are
; those of GWVXDAPI.H), switches the processor to 32-bit protected mode
; with a flat address space and interrupts off, and calls GWDOS32.C in
; extended memory, which runs the ported Linux drivers from <BASE>.BIN.
; The processor must be in real mode: with EMM386 or inside Windows/386 it
; is in virtual 8086 mode, and the entry answers GWV_E_V86.
;
; NASM -f bin; HOST is the 32-bit part made by tools/MKGWBIN.PY.
        bits    16
        cpu     386
        org     100h

GWD_MUX         equ 0B57Eh
GWD_MAGIC       equ 4757h
GWV_E_FAILED    equ 4
GWV_E_V86       equ 6
GWV_E_BUSY      equ 7

SEL_CODE32      equ 08h
SEL_DATA32      equ 10h
SEL_CODE16      equ 18h
SEL_DATA16      equ 20h

BUF_SIZE        equ 16384

start:  jmp     install

; ---- resident data -----------------------------------------------------
        align   8
gdt:    dq      0
        dw      0FFFFh, 0, 9A00h, 00CFh ; 32-bit code, base 0, 4 GB
        dw      0FFFFh, 0, 9200h, 00CFh ; 32-bit data
gdt16c: dw      0FFFFh, 0, 9A00h, 0     ; this segment, 16-bit code
gdt16d: dw      0FFFFh, 0, 9200h, 0     ; ... data, 64 KB limit
gdt_end:
gdtr:   dw      gdt_end - gdt - 1
gdtr_b: dd      0
        dw      0
idtr:   dw      32 * 8 - 1
idtr_b: dd      0
        dw      0
rm_gdt: times 4 dw 0
rm_idt: times 4 dw 0
rm_cr0: dd      0
rm_ss:  dw      0
rm_sp:  dw      0
old2f:  dd      0
xms:    dd      0
xmsh:   dw      0
host:   dd      0                       ; the 32-bit part (linear)
hstack: dd      0                       ; its stack
hesp:   dd      0                       ; ... while INT 21h runs
a20w:   dd      12345678h
copy_s: dd      0                       ; PH_COPY: from, to, bytes, zeros after
copy_d: dd      0
copy_n: dd      0
copy_z: dd      0
PH_CALL         equ 0
PH_RMINT        equ 1
PH_COPY         equ 2
PH_INIT         equ 3
phase:  db      0
busy:   db      0
dead:   db      0                       ; an exception ended a call: no more
a20bad: db      0
a20try: db      0
exc_no: db      0
        align   4
exc_ip: dd      0
regs:   times 6 dd 0                    ; struct gwd_regs
r_eax   equ regs
r_ebx   equ regs + 4
r_ecx   equ regs + 8
r_edx   equ regs + 12
r_esi   equ regs + 16
r_edi   equ regs + 20
rmq:                                    ; struct gwd_rm
q_ax:   dw      0
q_bx:   dw      0
q_cx:   dw      0
q_dx:   dw      0
q_ds:   dw      0
q_fl:   dw      0
q_mode3 dw      0
        align   8
idt:    times 32 * 2 dd 0

; ---- resident code: INT 2Fh and the far entry ---------------------------
int2f:  cmp     ax, GWD_MUX
        jne     .old
        cmp     bx, GWD_MAGIC
        jne     .old
        mov     ax, GWD_MAGIC
        push    cs
        pop     es
        mov     di, entry
        iret
.old:   jmp     far [cs:old2f]

entry:  cmp     word [cs:busy], 0       ; busy and dead
        jne     .no
        pushad
        push    ds
        push    es
        push    fs
        push    gs
        push    cs
        pop     ds
        mov     byte [busy], 1
        cld
        movzx   eax, ax
        mov     [r_eax], eax
        movzx   ebx, bx
        mov     [r_ebx], ebx
        movzx   ecx, cx
        mov     [r_ecx], ecx
        movzx   edx, dx
        mov     [r_edx], edx
        movzx   esi, si
        mov     [r_esi], esi
        movzx   edi, di
        xor     eax, eax
        mov     ax, es
        shl     eax, 4
        add     edi, eax
        mov     [r_edi], edi
        smsw    ax
        test    al, 1
        jnz     .v86
        mov     byte [phase], PH_CALL
        call    pmcall
.back:  mov     byte [busy], 0
        pop     gs
        pop     fs
        pop     es
        pop     ds
        mov     bp, sp                  ; the answer into the PUSHAD frame
        mov     ax, [cs:r_eax]
        mov     [bp + 28], ax
        mov     ax, [cs:r_ecx]
        mov     [bp + 24], ax
        mov     ax, [cs:r_edx]
        mov     [bp + 20], ax
        mov     ax, [cs:r_ebx]
        mov     [bp + 16], ax
        mov     ax, [cs:r_esi]
        mov     [bp + 4], ax
        popad
        retf
.v86:   mov     word [r_eax], GWV_E_V86
        jmp     .back
.no:    mov     ax, GWV_E_BUSY
        cmp     byte [cs:dead], 0
        je      .bz
        mov     ax, GWV_E_FAILED
.bz:    retf

; ---- real mode -> protected mode -> real mode; DS = CS --------------------
pmcall: mov     byte [a20bad], 0
        mov     byte [a20try], 3
        pushf
.again: cli
        mov     [rm_ss], ss
        mov     [rm_sp], sp
        mov     eax, cr0
        mov     [rm_cr0], eax
        sgdt    [rm_gdt]
        sidt    [rm_idt]
        o32 lgdt [gdtr]
        o32 lidt [idtr]
        and     al, 0F3h                ; the drivers' FPU code: no emulation, no trap
        or      al, 1
        mov     cr0, eax
        jmp     dword SEL_CODE32:0
fix_pm  equ     $ - 6                   ; the linear address of pm32

        bits    32
pm32:   mov     ax, SEL_DATA32
        mov     ds, ax
        mov     es, ax
        mov     fs, ax
        mov     gs, ax
        mov     ss, ax
        mov     ebx, 0
fix_b1  equ     $ - 4                   ; this segment's linear address
        mov     esp, [ebx + hstack]
        ; address line 20: the word at +1 MB must be another one
        mov     eax, [ebx + a20w]
        cmp     eax, [ebx + a20w + 100000h]
        jne     .a20
        not     dword [ebx + a20w]
        mov     eax, [ebx + a20w]
        cmp     eax, [ebx + a20w + 100000h]
        jne     .a20
        mov     byte [ebx + a20bad], 1
        jmp     leave32
.a20:   cld
        mov     al, [ebx + phase]
        cmp     al, PH_RMINT
        je      rmback
        cmp     al, PH_COPY
        je      .copy
        cmp     al, PH_INIT
        je      .init
        lea     eax, [ebx + regs]
        push    eax
        mov     eax, [ebx + host]
        add     eax, 5                  ; gwd_call
        call    eax
        jmp     leave32
.init:  lea     eax, [ebx + param]
        push    eax
        call    [ebx + host]            ; gwd_init
        mov     [ebx + r_eax], eax
        jmp     leave32
.copy:  mov     esi, [ebx + copy_s]
        mov     edi, [ebx + copy_d]
        mov     ecx, [ebx + copy_n]
        rep     movsb
        mov     ecx, [ebx + copy_z]
        xor     eax, eax
        rep     stosb
leave32:
        mov     byte [ebx + phase], PH_CALL
leave2: jmp     SEL_CODE16:pm16

; the 32-bit side's INT 21h (cdecl, no arguments; struct gwd_rm)
rmint32:
        push    ebp
        push    ebx
        push    esi
        push    edi
        mov     ebx, 0
fix_b2  equ     $ - 4
        mov     [ebx + hesp], esp
        mov     byte [ebx + phase], PH_RMINT
        jmp     leave2
rmback: mov     esp, [ebx + hesp]
        mov     byte [ebx + phase], PH_CALL
        pop     edi
        pop     esi
        pop     ebx
        pop     ebp
        ret

; an exception in the 32-bit code: give the call up, take no more
exc:    mov     ax, SEL_DATA32
        mov     ds, ax
        mov     ebx, 0
fix_b3  equ     $ - 4
        pop     eax                     ; the vector (EXC_STUBS)
        mov     [ebx + exc_no], al
        mov     ecx, [esp]              ; EIP, or the error code before it
        cmp     al, 8
        je      .err
        cmp     al, 10
        jb      .noerr
        cmp     al, 14
        ja      .noerr
.err:   mov     ecx, [esp + 4]
.noerr: mov     [ebx + exc_ip], ecx
        mov     byte [ebx + dead], 1
        mov     dword [ebx + r_eax], GWV_E_FAILED
        cmp     byte [ebx + inst], 0
        je      .out
        mov     dword [ebx + r_eax], -2 ; during the installation
.out:   jmp     leave32

exc_stubs:
%assign n 0
%rep 32
        push    byte n
        jmp     near exc
%assign n n + 1
%endrep
EXC_STUB        equ (($ - exc_stubs) / 32)

        bits    16
pm16:   mov     ax, SEL_DATA16
        mov     ds, ax
        mov     es, ax
        mov     fs, ax
        mov     gs, ax
        mov     ss, ax
        mov     eax, [rm_cr0]
        and     al, 0FEh
        mov     cr0, eax
        jmp     0:rm
fix_rm  equ     $ - 2                   ; this segment
rm:     mov     ax, cs
        mov     ds, ax
        mov     es, ax
        mov     fs, ax
        mov     gs, ax
        o32 lgdt [rm_gdt]
        o32 lidt [rm_idt]
        mov     ss, [rm_ss]
        mov     sp, [rm_sp]
        cmp     byte [a20bad], 0
        jne     .a20
        cmp     byte [phase], PH_RMINT
        je      .dos
        popf
        ret
; the line is off: the XMS driver switches it on (and keeps it), once more
.a20:   mov     byte [a20bad], 0
        cmp     dword [xms], 0
        je      .a20no
        dec     byte [a20try]
        jz      .a20no
        mov     ah, 5                   ; local enable A20
        call    far [xms]
        mov     ah, 7
        call    far [xms]               ; is it?
        or      ax, ax
        jnz     pmcall.again
.a20no: mov     dword [r_eax], GWV_E_FAILED
        popf
        ret
.dos:   mov     ax, [q_ax]
        mov     bx, [q_bx]
        mov     cx, [q_cx]
        mov     dx, [q_dx]
        cmp     word [q_mode3], 2       ; the video BIOS, not MS-DOS
        jne     .dos21
        mov     word [q_mode3], 0
        int     10h
        jmp     short .back
.dos21: push    ds
        mov     ds, [q_ds]
        int     21h
        pop     ds
.back:  mov     [q_ax], ax
        mov     [q_dx], dx
        pushf
        pop     word [q_fl]
        cld
        jmp     pmcall.again

inst:   db      1                       ; still installing
        align   16
resident_end:

; ---- installation -------------------------------------------------------
        align   4
param:                                  ; struct gwd_param
p_base: dd      0
p_size: dd      0
p_img:  dd      0
p_rmint dd      0
p_rm:   dd      0
p_buf:  dd      0
p_bseg: dw      0
p_bsize dw      BUF_SIZE
p_flags dd      0
p_dir:  times 80 db 0
p_test: times 24 db 0

XMS_MIN         equ 6144                ; KB: the least that makes sense

m_head: db      'GWDOS - GPUWIN GPU drivers for Windows 1.x/2.x and real mode, version 0.1', 13, 10
        db      'Retro-Driver-Consortium, by ages2001. GPL-2.0.', 13, 10, '$'
m_help: db      13, 10
        db      'GWDOS [/M] [/T:WxHxB@Hz] [/K:KB] [/D]   before Windows starts (AUTOEXEC.BAT)', 13, 10
        db      '  /M         list the modes with their refresh rates and leave', 13, 10
        db      '  /T:...     show a test picture, e.g. /T:1024x768x16@75, and leave', 13, 10
        db      '  /K:KB      extended memory to take at most (default: 7/8 of it)', 13, 10
        db      '  /D         the log to port E9h (emulators) as well', 13, 10
        db      '  /L         print the log of the resident GWDOS', 13, 10
        db      'The GPU drivers (GWAMD1.BIN...) and <name>.FW lie next to GWDOS.COM.', 13, 10
        db      'Needs a 386, HIMEM.SYS (XMS) and real mode (no EMM386).', 13, 10, '$'
m_386:  db      'A 386 or later is needed.', 13, 10, '$'
m_v86:  db      'The processor is in virtual 8086 mode (EMM386 or another memory manager):', 13, 10
        db      'GWDOS needs real mode. The display driver uses the video BIOS instead.', 13, 10, '$'
m_xms:  db      'No XMS driver: load HIMEM.SYS in CONFIG.SYS.', 13, 10, '$'
m_mem:  db      'Not enough extended memory.', 13, 10, '$'
m_low:  db      'Not enough memory below 640 KB.', 13, 10, '$'
m_twice db      'GWDOS is already loaded.', 13, 10, '$'
m_none: db      'GWDOS is not loaded.', 13, 10, '$'
m_exc:  db      'The GPU driver stopped with a processor exception; GWDOS is not loaded.', 13, 10, '$'
m_ok:   db      'GWDOS is resident.', 13, 10, '$'

install:
        cld
        mov     dx, m_head
        mov     ah, 9
        int     21h
        ; a 386: FLAGS bits 12-14 can be set
        pushf
        pushf
        pop     ax
        or      ax, 7000h
        push    ax
        popf
        pushf
        pop     ax
        popf
        test    ax, 7000h
        jnz     .is386
        mov     dx, m_386
        jmp     fail
.is386: call    cmdline
        test    byte [opt], 1
        jz      .nohelp
        mov     dx, m_help
        jmp     fail
.nohelp:
        ; loaded before?
        push    es
        mov     ax, GWD_MUX
        mov     bx, GWD_MAGIC
        int     2Fh
        mov     [old_ofs], di
        mov     [old_seg], es
        pop     es
        test    byte [opt], 2
        jnz     showlog
        cmp     ax, GWD_MAGIC
        jne     .first
        mov     dx, m_twice
        jmp     fail
.first: smsw    ax
        test    al, 1
        jz      .real
        mov     dx, m_v86
        jmp     fail
.real:  mov     ax, 4300h
        int     2Fh
        cmp     al, 80h
        je      .xms
        mov     dx, m_xms
        jmp     fail
.xms:   push    es
        mov     ax, 4310h
        int     2Fh
        mov     [xms], bx
        mov     [xms + 2], es
        pop     es
        ; the file buffer after the program
        mov     ax, cs
        add     ax, (prog_end - start + 100h + 15) / 16 + 64    ; 1 KB for the stack
        mov     [p_bseg], ax
        add     ax, BUF_SIZE / 16
        cmp     ax, [2]                 ; the top of our memory
        jbe     .low
        mov     dx, m_low
        jmp     fail
.low:   mov     sp, prog_end + 1024     ; the stack below it
        call    exedir
        ; extended memory: the largest free block, up to /K
        mov     ah, 88h                 ; XMS 3.0
        xor     bl, bl
        call    far [xms]
        or      ax, ax
        jz      .xms2
        cmp     bl, 80h
        je      .xms2
        cmp     bl, 0A0h
        je      .nomem
        or      eax, eax
        jz      .xms2
        call    share
        cmp     eax, XMS_MIN
        jb      .nomem
        mov     [got], eax
        mov     edx, eax
        mov     ah, 89h
        call    far [xms]
        or      ax, ax
        jnz     .have
.xms2:  mov     ah, 8
        xor     bl, bl
        call    far [xms]
        movzx   eax, ax
        call    share
        cmp     eax, 65535
        jbe     .t2
        mov     eax, 65535
.t2:    cmp     eax, XMS_MIN
        jb      .nomem
        mov     [got], eax
        mov     dx, ax
        mov     ah, 9
        call    far [xms]
        or      ax, ax
        jnz     .have
.nomem: mov     dx, m_mem
        jmp     fail
.have:  mov     [xmsh], dx
        mov     ah, 0Ch                 ; lock
        call    far [xms]
        or      ax, ax
        jz      .nomem
        push    dx
        push    bx
        pop     eax
        mov     ecx, [got]
        shl     ecx, 10
        add     ecx, eax                ; its end
        add     eax, 4095               ; from a page border on
        and     eax, 0FFFFF000h
        mov     [p_base], eax
        sub     ecx, eax
        mov     [p_size], ecx
        mov     [host], eax
        mov     ah, 5
        call    far [xms]               ; A20 on, and kept on
        ; linear addresses of this segment
        xor     ebx, ebx
        mov     bx, cs
        shl     ebx, 4
        mov     [fix_b1], ebx
        mov     [fix_b2], ebx
        mov     [fix_b3], ebx
        lea     eax, [ebx + pm32]
        mov     [fix_pm], eax
        mov     [fix_rm], cs
        lea     eax, [ebx + gdt]
        mov     [gdtr_b], eax
        lea     eax, [ebx + idt]
        mov     [idtr_b], eax
        mov     eax, ebx
        mov     [gdt16c + 2], ax
        mov     [gdt16d + 2], ax
        shr     eax, 16
        mov     [gdt16c + 4], al
        mov     [gdt16d + 4], al
        lea     eax, [ebx + rmint32]
        mov     [p_rmint], eax
        lea     eax, [ebx + rmq]
        mov     [p_rm], eax
        xor     eax, eax
        mov     ax, [p_bseg]
        shl     eax, 4
        mov     [p_buf], eax
        ; exceptions 0-31
        mov     di, idt
        lea     eax, [ebx + exc_stubs]
        mov     cx, 32
.idt:   mov     [di], ax
        mov     word [di + 2], SEL_CODE32
        mov     word [di + 4], 8E00h
        ror     eax, 16
        mov     [di + 6], ax
        ror     eax, 16
        add     eax, EXC_STUB
        add     di, 8
        loop    .idt
        ; the 32-bit part (GWBLOB1): relocate it here, then up
        mov     eax, [host]
        sub     eax, [image + 8]        ; - its link address
        mov     cx, [image + 20]
        mov     si, image + 32
        mov     di, cx
        shl     di, 2
        add     di, image + 32          ; its data
        mov     [img_d], di
        jcxz    .norel
.rel:   mov     bx, [si]
        add     si, 4
        add     [di + bx], eax
        loop    .rel
.norel: xor     eax, eax
        mov     ax, cs
        shl     eax, 4
        movzx   edx, word [img_d]
        add     eax, edx
        mov     [copy_s], eax
        mov     eax, [host]
        mov     [copy_d], eax
        mov     eax, [image + 16]
        mov     [copy_n], eax
        mov     ecx, [image + 12]
        sub     ecx, eax
        add     ecx, 4096               ; the rest of its last page too
        mov     [copy_z], ecx
        mov     eax, [image + 12]
        add     eax, 4095
        and     eax, 0FFFFF000h
        add     eax, STACK32
        mov     [p_img], eax
        add     eax, [host]
        sub     eax, 16
        mov     [hstack], eax
        mov     byte [phase], PH_COPY
        call    pmcall
        mov     byte [phase], PH_INIT
        call    pmcall
        cmp     word [q_mode3], 0
        je      .text
        mov     ax, 3
        int     10h
.text:  cmp     byte [dead], 0
        jne     .exc
        cmp     dword [r_eax], 0
        jle     unload
        cmp     byte [p_test], 0        ; /T and /M: done
        jne     unload
        test    byte [p_flags], 2
        jnz     unload
        ; resident
        mov     byte [inst], 0
        mov     dx, m_ok
        mov     ah, 9
        int     21h
        push    es
        mov     ax, 352Fh
        int     21h
        mov     [old2f], bx
        mov     [old2f + 2], es
        mov     es, [2Ch]               ; the environment
        mov     ah, 49h
        int     21h
        pop     es
        mov     dx, int2f
        mov     ax, 252Fh
        int     21h
        mov     dx, (resident_end - start + 100h + 15) / 16
        mov     ax, 3100h
        int     21h
.exc:   mov     dx, m_exc
        mov     ah, 9
        int     21h

; EAX = the largest free block in KB -> what GWDOS takes of it: /K, else seven
; eighths up to 128 MB (the rest for SMARTDRV...), all when that would be less
; than 24 MB
share:  mov     edx, [want]
        or      edx, edx
        jnz     .given
        mov     edx, eax
        shr     edx, 3
        neg     edx
        add     edx, eax
        cmp     edx, 24576
        jae     .cap
        mov     edx, 24576
.cap:   cmp     edx, 131072
        jbe     .given
        mov     edx, 131072
.given: cmp     eax, edx
        jbe     .ret
        mov     eax, edx
.ret:   ret

unload: mov     dx, [xmsh]
        mov     ah, 0Dh
        call    far [xms]
        mov     dx, [xmsh]
        mov     ah, 0Ah
        call    far [xms]
        mov     ah, 6
        call    far [xms]
        mov     ax, 4C00h
        cmp     dword [r_eax], 0
        jg      .rc
        inc     ax
.rc:    int     21h

fail:   mov     ah, 9
        int     21h
        mov     ax, 4C01h
        int     21h

; GWDOS /L: the resident one's log to the standard output
showlog:
        cmp     ax, GWD_MAGIC
        je      .is
        mov     dx, m_none
        jmp     fail
.is:    xor     bx, bx
        xor     dx, dx
.more:  mov     di, prog_end + 1024     ; over the unused part
        mov     cx, 1024
        mov     ax, 22h                 ; GWV_GETLOG
        push    cs
        pop     es
        call    far [old_ofs]
        or      ax, ax
        jnz     .end
        jcxz    .end
        push    bx
        push    dx
        mov     dx, prog_end + 1024
        mov     bx, 1
        mov     ah, 40h
        int     21h
        pop     dx
        pop     bx
        jmp     .more
.end:   mov     ax, 4C00h
        int     21h

; the options
cmdline:
        mov     si, 81h
.next:  lodsb
        cmp     al, 13
        je      .done
        cmp     al, '/'
        je      .opt
        cmp     al, '-'
        jne     .next
.opt:   lodsb
        cmp     al, 13
        je      .done
        and     al, 0DFh                ; upper case ('?' becomes 1Fh)
        cmp     al, 1Fh
        je      .help
        cmp     al, 'H'
        je      .help
        cmp     al, 'M'
        je      .list
        cmp     al, 'D'
        je      .dbg
        cmp     al, 'L'
        je      .log
        cmp     al, 'K'
        je      .kb
        cmp     al, 'T'
        je      .test
.help:  or      byte [opt], 1
.done:  ret
.list:  or      byte [p_flags], 2
        jmp     .next
.dbg:   or      byte [p_flags], 1
        jmp     .next
.log:   or      byte [opt], 2
        jmp     .next
.kb:    xor     ebx, ebx
.kd:    lodsb
        cmp     al, ':'
        je      .kd
        sub     al, '0'
        cmp     al, 9
        ja      .ke
        imul    ebx, ebx, 10
        movzx   eax, al
        add     ebx, eax
        jmp     .kd
.ke:    dec     si
        mov     [want], ebx
        jmp     .next
.test:  mov     di, p_test
        mov     cx, 22
.td:    lodsb
        cmp     al, ':'
        je      .td
        cmp     al, ' '
        jbe     .te
        mov     [di], al
        inc     di
        loop    .td
        inc     si
.te:    dec     si
        jmp     .next

; the directory of this program: its name follows the environment (DOS 3)
exedir: push    ds
        push    es
        mov     es, [2Ch]
        xor     di, di
        xor     ax, ax
        mov     cx, 8000h
.ev:    repne   scasb
        jcxz    .no
        cmp     [es:di], al
        jne     .ev
        add     di, 3                   ; the last zero and the count
        mov     si, p_dir
        mov     bx, si
        mov     cx, 78
.c:     mov     al, [es:di]
        mov     [si], al
        or      al, al
        jz      .e
        inc     di
        inc     si
        cmp     al, '\'
        jne     .n
        mov     bx, si
.n:     loop    .c
.e:     mov     byte [bx], 0            ; after the last backslash
.no:    pop     es
        pop     ds
        ret

opt:    db      0
        align   4
want:   dd      0
got:    dd      0
img_d:  dw      0
old_ofs dw      0
old_seg dw      0
STACK32         equ 262144
        align   4
image:  incbin  HOST
        align   16
prog_end:
