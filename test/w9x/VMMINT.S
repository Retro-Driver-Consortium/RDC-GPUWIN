/*
 * GPUWIN Windows 3.x/9x test bench: INT 20h (VMMcall) for the VxD under
 * test. "int 20h; dd service" calls vmm_service(service, args, regs) with
 * the caller's registers; the handler returns past the service dword
 * (and past the caller's argument dword when vmm_service says 4).
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
	.text
	.globl vmm_int20
vmm_int20:
	pushl	%eax
	pushl	%ecx
	pushl	%edx
	pushl	%ebx
	pushl	%esi
	pushl	%edi
	pushl	%ebp
	movl	%esp, %ebp
	/* frame: ebp edi esi ebx edx ecx eax, then eip cs eflags of the int */
	movl	28(%ebp), %esi          /* return EIP: the service dword */
	movl	(%esi), %eax
	addl	$4, 28(%ebp)
	leal	40(%ebp), %ecx          /* the caller's stack: its pushed arguments */
	pushl	%ebp                    /* registers (struct vmm_regs *) */
	pushl	%ecx
	pushl	%eax
	call	vmm_service
	addl	$12, %esp
	testl	%eax, %eax              /* a service that pops its argument: */
	jz	2f
	movl	$9, %ecx                /* the frame (ten dwords) up by 4 */
1:	movl	(%ebp,%ecx,4), %eax
	movl	%eax, 4(%ebp,%ecx,4)
	decl	%ecx
	jns	1b
	addl	$4, %ebp
	movl	%ebp, %esp
2:	popl	%ebp
	popl	%edi
	popl	%esi
	popl	%ebx
	popl	%edx
	popl	%ecx
	popl	%eax
	iret

	/* call a VxD procedure with EAX, EBX, EBP set (control and API procs) */
	.globl vxd_call
vxd_call:
	pushl	%ebp
	pushl	%ebx
	pushl	%esi
	pushl	%edi
	movl	20(%esp), %ecx          /* proc */
	movl	24(%esp), %eax
	movl	28(%esp), %ebx
	movl	32(%esp), %ebp
	call	*%ecx
	popl	%edi
	popl	%esi
	popl	%ebx
	popl	%ebp
	ret
