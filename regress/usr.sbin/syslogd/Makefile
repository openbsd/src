#	$OpenBSD: Makefile,v 1.38 2026/12/11 22:43:46 bluhm Exp $

# The following ports must be installed for the regression tests:
# p5-Socket6		Perl defines relating to AF_INET6 sockets
# p5-IO-Socket-SSL	perl interface to SSL sockets
#
# This package enables additional interoperability tests
# rsyslog		syslog daemon supporting databases, TCP, SSL, RELP
#
# Use doas(1) as SUDO.  sudo(8) works only with "Defaults !use_pty"
# in sudoers(5), as the tests send signals to the command's pid.
#
# Check wether all required perl packages are installed.  If some
# are missing print a warning and skip the tests, but do not fail.

PERL_REQUIRE !=	perl -Mstrict -Mwarnings -e ' \
    eval { require Socket6 } or print $@; \
    eval { require IO::Socket::SSL } or print $@; \
'
.if ! empty (PERL_REQUIRE)
regress:
	@echo "${PERL_REQUIRE}"
	@echo 'run "pkg_add p5-Socket6 p5-IO-Socket-SSL"'
	@echo SKIPPED
.endif

# Automatically generate regress targets from test cases in directory.

PROGS =			ttylog logflush
PERLS =			Client.pm Proc.pm RSyslogd.pm Server.pm \
			Syslogc.pm   Syslogd.pm funcs.pl syslogd.pl
ARGS !=			cd ${.CURDIR} && ls args-*.pl
REGRESS_TARGETS =	${ARGS:S/^/run-/}
.if ! exists(/usr/local/sbin/rsyslogd)
REGRESS_SKIP_TARGETS =	${REGRESS_TARGETS:Mrun-args-rsyslog*}
.endif
LDFLAGS +=		-lutil
CLEANFILES +=		*.log *.log.? *.conf ktrace.out stamp-* *.pid
CLEANFILES +=		*.out *.sock *.ktrace *.fstat ttylog *.ph */*.ph
CLEANFILES +=		*.pem *.req *.key *.crt *.srl empty toobig diskimage vnd

run-args-rsyslog-client-tls.pl run-args-rsyslog-tls.pl:
	# rsyslogd TLS client side is totally unreliable.  Startup of
	# GnuTLS may take a long time on slow machines.  Disable test.
	@echo DISABLED

.MAIN: all

REGRESS_SETUP_ONCE +=	setup
setup:
	[ -z "${SUDO}" ] || ${SUDO} true
	${SUDO} /etc/rc.d/syslogd stop

REGRESS_CLEANUP +=	cleanup
cleanup:
	-${SUDO} /etc/rc.d/syslogd restart

# Set variables so that make runs with and without obj directory.
# Only do that if necessary to keep visible output short.

.if ${.CURDIR} == ${.OBJDIR}
PERLINC =	-I.
PERLPATH =
.else
PERLINC =	-I${.CURDIR} -I${.OBJDIR}
PERLPATH =	${.CURDIR}/
.endif

# The arg tests take a perl hash with arguments controlling the
# test parameters.  Generally they consist of client, syslogd, server.

.for a in ${ARGS}
run-$a: $a
	time SUDO=${SUDO} KTRACE=${KTRACE} SYSLOGD=${SYSLOGD} perl ${PERLINC} ${PERLPATH}syslogd.pl ${PERLPATH}$a
.endfor

# create certificates for TLS

127.0.0.1.crt:
	openssl req -batch -new -subj /L=OpenBSD/O=syslogd-regress/OU=syslogd/CN=127.0.0.1/ -nodes -newkey rsa -keyout 127.0.0.1.key -x509 -out $@
	${SUDO} rm -f /etc/ssl/private/127.0.0.1:6514.key
	${SUDO} rm -f /etc/ssl/127.0.0.1:6514.crt
	${SUDO} rm -f /etc/ssl/private/127.0.0.1.key
	${SUDO} rm -f /etc/ssl/127.0.0.1.crt
	${SUDO} cp 127.0.0.1.key /etc/ssl/private/127.0.0.1.key
	${SUDO} cp 127.0.0.1.crt /etc/ssl/127.0.0.1.crt
	${SUDO} cp 127.0.0.1.key /etc/ssl/private/::1.key
	${SUDO} cp 127.0.0.1.crt /etc/ssl/::1.crt
	${SUDO} cp 127.0.0.1.key /etc/ssl/private/localhost.key
	${SUDO} cp 127.0.0.1.crt /etc/ssl/localhost.crt

ca.crt fake-ca.crt:
	openssl req -batch -new -subj /L=OpenBSD/O=syslogd-regress/OU=ca/CN=root/ -nodes -newkey rsa -keyout ${@:R}.key -x509 -out $@

client.req server.req:
	openssl req -batch -new -subj /L=OpenBSD/O=syslogd-regress/OU=${@:R}/CN=localhost/ -nodes -newkey rsa -keyout ${@:R}.key -out $@

myhost-client.req:
	openssl req -batch -new -subj /L=OpenBSD/O=syslogd-regress/OU=${@:R}/CN=myhost/ -nodes -newkey rsa -keyout ${@:R}.key -out $@

client.crt server.crt myhost-client.crt: ca.crt ${@:R}.req
	openssl x509 -CAcreateserial -CAkey ca.key -CA ca.crt -req -in ${@:R}.req -out $@

empty:
	true >$@

toobig:
	dd if=/dev/zero of=$@ bs=1 count=1 seek=50M

sys/syscall.ph: /usr/include/sys/syscall.h
	cd /usr/include && h2ph -h -d ${.OBJDIR} ${@:R:S/$/.h/}

# Create a full file system on vnd to trigger ENOSPC error.

.PHONY: disk mount unconfig

disk: unconfig
	dd if=/dev/zero of=diskimage bs=512 count=4k
	vnconfig diskimage >vnd
	newfs -b 4096 -f 2048 -m 0 $$(<vnd)c

mount: disk
	mkdir -p /mnt/regress-syslogd
	mount /dev/$$(<vnd)c /mnt/regress-syslogd

unconfig:
	-umount -f /dev/$$(<vnd)c 2>/dev/null || true
	-rmdir /mnt/regress-syslogd 2>/dev/null || true
	-vnconfig -u $$(<vnd) 2>/dev/null || true

stamp-filesystem:
	${SUDO} ${.MAKE} -C ${.CURDIR} mount
	${SUDO} chmod 1777 /mnt/regress-syslogd
	date >$@

REGRESS_CLEANUP +=	cleanup-filesystem
cleanup-filesystem:
	rm -f stamp-filesystem
	-${SUDO} umount /mnt/regress-syslogd
	-${SUDO} ${.MAKE} -C ${.CURDIR} unconfig

${REGRESS_TARGETS:M*filesystem*}: stamp-filesystem
${REGRESS_TARGETS:M*tls*}: client.crt server.crt 127.0.0.1.crt
${REGRESS_TARGETS:M*multilisten*}: 127.0.0.1.crt
${REGRESS_TARGETS:M*empty*}: empty
${REGRESS_TARGETS:M*toobig*}: toobig
${REGRESS_TARGETS:M*fake*}: fake-ca.crt
${REGRESS_TARGETS:M*myhost*}: myhost-client.crt
${REGRESS_TARGETS:M*sendsyslog*}: sys/syscall.ph
${REGRESS_TARGETS}: ttylog logflush

# make perl syntax check for all args files

.PHONY: syntax libevent

syntax: stamp-syntax

stamp-syntax: ${PERLS} ${ARGS}
.for p in ${PERLS}
	@perl -c ${PERLINC} ${PERLPATH}$p
.endfor
.for a in ${ARGS}
	@perl -c ${PERLPATH}$a
.endfor
	@date >$@

# run the tests with all variants of libevent backend
libevent:
	cd ${.CURDIR} && EVENT_NOKQUEUE=1 EVENT_NOPOLL=1 ${MAKE} regress
	cd ${.CURDIR} && EVENT_NOKQUEUE=1 EVENT_NOSELECT=1 ${MAKE} regress
	cd ${.CURDIR} && EVENT_NOPOLL=1 EVENT_NOSELECT=1 ${MAKE} regress

.include <bsd.regress.mk>

# h2ph(1) running as root creates sys/ owned by root
# must come after the .include: <bsd.prog.mk> contains .if !target(clean)
clean: clean-ph

clean-ph:
	${SUDO} rm -rf -- ${.OBJDIR}/sys
