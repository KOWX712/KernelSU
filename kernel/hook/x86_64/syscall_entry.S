/* SPDX-License-Identifier: GPL-2.0-only */
#include <linux/linkage.h>
#include <asm/ibt.h>
#include <asm/nospec-branch.h>

	.text

/*
 * long ksu_x64_sys_call(const struct pt_regs *regs, unsigned int nr)
 *
 * Replaces x64_sys_call via an indirect absolute jump (jmp *(%rip)).
 * Starts with ENDBR for CONFIG_X86_KERNEL_IBT and tail-calls directly into
 * ksu_syscall_table[nr] using JMP_NOSPEC without pushing a stack frame or
 * calling __fentry__, so sleeping native syscalls never retain a return
 * address inside kernelsu.ko across rmmod.
 */
SYM_FUNC_START(ksu_x64_sys_call)
	ENDBR
	movl	%esi, %eax
	movq	ksu_syscall_table(%rip), %rcx
	movq	(%rcx, %rax, 8), %rax
	JMP_NOSPEC rax
SYM_FUNC_END(ksu_x64_sys_call)
