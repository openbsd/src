/*	$OpenBSD: summitfb.c,v 1.3 2026/12/08 16:04:44 miod Exp $	*/
/*	$NetBSD: summitfb.c,v 1.43 2026/07/12 10:16:36 macallan Exp $	*/
/*	$NetBSD: summitreg.h,v 1.21 2026/07/10 22:24:02 andvar Exp $	*/

/*
 * Copyright (c) 2024 Michael Lorenz
 * Copyright (c) 2000-2003 Michael Shalayeff
 * All rights reserved.
 *
 * Redistribution and use in source and binary forms, with or without
 * modification, are permitted provided that the following conditions
 * are met:
 * 1. Redistributions of source code must retain the above copyright
 *    notice, this list of conditions and the following disclaimer.
 * 2. Redistributions in binary form must reproduce the above copyright
 *    notice, this list of conditions and the following disclaimer in the
 *    documentation and/or other materials provided with the distribution.
 *
 * THIS SOFTWARE IS PROVIDED BY THE AUTHOR ``AS IS'' AND ANY EXPRESS OR
 * IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE IMPLIED WARRANTIES
 * OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE ARE DISCLAIMED.
 * IN NO EVENT SHALL THE AUTHOR OR HIS RELATIVES BE LIABLE FOR ANY DIRECT,
 * INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR CONSEQUENTIAL DAMAGES
 * (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR
 * SERVICES; LOSS OF MIND, USE, DATA, OR PROFITS; OR BUSINESS INTERRUPTION)
 * HOWEVER CAUSED AND ON ANY THEORY OF LIABILITY, WHETHER IN CONTRACT,
 * STRICT LIABILITY, OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING
 * IN ANY WAY OUT OF THE USE OF THIS SOFTWARE, EVEN IF ADVISED OF
 * THE POSSIBILITY OF SUCH DAMAGE.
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

/* HP Visualize FX 4 and related hardware, aka Summit */

/*
 * register values, found by disassembling the ROM
 * some found by Sven Schnelle
 * ( see https://patchwork.kernel.org/project/linux-parisc/patch/20211031204952.25678-2-svens@stackframe.org/ )
 * some by me
 */

#define VISFX_CONTROL		0x641000
	#define CONTROL_WFC	0x00000200	/* FIFO when 0, direct when 1 */
#define VISFX_FC		0x641040	/* Fault Control */
#define VISFX_STATUS		0x641400	/* zero when idle */
/*
 * about the FIFO register:
 * - on FX4, there are 0x800 FIFO slots, quite a lot
 * - based on observation, every register write seems to occupy *two* slots
 * - we need to write 0 to VISFX_CONTROL to enable FIFO pacing
 * - the FIFO is quite difficult to overrun but things like x11perf copywinwin
 *   will do it if we're not careful
 */
#define VISFX_FIFO		0x641440
#define VISFX_FOEU		0x920400	/* Fragment Operation Enable */
#define VISFX_FOE		0x920404	/* Fragment Operation Enable */
	#define FOE_TEXTURE	0x00000001
	#define FOE_SPECULAR	0x00000002
	#define FOE_DEPTHCUE	0x00000004
	#define FOE_ALPHATEST	0x00000008
	#define FOE_STENCIL	0x00000010
	#define FOE_Z_TEST	0x00000020
	#define FOE_BLEND_ROP	0x00000040	/* IBO is used */
	#define FOE_DITHER	0x00000080
#define VISFX_RBS		0x920860	/* STI writes 0xe4 into this on
						 * FX5, seems to be another
						 * byte swapper */
#define VISFX_IBO		0x921110	/* ROP in lowest nibble */
#define	    RopClr 	0x0
#define	    RopSrc 	0x3
#define	    RopInv 	0xc
#define	    RopSet 	0xf

#define VISFX_CBR		0x92111c	/* constant colour for blending */
#define VISFX_IAA0		0x921200	/* XLUT, 16 entries */
#define VISFX_IAA(n)		(0x921200 + ((n) << 2))
#define VISFX_OTR		0x921148	/* overlay transparency */

#define VISFX_FCDA		0x9211d8	/* FX5 zeroes this */
/*
 0x00010000 - some sort of mask
 0x00020000 and 0x00040000 - similar patterns, different colours
 */

#define B2_MBWB			0x921194
#define B2_MBWC			0x921198
#define B2_MBWD			0x92119c

#define VISFX_VRAM_WRITE_MODE	0xa00808
#define VISFX_VRAM_READ_MODE	0xa0080c
#define VISFX_PIXEL_MASK	0xa0082c
#define VISFX_FG_COLOUR		0xa0083c
#define VISFX_BG_COLOUR		0xa00844
#define VISFX_PLANE_MASK	0xa0084c
/* this controls what we see in the FB aperture */
#define VISFX_APERTURE_ACCESS	0xa00858
	#define VISFX_DEPTH_8	0x30
	#define VISFX_DEPTH_32	0x50
#define VISFX_RPH		0xa0085c	/* read prefetch hint */
	#define VISFX_RPH_RTL	0x80000000	/* right-to-left */
	#define VISFX_RPH_LTR	0x00000000	/* left-to-right */

#define B2_BMAP_DBA		0xa008a4

#define VISFX_READ_DATA		0xa41480

/*
 * HP calls these BINC writes on NGLE
 * basically, you set write mode, POE, IBO etc., poke your destination
 * coordinates into VISFX_VRAM_WRITE_DEST, then write pixels into a DATA_*
 * register, which will perform the programmed operation(s) and move the
 * destination coordinates
 */
#define VISFX_VRAM_WRITE_DATA_INCRX	0xa60000
#define VISFX_VRAM_WRITE_DATA_INCRY	0xa68000
#define VISFX_VRAM_WRITE_DEST		0xac1000

#define VISFX_TCR			0xac1024	/* throttle control */
#define VISFX_CLIP_TL		0xac1050	/* clipping rect, top/left */
#define VISFX_CLIP_WH		0xac1054	/* clipping rect, w/h */

#define VISFX_WRITE_MODE_PLAIN	0x02000000
#define VISFX_WRITE_MODE_EXPAND	0x050004c0
#define VISFX_WRITE_MODE_FILL	0x050008c0
#define VISFX_WRITE_MODE_TRANSPARENT	0x00000800	/* bg is transparent */
#define VISFX_WRITE_MODE_MASK		0x00000400	/* apply pixel mask */
/* 0x00000200 - some pattern */
/* looks like 0x000000c0 enables fg/bg colours to be applied */

#define VISFX_READ_MODE_COPY	0x02000400

#define OTC01	0x00000000	/* one pixel per 32bit write */
#define OTC04	0x02000000	/* 4 pixels per 32bit write */
#define OTC32	0x05000000	/* 32 pixels per 32bit write */
#define BIN8I	0x00000000	/* 8bit indexed */
#define BIN12I	0x00010000	/* 12bit indexed */
#define BIN332F	0x00040000	/* R3G3B2 */
#define BIN8F	0x00070000	/* ARGB8 */
#define BINapln	0x00110000	/* attribute plane */
#define BINhost	0x00300000	/* DMA to host */
#define BUFovl	0x00000000	/* 8bit overlay */
#define BUFBL	0x00008000	/* back/left */
#define BUFFL	0x00004000	/* front/left */
#define BUFBR	0x00002000	/* back/right */
#define BUFFR	0x00001000	/* front/right */

/* attribute table, this only selects depth and CFS */
#define IAA_8I		0x00000000	/* 8bit CI */
#define IAA_8F		0x00000070	/* RGB8 */
#define IAA_CFS0	0x00000000	/* CFS select */
#define IAA_CFS1	0x00000100	/* CFS 1 etc. */

/* overlay transparency register */
#define OTR_T	0x00010000	/* when set 0 is transparent, otherwise 0xff */
#define OTR_A	0x00000100	/* always transparent */
#define OTR_L1	0x00000002	/* transparency controlled by CFS17 */
#define OTR_L0	0x00000001	/* transparency controlled by CFS16 */

/*
 * for STI colour change mode:
 * set VISFX_FG_COLOUR, VISFX_BG_COLOUR
 * set VISFX_VRAM_READ_MODE 0x05000400
 * set VISFX_VRAM_WRITE_MODE 0x050000c0
 */

/* fill */
#define VISFX_START		0xb3c000
#define VISFX_SIZE		0xb3c808	/* start, FX4 uses 0xb3c908 */

/* copy */
#define VISFX_COPY_SRC		0xb3c010
#define VISFX_COPY_WH		0xb3c008
#define VISFX_COPY_DST		0xb3cc00
/*
 * looks like ORing 0x800 to the register address starts a command
 * - 0x800 - fill
 * - 0xc00 - copy
 * 0x100 and 0x200 seem to have functions as well, not sure what though
 * for example, the FX4 ROM uses 0xb3c908 to start a rectangle fill, but
 * it also works with 0xb3c808 and 0xb3ca08
 * same with copy, 0xc00 seems to be what matters, setting 0x100 or 0x200
 * doesn't seem to make a difference
 * 0x400 or 0x100 by themselves don't start a command either
 */

/*
 * alpha blending operations
 * source and destination blend functions are in 0xf0 and 0x0f
 * how they're combined is in 0x700
 */
#define IBO_ROP		0	/* ROP in lower 4 bit */
#define IBO_ADD		0x200
#define IBO_S_MINUS_D	0x400	/* source - dest */
#define IBO_D_MINUS_S	0x500	/* dest - source */
#define IBO_MIN		0x600
#define IBO_MAX		0x700

/*
 * here are the blend functions I identified
 * apparently the upper byte in 32bit mode is not implemented on FX2/4/6, and
 * neither is any blend mode that takes the colour value from CBR
 * so no blending with screen-to-screen blits, alpha will always read zero
 * the only ways to actually use alpha blending is with fills ( the alpha part
 * of the FG register is used ) and BINC writes, or when using constant alpha
 */
#define IBO_ZERO		0
#define IBO_ONE			1
#define IBO_SRC			4	/* src alpha */
#define IBO_ONE_MINUS_SRC	5	/* 1 - src alpha */
#define IBO_CBR			14	/* alpha from CBR */
#define IBO_ONE_MINUS_CBR	15	/* 1 - alpha from CBR */

/*
 * use unbuffered space for cursor registers
 * The _POS, _INDEX and _DATA registers work exactly like on HCRX
 */

#define VISFX_CURSOR_POS	0x400000
#define VISFX_CURSOR_ENABLE	0x80000000
#define VISFX_CURSOR_INDEX	0x400004
#define VISFX_CURSOR_DATA	0x400008
#define VISFX_CURSOR_FG		0x40000c
#define VISFX_CURSOR_BG		0x400010
#define VISFX_COLOR_MASK	0x800018
#define VISFX_COLOR_INDEX	0x800020
#define VISFX_COLOR_VALUE	0x800024
#define VISFX_FATTR		0x80003c	/* force attribute */
#define VISFX_MPC		0x80004c
	#define MPC_VIDEO_ON	0x0c
	#define MPC_VSYNC_OFF	0x02
	#define MPC_HSYNC_OFF	0x01
#define VISFX_CFS0		0x800100	/* colour function select */
#define VISFX_CFS(n)		(VISFX_CFS0 + ((n) << 2))
/*
 * 0 ... 6 for image planes, 7 or bypass, 16 and 17 for overlay
 * these are selected by IAA* or FATTR registers
 */
#define CFS_CR		0x80	/* enable color recovery */
#define CFS_332		0x00	/* R3G3B2 */
#define CFS_8I	 	0x40	/* 8bit indexed */
#define CFS_8F		0x70	/* ARGB8 */
#define CFS_LUT0	0x00	/* use LUT 0 */
#define CFS_LUT1	0x01	/* LUT 1 etc. */
#define CFS_BYPASS	0x07	/* bypass LUT */

/* FX5 byte swapping stuff */
#define B2_DMA_BSCFB	0xaa0408	/* byte swapping on buffered FB reads */
#define UB_DMA_UBSCFB	0x6a0c08	/* byte swapping on unbuffered FB reads */
#define B2_PDU_BSCFB	0xa4303c	/* byte swapping on buffered FB writes */
#define UB_PDU_UBSCFB	0x64303c	/* byte swapping on unbuffered FB writes */
#define B2_MFU_BSCTD	0xb08044	/* byte swapping on TD registers */
#define B2_MFU_BSCCTL	0xb08048	/* byte swapping on TD pair registers */
#define B2_DMA_BSCBLK	0xaa0600	/* blanket swapper, 0x01 enables swapping */
#define B2_DMA_BSCSAV	0xaa0640	/* blanket swapper with enable bits */

#define SWAP_0123	0x1b1b1b1b	/* 0b00.01.10.11 -> 0x1b */
#define SWAP_3210	0xe4e4e4e4	/* 0b11.10.01.00 -> 0xe4 */

struct	summitfb_softc {
	struct device		 sc_dev;

	struct sti_rom		*sc_rom;

	struct rasops_info	 sc_ri;

	/* wsdisplay information */
	int			 sc_nscreens;
	u_int			 sc_wsmode;
	struct	wsscreen_descr	 sc_wsd;
	struct	wsscreen_descr	*sc_scrlist[1];
	struct	wsscreen_list	 sc_screenlist;

	int sc_fbwidth, sc_fbheight;
	int sc_is_lego;

	uint8_t sc_cmap_red[256];
	uint8_t sc_cmap_green[256];
	uint8_t sc_cmap_blue[256];

	uint32_t sc_write_mode, sc_read_mode;
	int sc_video_on;
};

struct cfdriver summitfb_cd = {
	NULL, "summitfb", DV_DULL
};

int	summitfb_match(struct device *, void *, void *);
void	summitfb_attach(struct device *, struct device *, void *);

const struct cfattach summitfb_ca = {
	.ca_devsize = sizeof(struct summitfb_softc),
	.ca_match = summitfb_match,
	.ca_attach = summitfb_attach
};

int	summitfb_copycols(void *, int, int, int, int);
int	summitfb_copyrows(void *, int, int, int);
int	summitfb_erasecols(void *, int, int, int, uint32_t);
int	summitfb_eraserows(void *, int, int, uint32_t);
int	summitfb_putchar(void *, int, int, u_int, uint32_t);
int	summitfb_do_cursor(struct rasops_info *);

int	summitfb_alloc_screen(void *, const struct wsscreen_descr *, void **,
	    int *, int *, uint32_t *);
void	summitfb_free_screen(void *, void *);
int	summitfb_ioctl(void *, u_long, caddr_t, int, struct proc *);
paddr_t summitfb_mmap(void *, off_t, int);
void	summitfb_set_video(void *, u_int, u_int);
int	summitfb_show_screen(void *, void *, int, void (*)(void *, int, int),
	    void *);

const struct wsdisplay_accessops summitfb_accessops = {
	.ioctl = summitfb_ioctl,
	.mmap = summitfb_mmap,
	.burn_screen = summitfb_set_video,
	.alloc_screen = summitfb_alloc_screen,
	.free_screen = summitfb_free_screen,
	.show_screen = summitfb_show_screen
};

int	summitfb_putcmap(struct summitfb_softc *, struct wsdisplay_cmap *);
int	summitfb_getcmap(struct summitfb_softc *, struct wsdisplay_cmap *);

void 	summitfb_setup(struct summitfb_softc *);
void	summitfb_restore_palette(struct summitfb_softc *);
inline int summitfb_putpalreg(struct sti_rom *, uint8_t, uint8_t, uint8_t,
	    uint8_t);

void	summitfb_setup_fb(struct summitfb_softc *);
void 	summitfb_clearfb(struct summitfb_softc *);
void	summitfb_rectfill(struct summitfb_softc *, int, int, int, int,
	    uint32_t);
void	summitfb_rectinvert(struct summitfb_softc *, int, int, int, int);
void	summitfb_bitblt(struct summitfb_softc *, int, int, int, int, int, int,
	    int);

inline void summitfb_wait(struct sti_rom *);
inline void summitfb_wait_fifo(struct sti_rom *, uint32_t);

/*
 * low-level hardware ops
 */

inline uint32_t
summitfb_read4(struct sti_rom *rom, uint32_t offset)
{
	bus_space_tag_t memt = rom->memt;
	bus_space_handle_t memh = rom->regh[2];
	uint32_t val;

	val = bus_space_read_4(memt, memh, offset - 0x400000);
	return htole32(val);
}

inline void
summitfb_write4(struct sti_rom *rom, uint32_t offset, uint32_t val)
{
	bus_space_tag_t memt = rom->memt;
	bus_space_handle_t memh = rom->regh[2];

	val = le32toh(val);
	bus_space_write_4(memt, memh, offset - 0x400000, val);
}

inline void
summitfb_wait(struct sti_rom *rom)
{
	while (summitfb_read4(rom, VISFX_STATUS) != 0)
		continue;
}

inline void
summitfb_wait_fifo(struct sti_rom *rom, uint32_t slots)
{
	uint32_t reg;

	do {
		reg = summitfb_read4(rom, VISFX_FIFO);
	} while (reg < slots);
}

inline void
summitfb_write_mode(struct summitfb_softc *sc, uint32_t mode)
{
	struct sti_rom *rom = sc->sc_rom;

	if (sc->sc_write_mode == mode)
		return;
	summitfb_wait(rom);
	summitfb_write4(rom, VISFX_VRAM_WRITE_MODE, mode);
	sc->sc_write_mode = mode;
}

inline void
summitfb_read_mode(struct summitfb_softc *sc, uint32_t mode)
{
	struct sti_rom *rom = sc->sc_rom;

	if (sc->sc_read_mode == mode)
		return;
	summitfb_wait(rom);
	summitfb_write4(rom, VISFX_VRAM_READ_MODE, mode);
	sc->sc_read_mode = mode;
}

/*
 * wsdisplay accessops
 */

int
summitfb_ioctl(void *v, u_long cmd, caddr_t data, int flag, struct proc *p)
{
	struct summitfb_softc *sc = (struct summitfb_softc *)v;
	struct wsdisplay_cmap *cm;
	struct wsdisplay_fbinfo *wdf;
	int mode;
	int ret;

	ret = 0;
	switch (cmd) {
	case WSDISPLAYIO_GETCMAP:
		cm = (struct wsdisplay_cmap *)data;
		ret = summitfb_getcmap(sc, cm);
		break;
	case WSDISPLAYIO_GETSUPPORTEDDEPTH:
		if (sc->sc_is_lego)
			*(u_int *)data = WSDISPLAYIO_DEPTH_8;
		else
			*(u_int *)data = WSDISPLAYIO_DEPTH_24_32;
		break;
	case WSDISPLAYIO_GINFO:
		wdf = (struct wsdisplay_fbinfo *)data;
		wdf->height = sc->sc_ri.ri_height;
		wdf->width  = sc->sc_ri.ri_width;
		wdf->offset = 0;
		if (sc->sc_is_lego) {
			wdf->depth = 8;
			wdf->stride = sc->sc_fbwidth;
			wdf->cmsize = 256;
		} else {
			wdf->depth = 32;
			wdf->stride = sc->sc_fbwidth * 4;
			wdf->cmsize = 0;
		}
		break;
	case WSDISPLAYIO_GTYPE:
		*(u_int *)data = WSDISPLAY_TYPE_STI;
		break;
	case WSDISPLAYIO_LINEBYTES:
		if (sc->sc_is_lego)
			*(u_int *)data = sc->sc_fbwidth;
		else
			*(u_int *)data = sc->sc_fbwidth * 4;
		break;
	case WSDISPLAYIO_PUTCMAP:
		cm = (struct wsdisplay_cmap *)data;
		ret = summitfb_putcmap(sc, cm);
		break;
	case WSDISPLAYIO_SMODE:
		mode = *(u_int *)data;
		if (mode != sc->sc_wsmode) {
			switch (mode) {
			case WSDISPLAYIO_MODE_EMUL:
			case WSDISPLAYIO_MODE_DUMBFB:
				sc->sc_wsmode = mode;
				summitfb_setup_fb(sc);
				break;
			case WSDISPLAYIO_MODE_MAPPED:
			default:
				ret = EINVAL;
				break;
			}
			if (mode == WSDISPLAYIO_MODE_EMUL) {
				/* clear screen */
				summitfb_rectfill(sc, 0, 0, sc->sc_fbwidth,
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
summitfb_mmap(void *v, off_t offset, int prot)
{
	struct summitfb_softc *sc = (struct summitfb_softc *)v;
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
summitfb_set_video(void *v, u_int on, u_int flags)
{
	struct summitfb_softc *sc = (struct summitfb_softc *)v;
	struct sti_rom *rom = sc->sc_rom;

	if (sc->sc_video_on == on)
		return;

	sc->sc_video_on = on;

	summitfb_wait(rom);
	if (on)
		summitfb_write4(rom, VISFX_MPC, MPC_VIDEO_ON);
	else
		summitfb_write4(rom, VISFX_MPC, MPC_VSYNC_OFF | MPC_HSYNC_OFF);
}

int
summitfb_alloc_screen(void *v, const struct wsscreen_descr *type,
    void **emulcookiep, int *cxp, int *cyp, uint32_t *attrp)
{
	struct summitfb_softc *sc = (struct summitfb_softc *)v;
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
summitfb_free_screen(void *v, void *emulcookie)
{
	struct rasops_info *ri = (struct rasops_info *)emulcookie;
	struct summitfb_softc *sc = (struct summitfb_softc *)ri->ri_hw;

	sc->sc_nscreens--;
}

int
summitfb_show_screen(void *v, void *emulcookie, int waitok,
    void (*cb)(void *, int, int), void *cbarg)
{
#if 0
	struct rasops_info *ri = (struct rasops_info *)emulcookie;
	struct summitfb_softc *sc = (struct summitfb_softc *)ri->ri_hw;
#endif

	return 0;
}

/*
 * accelerated rasops routines
 */

int
summitfb_putchar(void *emulcookie, int row, int col, u_int uc, uint32_t attr)
{
	struct rasops_info *ri = (struct rasops_info *)emulcookie;
	struct wsdisplay_font *font = ri->ri_font;
	struct summitfb_softc *sc = (struct summitfb_softc *)ri->ri_hw;
	struct sti_rom *rom = sc->sc_rom;
	uint8_t *data;
	int i, x, y, wi, he;
	int fg, bg, ul;
	uint32_t mask;

	wi = font->fontwidth;
	he = font->fontheight;
	x = ri->ri_xorigin + col * wi;
	y = ri->ri_yorigin + row * he;
	ri->ri_ops.unpack_attr(emulcookie, attr, &fg, &bg, &ul);

	/* if we're drawing a space we're done here */
	if (uc == ' ') {
		summitfb_rectfill(sc, x, y, wi, he, ri->ri_devcmap[bg]);
		if (ul) {
			summitfb_rectfill(sc, x, y + he - 1, wi, 1,
			    ri->ri_devcmap[fg]);
		}
		return 0;
	}

	summitfb_write_mode(sc, VISFX_WRITE_MODE_EXPAND);
	summitfb_wait_fifo(rom, 12);
	summitfb_write4(rom, VISFX_IBO, RopSrc);
	summitfb_write4(rom, VISFX_FG_COLOUR, ri->ri_devcmap[fg]);
	summitfb_write4(rom, VISFX_BG_COLOUR, ri->ri_devcmap[bg]);
	mask = 0xffffffffU << (32 - wi);
	summitfb_write4(rom, VISFX_PIXEL_MASK, mask);
	/* not a tpyo, coordinates *are* backwards for this register */
	summitfb_write4(rom, VISFX_VRAM_WRITE_DEST, (y << 16) | x);

	data = (uint8_t *)font->data +
	    (uc - font->firstchar) * ri->ri_fontscale;
	if (font->stride == 1) {
		uint8_t *data8 = data;
		for (i = 0; i < he; i++) {
			mask = *data8;
			summitfb_write4(rom, VISFX_VRAM_WRITE_DATA_INCRY,
			    mask << 24);
			data8++;
		}
	} else {
		uint16_t *data16 = (uint16_t *)data;
		for (i = 0; i < he; i++) {
			mask = *data16;
			summitfb_write4(rom, VISFX_VRAM_WRITE_DATA_INCRY,
			    mask << 16);
			data16++;
		}
	}
	if (ul) {
		summitfb_wait_fifo(rom, 2);
		summitfb_write4(rom, VISFX_VRAM_WRITE_DEST,
		    ((y + he - 1) << 16) | x);
		summitfb_write4(rom, VISFX_VRAM_WRITE_DATA_INCRY,
		    0xffffffff << (32 - wi));
	}

	return 0;
}

int
summitfb_copycols(void *emulcookie, int row, int srccol, int dstcol, int ncols)
{
	struct rasops_info *ri = (struct rasops_info *)emulcookie;
	struct wsdisplay_font *font = ri->ri_font;
	struct summitfb_softc *sc = (struct summitfb_softc *)ri->ri_hw;
	int32_t xs, xd, y, width, height;

	xs = ri->ri_xorigin + font->fontwidth * srccol;
	xd = ri->ri_xorigin + font->fontwidth * dstcol;
	y = ri->ri_yorigin + font->fontheight * row;
	width = font->fontwidth * ncols;
	height = font->fontheight;
	summitfb_bitblt(sc, xs, y, xd, y, width, height, RopSrc);

	return 0;
}

int
summitfb_erasecols(void *emulcookie, int row, int startcol, int ncols,
    uint32_t attr)
{
	struct rasops_info *ri = (struct rasops_info *)emulcookie;
	struct wsdisplay_font *font = ri->ri_font;
	struct summitfb_softc *sc = (struct summitfb_softc *)ri->ri_hw;
	int32_t x, y, width, height, fg, bg;

	x = ri->ri_xorigin + font->fontwidth * startcol;
	y = ri->ri_yorigin + font->fontheight * row;
	width = font->fontwidth * ncols;
	height = font->fontheight;
	ri->ri_ops.unpack_attr(emulcookie, attr, &fg, &bg, NULL);
	summitfb_rectfill(sc, x, y, width, height, ri->ri_devcmap[bg]);

	return 0;
}

int
summitfb_copyrows(void *emulcookie, int srcrow, int dstrow, int nrows)
{
	struct rasops_info *ri = (struct rasops_info *)emulcookie;
	struct wsdisplay_font *font = ri->ri_font;
	struct summitfb_softc *sc = (struct summitfb_softc *)ri->ri_hw;
	int32_t x, ys, yd, width, height;

	x = ri->ri_xorigin;
	ys = ri->ri_yorigin + font->fontheight * srcrow;
	yd = ri->ri_yorigin + font->fontheight * dstrow;
	width = ri->ri_emuwidth;
	height = font->fontheight * nrows;
	summitfb_bitblt(sc, x, ys, x, yd, width, height, RopSrc);

	return 0;
}

int
summitfb_eraserows(void *emulcookie, int srcrow, int nrows, uint32_t attr)
{
	struct rasops_info *ri = (struct rasops_info *)emulcookie;
	struct wsdisplay_font *font = ri->ri_font;
	struct summitfb_softc *sc = (struct summitfb_softc *)ri->ri_hw;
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
	summitfb_rectfill(sc, x, y, width, height, ri->ri_devcmap[bg]);

	return 0;
}

int
summitfb_do_cursor(struct rasops_info *ri)
{
	struct summitfb_softc *sc = (struct summitfb_softc *)ri->ri_hw;
	struct wsdisplay_font *font = ri->ri_font;
	int x, y, wi, he;

	wi = font->fontwidth;
	he = font->fontheight;
	x = ri->ri_ccol * wi + ri->ri_xorigin;
	y = ri->ri_crow * he + ri->ri_yorigin;
	summitfb_rectinvert(sc, x, y, wi, he);

	return 0;
}

/*
 * hardware ops
 */

void
summitfb_setup_fb(struct summitfb_softc *sc)
{
	struct sti_rom *rom = sc->sc_rom;

	summitfb_wait(rom);
	if (sc->sc_wsmode == WSDISPLAYIO_MODE_EMUL) {
		if (sc->sc_is_lego) {
			/* turn off swapping */
			summitfb_write4(rom, B2_DMA_BSCFB, SWAP_0123);
			summitfb_write4(rom, B2_PDU_BSCFB, SWAP_0123);
		}
		summitfb_write_mode(sc, VISFX_WRITE_MODE_PLAIN);
		summitfb_read_mode(sc, VISFX_WRITE_MODE_PLAIN);
		summitfb_write4(rom, VISFX_APERTURE_ACCESS, VISFX_DEPTH_8);
		/* make overlay opaque */
		summitfb_write4(rom, VISFX_OTR, OTR_T | OTR_L1 | OTR_L0);
	} else {
		if (sc->sc_is_lego) {
			/* on FX5/10 we use the image planes in 8bit for now */
			summitfb_write_mode(sc, OTC04 | BIN8I | BUFFL);
			summitfb_read_mode(sc, OTC04 | BIN8I | BUFFL);
			summitfb_write4(rom, VISFX_APERTURE_ACCESS,
			    VISFX_DEPTH_8);
			/* turn off overlay */
			summitfb_write4(rom, VISFX_OTR, OTR_A);
			/* turn on swapping */
			summitfb_write4(rom, B2_DMA_BSCFB, SWAP_3210);
			summitfb_write4(rom, B2_PDU_BSCFB, SWAP_3210);
		} else {
			/*
			 * on FX2/4/6 turn off the overlay and expose the
			 * 24bit framebuffer
			 */
			summitfb_write_mode(sc, OTC01 | BIN8F | BUFFL);
			summitfb_read_mode(sc, OTC01 | BIN8F | BUFFL);
			summitfb_write4(rom, VISFX_APERTURE_ACCESS,
			    VISFX_DEPTH_32);
			/* make overlay transparent */
			summitfb_write4(rom, VISFX_OTR, OTR_A);
		}
	}
	summitfb_write4(rom, VISFX_IBO, RopSrc);
	summitfb_restore_palette(sc);
}

void
summitfb_setup(struct summitfb_softc *sc)
{
	struct sti_rom *rom = sc->sc_rom;
	int i;

	sc->sc_video_on = 1;

	summitfb_wait(rom);
#if 1
	/* these control byte swapping */
	if (sc->sc_is_lego) {
		/* disable blanket swapper */
		summitfb_write4(rom, B2_DMA_BSCSAV, 0);
		summitfb_write4(rom, B2_DMA_BSCBLK, 0);
		/* no swapping for buffered access */
		summitfb_write4(rom, B2_DMA_BSCFB, SWAP_0123);
		summitfb_write4(rom, B2_PDU_BSCFB, SWAP_0123);
		/* no swapping for unbuffered */
		summitfb_write4(rom, UB_DMA_UBSCFB, SWAP_0123);
		summitfb_write4(rom, UB_PDU_UBSCFB, SWAP_0123);
		/* don't swap register accesses */
		summitfb_write4(rom, B2_MFU_BSCTD, SWAP_0123);
		summitfb_write4(rom, B2_MFU_BSCCTL, SWAP_0123);
		/*  */
		summitfb_write4(rom, VISFX_RBS, SWAP_3210);
	} else {
		summitfb_write4(rom, B2_MFU_BSCTD, 0x1b);
		summitfb_write4(rom, B2_MFU_BSCCTL, 0x1b);
		summitfb_write4(rom, 0x920860, 0xe4);	/* FBC_RBS */
	}

	summitfb_write4(rom, 0x921114, 0);	/* CPE, clip plane enable */
	summitfb_write4(rom, 0x9211d8, 0);	/* FCDA */

	summitfb_write4(rom, 0xa00818, 0);	/* WORG window origin */
	summitfb_write4(rom, 0xa0081c, 0);	/* FBS front buffer select*/
	summitfb_write4(rom, 0xa00850, 0);	/* MISC_CTL */
	summitfb_write4(rom, 0xa0086c, 0);	/* WCE window clipping enable */
#endif
	/* initialize drawing engine */
	summitfb_wait(rom);
	summitfb_write4(rom, VISFX_CONTROL, 0);	/* clear WFC */
	summitfb_write4(rom, VISFX_APERTURE_ACCESS, VISFX_DEPTH_8);
	summitfb_write4(rom, VISFX_PIXEL_MASK, 0xffffffff);
	summitfb_write4(rom, VISFX_PLANE_MASK, 0xffffffff);
	summitfb_write4(rom, VISFX_FOE, FOE_BLEND_ROP);
	summitfb_write4(rom, VISFX_IBO, RopSrc);
	summitfb_write_mode(sc, VISFX_WRITE_MODE_PLAIN);
	summitfb_read_mode(sc, OTC04 | BIN8I | BUFovl);
	summitfb_write4(rom, VISFX_CLIP_TL, 0);
	summitfb_write4(rom, VISFX_CLIP_WH,
	    (sc->sc_fbwidth << 16) | sc->sc_fbheight);
	/* turn off the cursor sprite */
	summitfb_write4(rom, VISFX_CURSOR_POS, 0);
	/* disable throttling by moving the throttle window way off screen */
	summitfb_write4(rom, VISFX_TCR, 0x10001000);

	/* make sure the overlay is opaque */
	summitfb_write4(rom, VISFX_OTR, OTR_T | OTR_L1 | OTR_L0);

	/* zero the attribute plane */
	summitfb_write_mode(sc, OTC32 | BINapln);
	summitfb_wait_fifo(rom, 12);
	summitfb_write4(rom, VISFX_PLANE_MASK, 0xff);
	summitfb_write4(rom, VISFX_IBO, RopSrc);
	summitfb_write4(rom, VISFX_FG_COLOUR, 0);
	summitfb_write4(rom, VISFX_START, 0);
	summitfb_write4(rom, VISFX_SIZE,
	    (sc->sc_fbwidth << 16) | sc->sc_fbheight);
	summitfb_wait(rom);
	summitfb_write4(rom, VISFX_PLANE_MASK, 0xffffffff);

	/*
	 * initialize XLUT, I mean attribute table
	 * set all to 24bit, CFS1
	 */
	if (!sc->sc_is_lego) {
		/*
		 * we don't know (yet) how any of this works on FX5/10, so only
		 * do it on FX2/4/6
		 */
		for (i = 0; i < 16; i++) {
			summitfb_write4(rom, VISFX_IAA(i), IAA_8F | IAA_CFS1);
			/* RGB8, no LUT */
			summitfb_write4(rom, VISFX_CFS(i), CFS_8F | CFS_BYPASS);
		}
		/* overlay is 8bit, uses LUT 0 */
		summitfb_write4(rom, VISFX_CFS(16), CFS_8I | CFS_LUT0);
		summitfb_write4(rom, VISFX_CFS(17), CFS_8I | CFS_LUT0);

		/* turn off force attr so the above takes effect */
		summitfb_write4(rom, VISFX_FATTR, 0);
	} else {
		summitfb_write4(rom, VISFX_CFS(1), CFS_8I | CFS_LUT1);
		summitfb_write4(rom, VISFX_FATTR, 0x91919191);
	}
	summitfb_setup_fb(sc);
}

int
summitfb_putcmap(struct summitfb_softc *sc, struct wsdisplay_cmap *cm)
{
	struct sti_rom *rom = sc->sc_rom;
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
		summitfb_putpalreg(rom, index, *r, *g, *b);
		index++;
		r++, g++, b++;
	}
	return 0;
}

int
summitfb_getcmap(struct summitfb_softc *sc, struct wsdisplay_cmap *cm)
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
summitfb_restore_palette(struct summitfb_softc *sc)
{
	struct sti_rom *rom = sc->sc_rom;
	const uint8_t *cmap = rasops_cmap;
	uint8_t *r, *g, *b;
	int i;

	if (sc->sc_wsmode == WSDISPLAYIO_MODE_EMUL || sc->sc_is_lego) {
		/* 8-bit rasops colormap */
		r = sc->sc_cmap_red;
		g = sc->sc_cmap_green;
		b = sc->sc_cmap_blue;
		for (i = 0; i < 256; i++) {
			*r++ = cmap[0];
			*g++ = cmap[1];
			*b++ = cmap[2];
			summitfb_putpalreg(rom, i, cmap[0], cmap[1], cmap[2]);
			cmap += 3;
		}
	} else {
		/* 32-bit ramp */
		for (i = 0; i < 256; i++)
			summitfb_putpalreg(rom, i, i, i, i);
	}
}

inline int
summitfb_putpalreg(struct sti_rom *rom, uint8_t idx, uint8_t r, uint8_t g,
    uint8_t b)
{
	summitfb_write4(rom, VISFX_COLOR_INDEX, idx);
	summitfb_write4(rom, VISFX_COLOR_VALUE, (r << 16) | (g << 8) | b);
	summitfb_write4(rom, VISFX_COLOR_MASK, 0xff);
	return 0;
}

void
summitfb_rectfill(struct summitfb_softc *sc, int x, int y, int wi, int he,
    uint32_t bg)
{
	struct sti_rom *rom = sc->sc_rom;

	summitfb_write_mode(sc, VISFX_WRITE_MODE_FILL);
	summitfb_wait_fifo(rom, 10);
	summitfb_write4(rom, VISFX_IBO, RopSrc);
	summitfb_write4(rom, VISFX_FG_COLOUR, bg);
	summitfb_write4(rom, VISFX_START, (x << 16) | y);
	summitfb_write4(rom, VISFX_SIZE, (wi << 16) | he);
}

void
summitfb_rectinvert(struct summitfb_softc *sc, int x, int y, int wi, int he)
{
	struct sti_rom *rom = sc->sc_rom;

	if (sc->sc_is_lego) {
		summitfb_read_mode(sc, OTC32 | VISFX_WRITE_MODE_MASK);
		summitfb_write_mode(sc, OTC32 | 0x80);
		summitfb_wait_fifo(rom, 10);
		summitfb_write4(rom, VISFX_IBO, 0x02000006);
		summitfb_write4(rom, VISFX_FG_COLOUR, 0xffffffff);
		summitfb_write4(rom, VISFX_START, (x << 16) | y);
		summitfb_write4(rom, VISFX_SIZE, (wi << 16) | he);
	} else
		summitfb_bitblt(sc, x, y, x, y, wi, he, RopInv);
}

void
summitfb_bitblt(struct summitfb_softc *sc, int xs, int ys, int xd, int yd,
    int wi, int he, int rop)
{
	struct sti_rom *rom = sc->sc_rom;

	summitfb_write_mode(sc, VISFX_WRITE_MODE_PLAIN);
	summitfb_read_mode(sc, VISFX_WRITE_MODE_PLAIN);
	summitfb_wait_fifo(rom, 10);
	summitfb_write4(rom, VISFX_IBO, rop);
	summitfb_write4(rom, VISFX_COPY_SRC, (xs << 16) | ys);
	summitfb_write4(rom, VISFX_COPY_WH, (wi << 16) | he);
	summitfb_write4(rom, VISFX_COPY_DST, (xd << 16) | yd);
}

/*
 * autoconf
 */

int
summitfb_match(struct device *parent, void *vcf, void *aux)
{
	struct sti_attach_args *saa = (struct sti_attach_args *)aux;

	switch (saa->rom->rom_dd.dd_grid[0]) {
	case STI_DD_LEGO:
	case STI_DD_SUMMIT:
		return 10;
	default:
		break;
	}

	return 0;
}

void
summitfb_attach(struct device *parent, struct device *self, void *aux)
{
	struct summitfb_softc *sc = (struct summitfb_softc *)self;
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
	printf(": %s, %dx%dx%d frame buffer",
	    inq.name, inq.fbwidth, inq.fbheight, inq.bppu);
	if (inq.fbwidth != inq.width || inq.fbheight != inq.height ||
	    inq.bppu != inq.bpp)
		printf(", %dx%dx%d display", inq.width, inq.height, inq.bpp);
	printf("\n");

	/*
	 * The frame buffer stride appears to be 2048, regardless of its
	 * resolution, but LEGO reports the same frame buffer size as the
	 * visible width and off-screen pixels are reported in inq.owidth
	 * and inq.oheight (SUMMIT correctly reports a 2048x2048 frame
	 * buffer memory).
	 */
	sc->sc_fbwidth = 2048;
	sc->sc_fbheight = inq.fbheight;	/* could be larger? */

	/* see if this is a FX2/4/6 or FX5/10 */
	sc->sc_is_lego = saa->rom->rom_dd.dd_grid[0] == STI_DD_LEGO;

	sc->sc_write_mode = sc->sc_read_mode = 0xffffffff;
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

	ri->ri_ops.copycols = summitfb_copycols;
	ri->ri_ops.copyrows = summitfb_copyrows;
	ri->ri_ops.erasecols = summitfb_erasecols;
	ri->ri_ops.eraserows = summitfb_eraserows;
	ri->ri_ops.putchar = summitfb_putchar;
	ri->ri_do_cursor = summitfb_do_cursor;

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

	summitfb_setup(sc);
	/*
	 * Clear screen now; we couldn't have rasops do it (passing RI_CLEAR),
	 * because we don't give it access to the frame buffer memory (ri_bits).
	 */
	summitfb_rectfill(sc, 0, 0, sc->sc_fbwidth, sc->sc_fbheight,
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
	waa.accessops = &summitfb_accessops;
	waa.accesscookie = sc;
	waa.defaultscreens = 0;
	config_found(self, &waa, wsemuldisplaydevprint);
}
