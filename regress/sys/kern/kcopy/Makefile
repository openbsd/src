# $OpenBSD: Makefile,v 1.2 2027/01/01 17:06:19 miod Exp $

PROG=		kcopy
SRCS=		kcopy.c
LDADD+=		-lpthread
DPADD+=		${LIBPTHREAD}
NOPIE=		yes
WARNINGS=	yes
CLEANFILES+=	kcopy_kernel.S kcopy_kernel_c.c

KERNEL_ROOT=	${.CURDIR}/../../../..

.if "${MACHINE_ARCH}" == "aarch64"
SRCS+=		kcopy_kernel.S
KERNEL_SRC=	${KERNEL_ROOT}/sys/arch/arm64/arm64/copy.S

kcopy_kernel.S: ${KERNEL_SRC} Makefile
	{ \
		printf '%s\n' \
		    '#include <machine/asm.h>' \
		    '#define EFAULT 14' \
		    '#define PCB_ONFAULT 0' \
		    '#define CI_CURPCB 0'; \
		awk '/^ENTRY\(kcopy\)/{p=1} \
		    p && /mrs[[:space:]]*x3,[[:space:]]*tpidr_el1/ { \
			print "\tadrp x3, kcopy_fake_cpu"; \
			print "\tadd x3, x3, #:lo12:kcopy_fake_cpu"; \
			next \
		    } \
		    p' ${KERNEL_SRC}; \
		printf '%s\n' \
		    '	.text' \
		    '.Lcopyfault:' \
		    '	ret' \
		    '	.data' \
		    '	.align 3' \
		    'kcopy_fake_cpu:' \
		    '	.quad	kcopy_fake_pcb' \
		    'kcopy_fake_pcb:' \
		    '	.space	512'; \
	} > $@

.elif "${MACHINE_ARCH}" == "alpha"
SRCS+=		kcopy_kernel.S
KERNEL_SRC=	${KERNEL_ROOT}/sys/arch/alpha/alpha/locore.s
LIBKERN_SRC=	${KERNEL_ROOT}/sys/lib/libkern/arch/alpha/memmove.S

kcopy_kernel.S: ${KERNEL_SRC} ${LIBKERN_SRC} Makefile
	{ \
		printf '%s\n' \
		    '#include <machine/asm.h>' \
		    '#define EFAULT 14' \
		    '#define CPU_INFO_CURPROC 0' \
		    '#define P_ADDR 0' \
		    '#define U_PCB_ONFAULT 0' \
		    '#define GET_CPUINFO lda v0, kcopy_fake_cpu'; \
		printf '%s\n' '	.set	noreorder'; \
		awk '/^NESTED\(kcopy,/{p=1} p{print} p && /^END\(kcopyerr\)/{exit}' ${KERNEL_SRC}; \
		printf '%s\n' '	.set	reorder'; \
		printf '%s\n' "#include \"${LIBKERN_SRC}\""; \
		printf '%s\n' \
		    '	.data' \
		    '	.align 4' \
		    'kcopy_fake_cpu:' \
		    '	.quad	kcopy_fake_proc' \
		    'kcopy_fake_proc:' \
		    '	.quad	kcopy_fake_pcb' \
		    'kcopy_fake_pcb:' \
		    '	.space	512'; \
	} > $@

.elif "${MACHINE_ARCH}" == "amd64"
SRCS+=		kcopy_kernel.S
KERNEL_SRC=	${KERNEL_ROOT}/sys/arch/amd64/amd64/copy.S

kcopy_kernel.S: ${KERNEL_SRC} Makefile
	{ \
		printf '%s\n' \
		    '#include <machine/asm.h>' \
		    '#define PCB_ONFAULT 0' \
		    '#undef CPUVAR' \
		    '#define CPUVAR(off) kcopy_fake_cpu'; \
		awk '/^ENTRY\(kcopy\)/{p=1} p && /^ENTRY\(copyout\)/{exit} p' ${KERNEL_SRC}; \
		printf '%s\n' \
		    '	.text' \
		    'copy_fault:' \
		    '	ret' \
		    '	.data' \
		    '	.align 8' \
		    'kcopy_fake_cpu:' \
		    '	.quad	kcopy_fake_pcb' \
		    'kcopy_fake_pcb:' \
		    '	.space	512'; \
	} > $@

.elif "${MACHINE_ARCH}" == "arm"
SRCS+=		kcopy_kernel.S
KERNEL_SRC=	${KERNEL_ROOT}/sys/arch/arm/arm/bcopyinout.S

kcopy_kernel.S: ${KERNEL_SRC} Makefile
	{ \
		printf '%s\n' \
		    '#include <machine/asm.h>' \
		    '#define EFAULT 14' \
		    '#define PCB_ONFAULT 0' \
		    '#define CI_CURPCB 0' \
		    '#define SAVE_REGS stmfd sp!, {r4-r11}' \
		    '#define RESTORE_REGS ldmfd sp!, {r4-r11}'; \
		awk '/^ENTRY\(kcopy\)/{p=1} \
		    p && /mrc[[:space:]]*CP15_TPIDRPRW\(r4\)/ { \
			print "\tldr r4, .Lkcopy_cpu_addr"; \
			next \
		    } \
		    p' ${KERNEL_SRC}; \
		printf '%s\n' \
		    '	.text' \
		    '.Lkcopy_cpu_addr:' \
		    '	.word	kcopy_fake_cpu' \
		    '.Lcopyfault:' \
		    '	mov	pc, lr' \
		    '	.data' \
		    '	.align 2' \
		    'kcopy_fake_cpu:' \
		    '	.word	kcopy_fake_pcb' \
		    'kcopy_fake_pcb:' \
		    '	.space	512'; \
	} > $@

.elif "${MACHINE_ARCH}" == "hppa"
SRCS+=		kcopy_kernel_c.c kcopy_kernel.S
KERNEL_SRC=	${KERNEL_ROOT}/sys/arch/hppa/hppa/machdep.c
SPCOPY_SRC=	${KERNEL_ROOT}/sys/lib/libkern/arch/hppa/spcopy.S

kcopy_kernel_c.c: ${KERNEL_SRC} Makefile
	{ \
		printf '%s\n' \
		    '#include <stddef.h>' \
		    '#define HPPA_SID_KERNEL kcopy_sid()' \
		    'int kcopy_sid(void);' \
		    'int spcopy(int, const void *, int, void *, size_t);' \
		    'int kcopy(const void *, void *, size_t);' \
		    'int'; \
		awk '/^kcopy\(const void \*from/{p=1} p{print} p && /^}/{exit}' ${KERNEL_SRC}; \
	} > $@

kcopy_kernel.S: ${SPCOPY_SRC} Makefile
	{ \
		printf '%s\n' \
		    '#include <machine/asm.h>' \
		    '#define EFAULT 14' \
		    '#define HPPA_FRAME_SIZE 64' \
		    '#define HPPA_FRAME_ARG(n) (-(32 + 4 * ((n) + 1)))' \
		    '#define HPPA_FRAME_CRP -20' \
		    '#define CI_CURPROC 0' \
		    '#define P_ADDR 0' \
		    '#define PCB_ONFAULT 0' \
		    '#define U_PCB 0'; \
		awk '/^LEAF_ENTRY\(spcopy\)/{p=1} \
		    p && /mfctl[[:space:]]*cr29,[[:space:]]*t1/ { \
			print "\tldil L%kcopy_fake_cpu, t1"; \
			print "\tldo R%kcopy_fake_cpu(t1), t1"; \
			next \
		    } \
		    p{print} \
		    p && /^EXIT\(spcopy\)/{exit}' ${SPCOPY_SRC}; \
		printf '%s\n' \
		    'LEAF_ENTRY(kcopy_sid)' \
		    '	mfsp	sr4, ret0' \
		    '	bv	0(rp)' \
		    '	nop' \
		    'EXIT(kcopy_sid)' \
		    '	.text' \
		    'copy_on_fault:' \
		    '	bv	0(rp)' \
		    '	nop' \
		    '	.data' \
		    '	.align 4' \
		    'kcopy_fake_cpu:' \
		    '	.word	kcopy_fake_proc' \
		    'kcopy_fake_proc:' \
		    '	.word	kcopy_fake_pcb' \
		    'kcopy_fake_pcb:' \
		    '	.space	512'; \
	} > $@

.elif "${MACHINE_ARCH}" == "i386"
SRCS+=		kcopy_kernel.S
KERNEL_SRC=	${KERNEL_ROOT}/sys/arch/i386/i386/locore.s

kcopy_kernel.S: ${KERNEL_SRC} Makefile
	{ \
		printf '%s\n' \
		    '#include <machine/asm.h>' \
		    '#define EFAULT 14' \
		    '#define PCB_ONFAULT 0' \
		    '#define FPADD 0' \
		    '#define GET_CURPCB(reg) movl $$kcopy_fake_pcb, reg'; \
		awk '/^ENTRY\(kcopy\)/{p=1} p && /^ENTRY\(copyout\)/{exit} p' ${KERNEL_SRC}; \
		printf '%s\n' \
		    '	.text' \
		    'copy_fault:' \
		    '	ret' \
		    '	.data' \
		    '	.align 4' \
		    'kcopy_fake_pcb:' \
		    '	.space	512'; \
	} > $@

.elif "${MACHINE_ARCH}" == "m88k"
SRCS+=		kcopy_kernel.S
KERNEL_SRC=	${KERNEL_ROOT}/sys/arch/m88k/m88k/subr.S
LIBKERN_SRC=	${KERNEL_ROOT}/sys/lib/libkern/arch/m88k/copy_subr.S

kcopy_kernel.S: ${KERNEL_SRC} ${LIBKERN_SRC} Makefile
	{ \
		printf '%s\n' \
		    '#include <machine/asm.h>' \
		    '#define EFAULT 14' \
		    '#define CI_CURPCB 0' \
		    '#define PCB_ONFAULT 0'; \
		awk '/^ENTRY\(kcopy\)/{p=1} \
		    p && /ldcr[[:space:]]*%r5,[[:space:]]*CPU/ { \
			print "\tor.u %r5, %r0, %hi16(kcopy_fake_cpu)"; \
			print "\tor %r5, %r5, %lo16(kcopy_fake_cpu)"; \
			next \
		    } \
		    p{print} \
		    p && /EFAULT/ {exit}' ${KERNEL_SRC}; \
		printf '%s\n' '#define BCOPY'; \
		printf '%s\n' "#include \"${LIBKERN_SRC}\""; \
		printf '%s\n' \
		    '	.data' \
		    '	.align 2' \
		    'kcopy_fake_cpu:' \
		    '	.word	kcopy_fake_pcb' \
		    'kcopy_fake_pcb:' \
		    '	.space	512'; \
	} > $@

.elif "${MACHINE_ARCH}" == "mips64"
SRCS+=		kcopy_kernel.S
KERNEL_SRC=	${KERNEL_ROOT}/sys/arch/mips64/mips64/lcore_access.S
LIBKERN_SRC=	${KERNEL_ROOT}/sys/lib/libkern/arch/mips64/memmove.S

kcopy_kernel.S: ${KERNEL_SRC} ${LIBKERN_SRC} Makefile
	{ \
		printf '%s\n' \
		    '#include <machine/asm.h>' \
		    '#define EFAULT 14' \
		    '#define KT_KCOPYERR 2' \
		    '#define CI_CURPROCPADDR 0' \
		    '#define PCB_ONFAULT 0' \
		    '#undef GET_CPU_INFO' \
		    '#define GET_CPU_INFO(ci, tmp) LA ci, kcopy_fake_cpu'; \
		printf '%s\n' \
		    '	.set	mips3' \
		    '	.set	noreorder'; \
		awk '/^NON_LEAF\(kcopy,/{p=1} p{print} p && /^END\(kcopy\)/{exit}' ${KERNEL_SRC}; \
		printf '%s\n' "#include \"${LIBKERN_SRC}\""; \
		printf '%s\n' \
		    '	.data' \
		    '	.align 3' \
		    'kcopy_fake_cpu:' \
		    '	.dword	kcopy_fake_pcb' \
		    'kcopy_fake_pcb:' \
		    '	.space	512'; \
	} > $@

.elif "${MACHINE_ARCH}" == "powerpc"
SRCS+=		kcopy_kernel_c.c kcopy_kernel.S
KERNEL_SRC=	${KERNEL_ROOT}/sys/arch/macppc/macppc/machdep.c
LIBKERN_SRC=	${KERNEL_ROOT}/sys/lib/libkern/arch/powerpc/memmove.S

kcopy_kernel_c.c: ${KERNEL_SRC} Makefile
	{ \
		printf '%s\n' \
		    '#include <stddef.h>' \
		    '#define EFAULT 14' \
		    'typedef char faultbuf[64];' \
		    'struct pcb { void *pcb_onfault; };' \
		    'struct user { struct pcb u_pcb; };' \
		    'struct proc { struct user *p_addr; };' \
		    'static struct user kcopy_user;' \
		    'static struct proc kcopy_proc = { &kcopy_user };' \
		    'struct proc *curproc = &kcopy_proc;' \
		    'int setfault(faultbuf *);' \
		    'void bcopy(const void *, void *, size_t);' \
		    'int kcopy(const void *, void *, size_t);' \
		    'int setfault(faultbuf *env) { (void)env; return 0; }' \
		    'int'; \
		awk '/^kcopy\(const void \*from/{p=1} p{print} p && /^}/{exit}' ${KERNEL_SRC}; \
	} > $@

kcopy_kernel.S: ${LIBKERN_SRC} Makefile
	{ \
		printf '%s\n' "#include \"${LIBKERN_SRC}\""; \
	} > $@

.elif "${MACHINE_ARCH}" == "powerpc64"
SRCS+=		kcopy_kernel.S
KERNEL_SRC=	${KERNEL_ROOT}/sys/arch/powerpc64/powerpc64/locore.S

kcopy_kernel.S: ${KERNEL_SRC} Makefile
	{ \
		printf '%s\n' \
		    '#include <machine/asm.h>' \
		    '#define EFAULT 14' \
		    '#define CI_CURPCB 0' \
		    '#define PCB_ONFAULT 0'; \
		printf '%s\n' '	.abiversion 2'; \
		awk '/^[[:space:]]*\.globl kcopy/{p=1; print "\tENTRY(kcopy)"; skip=1; next} \
		    p && skip && /^kcopy:/{skip=0; next} \
		    p && /mfsprg0[[:space:]]*%r7/ { \
			print "\taddis %r7, %r2, kcopy_fake_cpu@toc@ha"; \
			print "\taddi %r7, %r7, kcopy_fake_cpu@toc@l"; \
			next \
		    } \
		    p && /^[[:space:]]*\.globl copystr/{exit} \
		    p' ${KERNEL_SRC}; \
		printf '%s\n' \
		    '	.data' \
		    '	.align 3' \
		    'kcopy_fake_cpu:' \
		    '	.quad	kcopy_fake_pcb' \
		    'kcopy_fake_pcb:' \
		    '	.space	512'; \
	} > $@

.elif "${MACHINE_ARCH}" == "riscv64"
SRCS+=		kcopy_kernel.S
KERNEL_SRC=	${KERNEL_ROOT}/sys/arch/riscv64/riscv64/copy.S

kcopy_kernel.S: ${KERNEL_SRC} Makefile
	{ \
		printf '%s\n' \
		    '#include <machine/asm.h>' \
		    '#define EFAULT 14' \
		    '#undef SWAP_FAULT_HANDLER' \
		    '#define SWAP_FAULT_HANDLER(handler, tmp0, tmp1) la tmp0, kcopy_fake_pcb; sd handler, 0(tmp0)' \
		    '#undef SET_FAULT_HANDLER' \
		    '#define SET_FAULT_HANDLER(handler, pcb) la pcb, kcopy_fake_pcb; sd handler, 0(pcb)' \
		    '#undef ENTER_USER_ACCESS' \
		    '#define ENTER_USER_ACCESS(tmp)' \
		    '#undef EXIT_USER_ACCESS' \
		    '#define EXIT_USER_ACCESS(tmp)'; \
		awk '/^ENTRY\(kcopy\)/{p=1} p{print} p && /^END\(kcopy\)/{p=0}' ${KERNEL_SRC}; \
		awk '/^\.Lcopyio:/{p=1} p && /^END\(copyin\)/{exit} p{print}' ${KERNEL_SRC}; \
		printf '%s\n' \
		    '	.data' \
		    '	.align 3' \
		    'kcopy_fake_pcb:' \
		    '	.space	512'; \
	} > $@

.elif "${MACHINE_ARCH}" == "sh"
SRCS+=		kcopy_kernel.S
KERNEL_SRC=	${KERNEL_ROOT}/sys/arch/sh/sh/locore_subr.S
LIBKERN_SRC=	${KERNEL_ROOT}/sys/lib/libkern/arch/sh/memmove.S

kcopy_kernel.S: ${KERNEL_SRC} ${LIBKERN_SRC} Makefile
	{ \
		printf '%s\n' \
		    '#include <machine/asm.h>' \
		    '#define EFAULT 14' \
		    '#define PCB_ONFAULT 0'; \
		awk '/^ENTRY\(kcopy\)/{p=1} p{print} p && /[[:space:]]*SET_ENTRY_SIZE\(kcopy\)/{exit}' ${KERNEL_SRC}; \
		printf '%s\n' "#include \"${LIBKERN_SRC}\""; \
		printf '%s\n' \
		    '	.data' \
		    '	.align 2' \
		    '	.globl	curpcb' \
		    'curpcb:' \
		    '	.long	kcopy_fake_pcb' \
		    'kcopy_fake_pcb:' \
		    '	.space	512'; \
	} > $@

.elif "${MACHINE_ARCH}" == "sparc64"
SRCS+=		kcopy_kernel.S
KERNEL_SRC=	${KERNEL_ROOT}/sys/arch/sparc64/sparc64/locore.s

kcopy_kernel.S: ${KERNEL_SRC} Makefile
	{ \
		printf '%s\n' \
		    '#include <machine/asm.h>' \
		    '#define EFAULT 14' \
		    '#define PCB_ONFAULT 0' \
		    '#define BCOPY_SMALL 32' \
		    '#define NOTREACHED' \
		    '#define GET_CPCB(pcb) set kcopy_fake_pcb, pcb'; \
		awk '/^ENTRY\(kcopy\)/,/^END\(kcopy\)/' ${KERNEL_SRC}; \
		printf '%s\n' \
		    '	.data' \
		    '	.align 8' \
		    'kcopy_fake_pcb:' \
		    '	.space	512'; \
	} > $@

.else
SRCS=		kcopy.c
regress:
	@echo SKIPPED
.endif

.include <bsd.regress.mk>
