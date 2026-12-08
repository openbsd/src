/*	$OpenBSD: pinnacle.c,v 1.1 2026/12/08 20:15:52 miod Exp $	*/

/*
 * Copyright (c) 2026, Miodrag Vallat.
 *
 * Permission to use, copy, modify, and distribute this software for any
 * purpose with or without fee is hereby granted, provided that the above
 * copyright notice and this permission notice appear in all copies.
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

#include <machine/bus.h>

#include <dev/wsfont/wsfont.h>
#include <dev/wscons/wsconsio.h>
#include <dev/wscons/wsdisplayvar.h>
#include <dev/rasops/rasops.h>

#include <dev/ic/stireg.h>
#include <dev/ic/stivar.h>

/*
 * Due to the lack of public documentation, not much is known about the
 * operation of the hardware.
 * This driver has been made possible by running its own ROM code within
 * the usti exercizer ( https://codeberg.org/miod/usti ), allowing to get a
 * list of which registers were being accessed, as well as the values being
 * expected from or written to them.
 */

/*
 * Hardware registers which function is known.
 *
 * The names have been chosen to be similar to the ngle or summmit registers
 * of similar function.
 * Alas, a quick look at their addresses in the various other drivers
 * shows that there is probably no chance of ever having a single driver
 * to work on all Visualize frame buffer series.
 */

#define	PINNACLE_BG_COLOUR		0x960014
#define	PINNACLE_CLIP_TL		0x960404
#define	PINNACLE_CLIP_HW		0x960408
#define	PINNACLE_COLORMAP		0x250000
#define	PINNACLE_COPY_DST		0x87cc00
#define	PINNACLE_COPY_SRC		0x87c010
#define	PINNACLE_COPY_WH		0x87c008
#define	PINNACLE_FG_COLOUR		0x960010
#define	PINNACLE_PIXEL_MASK		0x96000c
#define	PINNACLE_SIZE			0x87c808
#define	PINNACLE_START			0x87c000
#define	PINNACLE_STATUS			0x800400
#define	PINNACLE_VRAM_WRITE_DATA_INCRY	0x928000
#define	PINNACLE_VRAM_WRITE_DEST	0x940000

/* byte-swapping constants from summitfb.c */
#define	SWAP_0123	0x1b1b1b1b	/* 0b00.01.10.11 -> 0x1b */
#define	SWAP_3210	0xe4e4e4e4	/* 0b11.10.01.00 -> 0xe4 */

struct	pinnacle_softc {
	struct device		 sc_dev;
	struct sti_rom		*sc_rom;
	struct rasops_info	 sc_ri;

	/* wsdisplay information */
	int			 sc_nscreens;
	u_int			 sc_wsmode;
	struct	wsscreen_descr	 sc_wsd;
	struct	wsscreen_descr	*sc_scrlist[1];
	struct	wsscreen_list	 sc_screenlist;

	uint8_t			 sc_cmap[256 * 3];	/* shadow colormap */
};

struct cfdriver pinnacle_cd = {
	NULL, "pinnacle", DV_DULL
};

int	pinnacle_match(struct device *, void *, void *);
void	pinnacle_attach(struct device *, struct device *, void *);

const struct cfattach pinnacle_ca = {
	.ca_devsize = sizeof(struct pinnacle_softc),
	.ca_match = pinnacle_match,
	.ca_attach = pinnacle_attach
};

int	pinnacle_alloc_screen(void *, const struct wsscreen_descr *, void **,
	    int *, int *, uint32_t *);
void	pinnacle_free_screen(void *, void *);
int	pinnacle_ioctl(void *, u_long, caddr_t, int, struct proc *);
paddr_t pinnacle_mmap(void *, off_t, int);
int	pinnacle_show_screen(void *, void *, int, void (*)(void *, int, int),
	    void *);

const struct wsdisplay_accessops pinnacle_accessops = {
	.ioctl = pinnacle_ioctl,
	.mmap = pinnacle_mmap,
	.alloc_screen = pinnacle_alloc_screen,
	.free_screen = pinnacle_free_screen,
	.show_screen = pinnacle_show_screen
};

int	pinnacle_copycols(void *, int, int, int, int);
int	pinnacle_copyrows(void *, int, int, int);
int	pinnacle_erasecols(void *, int, int, int, uint32_t);
int	pinnacle_eraserows(void *, int, int, uint32_t);
int	pinnacle_putchar(void *, int, int, u_int, uint32_t);
int	pinnacle_do_cursor(struct rasops_info *);

int	pinnacle_putcmap(struct pinnacle_softc *, struct wsdisplay_cmap *);
int	pinnacle_getcmap(struct pinnacle_softc *, struct wsdisplay_cmap *);
void	pinnacle_loadcmap(struct pinnacle_softc *, u_int, u_int);
void 	pinnacle_setup(struct pinnacle_softc *, int);

void	pinnacle_rectfill(struct pinnacle_softc *, int, int, uint32_t);
void	pinnacle_rectinvert(struct pinnacle_softc *, int, int);
void	pinnacle_bitblt(struct pinnacle_softc *, int, int, int);

/*
 * Register access operations.
 *
 * The device registers are split in two STI regions:
 * - STI region 2 covers registers from addresses 20.0000 to bf.ffff
 * - STI region 3 covers registers from addresses c0.0000 to ff.ffff
 */

inline uint32_t
pinnacle_read4(struct sti_rom *rom, uint32_t offset)
{
	bus_space_tag_t memt = rom->memt;
	bus_space_handle_t memh = rom->regh[2];
	uint32_t val;

	val = bus_space_read_4(memt, memh, offset - 0x200000);
	return htole32(val);
}

inline void
pinnacle_write4(struct sti_rom *rom, uint32_t offset, uint32_t val)
{
	bus_space_tag_t memt = rom->memt;
	bus_space_handle_t memh = rom->regh[2];

	val = le32toh(val);
	bus_space_write_4(memt, memh, offset - 0x200000, val);
}

inline uint32_t
pinnacle_read4_ext(struct sti_rom *rom, uint32_t offset)
{
	bus_space_tag_t memt = rom->memt;
	bus_space_handle_t memh = rom->regh[3];
	uint32_t val;

	val = bus_space_read_4(memt, memh, offset - 0xc00000);
	return htole32(val);
}

inline void
pinnacle_write4_ext(struct sti_rom *rom, uint32_t offset, uint32_t val)
{
	bus_space_tag_t memt = rom->memt;
	bus_space_handle_t memh = rom->regh[3];

	val = le32toh(val);
	bus_space_write_4(memt, memh, offset - 0xc00000, val);
}

inline void
pinnacle_wait(struct sti_rom *rom)
{
	while (pinnacle_read4(rom, PINNACLE_STATUS) != 0)
		continue;
}

/*
 * wsdisplay accessops
 */

int
pinnacle_ioctl(void *v, u_long cmd, caddr_t data, int flag, struct proc *p)
{
	struct pinnacle_softc *sc = (struct pinnacle_softc *)v;
	struct wsdisplay_cmap *cm;
	struct wsdisplay_fbinfo *wdf;
	int mode;
	int ret;

	ret = 0;
	switch (cmd) {
	case WSDISPLAYIO_GETCMAP:
		cm = (struct wsdisplay_cmap *)data;
		ret = pinnacle_getcmap(sc, cm);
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
		wdf->stride = sc->sc_ri.ri_stride;
		wdf->cmsize = 256;
		break;
	case WSDISPLAYIO_GTYPE:
		*(u_int *)data = WSDISPLAY_TYPE_STI;
		break;
	case WSDISPLAYIO_LINEBYTES:
		*(u_int *)data = sc->sc_ri.ri_stride;
		break;
	case WSDISPLAYIO_PUTCMAP:
		cm = (struct wsdisplay_cmap *)data;
		ret = pinnacle_putcmap(sc, cm);
		if (ret == 0)
			pinnacle_loadcmap(sc, cm->index, cm->count);
		break;
	case WSDISPLAYIO_SMODE:
		mode = *(u_int *)data;
		if (mode != sc->sc_wsmode) {
			switch (mode) {
			case WSDISPLAYIO_MODE_EMUL:
#ifdef notyet
			case WSDISPLAYIO_MODE_DUMBFB:
#endif
				sc->sc_wsmode = mode;
				pinnacle_setup(sc, 0);
				break;
			case WSDISPLAYIO_MODE_MAPPED:
			default:
				ret = EINVAL;
				break;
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
pinnacle_mmap(void *v, off_t offset, int prot)
{
	struct pinnacle_softc *sc = (struct pinnacle_softc *)v;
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

int
pinnacle_alloc_screen(void *v, const struct wsscreen_descr *type,
    void **emulcookiep, int *cxp, int *cyp, uint32_t *attrp)
{
	struct pinnacle_softc *sc = (struct pinnacle_softc *)v;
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
pinnacle_free_screen(void *v, void *emulcookie)
{
	struct rasops_info *ri = (struct rasops_info *)emulcookie;
	struct pinnacle_softc *sc = (struct pinnacle_softc *)ri->ri_hw;

	sc->sc_nscreens--;
}

int
pinnacle_show_screen(void *v, void *emulcookie, int waitok,
    void (*cb)(void *, int, int), void *cbarg)
{
#if 0
	struct rasops_info *ri = (struct rasops_info *)emulcookie;
	struct pinnacle_softc *sc = (struct pinnacle_softc *)ri->ri_hw;
#endif

	return 0;
}

/*
 * accelerated rasops routines
 */

int
pinnacle_putchar(void *emulcookie, int row, int col, u_int uc, uint32_t attr)
{
	struct rasops_info *ri = (struct rasops_info *)emulcookie;
	struct wsdisplay_font *font = ri->ri_font;
	struct pinnacle_softc *sc = (struct pinnacle_softc *)ri->ri_hw;
	struct sti_rom *rom = sc->sc_rom;
	uint8_t *data;
	int i, x, y, wi, he;
	int fg, bg, ul;

	wi = font->fontwidth;
	he = font->fontheight;
	x = ri->ri_xorigin + col * wi;
	y = ri->ri_yorigin + row * he;
	ri->ri_ops.unpack_attr(emulcookie, attr, &fg, &bg, &ul);

	if (uc == ' ') {
		pinnacle_rectfill(sc, (x << 16) | y, (wi << 16) | he,
		    ri->ri_devcmap[bg]);
		if (ul) {
			pinnacle_rectfill(sc, (x << 16) | (y + he - 1),
			    (wi << 16) | 1, ri->ri_devcmap[fg]);
		}
		return 0;
	}

	pinnacle_wait(rom);
	pinnacle_write4(rom, 0x98010c, 0);
	pinnacle_write4(rom, 0x980114, 0);

	pinnacle_write4(rom, PINNACLE_FG_COLOUR, ri->ri_devcmap[fg]);
	pinnacle_write4(rom, PINNACLE_BG_COLOUR, ri->ri_devcmap[bg]);

	pinnacle_write4(rom, 0x960004, 0x0d041808);
	/* another register which apparently takes X and Y swapped */
	pinnacle_write4(rom, PINNACLE_VRAM_WRITE_DEST, (y << 16) | x);

	pinnacle_write4(rom, PINNACLE_PIXEL_MASK, 0xffffffffU << (32 - wi));

	data = (uint8_t *)font->data +
	    (uc - font->firstchar) * ri->ri_fontscale;
	if (font->stride == 1) {
		for (i = 0; i < he; i++) {
			pinnacle_write4(rom, PINNACLE_VRAM_WRITE_DATA_INCRY,
			    *(uint8_t *)data << 24);
			data++;
		}
	} else {
		for (i = 0; i < he; i++) {
			pinnacle_write4(rom, PINNACLE_VRAM_WRITE_DATA_INCRY,
			    *(uint16_t *)data << 16);
			data += 2;
		}
	}
	if (ul) {
		pinnacle_write4(rom, PINNACLE_VRAM_WRITE_DEST,
		    ((y + he - 1) << 16) | x);
		pinnacle_write4(rom, PINNACLE_VRAM_WRITE_DATA_INCRY,
		    0xffffffffU << (32 - wi));
	}
	pinnacle_wait(rom);

	return 0;
}

int
pinnacle_copycols(void *emulcookie, int row, int srccol, int dstcol, int ncols)
{
	struct rasops_info *ri = (struct rasops_info *)emulcookie;
	struct wsdisplay_font *font = ri->ri_font;
	struct pinnacle_softc *sc = (struct pinnacle_softc *)ri->ri_hw;
	int32_t xs, xd, y, width, height;

	xs = ri->ri_xorigin + font->fontwidth * srccol;
	xd = ri->ri_xorigin + font->fontwidth * dstcol;
	y = ri->ri_yorigin + font->fontheight * row;
	width = font->fontwidth * ncols;
	height = font->fontheight;
	pinnacle_bitblt(sc, (xs << 16) | y, (xd << 16) | y,
	    (width << 16) | height);

	return 0;
}

int
pinnacle_erasecols(void *emulcookie, int row, int startcol, int ncols,
    uint32_t attr)
{
	struct rasops_info *ri = (struct rasops_info *)emulcookie;
	struct wsdisplay_font *font = ri->ri_font;
	struct pinnacle_softc *sc = (struct pinnacle_softc *)ri->ri_hw;
	int32_t x, y, width, height, fg, bg;

	x = ri->ri_xorigin + font->fontwidth * startcol;
	y = ri->ri_yorigin + font->fontheight * row;
	width = font->fontwidth * ncols;
	height = font->fontheight;
	ri->ri_ops.unpack_attr(emulcookie, attr, &fg, &bg, NULL);
	pinnacle_rectfill(sc, (x << 16) | y, (width << 16) | height,
	    ri->ri_devcmap[bg]);

	return 0;
}

int
pinnacle_copyrows(void *emulcookie, int srcrow, int dstrow, int nrows)
{
	struct rasops_info *ri = (struct rasops_info *)emulcookie;
	struct wsdisplay_font *font = ri->ri_font;
	struct pinnacle_softc *sc = (struct pinnacle_softc *)ri->ri_hw;
	int32_t x, ys, yd, width, height;

	x = ri->ri_xorigin;
	ys = ri->ri_yorigin + font->fontheight * srcrow;
	yd = ri->ri_yorigin + font->fontheight * dstrow;
	width = ri->ri_emuwidth;
	height = font->fontheight * nrows;
	pinnacle_bitblt(sc, (x << 16) | ys, (x << 16) | yd,
	    (width << 16) | height);

	return 0;
}

int
pinnacle_eraserows(void *emulcookie, int srcrow, int nrows, uint32_t attr)
{
	struct rasops_info *ri = (struct rasops_info *)emulcookie;
	struct wsdisplay_font *font = ri->ri_font;
	struct pinnacle_softc *sc = (struct pinnacle_softc *)ri->ri_hw;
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
	pinnacle_rectfill(sc, (x << 16) | y, (width << 16) | height,
	    ri->ri_devcmap[bg]);

	return 0;
}

int
pinnacle_do_cursor(struct rasops_info *ri)
{
	struct pinnacle_softc *sc = (struct pinnacle_softc *)ri->ri_hw;
	struct wsdisplay_font *font = ri->ri_font;
	int x, y, wi, he;

	wi = font->fontwidth;
	he = font->fontheight;
	x = ri->ri_ccol * wi + ri->ri_xorigin;
	y = ri->ri_crow * he + ri->ri_yorigin;
	pinnacle_rectinvert(sc, (x << 16) | y, (wi << 16) | he);

	return 0;
}

/*
 * Hardware setup
 */

void
pinnacle_setup(struct pinnacle_softc *sc, int firsttime)
{
	struct sti_rom *rom = sc->sc_rom;
	struct rasops_info *ri = &sc->sc_ri;

	/* select endianness */
	if (sc->sc_wsmode == WSDISPLAYIO_MODE_EMUL) {
		pinnacle_write4_ext(rom, 0xc0059c, SWAP_0123);
		pinnacle_write4(rom, 0x800490, SWAP_0123);
		pinnacle_write4_ext(rom, 0xc00598, SWAP_0123);
		pinnacle_write4(rom, 0x800480, SWAP_0123);
		pinnacle_wait(rom);
	} else {
		/*
		 * Much more needs to be done here to set up the frame buffer
		 * for X11.
		 * This code path is currently disabled in the
		 * WSDISPLAYIO_SMODE ioctl.
		 */
#ifdef notyet
		pinnacle_write4_ext(rom, 0xc0059c, SWAP_3210);
		pinnacle_write4(rom, 0x800490, SWAP_3210);
		pinnacle_write4_ext(rom, 0xc00598, SWAP_3210);
		pinnacle_write4(rom, 0x800480, SWAP_3210);
		pinnacle_wait(rom);
#endif
	}

	if (firsttime) {
		pinnacle_write4_ext(rom, 0xc00080, 0x00000500);
		pinnacle_write4_ext(rom, 0xc00040,
		    pinnacle_read4_ext(rom, 0xc00040) | 0x2f000000);

		pinnacle_write4(rom, 0x240014, 0);
		pinnacle_write4(rom, 0xa40048, 0);
		pinnacle_write4(rom, 0xa40008, 0);
		pinnacle_write4(rom, 0x240010, 0xffffff00);
		pinnacle_write4(rom, 0xa40004, 0x00010003);
		pinnacle_wait(rom);
		pinnacle_write4(rom, 0xa40068, 0x80);
		pinnacle_wait(rom);

		pinnacle_write4(rom, 0x960400, 0);
		pinnacle_write4(rom, PINNACLE_CLIP_TL, 0);
		/* another register which apparently takes X and Y swapped */
		pinnacle_write4(rom, PINNACLE_CLIP_HW,
		    (ri->ri_height << 16) | ri->ri_width);
		pinnacle_write4(rom, 0x96040c, 0x80);
		pinnacle_wait(rom);

		pinnacle_write4(rom, 0x240000, 0);
		pinnacle_wait(rom);
	}

	if (sc->sc_wsmode == WSDISPLAYIO_MODE_EMUL) {
		const uint8_t *cmap = rasops_cmap;
		uint8_t *r, *g, *b;
		unsigned int i;

		r = sc->sc_cmap;
		g = r + 256;
		b = g + 256;
		for (i = 256; i != 0; i--) {
			*r++ = *cmap++;
			*g++ = *cmap++;
			*b++ = *cmap++;
		}

		pinnacle_loadcmap(sc, 0, 256);

		/* clear screen */
		pinnacle_rectfill(sc, 0, (ri->ri_width << 16) | ri->ri_height,
		    ri->ri_devcmap[WSCOL_BLACK]);
	}
}

int
pinnacle_putcmap(struct pinnacle_softc *sc, struct wsdisplay_cmap *cm)
{
	u_int index = cm->index, count = cm->count;
	int error;
	uint8_t tmp[3 * 256];

	if (index >= 256 || count > 256 - index)
		return EINVAL;

	if ((error = copyin(cm->red, tmp, count)) != 0)
		return error;
	if ((error = copyin(cm->green, tmp + count, count)) != 0)
		return error;
	if ((error = copyin(cm->blue, tmp + 2 * count, count)) != 0)
		return error;

	memcpy(sc->sc_cmap + index, tmp, count);
	memcpy(sc->sc_cmap + 256 + index, tmp + count, count);
	memcpy(sc->sc_cmap + 2 * 256 + index, tmp + 2 * count, count);
	return 0;
}

int
pinnacle_getcmap(struct pinnacle_softc *sc, struct wsdisplay_cmap *cm)
{
	u_int index = cm->index, count = cm->count;
	int error;

	if (index >= 256 || count > 256 - index)
		return EINVAL;

	if ((error = copyout(&sc->sc_cmap + index, cm->red, count)) != 0)
		return error;
	if ((error =
	    copyout(&sc->sc_cmap + 256 + index, cm->green, count)) != 0)
		return error;
	if ((error =
	    copyout(&sc->sc_cmap + 2 * 256 + index, cm->blue, count)) != 0)
		return error;

	return 0;
}

void
pinnacle_loadcmap(struct pinnacle_softc *sc, u_int index, u_int count)
{
	struct sti_rom *rom = sc->sc_rom;
	uint8_t *r, *g, *b;
	uint32_t cmapaddr;
	uint32_t cmapdata;
	
	r = sc->sc_cmap + index;
	g = r + 256;
	b = g + 256;
	cmapaddr = PINNACLE_COLORMAP + index * 4;
	while (count-- != 0) {
		if ((cmapaddr % (4 * 8)) == 0)
			pinnacle_wait(rom);
		cmapdata = ((uint32_t)*b << 16) | ((uint32_t)*g << 8) | *r;
		pinnacle_write4(rom, cmapaddr, cmapdata << 8);
		r++;
		g++;
		b++;
		cmapaddr += 4;
	}
}

void
pinnacle_rectfill(struct pinnacle_softc *sc, int xy, int wh, uint32_t bg)
{
	struct sti_rom *rom = sc->sc_rom;

	pinnacle_wait(rom);
	pinnacle_write4(rom, 0x98010c, 0);
	pinnacle_write4(rom, 0x980114, 0);
	pinnacle_write4(rom, 0x980230, 0xff);

	pinnacle_write4(rom, PINNACLE_FG_COLOUR, bg);
	pinnacle_write4(rom, 0x960004, 0x08041808);
	pinnacle_write4(rom, PINNACLE_START, xy);
	pinnacle_write4(rom, PINNACLE_SIZE, wh);
}

void
pinnacle_rectinvert(struct pinnacle_softc *sc, int xy, int wh)
{
	struct sti_rom *rom = sc->sc_rom;

	pinnacle_wait(rom);
	pinnacle_write4(rom, 0x98010c, 0);
	pinnacle_write4(rom, 0x980114, 0);
	pinnacle_write4(rom, 0x980230, 0xff);

	pinnacle_write4(rom, PINNACLE_FG_COLOUR, 0xffffffff);
	pinnacle_write4(rom, 0x960004, 0x08041808);
	pinnacle_write4(rom, 0x98010c, 0x02000006);
	pinnacle_write4(rom, PINNACLE_START, xy);
	pinnacle_write4(rom, PINNACLE_SIZE, wh);
}

void
pinnacle_bitblt(struct pinnacle_softc *sc, int xys, int xyd, int wh)
{
	struct sti_rom *rom = sc->sc_rom;

	pinnacle_wait(rom);
	pinnacle_write4(rom, 0x98010c, 0);
	pinnacle_write4(rom, 0x980114, 0);
	pinnacle_write4(rom, 0x980230, 0xff);

	pinnacle_write4(rom, 0x960000, 0x00041808);
	pinnacle_write4(rom, PINNACLE_COPY_SRC, xys);
	pinnacle_write4(rom, PINNACLE_COPY_WH, wh);
	pinnacle_write4(rom, PINNACLE_COPY_DST, xyd);
}

/*
 * autoconf
 */

int
pinnacle_match(struct device *parent, void *vcf, void *aux)
{
	struct sti_attach_args *saa = (struct sti_attach_args *)aux;

	switch (saa->rom->rom_dd.dd_grid[0]) {
	case STI_DD_PINNACLE:
		return 10;
	default:
		break;
	}

	return 0;
}

void
pinnacle_attach(struct device *parent, struct device *self, void *aux)
{
	struct pinnacle_softc *sc = (struct pinnacle_softc *)self;
	struct sti_attach_args *saa = (struct sti_attach_args *)aux;
	struct sti_rom *rom = saa->rom;
	struct rasops_info *ri;
	struct sti_inqconfout inq;
	struct sti_einqconfout einq;
	struct wsemuldisplaydev_attach_args waa = {};
	int error;

	sc->sc_rom = saa->rom;

	/*
	 * Gather geometry information from the rom microcode, for which
	 * registers contain these values is not yet known.
	 */
	error = sti_inquire(rom, saa->romh, &inq, &einq, self->dv_xname);
	if (error != 0)
		return;
	printf(": %s, %dx%dx%d frame buffer\n",
	    inq.name, inq.fbwidth, inq.fbheight, inq.bppu);

	sc->sc_wsmode = WSDISPLAYIO_MODE_EMUL;

	ri = &sc->sc_ri;
	ri->ri_hw = sc;
	ri->ri_flg = RI_FULLCLEAR | RI_CENTER;
	ri->ri_depth = 8;
	ri->ri_width = inq.width;
	ri->ri_height = inq.height;
	ri->ri_stride = ri->ri_width;
	ri->ri_bits = NULL;

	rasops_init(ri, 160, 160);

	ri->ri_ops.copycols = pinnacle_copycols;
	ri->ri_ops.copyrows = pinnacle_copyrows;
	ri->ri_ops.erasecols = pinnacle_erasecols;
	ri->ri_ops.eraserows = pinnacle_eraserows;
	ri->ri_ops.putchar = pinnacle_putchar;
	ri->ri_do_cursor = pinnacle_do_cursor;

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

	pinnacle_setup(sc, 1);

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
	waa.accessops = &pinnacle_accessops;
	waa.accesscookie = sc;
	waa.defaultscreens = 0;
	config_found(self, &waa, wsemuldisplaydevprint);
}
