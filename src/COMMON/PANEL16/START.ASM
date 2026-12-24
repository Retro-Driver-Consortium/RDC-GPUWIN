; GWPANEL for 16-bit Windows - start-up code (NASM, OMF output), from WINVBE
; SPDX-License-Identifier: GPL-2.0-or-later
;
; The application start-up of the Windows 1.x/2.x SDKs: INITTASK sets up
; the task (DS = SS = the data segment, local heap, stack), WAITEVENT(0)
; and INITAPP(hInstance) create the message queue, then WinMain is called.
; Only functions that Windows 1.01 already has are used, so the program
; does not need the C library start-up of Open Watcom (which is Windows 3.x
; only).

        cpu     8086
        bits    16

; Windows writes its task data into the first 16 bytes of the data segment
segment _NULL public class=BEGDATA use16 align=16
        dw      0, 0, 0, 0, 0, 0, 0, 0
segment _DATA public class=DATA use16 align=2
segment _BSS public class=BSS use16 align=2
group DGROUP _NULL _DATA _BSS

        extern  INITTASK            ; KERNEL.91
        extern  WAITEVENT           ; KERNEL.30
        extern  INITAPP             ; USER.5
        extern  WINMAIN             ; int PASCAL WinMain(hInst, hPrev, lpCmd, nShow)

segment _DATA
hinst   dw      0

segment START_TEXT public class=CODE use16 align=16

        global  _wstart_
_wstart_:                           ; referenced by Open Watcom for WinMain
..start:
        xor     bp,bp
        push    bp
        call    far INITTASK
        or      ax,ax
        jz      .fail
        push    es                  ; command line ES:BX
        push    bx
        push    dx                  ; nCmdShow
        push    si                  ; hPrevInstance
        push    di                  ; hInstance
        mov     [hinst],di
        xor     ax,ax
        push    ax
        call    far WAITEVENT
        push    word [hinst]
        call    far INITAPP
        pop     di                  ; INITAPP of Windows 1.x returns no status
        pop     si
        pop     dx
        pop     bx
        pop     es
        push    di                  ; hInstance
        push    si                  ; hPrevInstance
        push    es                  ; lpCmdLine
        push    bx
        push    dx                  ; nCmdShow
        push    cs                  ; same code segment: a near call with CS
        call    WINMAIN             ; pushed needs no entry table reference
        mov     ah,4Ch
        int     21h
.fail:
        mov     ax,4CFFh
        int     21h
