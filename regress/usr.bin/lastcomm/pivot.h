#ifndef REGRESS_PIVOT_H
#define REGRESS_PIVOT_H

static void pivot(void *newstack) {
#if defined(__aarch64__)
    asm("mov sp, %0; ldr lr, [sp]; ret;" ::"r"(newstack));
#elif defined(__amd64__)
    asm("mov %0, %%rsp; retq;" ::"r"(newstack));
#elif defined(__arm__)
    asm("mov sp, %0; ldr lr, [sp]; bx lr;" ::"r"(newstack));
#elif defined(__i386__)
    asm("mov %0, %%esp; retl;" ::"r"(newstack));
#elif defined(__mips64__)
    asm("move $sp, %0; ld $ra, 0($sp); jr $ra;" ::"r"(newstack));
#elif defined(__powerpc64__)
    asm("mr %%r1, %0; ld %%r3, 0(%%r1); mtlr %%r3; blr;" ::"r"(newstack));
#elif defined(__powerpc__)
    asm("mr %%r1, %0; lwz %%r3, 0(%%r1); mtlr %%r3; blr;" ::"r"(newstack));
#elif defined(__riscv)
    asm("mv sp, %0; ld ra, 0(sp); jr ra" ::"r"(newstack));
#elif defined(__sh__)
    asm("mov %0, r15; mov.l @r15, r0; jmp @r0; nop;" ::"r"(newstack) :"r0");
#elif defined(__sparc64__)
    /* load address first, register window may be spilled to new stack */
    asm("ldx [%0], %%g1; sub %0, 2047, %%sp; jmp %%g1; nop;" ::"r"(newstack)
	:"g1");
#endif
}

#endif
