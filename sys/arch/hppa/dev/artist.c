/*	$OpenBSD: artist.c,v 1.2 2027/01/01 07:59:52 miod Exp $	*/
/*	$NetBSD: gftfb.c,v 1.41 2026/05/19 09:24:10 macallan Exp $	*/

/*
 * Copyright (c) 2024 Michael Lorenz
 *
 * Permission to use, copy, modify, and distribute this software for any
 * purpose with or without fee is hereby granted, provided that the above
 * copyright notice, this permission notice, and the disclaimer below
 * appear in all copies.
 *
 * THE SOFTWARE IS PROVIDED "AS IS" AND THE AUTHOR DISCLAIMS ALL WARRANTIES
 * WITH REGARD TO THIS SOFTWARE INCLUDING ALL IMPLIED WARRANTIES OF
 * MERCHANTABILITY AND FITNESS. IN NO EVENT SHALL THE AUTHOR BE LIABLE FOR
 * ANY SPECIAL, DIRECT, INDIRECT, OR CONSEQUENTIAL DAMAGES OR ANY DAMAGES
 * WHATSOEVER RESULTING FROM LOSS OF USE, DATA OR PROFITS, WHETHER IN AN
 * ACTION OF CONTRACT, NEGLIGENCE OR OTHER TORTIOUS ACTION, ARISING OUT OF
 * OR IN CONNECTION WITH THE USE OR PERFORMANCE OF THIS SOFTWARE.
 */

#include <sys/param.h>
#include <sys/systm.h>
#include <sys/device.h>
#include <sys/malloc.h>

#include <uvm/uvm_extern.h>

#include <machine/bus.h>

#include <dev/wscons/wsdisplayvar.h>
#include <dev/wscons/wsconsio.h>

#include <dev/wsfont/wsfont.h>
#include <dev/rasops/rasops.h>

#include <dev/ic/stireg.h>
#include <dev/ic/stivar.h>

#include <hppa/dev/nglereg.h>

struct	artist_softc {
	struct device		 sc_dev;

	struct sti_rom		*sc_rom;

	struct rasops_info	 sc_ri;

	/* wsdisplay information */
	int			 sc_nscreens;
	u_int			 sc_wsmode;
	struct	wsscreen_descr	 sc_wsd;
	struct	wsscreen_descr	*sc_scrlist[1];
	struct	wsscreen_list	 sc_screenlist;

	int	sc_pci;

	int sc_fbwidth, sc_fbheight;

	uint8_t sc_cmap_red[256];
	uint8_t sc_cmap_green[256];
	uint8_t sc_cmap_blue[256];

	uint32_t sc_sba, sc_dba;
	int sc_video_on;
};

struct cfdriver artist_cd = {
	NULL, "artist", DV_DULL
};

int	artist_match(struct device *, void *, void *);
void	artist_attach(struct device *, struct device *, void *);

const struct cfattach artist_ca = {
	.ca_devsize = sizeof(struct artist_softc),
	.ca_match = artist_match,
	.ca_attach = artist_attach
};

int	artist_copycols(void *, int, int, int, int);
int	artist_copyrows(void *, int, int, int);
int	artist_erasecols(void *, int, int, int, uint32_t);
int	artist_eraserows(void *, int, int, uint32_t);
int	artist_putchar(void *, int, int, u_int, uint32_t);
int	artist_do_cursor(struct rasops_info *);

int	artist_alloc_screen(void *, const struct wsscreen_descr *, void **,
	    int *, int *, uint32_t *);
void	artist_free_screen(void *, void *);
int	artist_ioctl(void *, u_long, caddr_t, int, struct proc *);
paddr_t artist_mmap(void *, off_t, int);
void	artist_set_video(void *, u_int, u_int);
int	artist_show_screen(void *, void *, int, void (*)(void *, int, int),
	    void *);

const struct wsdisplay_accessops artist_accessops = {
	.ioctl = artist_ioctl,
	.mmap = artist_mmap,
	.burn_screen = artist_set_video,
	.alloc_screen = artist_alloc_screen,
	.free_screen = artist_free_screen,
	.show_screen = artist_show_screen
};

int	artist_putcmap(struct artist_softc *, struct wsdisplay_cmap *);
int	artist_getcmap(struct artist_softc *, struct wsdisplay_cmap *);

void 	artist_setup(struct artist_softc *);
void	artist_restore_palette(struct artist_softc *);
inline int artist_putpalreg(struct artist_softc *, uint8_t, uint8_t, uint8_t,
	    uint8_t);

void	artist_setup_fb(struct artist_softc *);

void	artist_fillmode(struct artist_softc *);
void	artist_rectfill(struct artist_softc *, int, int, int, int, uint32_t);
void	artist_bitblt(struct artist_softc *, int, int, int, int, int, int, int);

inline void artist_wait(struct artist_softc *);
inline void artist_wait_fifo(struct artist_softc *, uint32_t);

/*
 * low-level hardware ops
 */

inline void artist_bt458_write(struct artist_softc *sc, bus_addr_t r,
    uint32_t v)
{
	struct sti_rom *rom = sc->sc_rom;
	bus_space_tag_t memt = rom->memt;
	bus_space_handle_t memh = rom->regh[2];

	v <<= 24;
	if (sc->sc_pci)
		v = le32toh(v);
	bus_space_write_4(memt, memh, NGLE_REG_RAMDAC + (r << 2), v);
}

inline uint32_t
artist_read4(struct artist_softc *sc, uint32_t offset)
{
	struct sti_rom *rom = sc->sc_rom;
	bus_space_tag_t memt = rom->memt;
	bus_space_handle_t memh = rom->regh[2];
	uint32_t val;

	val = bus_space_read_4(memt, memh, offset);
	if (sc->sc_pci)
		val = htole32(val);
	return val;
}

inline void
artist_write4(struct artist_softc *sc, uint32_t offset, uint32_t val)
{
	struct sti_rom *rom = sc->sc_rom;
	bus_space_tag_t memt = rom->memt;
	bus_space_handle_t memh = rom->regh[2];

	if (sc->sc_pci)
		val = le32toh(val);
	bus_space_write_4(memt, memh, offset, val);
}

inline uint8_t
artist_read1(struct artist_softc *sc, uint32_t offset)
{
	struct sti_rom *rom = sc->sc_rom;
	bus_space_tag_t memt = rom->memt;
	bus_space_handle_t memh = rom->regh[2];
	return bus_space_read_1(memt, memh, offset);
}

inline void
artist_write1(struct artist_softc *sc, uint32_t offset, uint8_t val)
{
	struct sti_rom *rom = sc->sc_rom;
	bus_space_tag_t memt = rom->memt;
	bus_space_handle_t memh = rom->regh[2];
	bus_space_write_1(memt, memh, offset, val);
}

inline void
artist_wait(struct artist_softc *sc)
{
	uint8_t stat;

	do {
		stat = artist_read1(sc, NGLE_BUSY);
		if (stat == 0)
			stat = artist_read1(sc, NGLE_BUSY);
	} while (stat != 0);
}

inline void
artist_wait_fifo(struct artist_softc *sc, uint32_t slots)
{
	uint32_t reg;

	do {
		reg = artist_read4(sc, NGLE_FIFO);
	} while (reg < slots);
}

inline void
artist_sba(struct artist_softc *sc, uint32_t mode)
{
	if (sc->sc_sba != mode) {
		artist_wait(sc);
		artist_write4(sc, NGLE_SBA, mode);
		sc->sc_sba = mode;
	}
}

inline void
artist_dba(struct artist_softc *sc, uint32_t mode)
{
	if (sc->sc_dba != mode) {
		artist_wait_fifo(sc, 2);
		artist_write4(sc, NGLE_DBA, mode);
		sc->sc_dba = mode;
	}
}

inline void
artist_both(struct artist_softc *sc, uint32_t mode)
{
	if (sc->sc_dba != mode || sc->sc_sba != mode) {
		artist_wait(sc);
		artist_write4(sc, NGLE_BAboth, mode);
		sc->sc_dba = sc->sc_sba = mode;
	}
}

/*
 * wsdisplay accessops
 */

int
artist_ioctl(void *v, u_long cmd, caddr_t data, int flag, struct proc *p)
{
	struct artist_softc *sc = (struct artist_softc *)v;
	struct wsdisplay_cmap *cm;
	struct wsdisplay_fbinfo *wdf;
	int mode;
	int ret;

	ret = 0;
	switch (cmd) {
	case WSDISPLAYIO_GETCMAP:
		cm = (struct wsdisplay_cmap *)data;
		ret = artist_getcmap(sc, cm);
		break;
	case WSDISPLAYIO_GETSUPPORTEDDEPTH:
		*(u_int *)data = WSDISPLAYIO_DEPTH_8;
		break;
	case WSDISPLAYIO_GINFO:
		wdf = (struct wsdisplay_fbinfo *)data;
		wdf->height = sc->sc_ri.ri_height;
		wdf->width  = sc->sc_ri.ri_width;
		wdf->offset = 0;
		wdf->depth = 8;
		wdf->stride = sc->sc_fbwidth;
		wdf->cmsize = 256;
		break;
	case WSDISPLAYIO_GTYPE:
		*(u_int *)data = WSDISPLAY_TYPE_STI;
		break;
	case WSDISPLAYIO_LINEBYTES:
		*(u_int *)data = sc->sc_fbwidth;
		break;
	case WSDISPLAYIO_PUTCMAP:
		cm = (struct wsdisplay_cmap *)data;
		ret = artist_putcmap(sc, cm);
		break;
	case WSDISPLAYIO_SMODE:
		mode = *(u_int *)data;
		if (mode != sc->sc_wsmode) {
			switch (mode) {
			case WSDISPLAYIO_MODE_EMUL:
			case WSDISPLAYIO_MODE_DUMBFB:
				sc->sc_wsmode = mode;
				artist_setup(sc);
				break;
			case WSDISPLAYIO_MODE_MAPPED:
			default:
				ret = EINVAL;
				break;
			}
			if (mode == WSDISPLAYIO_MODE_EMUL) {
				/* clear screen */
				artist_rectfill(sc, 0, 0, sc->sc_fbwidth,
				    sc->sc_fbheight,
				    sc->sc_ri.ri_devcmap[WSCOL_BLACK]);
			}
		}
		break;
	case WSDISPLAYIO_GVIDEO:
	case WSDISPLAYIO_SVIDEO:
		break;
	default:
		return (-1);		/* not supported yet */
	}

	return (ret);
}

paddr_t
artist_mmap(void *v, off_t offset, int prot)
{
	struct artist_softc *sc = (struct artist_softc *)v;
	struct sti_rom *rom = sc->sc_rom;
	paddr_t pa;

	if ((offset & PAGE_MASK) != 0)
		return -1;

	if (offset < 0 || offset >= rom->sizes[1 /* frame buffer */])
		return -1;

#if 0 /* XXX not all platforms provide bus_space_mmap() yet */
	pa = bus_space_mmap(rom->memt, rom->regions[1], offset, prot,
	    BUS_SPACE_MAP_LINEAR);
#else
	pa = (paddr_t)rom->regions[1] + offset;
#endif

	return pa;
}

void
artist_set_video(void *v, u_int on, u_int flags)
{
	struct artist_softc *sc = (struct artist_softc *)v;

	if (sc->sc_video_on == on)
		return;

	sc->sc_video_on = on;

	artist_wait(sc);
	if (on) {
		artist_write4(sc, NGLE_EG_MISCVID,
		    artist_read4(sc, NGLE_EG_MISCVID) | MISCVID_VIDEO_ON);
		artist_write4(sc, NGLE_EG_MISCCTL,
		    artist_read4(sc, NGLE_EG_MISCCTL) | MISCCTL_VIDEO_ON);
	} else {
		artist_write4(sc, NGLE_EG_MISCVID,
		    artist_read4(sc, NGLE_EG_MISCVID) &  ~MISCVID_VIDEO_ON);
		artist_write4(sc, NGLE_EG_MISCCTL,
		    artist_read4(sc, NGLE_EG_MISCCTL) & ~MISCCTL_VIDEO_ON);
	}
}

int
artist_alloc_screen(void *v, const struct wsscreen_descr *type,
    void **emulcookiep, int *cxp, int *cyp, uint32_t *attrp)
{
	struct artist_softc *sc = (struct artist_softc *)v;
	struct rasops_info *ri = &sc->sc_ri;

	if (sc->sc_nscreens > 0)
		return ENOMEM;

	*emulcookiep = ri;
	*cxp = 0;
	*cyp = 0;
	if (ISSET(ri->ri_caps, WSSCREEN_WSCOLORS)) {
		ri->ri_ops.pack_attr(ri, WSCOL_WHITE, WSCOL_BLACK,
		    WSATTR_WSCOLORS, attrp);
	} else
		ri->ri_ops.pack_attr(ri, 0, 0, 0, attrp);
	sc->sc_nscreens++;
	return 0;
}

void
artist_free_screen(void *v, void *emulcookie)
{
	struct rasops_info *ri = (struct rasops_info *)emulcookie;
	struct artist_softc *sc = (struct artist_softc *)ri->ri_hw;

	sc->sc_nscreens--;
}

int
artist_show_screen(void *v, void *emulcookie, int waitok,
    void (*cb)(void *, int, int), void *cbarg)
{
#if 0
	struct rasops_info *ri = (struct rasops_info *)emulcookie;
	struct artist_softc *sc = (struct artist_softc *)ri->ri_hw;
#endif

	return 0;
}

/*
 * accelerated rasops routines
 */

int
artist_putchar(void *emulcookie, int row, int col, u_int uc, uint32_t attr)
{
	struct rasops_info *ri = (struct rasops_info *)emulcookie;
	struct wsdisplay_font *font = ri->ri_font;
	struct artist_softc *sc = (struct artist_softc *)ri->ri_hw;
	uint8_t *data;
	int i, x, y, wi, he;
	int fg, bg, ul;
	uint32_t mask, cmask;

	wi = font->fontwidth;
	he = font->fontheight;
	x = ri->ri_xorigin + col * wi;
	y = ri->ri_yorigin + row * he;
	ri->ri_ops.unpack_attr(emulcookie, attr, &fg, &bg, &ul);

	/* if we're drawing a space we're done here */
	if (uc == ' ') {
		artist_rectfill(sc, x, y, wi, he, ri->ri_devcmap[bg]);
		if (ul) {
			artist_rectfill(sc, x, y + he - 1, wi, 1,
			    ri->ri_devcmap[fg]);
		}
		return 0;
	}

	/*
	 * rectangle fills are implemented as colour expansion by the hardware,
	 * so we can use the same settings and avoid a bunch of writes to DBA
	 */
	artist_fillmode(sc);

	artist_wait_fifo(sc, 4);

	artist_write4(sc, NGLE_FG, ri->ri_devcmap[fg]);
	artist_write4(sc, NGLE_BG, ri->ri_devcmap[bg]);
	/* pixel address in 32bit since we're in AddrLong mode */
	artist_write4(sc, NGLE_BINC_DST, (x << 2) | (y << 13));
	/* make a mask covering the character width */
	cmask = 0xffffffff << (32 - wi);
	artist_write4(sc, NGLE_BINC_MASK, cmask);
	/*
	 * ...and now we hammer pixel data into BINC, moving down.
	 * Unlike FX, we *can* overrun the pipeline with BINC writes,
	 * especially with colour expansion while scrolling.
	 * HCRX seems to have a 32 entry pipeline, let's assume we won't
	 * encounter fonts taller than that for now...
	 */
	if (he > 31) {
		artist_wait(sc);
	} else
		artist_wait_fifo(sc, he);

	data = (uint8_t *)font->data +
	    (uc - font->firstchar) * ri->ri_fontscale;
	if (font->stride == 1) {
		uint8_t *data8 = data;
		for (i = 0; i < he; i++) {
			mask = *data8;
			artist_write4(sc, NGLE_BINC_DATA_D, mask << 24);
			data8++;
		}
	} else {
		uint16_t *data16 = (uint16_t *)data;
		for (i = 0; i < he; i++) {
			mask = *data16;
			artist_write4(sc, NGLE_BINC_DATA_D, mask << 16);
			data16++;
		}
	}
	if (ul) {
		artist_wait_fifo(sc, 2);
		artist_write4(sc, NGLE_BINC_DST,
		    (x << 2) | ((y + he - 1) << 13));
		artist_write4(sc, NGLE_BINC_DATA_D, cmask);
	}

	return 0;
}

int
artist_copycols(void *emulcookie, int row, int srccol, int dstcol, int ncols)
{
	struct rasops_info *ri = (struct rasops_info *)emulcookie;
	struct wsdisplay_font *font = ri->ri_font;
	struct artist_softc *sc = (struct artist_softc *)ri->ri_hw;
	int32_t xs, xd, y, width, height;

	xs = ri->ri_xorigin + font->fontwidth * srccol;
	xd = ri->ri_xorigin + font->fontwidth * dstcol;
	y = ri->ri_yorigin + font->fontheight * row;
	width = font->fontwidth * ncols;
	height = font->fontheight;
	artist_bitblt(sc, xs, y, xd, y, width, height, RopSrc);

	return 0;
}

int
artist_erasecols(void *emulcookie, int row, int startcol, int ncols,
    uint32_t attr)
{
	struct rasops_info *ri = (struct rasops_info *)emulcookie;
	struct wsdisplay_font *font = ri->ri_font;
	struct artist_softc *sc = (struct artist_softc *)ri->ri_hw;
	int32_t x, y, width, height, fg, bg;

	x = ri->ri_xorigin + font->fontwidth * startcol;
	y = ri->ri_yorigin + font->fontheight * row;
	width = font->fontwidth * ncols;
	height = font->fontheight;
	ri->ri_ops.unpack_attr(emulcookie, attr, &fg, &bg, NULL);
	artist_rectfill(sc, x, y, width, height, ri->ri_devcmap[bg]);

	return 0;
}

int
artist_copyrows(void *emulcookie, int srcrow, int dstrow, int nrows)
{
	struct rasops_info *ri = (struct rasops_info *)emulcookie;
	struct wsdisplay_font *font = ri->ri_font;
	struct artist_softc *sc = (struct artist_softc *)ri->ri_hw;
	int32_t x, ys, yd, width, height;

	x = ri->ri_xorigin;
	ys = ri->ri_yorigin + font->fontheight * srcrow;
	yd = ri->ri_yorigin + font->fontheight * dstrow;
	width = ri->ri_emuwidth;
	height = font->fontheight * nrows;
	artist_bitblt(sc, x, ys, x, yd, width, height, RopSrc);

	return 0;
}

int
artist_eraserows(void *emulcookie, int srcrow, int nrows, uint32_t attr)
{
	struct rasops_info *ri = (struct rasops_info *)emulcookie;
	struct wsdisplay_font *font = ri->ri_font;
	struct artist_softc *sc = (struct artist_softc *)ri->ri_hw;
	int32_t x, y, width, height, fg, bg;

	if (nrows == ri->ri_rows && ISSET(ri->ri_flg, RI_FULLCLEAR)) {
		x = 0;
		y = 0;
		width = ri->ri_width;
		height = ri->ri_height;
	} else {
		x = ri->ri_xorigin;
		y = ri->ri_yorigin + font->fontheight * srcrow;
		width = ri->ri_emuwidth;
		height = font->fontheight * nrows;
	}
	ri->ri_ops.unpack_attr(emulcookie, attr, &fg, &bg, NULL);
	artist_rectfill(sc, x, y, width, height, ri->ri_devcmap[bg]);

	return 0;
}

int
artist_do_cursor(struct rasops_info *ri)
{
	struct artist_softc *sc = (struct artist_softc *)ri->ri_hw;
	struct wsdisplay_font *font = ri->ri_font;
	int x, y, wi, he;

	wi = font->fontwidth;
	he = font->fontheight;
	x = ri->ri_ccol * wi + ri->ri_xorigin;
	y = ri->ri_crow * he + ri->ri_yorigin;
	artist_bitblt(sc, x, y, x, y, wi, he, RopInv);

	return 0;
}

/*
 * hardware ops
 */

void
artist_setup_fb(struct artist_softc *sc)
{
	artist_both(sc, BA(IndexedDcd, Otc04, Ots08, AddrByte, 0, BINapp0I, 0));
	artist_write4(sc, NGLE_IBO, 
	    IBOvals(RopSrc, 0, BitmapExtent08, 0, DataDynamic, 1, 0, 0));
	artist_wait(sc);
	artist_write1(sc, NGLE_CONTROL_FB, 1);
}

void
artist_setup(struct artist_softc *sc)
{
	sc->sc_sba = sc->sc_dba = 0;

	/* set Bt458 read mask register to all planes */
	artist_wait(sc);
	artist_bt458_write(sc, 0x08, 0x04);
	artist_bt458_write(sc, 0x0a, 0xff);

	artist_setup_fb(sc);

	/* attr. planes */
	artist_wait(sc);
	artist_dba(sc, 
	    BA(IndexedDcd, Otc32, OtsIndirect, AddrLong, 0, BINattr, 0));
	artist_write4(sc, NGLE_IBO,
	    IBOvals(RopSrc, 0, BitmapExtent08, 1, DataDynamic, 0, 1, 0));
	artist_write4(sc, NGLE_CPR, NGLE_ARTIST_CMAP0);
	artist_write4(sc, NGLE_TRANSFER_DATA, 0xffffffff);

	artist_wait(sc);
	artist_write4(sc, NGLE_DST_XY, 0x00000000);
	artist_write4(sc, NGLE_RECT_SIZE_START,
	    (sc->sc_fbwidth << 16) | sc->sc_fbheight);

	/*
	 * blit into offscreen memory to force flush previous - apparently
	 * some chips have a bug this works around
	 */
	artist_write4(sc, NGLE_DST_XY, 0x500 << 16);
	artist_write4(sc, NGLE_RECT_SIZE_START, (4 << 16) | 1);

	artist_wait(sc);
	artist_write4(sc, NGLE_CPR, 0x00000000);

	artist_setup_fb(sc);

	/* disable cursor sprite */
	artist_wait_fifo(sc, 2);
	artist_write4(sc, NGLE_EG_CURSOR, 0);

	/* enable all frame buffer planes */
	artist_write4(sc, 0x200224, 0xff);

	/* make sure video output is enabled */
	sc->sc_video_on = 0;
	artist_wait(sc);
	artist_set_video(sc, 1, 0);

	artist_restore_palette(sc);
}

int
artist_putcmap(struct artist_softc *sc, struct wsdisplay_cmap *cm)
{
	uint8_t *r, *g, *b;
	u_int index = cm->index;
	u_int count = cm->count;
	int i, error;
	uint8_t rbuf[256], gbuf[256], bbuf[256];

	if (index >= 256 || count > 256 - index)
		return EINVAL;
	error = copyin(cm->red, &rbuf[index], count);
	if (error)
		return error;
	error = copyin(cm->green, &gbuf[index], count);
	if (error)
		return error;
	error = copyin(cm->blue, &bbuf[index], count);
	if (error)
		return error;

	memcpy(&sc->sc_cmap_red[index], &rbuf[index], count);
	memcpy(&sc->sc_cmap_green[index], &gbuf[index], count);
	memcpy(&sc->sc_cmap_blue[index], &bbuf[index], count);

	r = &sc->sc_cmap_red[index];
	g = &sc->sc_cmap_green[index];
	b = &sc->sc_cmap_blue[index];

	for (i = 0; i < count; i++) {
		artist_putpalreg(sc, index, *r, *g, *b);
		index++;
		r++, g++, b++;
	}
	return 0;
}

int
artist_getcmap(struct artist_softc *sc, struct wsdisplay_cmap *cm)
{
	u_int index = cm->index;
	u_int count = cm->count;
	int error;

	if (index >= 256 || count > 256 - index)
		return EINVAL;

	error = copyout(&sc->sc_cmap_red[index], cm->red, count);
	if (error != 0)
		return error;
	error = copyout(&sc->sc_cmap_green[index], cm->green, count);
	if (error != 0)
		return error;
	error = copyout(&sc->sc_cmap_blue[index], cm->blue, count);
	if (error != 0)
		return error;

	return 0;
}

void
artist_restore_palette(struct artist_softc *sc)
{
	const uint8_t *cmap = rasops_cmap;
	uint8_t *r, *g, *b;
	int i;

	/* 8-bit rasops colormap */
	r = sc->sc_cmap_red;
	g = sc->sc_cmap_green;
	b = sc->sc_cmap_blue;
	for (i = 0; i < 256; i++) {
		*r++ = cmap[0];
		*g++ = cmap[1];
		*b++ = cmap[2];
		artist_putpalreg(sc, i, cmap[0], cmap[1], cmap[2]);
		cmap += 3;
	}
}

inline int
artist_putpalreg(struct artist_softc *sc, uint8_t idx,
    uint8_t r, uint8_t g, uint8_t b)
{
	artist_both(sc, BA(FractDcd, Otc24, Ots08, Addr24, 0, BINcmap, 0));
	artist_write4(sc, NGLE_IBO,
	    IBOvals(RopSrc, 0, BitmapExtent08, 0, DataDynamic, 0, 0, 0));
	artist_write4(sc, NGLE_PLANEMASK, 0xffffffff);

	artist_wait(sc);
	artist_write4(sc, NGLE_BINC_DST, 0x400 | (idx << 2));
	artist_write4(sc, NGLE_BINC_DATA_R, (r << 16) | (g << 8) | b);

	artist_write4(sc, NGLE_BINC_SRC, 0x400);
	artist_write4(sc, NGLE_EG_LUTBLT, LBC_ENABLE | 0x100);
	artist_setup_fb(sc);

	return 0;
}

void
artist_fillmode(struct artist_softc *sc)
{
	artist_dba(sc,
	    BA(IndexedDcd, Otc32, OtsIndirect, AddrLong, 0, BINapp0I, 0));
	artist_wait_fifo(sc, 3);
	artist_write4(sc, NGLE_PLANEMASK, 0xff);
	artist_write4(sc, NGLE_IBO,
	    IBOvals(RopSrc, 0, BitmapExtent08, 1, DataDynamic, 0, 0, 0));
}

void
artist_rectfill(struct artist_softc *sc, int x, int y, int wi, int he,
    uint32_t bg)
{
	artist_fillmode(sc);

	artist_wait_fifo(sc, 4);

	artist_write4(sc, NGLE_TRANSFER_DATA, 0xffffffff);
	artist_write4(sc, NGLE_FG, bg);
	artist_write4(sc, NGLE_DST_XY, (x << 16) | y);
	artist_write4(sc, NGLE_RECT_SIZE_START, (wi << 16) | he);
}

void
artist_bitblt(struct artist_softc *sc, int xs, int ys, int xd, int yd,
    int wi, int he, int rop)
{
	artist_both(sc, BA(IndexedDcd, Otc04, Ots08, AddrLong, 0, BINapp0I, 0));
	artist_wait_fifo(sc, 5);
	artist_write4(sc, NGLE_IBO,
	   IBOvals(rop, 0, BitmapExtent08, 1, DataDynamic, MaskOtc, 0, 0));
	artist_write4(sc, NGLE_PLANEMASK, 0xff);
	artist_write4(sc, NGLE_SRC_XY, (xs << 16) | ys);
	artist_write4(sc, NGLE_SIZE, (wi << 16) | he);
	artist_write4(sc, NGLE_BLT_DST_START, (xd << 16) | yd);
}

/*
 * autoconf
 */

int
artist_match(struct device *parent, void *vcf, void *aux)
{
	struct sti_attach_args *saa = (struct sti_attach_args *)aux;

	switch (saa->rom->rom_dd.dd_grid[0]) {
	case STI_DD_ARTIST:
	case STI_DD_EG:
		return 10;
	default:
		break;
	}

	return 0;
}

void
artist_attach(struct device *parent, struct device *self, void *aux)
{
	extern const struct cfattach sti_pci_ca;
	struct artist_softc *sc = (struct artist_softc *)self;
	struct sti_attach_args *saa = (struct sti_attach_args *)aux;
	struct sti_rom *rom = saa->rom;
	struct rasops_info *ri;
	struct sti_inqconfout inq;
	struct sti_einqconfout einq;
	struct wsemuldisplaydev_attach_args waa = {};
	int error;

	sc->sc_rom = saa->rom;
	sc->sc_pci = parent->dv_cfdata->cf_attach == &sti_pci_ca;

	/*
	 * Gather geometry information from the rom microcode, for which
	 * registers contain these values is not yet known.
	 */
	error = sti_inquire(rom, saa->romh, &inq, &einq, self->dv_xname);
	if (error != 0)
		return;
	printf(": %s, %dx%dx%d frame buffer",
	    inq.name, inq.fbwidth, inq.fbheight, inq.bppu);
	if (inq.fbwidth != inq.width || inq.fbheight != inq.height ||
	    inq.bppu != inq.bpp)
		printf(", %dx%dx%d display", inq.width, inq.height, inq.bpp);
	printf("\n");

	sc->sc_fbwidth = inq.fbwidth;
	sc->sc_fbheight = inq.fbheight;

	sc->sc_wsmode = WSDISPLAYIO_MODE_EMUL;

	ri = &sc->sc_ri;
	ri->ri_hw = sc;
	ri->ri_flg = RI_FULLCLEAR | RI_CENTER;
	ri->ri_depth = 8;
	ri->ri_width = inq.width;
	ri->ri_height = inq.height;
	/*
	 * Pretend off-display space does not exist, for the sake of proper
	 * RI_CENTER adjustment; otherwise we would get nonsensical
	 * ri_xorigin and ri_yorigin values.
	 */
	ri->ri_stride = ri->ri_width;
	ri->ri_bits = NULL;

	rasops_init(ri, 160, 160);

	ri->ri_ops.copycols = artist_copycols;
	ri->ri_ops.copyrows = artist_copyrows;
	ri->ri_ops.erasecols = artist_erasecols;
	ri->ri_ops.eraserows = artist_eraserows;
	ri->ri_ops.putchar = artist_putchar;
	ri->ri_do_cursor = artist_do_cursor;

	strlcpy(sc->sc_wsd.name, "std", sizeof(sc->sc_wsd.name));
	sc->sc_wsd.ncols = ri->ri_cols;
	sc->sc_wsd.nrows = ri->ri_rows;
	sc->sc_wsd.textops = &ri->ri_ops;
	sc->sc_wsd.capabilities = ri->ri_caps;
	sc->sc_wsd.fontwidth = ri->ri_font->fontwidth;
	sc->sc_wsd.fontheight = ri->ri_font->fontheight;

	sc->sc_scrlist[0] = &sc->sc_wsd;
	sc->sc_screenlist.nscreens = 1;
	sc->sc_screenlist.screens =
	    (const struct wsscreen_descr **)sc->sc_scrlist;

	artist_setup(sc);
	/*
	 * Clear screen now; we couldn't have rasops do it (passing RI_CLEAR),
	 * because we don't give it access to the frame buffer memory (ri_bits).
	 */
	artist_rectfill(sc, 0, 0, sc->sc_fbwidth, sc->sc_fbheight,
	    ri->ri_devcmap[WSCOL_BLACK]);

	/* attach as console if required */
	if (saa->console) {
		uint32_t defattr;

		if (ISSET(ri->ri_caps, WSSCREEN_WSCOLORS)) {
			ri->ri_ops.pack_attr(ri, WSCOL_WHITE, WSCOL_BLACK,
			    WSATTR_WSCOLORS, &defattr);
		} else {
			ri->ri_ops.pack_attr(ri, 0, 0, 0, &defattr);
		}
		wsdisplay_cnattach(&sc->sc_wsd, ri, ri->ri_ccol, ri->ri_crow,
		    defattr);
	}

	waa.console = saa->console;
	waa.scrdata = &sc->sc_screenlist;
	waa.accessops = &artist_accessops;
	waa.accesscookie = sc;
	waa.defaultscreens = 0;
	config_found(self, &waa, wsemuldisplaydevprint);
}
