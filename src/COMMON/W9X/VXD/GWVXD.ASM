; GPUWIN.386 - the GPUWIN VxD for Windows 3.0/3.1/3.11 386 enhanced mode
; ([386Enh] device=gpuwin.386) and Windows 95/98/ME.
; SPDX-License-Identifier: GPL-2.0-or-later
;
; It runs GPUWIN's GPU drivers (the ported Linux drivers on LKPI and
; GWCORE, the C blob) in ring 0 and gives the display
; driver GPUWIN.DRV a protected-mode API: INT 2Fh AX=1684h BX=3C47h
; returns its entry, AX = function (src/COMMON/W9X/GWVXDAPI.H). The drivers start
; on the first GWV_INIT, in the system VM, when Windows' display driver is
; enabled.
;
; Like WINVBE.386 (by ages2001), whose layout and build this follows: NASM
; assembles this file twice as a flat binary (org 0 and org 10000h);
; tools/MKVXD32.PY derives the relocations from the difference and writes
; the LE file.
;
; The C blob is not part of the VxD: Windows' VxD loaders refuse (3.x) or
; leave out (98) a device of several MB, and a computer needs the drivers of
; its own adapter's generation only. The display driver reads GPUWIN.BIN
; (GWAMD1.BIN to GWAMD3.BIN, ...: tools/MKGWBIN.PY) and hands it over with
; GWV_LOAD; the VxD puts it in fixed system pages and relocates it. Until
; then every other function answers GWV_E_NOTLOADED.
        bits 32
%ifndef ORG
%define ORG 0
%endif
        org ORG

%macro VMMcall 1
        int     20h
        dd      00010000h + %1
%endmacro

%macro VxDcall 2
        int     20h
        dd      (%1 << 16) + %2
%endmacro

Get_VMM_Version     equ 0
Exec_VxD_Int        equ 8Fh         ; Windows 3.1 and later
Get_Exec_Path       equ 0B6h
IFSMgr              equ 0040h
IFSMgr_Ring0_FileIO equ 32h         ; Windows 95 and later
Map_Flat            equ 1Ch
HeapAllocate        equ 4Fh
HeapFree            equ 51h
PageAllocate        equ 53h
PageFree            equ 55h
BIG_ALLOC           equ 10000h      ; from here on: pages, not the heap
BIG_SLOTS           equ 512
CopyPageTable       equ 61h
Call_When_VM_Returns equ 0Dh
Call_When_Idle      equ 3Ah
Hook_V86_Int_Chain  equ 41h
Set_Global_Time_Out equ 3Ch
VTD                 equ 0005h
VTD_Begin_Min_Int_Period equ 3
TICK_MS             equ 4           ; the system timer's period once areas are collected
Begin_Nest_V86_Exec equ 82h
Begin_Nest_Exec     equ 83h
Exec_Int            equ 84h
End_Nest_Exec       equ 86h
Begin_Use_Locked_PM_Stack equ 8Bh
End_Use_Locked_PM_Stack equ 8Ch
Save_Client_State   equ 8Dh
Restore_Client_State equ 8Eh
MapPhysToLinear     equ 6Ch

Device_Init         equ 1
Sys_VM_Init         equ 3
Power_Event         equ 1Ah
PWR_SUSPENDRESUME   equ 2
PWR_CRITICALRESUME  equ 3
POOL_PAGES          equ 256         ; 1 MB contiguous, taken at Device_Init

; each vendor package's VxD has a number and a name of its own (BUILD.PY):
; after a change of cards two of them are loaded
%ifndef VXD_ID
%define VXD_ID 3C47h
%define VXD_NAME 'GPUWIN  '
%endif
GWV_DEVICE_ID       equ VXD_ID
GWV_SETBUF          equ 1
GWV_E_NOBUF         equ 2
GWV_E_FAILED        equ 4
GWV_E_NOTLOADED     equ 5
GWV_LOAD            equ 12h
GWV_SETMODE         equ 5
GWV_RESTORE         equ 6
GWV_SCREEN          equ 0016h
GWV_SND             equ 001Ch

GWV_NOTIFY          equ 0B57Eh      ; INT 2Fh to the display driver, BX = event
GWVN_RESUME         equ 1           ; back from suspend
GWVN_MODECHECK      equ 3           ; an MS-DOS box's BIOS has set a video mode

Client_EAX          equ 1Ch
Client_ECX          equ 18h
Client_ES           equ 38h
Client_EDI          equ 00h
Client_EBX          equ 10h
Client_EDX          equ 14h
Client_EFLAGS       equ 2Ch

ddb:    dd 0                    ; DDB_Next
        dw 0300h                ; DDB_SDK_Version (Windows 3.0)
        dw GWV_DEVICE_ID        ; DDB_Req_Device_Number
        db 0, 1                 ; version 0.1
        dw 0                    ; DDB_Flags
        db VXD_NAME             ; DDB_Name
        dd 80000000h            ; DDB_Init_Order: undefined
        dd control              ; DDB_Control_Proc
        dd 0                    ; DDB_V86_API_Proc
        dd pm_api               ; DDB_PM_API_Proc
        dd 0, 0                 ; DDB_V86_API_CSIP, DDB_PM_API_CSIP
        dd 0                    ; DDB_Reference_Data
        dd 0, 0                 ; DDB_Service_Table_Ptr, DDB_Service_Table_Size

; ---------------------------------------------------------------------
control:
        cmp     eax, Device_Init
        je      .init
        cmp     eax, Power_Event
        je      .power
        cmp     eax, Sys_VM_Init
        jne     .out
        mov     [sysvm], ebx
.out:   clc
        ret
; back from suspend (APM or ACPI): the adapter may have lost its mode
.power: cmp     esi, PWR_SUSPENDRESUME
        je      .res
        cmp     esi, PWR_CRITICALRESUME
        jne     .out
.res:   mov     byte [pend_resume], 1
        jmp     .out
; Windows 3.x gives physically contiguous pages only while devices start:
; keep a pool for the GPU drivers, which start much later (GWV_INIT)
.init:  pushad
        push    0                       ; the physical address
        mov     eax, esp
        push    0Fh                     ; PAGEZEROINIT|PAGEUSEALIGN|PAGECONTIG|PAGEFIXED
        push    eax                     ; &phys
        push    0FFFFFh                 ; below 4 GB
        push    0
        push    0Fh                     ; 64 KB aligned
        push    0
        push    1                       ; PG_SYS
        push    POOL_PAGES
        VMMcall PageAllocate
        add     esp, 32
        pop     ecx
        test    eax, eax
        jz      .nopool
        mov     [pool_lin], edx
        mov     [pool_phys], ecx
        mov     dword [pool_left], POOL_PAGES
.nopool:
        mov     [sysvm], ebx
        mov     eax, 10h                ; mode sets of MS-DOS boxes
        mov     esi, int10_hook
        VMMcall Hook_V86_Int_Chain
        mov     esi, idle_cb
        VMMcall Call_When_Idle
        popad
        clc
        ret

; ---------------------------------------------------------------------
; MS-DOS boxes and the video BIOS, while Windows has the screen (gpu_on),
; from WINVBE's VxD.
;
; A windowed MS-DOS box calls the video BIOS like any DOS program. The VDD
; virtualizes the VGA registers for it, but a BIOS also programs its card
; past them (the Bochs/QEMU/VirtualBox interface, every GPU of the last 25
; years), and Windows' screen is gone. The mode set nearly every program
; makes, text mode when that is there already, is done here without the
; BIOS; after any other one the display driver sets its mode again as soon
; as Windows is idle.
int10_hook:
        cmp     byte [gpu_on], 0
        je      .pass
        cmp     ebx, [sysvm]
        je      .pass
        mov     ax, [ebp + Client_EAX]
        test    ah, ah                  ; set mode
        jnz     .nm
        call    text_emul
        jnc     .done
        jmp     .mode
.nm:    cmp     ax, 4F02h               ; VBE set mode
        je      .mode
        cmp     ax, 4F04h               ; VBE state save/restore
        je      .mode
        cmp     ax, 1C02h               ; state restore
        jne     .pass
.mode:  pushad
        mov     esi, int10_ret
        xor     edx, edx
        xor     eax, eax
        VMMcall Call_When_VM_Returns
        popad
.pass:  stc
        ret
.done:  clc
        ret

int10_ret:
        mov     byte [pend_check], 1
        ret

; a text mode in a VM that is in that kind of text mode already: the BIOS
; data of the mode, the screen cleared (BIOS scroll) and the cursor home
; (BIOS); the VDD's virtual registers already hold the mode.
; CF clear: done, the INT is consumed
text_emul:
        pushad
        movzx   ecx, byte [ebp + Client_EAX]    ; AL: mode, bit 7 = no clear
        mov     eax, ecx
        and     al, 7Fh
        cmp     al, 3
        ja      .no
        mov     esi, [ebx + 4]                  ; CB_High_Linear
        add     esi, 400h                       ; BIOS data area
        mov     dl, [esi + 49h]
        cmp     dl, 3
        ja      .no                             ; graphics now: the real BIOS
        mov     ah, al
        shr     ah, 1
        mov     dh, dl
        shr     dh, 1
        cmp     ah, dh                          ; the same width (40 or 80)
        jne     .no
        cmp     byte [esi + 62h], 0             ; page 0
        jne     .no
        cmp     byte [esi + 84h], 24            ; 25 rows
        jne     .no
        cmp     word [esi + 85h], 16            ; 8x16 font
        jne     .no
        mov     [esi + 49h], al
        movzx   edx, ah
        mov     dx, [cols_tab + edx * 2]
        mov     [esi + 4Ah], dx                 ; columns
        shl     edx, 1
        imul    edx, edx, 25
        add     edx, 0FFh
        xor     dl, dl
        mov     [esi + 4Ch], dx                 ; page size
        mov     word [esi + 4Eh], 0             ; page start
        lea     edi, [esi + 50h]                ; cursor positions
        push    ecx
        xor     eax, eax
        mov     ecx, 4
        cld
        rep     stosd
        pop     ecx
        mov     edi, client_save2
        VMMcall Save_Client_State
        VMMcall Begin_Nest_V86_Exec
        test    cl, 80h
        jnz     .nc
        mov     dx, [esi + 4Ah]
        dec     dx
        mov     dh, 24                          ; DH, DL: the last row and column
        mov     [ebp + Client_EDX], dx
        mov     word [ebp + Client_EAX], 0600h  ; scroll up, AL = 0: clear
        mov     word [ebp + Client_ECX], 0
        mov     byte [ebp + Client_EBX + 1], 07h
        mov     eax, 10h
        VMMcall Exec_Int
.nc:    mov     word [ebp + Client_EAX], 0200h  ; cursor 0,0 on page 0
        mov     word [ebp + Client_EDX], 0
        mov     byte [ebp + Client_EBX + 1], 0
        mov     eax, 10h
        VMMcall Exec_Int
        VMMcall End_Nest_Exec
        mov     esi, client_save2
        VMMcall Restore_Client_State
        popad
        clc
        ret
.no:    popad
        stc
        ret

cols_tab dw 40, 80

; Call_When_Idle: EBX = system VM, EBP = its client registers. KERNEL is
; idle, so the display driver, GDI and USER are not in the middle of
; something: pending events go to the driver as INT 2Fh, the way the VDD
; sends 4001h and 4002h.
idle_cb:
        mov     al, [pend_resume]
        or      al, [pend_check]
        jz      .out
        cmp     byte [gpu_on], 0                ; an MS-DOS box has the screen:
        je      .drop                           ; the switch back sets the mode
        test    dword [ebp + Client_EFLAGS], 20000h
        jnz     .out                            ; virtual 8086 mode now: later
        mov     dx, GWVN_RESUME
        cmp     byte [pend_resume], 0
        jne     .go
        mov     dx, GWVN_MODECHECK
.go:    mov     word [pend_resume], 0           ; (and pend_check)
        pushad
        mov     [notify_ev], dx
        mov     edi, client_save
        VMMcall Save_Client_State
        VMMcall Begin_Use_Locked_PM_Stack
        VMMcall Begin_Nest_Exec
        mov     word [ebp + Client_EAX], GWV_NOTIFY
        mov     ax, [notify_ev]
        mov     [ebp + Client_EBX], ax
        mov     eax, 2Fh
        VMMcall Exec_Int
        VMMcall End_Nest_Exec
        VMMcall End_Use_Locked_PM_Stack
        mov     esi, client_save
        VMMcall Restore_Client_State
        popad
.out:   clc
        ret
.drop:  mov     word [pend_resume], 0
        clc
        ret

; ---------------------------------------------------------------------
; protected-mode API of the system VM: EBX = VM, EBP = client registers
pm_api:
        cmp     word [ebp + Client_EAX], GWV_SCREEN
        jne     .buf
        mov     al, [ebp + Client_EBX]
        mov     [gpu_on], al
        mov     word [ebp + Client_EAX], 0
        ret
.buf:   cmp     word [ebp + Client_EAX], GWV_SETBUF
        jne     .call
        ; the mailbox: the client's ES:DI as a linear address
        mov     ax, (Client_ES << 8) | Client_EDI
        VMMcall Map_Flat
        cmp     eax, -1
        je      .nobuf
        mov     [mbox], eax
        movzx   eax, word [ebp + Client_ECX]
        mov     [mbox_size], eax
        mov     word [ebp + Client_EAX], 0
        ret
.nobuf: mov     word [ebp + Client_EAX], GWV_E_NOBUF
        ret
.call:  cmp     word [ebp + Client_EAX], GWV_SND
        jne     .call2
        mov     ax, (Client_ES << 8) | Client_EDI
        VMMcall Map_Flat
        cmp     eax, -1
        je      .nobuf
        mov     [snd_flat], eax
        movzx   eax, word [ebp + Client_ECX]
        mov     [snd_size], eax
.call2: cmp     word [ebp + Client_EAX], GWV_LOAD
        je      load
        cmp     dword [blob_base], 0
        jne     .go
        mov     word [ebp + Client_EAX], GWV_E_NOTLOADED
        ret
.go:
        pushad
        mov     ax, [ebp + Client_EAX]
        mov     [api_fn], ax
        mov     [api_esp], esp          ; the C code gets a stack of its own
        inc     byte [api_busy]
        mov     esp, blob_stack_top
        cmp     byte [blob_ready], 0
        jne     .rdy
%ifdef DEBUGE9
%ifdef DEBUGLVL
        push    DEBUGLVL                ; 2: DRM debug output too
%else
        push    1
%endif
%else
        push    0
%endif
        push    svc_table
        mov     eax, [blob_base]
        call    eax                     ; gwv_setup
        add     esp, 8
        mov     byte [blob_ready], 1
.rdy:   cmp     word [api_fn], GWV_SND
        jne     .mb
        push    dword [snd_size]
        push    dword [snd_flat]
        jmp     .args
.mb:    push    dword [mbox_size]
        push    dword [mbox]
.args:
        push    ebp
        mov     eax, [blob_base]
        add     eax, 5
        call    eax                     ; gwv_api
        add     esp, 12
        mov     esp, [api_esp]
        dec     byte [api_busy]
        ; who has the screen: Windows through the GPU driver, or the VGA
        cmp     word [api_fn], GWV_RESTORE
        je      .vga
        cmp     word [api_fn], GWV_SETMODE
        jne     .kept
        cmp     word [ebp + Client_EAX], 0
        jne     .kept
        mov     byte [gpu_on], 1
        jmp     .kept
.vga:   mov     byte [gpu_on], 0
.kept:  popad
        ret

; ---------------------------------------------------------------------
; void later(ms): gwv_tick once, ms milliseconds from now (VMM time-out)
vh_later:
        push    ebx
        push    esi
        push    edi
        push    ebp
        cmp     byte [tick_fast], 0
        jne     .set
        mov     byte [tick_fast], 1
        mov     eax, TICK_MS
        VxDcall VTD, VTD_Begin_Min_Int_Period
.set:   mov     eax, [esp + 20]
        xor     edx, edx
        mov     esi, tick
        VMMcall Set_Global_Time_Out
        pop     ebp
        pop     edi
        pop     esi
        pop     ebx
        ret

tick:   cmp     byte [api_busy], 0      ; (gwv_api reads a file: MS-DOS runs)
        jne     .again
        mov     [api_esp], esp
        mov     esp, blob_stack_top
        inc     byte [api_busy]
        mov     eax, [blob_base]
        add     eax, 10
        call    eax                     ; gwv_tick
        mov     esp, [api_esp]
        dec     byte [api_busy]
        ret
.again: mov     eax, TICK_MS
        xor     edx, edx
        mov     esi, tick
        VMMcall Set_Global_Time_Out
        ret

; ---------------------------------------------------------------------
; GWV_LOAD, CX = step; the mailbox holds (dwords):
;   0 begin:  link address of the image, its size in memory
;   1 data:   offset, length, then the bytes
;   2 relocs: count, then offsets of dwords that get (load - link) added
;   3 done:   the blob runs from now on
load:   pushad
        mov     esi, [mbox]
        test    esi, esi
        jz      .fail
        movzx   eax, word [ebp + Client_ECX]
        cmp     eax, 1
        jb      .begin
        je      .data
        cmp     eax, 3
        jb      .reloc
        ja      .fail
        mov     eax, [load_base]        ; done
        test    eax, eax
        jz      .fail
        mov     [blob_base], eax
        jmp     .ok
.begin: cmp     dword [load_base], 0
        jne     .fail                   ; once
        mov     eax, [esi + 4]
        test    eax, eax
        jz      .fail
        mov     [load_size], eax
        add     eax, 0FFFh
        shr     eax, 12
        push    9                       ; PAGEZEROINIT | PAGEFIXED
        push    0                       ; no physical address wanted
        push    0                       ; highest page
        push    0                       ; lowest page
        push    0                       ; alignment
        push    0                       ; VM
        push    1                       ; PG_SYS
        push    eax                     ; pages
        VMMcall PageAllocate
        add     esp, 32
        test    eax, eax
        jz      .fail
        mov     [load_base], edx
        sub     edx, [esi]
        mov     [load_delta], edx
        jmp     .ok
.data:  mov     edi, [load_base]
        test    edi, edi
        jz      .fail
        mov     eax, [esi]              ; offset
        mov     ecx, [esi + 4]          ; length
        mov     edx, [mbox_size]
        sub     edx, 8
        jb      .fail
        cmp     ecx, edx
        ja      .fail
        mov     edx, eax
        add     edx, ecx
        jc      .fail
        cmp     edx, [load_size]
        ja      .fail
        add     edi, eax
        add     esi, 8
        cld
        rep     movsb
        jmp     .ok
.reloc: mov     edi, [load_base]
        test    edi, edi
        jz      .fail
        mov     ecx, [esi]              ; count
        mov     eax, [mbox_size]
        shr     eax, 2
        dec     eax
        cmp     ecx, eax
        ja      .fail
        add     esi, 4
        mov     edx, [load_delta]
        mov     ebx, [load_size]
        sub     ebx, 4
        jecxz   .ok
.rl:    lodsd
        cmp     eax, ebx
        ja      .fail
        add     [edi + eax], edx
        loop    .rl
.ok:    popad
        mov     word [ebp + Client_EAX], 0
        ret
.fail:  popad
        mov     word [ebp + Client_EAX], GWV_E_FAILED
        ret

; ---------------------------------------------------------------------
; VMM services for the C blob (cdecl; EBX, ESI, EDI, EBP kept)
; blocks of 64 KB and more come from _PageAllocate: the Windows 3.0/3.1
; heap refuses them (frame buffers and GEM objects of several MB)
vh_alloc:
        mov     eax, [esp + 4]
        cmp     eax, BIG_ALLOC
        jae     .big
        push    1                       ; HEAPZEROINIT
        push    eax
        VMMcall HeapAllocate
        add     esp, 8
        ret
.big:   push    esi
        mov     esi, big_tab            ; a free slot
.find:  cmp     dword [esi], 0
        je      .slot
        add     esi, 8
        cmp     esi, big_tab + BIG_SLOTS * 8
        jb      .find
        xor     eax, eax
        pop     esi
        ret
.slot:  add     eax, 0FFFh
        shr     eax, 12
        push    9                       ; PAGEZEROINIT | PAGEFIXED
        push    0
        push    0
        push    0
        push    0
        push    0
        push    1                       ; PG_SYS
        push    eax
        VMMcall PageAllocate
        add     esp, 32
        test    eax, eax
        jz      .no
        mov     [esi], edx              ; linear address
        mov     [esi + 4], eax          ; handle
        mov     eax, edx
.no:    pop     esi
        ret
vh_free:
        mov     eax, [esp + 4]
        test    eax, eax
        jz      .out
        mov     ecx, big_tab
.find:  cmp     [ecx], eax
        je      .big
        add     ecx, 8
        cmp     ecx, big_tab + BIG_SLOTS * 8
        jb      .find
        push    0
        push    eax
        VMMcall HeapFree
        add     esp, 8
        ret
.big:   mov     dword [ecx], 0
        push    0
        push    dword [ecx + 4]
        VMMcall PageFree
        add     esp, 8
.out:   ret
vh_map:
        push    0
        push    dword [esp + 12]        ; size
        push    dword [esp + 12]        ; physical
        VMMcall MapPhysToLinear
        add     esp, 12
        cmp     eax, -1
        jne     .ok
        xor     eax, eax
.ok:    ret
; physically contiguous system pages (AGP memory of integrated graphics):
; _PageAllocate(nPages, PG_SYS, 0, 0, 0, max, &phys,
;               PAGEZEROINIT | PAGEUSEALIGN | PAGECONTIG | PAGEFIXED)
vh_alloc_contig:
        mov     eax, [esp + 4]          ; size
        add     eax, 0FFFh
        shr     eax, 12
        push    0Fh                     ; flags
        push    dword [esp + 12]        ; &phys
        push    0FFFFFh                 ; highest page: below 4 GB
        push    0                       ; lowest page
        push    0                       ; alignment: a page
        push    0                       ; VM
        push    1                       ; PG_SYS
        push    eax                     ; pages
        VMMcall PageAllocate
        add     esp, 32
        test    eax, eax
        jz      .pool
        mov     eax, edx                ; the linear address
        ret
        ; refused (Windows 3.x after its start): one page is contiguous
        ; anyway; more come from the pool
.pool:  mov     eax, [esp + 4]
        add     eax, 0FFFh
        shr     eax, 12
        cmp     eax, 1
        ja      .carve
        push    9                       ; PAGEZEROINIT | PAGEFIXED
        push    0
        push    0
        push    0
        push    0
        push    0
        push    1                       ; PG_SYS
        push    1
        VMMcall PageAllocate
        add     esp, 32
        test    eax, eax
        jz      .no
        push    edx
        push    edx
        call    vh_lin_to_phys
        add     esp, 4
        mov     ecx, [esp + 12]         ; &phys
        mov     [ecx], eax
        pop     eax                     ; the linear address
        ret
.carve: cmp     eax, [pool_left]
        ja      .no
        sub     [pool_left], eax
        shl     eax, 12
        mov     edx, [pool_lin]
        mov     ecx, [pool_phys]
        add     [pool_lin], eax
        add     [pool_phys], eax
        mov     eax, [esp + 8]          ; &phys
        mov     [eax], ecx
        mov     eax, edx                ; zeroed by PAGEZEROINIT at Device_Init
        ret
.no:    xor     eax, eax
        ret
; physical address of a linear one (heap or page memory): _CopyPageTable
; of its page; EDX:EAX (0 when not present)
vh_lin_to_phys:
        push    0                       ; the page table entry
        mov     eax, esp
        push    0                       ; flags
        push    eax                     ; &entry
        push    1                       ; one page
        mov     eax, [esp + 20]         ; linear address
        shr     eax, 12
        push    eax
        VMMcall CopyPageTable
        add     esp, 16
        pop     edx                     ; the entry
        test    eax, eax
        jz      .no
        test    dl, 1                   ; present
        jz      .no
        mov     eax, [esp + 4]
        and     eax, 0FFFh
        and     edx, 0FFFFF000h
        or      eax, edx
        xor     edx, edx
        ret
.no:    xor     eax, eax
        xor     edx, edx
        ret
; ---------------------------------------------------------------------
; files in Windows' system directory (where WIN386.EXE or VMM32.VXD is):
; GPUWIN.FW, the GPU firmware. Windows 95 and later: IFSMgr's ring-0 file
; I/O; Windows 3.1: MS-DOS through Exec_VxD_Int (flat pointers, as for a
; 32-bit protected-mode program); Windows 3.0 has neither.
;
; vh_file_open(name): a handle, -1 if not there
vh_file_open:
        push    ebx
        push    esi
        push    edi
        push    ebp
        VMMcall Get_Exec_Path           ; EDX: the path, ECX: its length to the last '\'
        cmp     ecx, FPATH_MAX - 16
        ja      .no
        mov     esi, edx
        mov     edi, fpath
        cld
        rep movsb
        mov     esi, [esp + 20]         ; the name
        mov     ecx, 15
.cp:    lodsb
        stosb
        test    al, al
        jz      .copied
        loop    .cp
        jmp     .no
.copied:
        VMMcall Get_VMM_Version         ; AH.AL
        mov     byte [fifs], 0
        cmp     ah, 4
        jb      .dos
        mov     byte [fifs], 1
        mov     eax, 0D500h             ; R0_OPENCREATFILE
        mov     ebx, 0                  ; read, compatibility sharing
        xor     ecx, ecx                ; attributes
        mov     edx, 1                  ; open an existing file
        mov     esi, fpath
        VxDcall IFSMgr, IFSMgr_Ring0_FileIO
        jc      .no
        jmp     .out
.dos:   cmp     ax, 030Ah
        jb      .no                     ; Windows 3.0: no Exec_VxD_Int
        mov     eax, 3D00h              ; open, read only
        mov     edx, fpath
        push    dword 21h
        VMMcall Exec_VxD_Int
        jc      .no
        movzx   eax, ax
        jmp     .out
.no:    mov     eax, -1
.out:   pop     ebp
        pop     edi
        pop     esi
        pop     ebx
        ret

; vh_file_read(handle, offset, buffer, length): 0, -1 if short or failed
vh_file_read:
        push    ebx
        push    esi
        push    edi
        push    ebp
        mov     ebx, [esp + 20]
        mov     ebp, [esp + 32]         ; length
        cmp     byte [fifs], 0
        je      .dos
        mov     eax, 0D600h             ; R0_READFILE
        mov     ecx, ebp
        mov     edx, [esp + 24]         ; offset
        mov     esi, [esp + 28]         ; buffer
        VxDcall IFSMgr, IFSMgr_Ring0_FileIO
        jc      .no
        cmp     eax, ebp
        jne     .no
        jmp     .ok
.dos:   mov     eax, 4200h              ; seek from the start: CX:DX
        mov     edx, [esp + 24]
        movzx   ecx, word [esp + 26]
        and     edx, 0FFFFh
        push    dword 21h
        VMMcall Exec_VxD_Int
        jc      .no
        mov     edi, [esp + 28]         ; buffer
.chunk: test    ebp, ebp
        jz      .ok
        mov     ecx, ebp
        cmp     ecx, 8000h
        jbe     .rd
        mov     ecx, 8000h
.rd:    push    ecx
        mov     eax, 3F00h              ; read CX bytes to DS:EDX
        mov     edx, edi
        mov     ebx, [esp + 24]         ; the handle (one push deeper)
        push    dword 21h
        VMMcall Exec_VxD_Int
        pop     ecx
        jc      .no
        movzx   eax, ax
        cmp     eax, ecx
        jne     .no
        add     edi, ecx
        sub     ebp, ecx
        jmp     .chunk
.ok:    xor     eax, eax
        jmp     .out
.no:    mov     eax, -1
.out:   pop     ebp
        pop     edi
        pop     esi
        pop     ebx
        ret

; vh_file_close(handle)
vh_file_close:
        push    ebx
        push    esi
        push    edi
        push    ebp
        mov     ebx, [esp + 20]
        cmp     byte [fifs], 0
        je      .dos
        mov     eax, 0D700h             ; R0_CLOSEFILE
        VxDcall IFSMgr, IFSMgr_Ring0_FileIO
        jmp     .out
.dos:   mov     eax, 3E00h
        push    dword 21h
        VMMcall Exec_VxD_Int
.out:   pop     ebp
        pop     edi
        pop     esi
        pop     ebx
        ret

vh_dbg:
        push    esi
        mov     esi, [esp + 8]
.l:     lodsb
        test    al, al
        jz      .e
        out     0E9h, al
        jmp     .l
.e:     pop     esi
        ret

        align 4
svc_table dd vh_alloc, vh_free, vh_map, vh_dbg, vh_alloc_contig, vh_lin_to_phys
          dd vh_file_open, vh_file_read, vh_file_close, vh_later
FPATH_MAX equ 260
fpath   times FPATH_MAX db 0
fifs    db 0
sysvm   dd 0
mbox    dd 0
mbox_size dd 0
api_esp dd 0
api_fn  dw 0
notify_ev dw 0
gpu_on  db 0                    ; Windows' screen is on: a GPU driver's mode, or the video BIOS' (GWV_SCREEN)
pend_resume db 0                ; events for the display driver
pend_check db 0
        align 4
client_save times 32 dd 0       ; Client_Reg_Struc (6Ch bytes)
client_save2 times 32 dd 0
blob_ready db 0
        align 4
snd_flat dd 0
snd_size dd 0
api_busy db 0
tick_fast db 0
        align 4
big_tab times BIG_SLOTS * 2 dd 0        ; linear address, page handle
pool_lin dd 0
pool_phys dd 0
pool_left dd 0
        align 4
blob_base dd 0                  ; the relocated image, after GWV_LOAD done
load_base dd 0
load_size dd 0
load_delta dd 0

        align 16
        times 10000h db 0               ; the C code's stack
blob_stack_top:
