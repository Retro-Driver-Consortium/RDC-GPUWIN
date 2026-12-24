/*
 * GPUWIN bare-metal test kernel - multiboot entry.
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

	.section .multiboot, "a"
	.align 4
	.long 0x1badb002                /* magic */
	.long 0x00000003                /* page-align modules, memory info */
	.long -(0x1badb002 + 0x00000003)

	.text
	.globl _start
_start:
	cli
	movl $bm_stack_top, %esp
	pushl %ebx                      /* multiboot information */
	pushl %eax                      /* multiboot magic */
	call bm_main
	pushl $1
	call gwos_bm_exit
1:	hlt
	jmp 1b

	.globl bm_stack_top
	.bss
	.align 16
	.space 262144
bm_stack_top:
