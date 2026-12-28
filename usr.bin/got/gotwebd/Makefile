.PATH:${.CURDIR}/../lib
.PATH:${.CURDIR}/../template

.include "../got-version.mk"

LDADD +=	-lz -lutil
.if ${GOT_RELEASE} == "Yes"
BINDIR ?=	${PREFIX}/sbin
LIBEXECDIR ?=	${PREFIX}/libexec
CHROOT_DIR ?=	/var/www
HTTPD_DIR =	${CHROOT_DIR}/htdocs
WWWUSR ?=	www
WWWGRP ?=	www
.else
CHROOT_DIR ?=	${PREFIX}/www
HTTPD_DIR =	${CHROOT_DIR}/htdocs
WWWUSR ?=	${BINOWN}
WWWGRP ?=	${BINGRP}
.endif
PROG_DIR =	${HTTPD_DIR}/${PROG}

PROG =		gotwebd
SRCS =		config.c sockets.c auth.c login.c gotwebd.c parse.y \
		fcgi.c gotweb.c got_operations.c tmpl.c pages.c media.c
SRCS +=		blame.c commit_graph.c delta.c diff.c \
		diffreg.c error.c object.c object_cache.c \
		object_idset.c object_parse.c opentemp.c path.c pack.c \
		privsep.c reference.c repository.c hash.c \
		utf8.c inflate.c buf.c rcsutil.c diff3.c \
		lockfile.c deflate.c object_create.c delta_cache.c \
		gotconfig.c diff_main.c diff_atomize_text.c diff_myers.c \
		diff_output.c diff_output_plain.c diff_output_unidiff.c \
		diff_output_edscript.c diff_patience.c bloom.c murmurhash2.c \
		sigs.c date.c \
		object_open_privsep.c read_gitconfig_privsep.c \
		read_gotconfig_privsep.c pollfd.c reference_parse.c \
		object_qid.c log.c repository_gitconfig.c

.if exists(${.CURDIR}/../template/obj/template)
TEMPLATE = ${.CURDIR}/../template/obj/template
.else
TEMPLATE = ${.CURDIR}/../template/template
.endif

.SUFFIXES: .tmpl
.tmpl.c:
	${TEMPLATE} -o $@ $<

CLEANFILES = pages.c

MAN =		${PROG}.conf.5 ${PROG}.8

CPPFLAGS +=	-I${.CURDIR}/../include -I${.CURDIR}/../lib -I${.CURDIR}
CPPFLAGS +=	-I${.CURDIR}/../template
LDADD +=	-lz -levent -lutil -lm -lcrypto
YFLAGS =
DPADD =		${LIBEVENT} ${LIBUTIL} ${LIBM} ${LIBCRYPTO}
#CFLAGS +=	-DGOT_NO_OBJ_CACHE

.include <bsd.prog.mk>

.if ${GOT_RELEASE} != "Yes"
NOMAN = Yes
.endif

.if defined(PROFILE)
CPPFLAGS += -DPROFILE
DEBUG = -O0 -pg -g -static
.else
DEBUG = -O0 -g
.endif

realinstall:
	if [ ! -d ${DESTDIR}${PROG_DIR}/. ]; then \
		${INSTALL} -d -o ${BINOWN} -g ${BINGRP} -m 755 ${DESTDIR}${PROG_DIR}; \
	fi
	${INSTALL} -c -o ${WWWUSR} -g ${WWWGRP} -m 0644 \
	    ${.CURDIR}/files/htdocs/${PROG}/* ${DESTDIR}${PROG_DIR}

WWWDIR=		${DESTDIR}/var/www/htdocs/gotwebd
WWWFILES=	android-chrome-192x192.png android-chrome-384x384.png \
		apple-touch-icon.png browserconfig.xml favicon-16x16.png \
		favicon-32x32.png favicon.ico got.png got_large.png \
		gotweb.css mstile-150x150.png safari-pinned-tab.svg \
		site.webmanifest
distribution:
	${INSTALL} -d -o root -g wheel -m 0755 ${WWWDIR}
	for i in ${WWWFILES}; do \
		${INSTALL} -C -o root -g wheel -m 0644 \
			${.CURDIR}/files/htdocs/gotwebd/$$i ${WWWDIR}; \
	done
