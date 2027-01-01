# $OpenBSD: Makefile,v 1.12 2027/01/01 12:51:42 bluhm Exp $

# Start with a clean /var/account/acct accounting file and turn on
# process accounting with accton(8).  Each test executes a command
# with a unique name and checks the flags in the lastcomm(1) output.
# Run tests with fork, map, core, xsig, pledge, unveil, trap accounting.

.if ! (make(clean) || make(cleandir) || make(obj))

MOUNT_OBJ !!= mount | grep ^$$(df -P . | tail -1 | awk '{ print $$1 }')

.if "${MOUNT_OBJ:M*wxallowed*}" == ""
REGRESS_SKIP_TARGETS +=	run-syscallwx
.endif

.endif

.if ${MACHINE} == amd64
# failed stack check in syscall overwrites signal handler in rax with EPERM
REGRESS_EXPECTED_FAILURES +=	run-callstack
.endif
# pinsyscalls(2) kills the process with SIGABRT, no handler is called
REGRESS_EXPECTED_FAILURES +=	run-syscallwx

PROGS=			crash unveil
.if ${MACHINE_ARCH} == aarch64 || ${MACHINE_ARCH} == amd64 || \
    ${MACHINE_ARCH} == arm || ${MACHINE_ARCH} == i386 || \
    ${MACHINE_ARCH} == mips64 || ${MACHINE_ARCH} == mips64el || \
    ${MACHINE_ARCH} == riscv64 || ${MACHINE_ARCH} == sh || \
    ${MACHINE_ARCH} == sparc64
PROGS+=			trapstack callstack syscallwx
.elif ${MACHINE_ARCH} == powerpc || ${MACHINE_ARCH} == powerpc64
# needs assembler code in gadget.S
PROGS+=			trapstack callstack
REGRESS_SKIP_TARGETS +=	run-syscallwx
.else
# needs assembler code in pivot.h and gadget.S
REGRESS_SKIP_TARGETS +=	run-trapstack run-callstack run-syscallwx
.endif
WARNINGS=		Yes
SRCS_syscallwx=		syscallwx.c gadget.S
LDADD_syscallwx=	-Wl,-z,wxneeded
CLEANFILES=		regress-*

REGRESS_SETUP =		${PROGS}

REGRESS_SETUP_ONCE =	setup-rotate
# Rotate accouting files and keep statistics, from /etc/daily.
setup-rotate:
	${SUDO} touch /var/account/acct
	-${SUDO} mv -f /var/account/acct.2 /var/account/acct.3
	-${SUDO} mv -f /var/account/acct.1 /var/account/acct.2
	-${SUDO} mv -f /var/account/acct.0 /var/account/acct.1
	${SUDO} cp -f /var/account/acct /var/account/acct.0
	${SUDO} sa -sq
	${SUDO} accton /var/account/acct

REGRESS_TARGETS +=	run-fork
run-fork:
	# Create shell program, fork a sub shell, and check the -F flag.
	cp -f /bin/sh regress-fork
	./regress-fork -c '( : ) &'
	lastcomm regress-fork | grep -q ' -F '

REGRESS_TARGETS +=	run-trapstack
run-trapstack: trapstack
	# Use invalid stack pointer, trap, SIGSEGV handler, check -M flag.
	cp -f trapstack regress-trapstack
	./regress-trapstack
	lastcomm regress-trapstack | grep -q ' -MT '

REGRESS_TARGETS +=	run-callstack
run-callstack: callstack
	# Use invalid stack pointer, syscall, SIGSEGV handler, check -M flag.
	cp -f callstack regress-callstack
	./regress-callstack
	lastcomm regress-callstack | grep -q ' -MT '

REGRESS_TARGETS +=	run-syscallwx
run-syscallwx: syscallwx
	# Use writable syscall code, run SIGSEGV handler, check -M flag.
	cp -f syscallwx regress-syscallwx
	./regress-syscallwx
	lastcomm regress-syscallwx | grep -q ' -MT '

REGRESS_TARGETS +=	run-core
run-core:
	# Create shell program, abort sub shell, and check the -DX flag.
	cp -f /bin/sh regress-core
	rm -f regress-core.core
	ulimit -c 100000; ./regress-core -c '( : ) & kill -SEGV $$!; wait'
	lastcomm regress-core | grep -q ' -FDX '

REGRESS_TARGETS +=	run-xsig
run-xsig:
	# Create shell program, kill sub shell, and check the -X flag.
	cp -f /bin/sh regress-xsig
	./regress-xsig -c '( : ) & kill -KILL $$!; wait'
	lastcomm regress-xsig | grep -q ' -FX '

REGRESS_TARGETS +=	run-pledge
run-pledge:
	# Create perl program, violate pledge, and check the -P flag.
	cp -f /usr/bin/perl regress-pledge
	ulimit -c 0; ! ./regress-pledge -MOpenBSD::Pledge -e\
	    'pledge("stdio") or die $$!; chdir("/")'
	lastcomm regress-pledge | grep -q ' -XP '

REGRESS_TARGETS +=	run-unveil
run-unveil: unveil
	# Attempt to open veiled file, check -U flag.
	cp -f unveil regress-unveil
	./regress-unveil
	lastcomm regress-unveil | grep -q ' -U '

REGRESS_TARGETS +=	run-trap
run-trap: crash
	# Build crashing program, run SIGSEGV handler, and check the -T flag.
	cp -f crash regress-trap
	./regress-trap
	lastcomm regress-trap | grep -q ' -T '

.include <bsd.regress.mk>
