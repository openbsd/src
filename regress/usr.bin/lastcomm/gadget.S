/*	$OpenBSD: gadget.S,v 1.3 2027/01/01 12:51:42 bluhm Exp $	*/

#include <sys/syscall.h>
#include <machine/asm.h>
#if defined(__sparc64__)
#include <machine/trap.h>
#endif

#if !defined(_ASM_TYPE_FUNCTION)
#define _ASM_TYPE_FUNCTION @function
#endif

        .section .rodata
        .globl	gadget_getpid
        .type	gadget_getpid,_ASM_TYPE_FUNCTION
gadget_getpid:
#if defined(__amd64__)
	endbr64
	mov	$SYS_getpid, %eax
	syscall
	ret
#elif defined(__aarch64__)
	bti	c
	mov	x8, #SYS_getpid
	svc	0
	dsb	nsh
	isb
	ret
#elif defined(__arm__)
	mov	r12, #SYS_getpid
	swi	0
	dsb	nsh
	isb
	bx	lr
#elif defined(__i386__)
	movl	$SYS_getpid, %eax
	int	$0x80
	ret
#elif defined(__mips64__)
	li	v0, SYS_getpid
	syscall
	j	ra
#elif defined(__riscv)
	li	t0, SYS_getpid
	ecall
	ret
#elif defined(__sh__)
	mov	#SYS_getpid, r0
	trapa	#0x80
	rts
	 nop
#elif defined(__sparc64__)
	mov	SYS_getpid, %g1
	t	ST_SYSCALL
	retl
	 nop
#else
#error "Missing gadget."
#endif

	/* syscallwx copies a whole page, octeon has 16K pages */
	.space 16384
