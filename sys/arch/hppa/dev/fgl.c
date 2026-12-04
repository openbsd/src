/*	$OpenBSD: fgl.c,v 1.1 2026/12/04 17:48:06 miod Exp $	*/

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

#include <dev/wscons/wsdisplayvar.h>
#include <dev/wscons/wsconsio.h>

#include <dev/wsfont/wsfont.h>
#include <dev/rasops/rasops.h>

#include <dev/pci/pcivar.h>	/* pcireg_t */

#include <dev/ic/stireg.h>
#include <dev/ic/stivar.h>

#define	PCI_CFG_ENDIAN0		0x40
#define	PCI_CFG_ENDIAN1		0x44
#define	PCI_CFG_ENDIAN2		0x48

/*
 * IBM GXT6000P partial register defines, obtained from
 * Linux' drivers/video/fbdev/gxt4500.c (which defines more registers than
 * this 80-line snippet).
 */

/* Misc control/status registers */
#define CTRL_REG0		0x1004
#define   CR0_RASTER_RESET		0x8

/* Framebuffer control registers */
#define FB_AB_CTRL		0x1100
#define FB_CD_CTRL		0x1104
#define REFRESH_AB_CTRL		0x1114
#define REFRESH_CD_CTRL		0x1118
#define FB_OVL_CTRL		0x111c
#define   FB_CTRL_TYPE			0x80000000
#define   FB_CTRL_WIDTH_MASK		0x007f0000
#define   FB_CTRL_WIDTH_SHIFT		16
#define   FB_CTRL_START_SEG_MASK	0x00003fff

#define REFRESH_START		0x1098
#define REFRESH_SIZE		0x109c

/* "Direct" framebuffer access registers */
#define DFA_FB_A		0x11e0
#define   DFA_FB_ENABLE			0x80000000
#define   DFA_FB_BASE_MASK		0x03f00000
#define   DFA_FB_STRIDE_1k		0x00000000
#define   DFA_FB_STRIDE_2k		0x00000010
#define   DFA_FB_STRIDE_4k		0x00000020
#define   DFA_PIX_8BIT			0x00000000
#define   DFA_PIX_24BIT			0x00000004
#define   DFA_PIX_32BIT			0x00000005

/* Display timing generator registers */
#define DTG_CONTROL		0x1900
#define   DTG_CTL_SCREEN_REFRESH	2
#define   DTG_CTL_ENABLE		1
#define DTG_HORIZ_EXTENT	0x1904
#define DTG_HORIZ_DISPLAY	0x1908
#define DTG_HSYNC_START		0x190c
#define DTG_HSYNC_END		0x1910
#define DTG_HSYNC_END_COMP	0x1914
#define DTG_VERT_EXTENT		0x1918
#define DTG_VERT_DISPLAY	0x191c
#define DTG_VSYNC_START		0x1920
#define DTG_VSYNC_END		0x1924
#define DTG_VERT_SHORT		0x1928

/* PLL/RAMDAC registers */
#define DISP_CTL		0x402c
#define   DISP_CTL_OFF			2
#define SYNC_CTL		0x4034
#define   SYNC_CTL_SYNC_ON_RGB		1
#define   SYNC_CTL_SYNC_OFF		2
#define   SYNC_CTL_HSYNC_INV		8
#define   SYNC_CTL_VSYNC_INV		0x10
#define   SYNC_CTL_HSYNC_OFF		0x20
#define   SYNC_CTL_VSYNC_OFF		0x40

#define PLL_M			0x4040
#define PLL_N			0x4044
#define PLL_POSTDIV		0x4048
#define PLL_C			0x404c

/* Hardware cursor */
#define CURSOR_MODE		0x4084

/* Window attribute table */
#define WAT_FMT			0x4100
#define   WAT_FMT_24BIT			0
#define   WAT_FMT_32BIT			3	/* 0 vs. 3 is a guess */
#define   WAT_FMT_8BIT			0xa
#define WAT_CMAP_OFFSET		0x4104		/* 4-bit value gets << 6 */
#define WAT_CTRL		0x4108
#define   WAT_CTRL_SEL_B		1	/* select B buffer if 1 */
#define   WAT_CTRL_NO_INC		2
#define WAT_GAMMA_CTRL		0x410c
#define   WAT_GAMMA_DISABLE		1	/* disables gamma cmap */
#define WAT_OVL_CTRL		0x430c		/* controls overlay */

/* Colormap array; 1k entries of 4 bytes each */
#define CMAP			0x6000

struct	fgl_softc {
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
	unsigned int		 sc_video_mode;
	int			 sc_truecolor;		/* run X11 in 32bpp? */
};

struct cfdriver fgl_cd = {
	NULL, "fgl", DV_DULL
};

int	fgl_match(struct device *, void *, void *);
void	fgl_attach(struct device *, struct device *, void *);

const struct cfattach fgl_ca = {
	.ca_devsize = sizeof(struct fgl_softc),
	.ca_match = fgl_match,
	.ca_attach = fgl_attach
};

int	fgl_alloc_screen(void *, const struct wsscreen_descr *, void **,
	    int *, int *, uint32_t *);
void	fgl_burn_screen(void *, u_int, u_int);
void	fgl_free_screen(void *, void *);
int	fgl_ioctl(void *, u_long, caddr_t, int, struct proc *);
paddr_t fgl_mmap(void *, off_t, int);
int	fgl_show_screen(void *, void *, int, void (*)(void *, int, int),
	    void *);

const struct wsdisplay_accessops fgl_accessops = {
	.ioctl = fgl_ioctl,
	.mmap = fgl_mmap,
	.burn_screen = fgl_burn_screen,
	.alloc_screen = fgl_alloc_screen,
	.free_screen = fgl_free_screen,
	.show_screen = fgl_show_screen
};

int	fgl_putcmap(struct fgl_softc *, struct wsdisplay_cmap *);
int	fgl_getcmap(struct fgl_softc *, struct wsdisplay_cmap *);
void	fgl_loadcmap(struct fgl_softc *, u_int, u_int);
void 	fgl_setup(struct fgl_softc *, int, u_int);

inline void fgl_write(struct sti_rom *rom, bus_addr_t reg, uint32_t val)
{
	val = le32toh(val);
	bus_space_write_4(rom->memt, rom->regh[2], reg, val);
}

inline uint32_t fgl_read(struct sti_rom *rom, bus_addr_t reg)
{
	uint32_t val = bus_space_read_4(rom->memt, rom->regh[2], reg);
	return htole32(val);
}

/*
 * wsdisplay accessops
 */

int
fgl_ioctl(void *v, u_long cmd, caddr_t data, int flag, struct proc *p)
{
	struct fgl_softc *sc = (struct fgl_softc *)v;
	struct wsdisplay_cmap *cm;
	struct wsdisplay_fbinfo *wdf;
	int mode;
	int ret;

	ret = 0;
	switch (cmd) {
	case WSDISPLAYIO_GETCMAP:
		cm = (struct wsdisplay_cmap *)data;
		ret = fgl_getcmap(sc, cm);
		break;
	case WSDISPLAYIO_GETSUPPORTEDDEPTH:
		if (sc->sc_truecolor)
			*(u_int *)data = WSDISPLAYIO_DEPTH_24_32;
		else
			*(u_int *)data = WSDISPLAYIO_DEPTH_8;
		break;
	case WSDISPLAYIO_GINFO:
		wdf = (struct wsdisplay_fbinfo *)data;
		wdf->height = sc->sc_ri.ri_height;
		wdf->width  = sc->sc_ri.ri_width;
		wdf->offset = 0;
		if (sc->sc_truecolor) {
			wdf->depth = 32;
			wdf->stride = sc->sc_ri.ri_stride * 4;
			wdf->cmsize = 0;
		} else {
			wdf->depth = 8;
			wdf->stride = sc->sc_ri.ri_stride;
			wdf->cmsize = 256;
		}
		break;
	case WSDISPLAYIO_GTYPE:
		*(u_int *)data = WSDISPLAY_TYPE_STI;
		break;
	case WSDISPLAYIO_LINEBYTES:
		if (sc->sc_truecolor)
			*(u_int *)data = sc->sc_ri.ri_stride * 4;
		else
			*(u_int *)data = sc->sc_ri.ri_stride;
		break;
	case WSDISPLAYIO_PUTCMAP:
		cm = (struct wsdisplay_cmap *)data;
		ret = fgl_putcmap(sc, cm);
		if (ret == 0)
			fgl_loadcmap(sc, cm->index, cm->count);
		break;
	case WSDISPLAYIO_SMODE:
		mode = *(u_int *)data;
		if (mode != sc->sc_wsmode) {
			switch (mode) {
			case WSDISPLAYIO_MODE_EMUL:
				sc->sc_wsmode = mode;
				fgl_setup(sc, 0, 8);
				break;
			case WSDISPLAYIO_MODE_DUMBFB:
				sc->sc_wsmode = mode;
				if (sc->sc_truecolor)
					fgl_setup(sc, 0, 32);
				else
					fgl_setup(sc, 0, 8);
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
fgl_mmap(void *v, off_t offset, int prot)
{
	struct fgl_softc *sc = (struct fgl_softc *)v;
	struct sti_rom *rom = sc->sc_rom;
	paddr_t pa;

	if ((offset & PAGE_MASK) != 0)
		return -1;

	if (offset < 0 || offset >= rom->sizes[1 /* frame buffer */])
		return -1;

	pa = (paddr_t)rom->regions[1] + offset;	/* XXX bus_space_mmap */

	return pa;
}

void
fgl_burn_screen(void *v, u_int on, u_int flags)
{
	struct fgl_softc *sc = (struct fgl_softc *)v;
	struct sti_rom *rom = sc->sc_rom;
	uint32_t sctl, dctl;

	sctl = fgl_read(rom, SYNC_CTL);
	dctl = fgl_read(rom, DISP_CTL);
	if (on) {
		sctl &= ~(SYNC_CTL_SYNC_OFF | SYNC_CTL_HSYNC_OFF |
		    SYNC_CTL_VSYNC_OFF);
		dctl &= ~DISP_CTL_OFF;
	} else {
		sctl |= SYNC_CTL_SYNC_OFF | SYNC_CTL_HSYNC_OFF;
		if (flags & WSDISPLAY_BURN_VBLANK)
			sctl |= SYNC_CTL_VSYNC_OFF;
		dctl |= DISP_CTL_OFF;
	}
	fgl_write(rom, SYNC_CTL, sctl);
	fgl_write(rom, DISP_CTL, dctl);
}

int
fgl_alloc_screen(void *v, const struct wsscreen_descr *type,
    void **emulcookiep, int *cxp, int *cyp, uint32_t *attrp)
{
	struct fgl_softc *sc = (struct fgl_softc *)v;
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
fgl_free_screen(void *v, void *emulcookie)
{
	struct rasops_info *ri = (struct rasops_info *)emulcookie;
	struct fgl_softc *sc = (struct fgl_softc *)ri->ri_hw;

	sc->sc_nscreens--;
}

int
fgl_show_screen(void *v, void *emulcookie, int waitok,
    void (*cb)(void *, int, int), void *cbarg)
{
#if 0
	struct rasops_info *ri = (struct rasops_info *)emulcookie;
	struct fgl_softc *sc = (struct fgl_softc *)ri->ri_hw;
#endif

	return 0;
}

int
fgl_putcmap(struct fgl_softc *sc, struct wsdisplay_cmap *cm)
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
fgl_getcmap(struct fgl_softc *sc, struct wsdisplay_cmap *cm)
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
fgl_loadcmap(struct fgl_softc *sc, u_int index, u_int count)
{
	struct sti_rom *rom = sc->sc_rom;
	uint8_t *r, *g, *b;
	bus_addr_t cmapaddr;
	uint32_t cmapdata;

	r = sc->sc_cmap + index;
	g = r + 256;
	b = g + 256;
	cmapaddr = CMAP + index * 4;
	while (count-- != 0) {
		cmapdata = ((uint32_t)*r << 16) | ((uint32_t)*g << 8) | *b;
		fgl_write(rom, cmapaddr, cmapdata);
		r++;
		g++;
		b++;
		cmapaddr += 4;
	}
}

/*
 * Video mode constants.
 * As we don't know where to get EDID information so as to pick the best mode
 * for the monitor, we get to choose. Ideally we want at least a 1280x1024
 * mode, but until a way to speed-up console scrolling is found, stick to
 * 1024x768.
 */

struct fgl_video_mode {
	int width;
	int height;
	int hsync_start;
	int hsync_end;
	int htotal;
	int vsync_start;
	int vsync_end;
	int vtotal;

	int pll_c_or;
	int pll_m;	/* from mdivtab[] in Linux gxt4500.c */
	int pll_n;	/* from ndivtab[] in Linux gxt4500.c */
	int pll_pd1;
	int pll_pd2;

	int pixel_clock;
};

#define	FGL_REF_CLOCK	40000

static const struct fgl_video_mode fgl_modes[] = {
	/* This comes from the
   M("1024x768x60",1024,768,65000,1048,1184,1344,771,777,806,HN|VN),
	   entry in sys/dev/videomode/videomode.c */
	{ 1024, 768, 1048, 1184, 1344, 771, 777, 806,
	  /* 65000 kHz clock -> 15384.6 picoseconds */
	  /* -> PLL M=5, N=78, PD1=3, PD2=2 */
	  0x76, 0x28, 0xaf, 3, 2,
	  (FGL_REF_CLOCK * 5 * 3 * 2 / 78) },
	/* This comes from the
   M("1280x1024x60",1280,1024,108000,1328,1440,1688,1025,1028,1066,HP|VP),
	   entry in sys/dev/videomode/videomode.c */
	{ 1280, 1024, 1328, 1440, 1688, 1025, 1028, 1066,
	  /* 108000 kHz clock -> 9259.3 picoseconds */
	  /* -> PLL M=5, N=86, PD1=2, PD2=2 */
	  0x76, 0x28, 0xa4, 2, 2,
	  (FGL_REF_CLOCK * 5 * 2 * 2 / 86) }
};

void
fgl_setup(struct fgl_softc *sc, int firsttime, u_int depth)
{
	struct sti_rom *rom = sc->sc_rom;
	const struct fgl_video_mode *mode = fgl_modes + sc->sc_video_mode;
	uint32_t dtg_ctl, dfa_ctl, sync_ctl;
	unsigned int tiles, i;

	/*
	 * The first time we are here, setup the video mode, replacing the
	 * horrible 640x400 VGA-like the STI rom sets up in.
	 */
	if (firsttime) {
		/* disable display timing generator */
		dtg_ctl = fgl_read(rom, DTG_CONTROL);
		dtg_ctl &= ~(DTG_CTL_ENABLE | DTG_CTL_SCREEN_REFRESH);
		fgl_write(rom, DTG_CONTROL, dtg_ctl);

		/* update PLL registers */
		fgl_write(rom, PLL_C,
		    (fgl_read(rom, PLL_C) & ~0x7f) | mode->pll_c_or);
		fgl_write(rom, PLL_M, mode->pll_m);
		fgl_write(rom, PLL_N, mode->pll_n);
		fgl_write(rom, PLL_POSTDIV,
		    ((8 - mode->pll_pd1) << 3) | (8 - mode->pll_pd2));
		delay(20000);

		/* disable hardware cursor */
		fgl_write(rom, CURSOR_MODE, 0);

		/* reset raster engine */
		fgl_write(rom, CTRL_REG0,
		    CR0_RASTER_RESET | (CR0_RASTER_RESET << 16));
		delay(10);
		fgl_write(rom, CTRL_REG0, CR0_RASTER_RESET << 16);

		/* set display timing generator parameters */
		fgl_write(rom, DTG_HORIZ_EXTENT, mode->htotal - 1);
		fgl_write(rom, DTG_HORIZ_DISPLAY, mode->width - 1);
		fgl_write(rom, DTG_HSYNC_START, mode->hsync_start - 1);
		fgl_write(rom, DTG_HSYNC_END, mode->hsync_end - 1);
		fgl_write(rom, DTG_HSYNC_END_COMP, mode->hsync_end - 1);
		fgl_write(rom, DTG_VERT_EXTENT, mode->vtotal - 1);
		fgl_write(rom, DTG_VERT_DISPLAY, mode->height - 1);
		fgl_write(rom, DTG_VSYNC_START, mode->vsync_start - 1);
		fgl_write(rom, DTG_VSYNC_END, mode->vsync_end -1);
		fgl_write(rom, DTG_VERT_SHORT, mode->htotal -
		     (3300000 / mode->pixel_clock) - 1);

		/* enable display timing generator */
		dtg_ctl |= DTG_CTL_ENABLE | DTG_CTL_SCREEN_REFRESH;
		fgl_write(rom, DTG_CONTROL, dtg_ctl);

		/* setup frame buffer size and tiles */
		tiles = (mode->width + 63) / 64;
		fgl_write(rom, FB_AB_CTRL,
		    FB_CTRL_TYPE | (tiles << FB_CTRL_WIDTH_SHIFT));
		fgl_write(rom, REFRESH_AB_CTRL,
		    FB_CTRL_TYPE | (tiles << FB_CTRL_WIDTH_SHIFT));
		fgl_write(rom, FB_CD_CTRL,
		    FB_CTRL_TYPE | (tiles << FB_CTRL_WIDTH_SHIFT));
		fgl_write(rom, REFRESH_CD_CTRL,
		    FB_CTRL_TYPE | (tiles << FB_CTRL_WIDTH_SHIFT));
		fgl_write(rom, REFRESH_START, 0);
		fgl_write(rom, REFRESH_SIZE, (mode->width << 16) | mode->height);

		fgl_burn_screen(sc, 1, 0);
	}

	/* setup pixel format and frame buffer access mode */
	dfa_ctl = DFA_FB_ENABLE |
	    (mode->width > 1024 ? DFA_FB_STRIDE_2k : DFA_FB_STRIDE_1k);
	dfa_ctl |= depth == 8 ? DFA_PIX_8BIT : DFA_PIX_24BIT;
	fgl_write(rom, DFA_FB_A, dfa_ctl);

	/* setup all windows to direct access */
	for (i = 0; i < 32; i++) {
		fgl_write(rom, WAT_FMT + (i << 4),
		    depth == 8 ? WAT_FMT_8BIT : WAT_FMT_24BIT);
		fgl_write(rom, WAT_CMAP_OFFSET + (i << 4), 0);
		fgl_write(rom, WAT_CTRL + (i << 4), 0);
		fgl_write(rom, WAT_GAMMA_CTRL + (i << 4), WAT_GAMMA_DISABLE);
	}

	/* make sure sync signals are enabled */
	sync_ctl = fgl_read(rom, SYNC_CTL);
	sync_ctl &= ~SYNC_CTL_SYNC_ON_RGB;	/* no sync on green */
	sync_ctl |= SYNC_CTL_HSYNC_INV | SYNC_CTL_VSYNC_INV;
	fgl_write(rom, SYNC_CTL, sync_ctl);

	if (depth == 8) {
		const uint8_t *cmap = rasops_cmap;
		uint8_t *r, *g, *b;

		r = sc->sc_cmap;
		g = r + 256;
		b = g + 256;
		for (i = 256; i != 0; i--) {
			*r++ = *cmap++;
			*g++ = *cmap++;
			*b++ = *cmap++;
		}

		fgl_loadcmap(sc, 0, 256);
	}
}

/*
 * autoconf
 */

int
fgl_match(struct device *parent, void *vcf, void *aux)
{
	struct sti_attach_args *saa = (struct sti_attach_args *)aux;

	switch (saa->rom->rom_dd.dd_grid[0]) {
	case STI_DD_FIREGL:
		/*
		 * We expect a PCI attachment here.
		 */
		if (saa->rom->rom_conf_read != NULL &&
		    saa->rom->rom_conf_write != NULL)
			return 10;
		/* FALLTHROUGH */
	default:
		break;
	}

	return 0;
}

void
fgl_attach(struct device *parent, struct device *self, void *aux)
{
	struct fgl_softc *sc = (struct fgl_softc *)self;
	struct sti_attach_args *saa = (struct sti_attach_args *)aux;
	struct sti_rom *rom = saa->rom;
	struct rasops_info *ri;
	struct wsemuldisplaydev_attach_args waa = {};
	pcireg_t endian2;
	int width, height;

	sc->sc_rom = saa->rom;

	/*
	 * This update of two PCI configuration registers is required to
	 * perform correct byte-swapping setup. It copies what the
	 * STI ROM does.
	 */
	(*rom->rom_conf_write)(rom->rom_conf_cookie, PCI_CFG_ENDIAN0,
	    0x00333303);
	endian2 =
	    (*rom->rom_conf_read)(rom->rom_conf_cookie, PCI_CFG_ENDIAN2);
	endian2 = (endian2 & ~0x04000000) | 0x08000000;
	(*rom->rom_conf_write)(rom->rom_conf_cookie, PCI_CFG_ENDIAN2,
	    endian2);

	sc->sc_wsmode = WSDISPLAYIO_MODE_EMUL;
	sc->sc_video_mode = 0;		/* 1024x768 */
	sc->sc_truecolor = 0;
	if (self->dv_cfdata->cf_flags & 1)
		sc->sc_video_mode = 1;	/* 1280x1024 */
	if (self->dv_cfdata->cf_flags & 2)
		sc->sc_truecolor = 1;

	fgl_setup(sc, 1, 8);

	width = fgl_modes[sc->sc_video_mode].width;
	height = fgl_modes[sc->sc_video_mode].height;

	ri = &sc->sc_ri;
	ri->ri_hw = sc;
	ri->ri_flg = RI_FULLCLEAR | RI_CLEAR | RI_CENTER;
	ri->ri_depth = 8;
	ri->ri_width = width;
	ri->ri_height = height;
	ri->ri_stride = ri->ri_width > 1024 ? 2048 : 1024;
	ri->ri_bits = (void *)rom->regions[1];

	rasops_init(ri, 160, 160);

	printf(": %dx%dx%d frame buffer\n",
	    width, height, sc->sc_truecolor ? 32 : 8);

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
	waa.accessops = &fgl_accessops;
	waa.accesscookie = sc;
	waa.defaultscreens = 0;
	config_found(self, &waa, wsemuldisplaydevprint);
}
