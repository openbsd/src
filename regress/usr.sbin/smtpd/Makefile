#	$OpenBSD: Makefile,v 1.2 2027/01/02 17:11:43 op Exp $

# The following ports must be installed for the regression tests:
# p5-Socket6		Perl defines relating to AF_INET6 sockets
# p5-IO-Socket-SSL	Perl interface to SSL sockets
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

REGRESS_SETUP_ONCE +=	setup
setup:
	${SUDO} true
	${SUDO} /etc/rc.d/smtpd stop

REGRESS_CLEANUP +=	cleanup
cleanup:
	-${SUDO} /etc/rc.d/smtpd restart

# Automatically generate regress targets from test cases in directory.

ARGS !=			cd ${.CURDIR} && ls args-*.pl
CLEANFILES +=		*.log smtpd.conf aliases-test.txt vusers-db vusers-file.txt
CLEANFILES +=		ktrace.out stamp-*

# Set variables so that make runs with and without obj directory.
# Only do that if necessary to keep visible output short.

.if ${.CURDIR} == ${.OBJDIR}
PERLINC =	-I.
PERLPATH =
.else
PERLINC =	-I${.CURDIR}
PERLPATH =	${.CURDIR}/
.endif

# The arg tests take a perl hash with arguments controlling the
# test parameters.  Generally they consist of client, relayd, server.

.for test in ${ARGS}
REGRESS_TARGETS +=	run-${test}
run-${test}: ${test}
	time SUDO="${SUDO}" KTRACE=${KTRACE} SMTPD=${SMTPD} CURDIR=${.CURDIR} \
		perl ${PERLINC} ${PERLPATH}smtpd.pl ${PERLPATH}${test}
.endfor

# The TLS tests use a self-signed RSA and EC server certificate.

CLEANFILES +=		*.crt *.key

server.crt:
	openssl req -batch -new -x509 -nodes -newkey rsa:2048 \
	    -subj /L=OpenBSD/O=smtpd-regress/OU=server/CN=localhost/ \
	    -keyout server.key -out server.crt
	chmod 600 server.key
	${SUDO} chown root:bin server.key server.crt

server-ec.crt:
	openssl ecparam -name secp384r1 -genkey -noout -out server-ec.key
	openssl req -batch -new -x509 -key server-ec.key \
	    -subj /L=OpenBSD/O=smtpd-regress/OU=server-ec/CN=localhost/ \
	    -out server-ec.crt
	chmod 600 server-ec.key
	${SUDO} chown root:bin server-ec.key server-ec.crt

${REGRESS_TARGETS:M*tls*}: server.crt server-ec.crt

# make perl syntax check for all args files

.PHONY: syntax

syntax: stamp-syntax

stamp-syntax: ${ARGS}
.for test in ${ARGS}
	@perl -c ${PERLPATH}${test}
.endfor
	@date >$@

.include <bsd.regress.mk>
