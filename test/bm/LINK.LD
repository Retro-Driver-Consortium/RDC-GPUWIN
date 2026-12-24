/* GPUWIN bare-metal test kernel - linker script. SPDX-License-Identifier: GPL-2.0-or-later */
ENTRY(_start)
SECTIONS
{
	. = 0x100000;
	.text : {
		*(.multiboot)
		*(.text .text.*)
	}
	.rodata : { *(.rodata .rodata.* .rdata .rdata$*) }
	.lkpi_init : {
		__start_lkpi_init = .;
		KEEP(*(.lkpi_init))
		__stop_lkpi_init = .;
	}
	.data : { *(.data .data.*) }
	.bss : { *(.bss .bss.*) *(COMMON) }
	_end = .;
	/DISCARD/ : { *(.comment) *(.note*) *(.eh_frame) }
}
