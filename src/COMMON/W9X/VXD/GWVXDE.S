# GPUWIN.386: jump table at the start of the C blob (see GWVXDC.C)
# SPDX-License-Identifier: GPL-2.0-or-later
        .text
        .globl _gwv_entry
_gwv_entry:
        jmp     _gwv_setup
        jmp     _gwv_api
        jmp     _gwv_tick
