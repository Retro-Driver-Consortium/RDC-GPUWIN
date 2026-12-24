# GWDOS: jump table at the start of the 32-bit part (see GWDOS32.C)
# SPDX-License-Identifier: GPL-2.0-or-later
        .text
        .globl _gwd_entry
_gwd_entry:
        jmp     _gwd_init
        jmp     _gwd_call
