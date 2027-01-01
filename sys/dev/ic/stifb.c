/*	$OpenBSD: stifb.c,v 1.10 2027/01/01 10:20:13 miod Exp $	*/

/*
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
/*
 * TODO:
 *	call sti procs asynchronously;
 *	implement console scroll-back;
 *	X11 support on more models.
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

#include <dev/ic/stireg.h>
#include <dev/ic/stivar.h>

struct stifb_softc {
	struct device		 sc_dev;

	struct sti_rom		*sc_rom;

	int			 sc_bpp;

	struct sti_cfg		 sc_cfg;
	struct sti_ecfg		 sc_ecfg;

	struct sti_font		 sc_font;	/* font metrics */
	int			 sc_romfont;	/* using ROM font */
	struct sti_font		*sc_fontdata;	/* font data in memory */

	u_int8_t		 sc_rcmap[STI_NCMAP],
				 sc_gcmap[STI_NCMAP],
				 sc_bcmap[STI_NCMAP];

	bus_addr_t		 fbaddr;
	bus_size_t		 fblen;

	/* wsdisplay information */
	int			 sc_nscreens;
	u_int			 sc_wsmode;
	struct	wsscreen_descr	 sc_wsd;
	struct	wsscreen_descr	*sc_scrlist[1];
	struct	wsscreen_list	 sc_screenlist;

	/*
	 * Board-specific function data and pointers
	 */
	void			(*setupfb)(struct stifb_softc *);
	int			(*putcmap)(struct stifb_softc *, u_int, u_int);

	uint32_t		reg10_value;
	uint32_t		reg12_value;
	bus_addr_t		cmap_finish_register;
};

struct cfdriver stifb_cd = {
	NULL, "stifb", DV_DULL
};

int	stifb_match(struct device *, void *, void *);
void	stifb_attach(struct device *, struct device *, void *);

const struct cfattach stifb_ca = {
	.ca_devsize = sizeof(struct stifb_softc),
	.ca_match = stifb_match,
	.ca_attach = stifb_attach
};

int	stifb_pack_attr(void *, int, int, int, uint32_t *);
int	stifb_copycols(void *, int, int, int, int);
int	stifb_copyrows(void *, int, int, int);
int	stifb_cursor(void *, int, int, int);
int	stifb_erasecols(void *, int, int, int, uint32_t);
int	stifb_eraserows(void *, int, int, uint32_t);
int	stifb_mapchar(void *, int, u_int *);
int	stifb_putchar(void *, int, int, u_int, uint32_t);
void	stifb_unpack_attr(void *, uint32_t, int *, int *, int *);

struct wsdisplay_emulops stifb_emulops = {
	.cursor = stifb_cursor,
	.mapchar = stifb_mapchar,
	.putchar = stifb_putchar,
	.copycols = stifb_copycols,
	.erasecols = stifb_erasecols,
	.copyrows = stifb_copyrows,
	.eraserows = stifb_eraserows,
	.pack_attr = stifb_pack_attr,
	.unpack_attr = stifb_unpack_attr
};

int	stifb_alloc_screen(void *, const struct wsscreen_descr *, void **,
	    int *, int *, uint32_t *);
void	stifb_free_screen(void *, void *);
int	stifb_ioctl(void *, u_long, caddr_t, int, struct proc *);
paddr_t stifb_mmap(void *, off_t, int);
int	stifb_show_screen(void *, void *, int, void (*)(void *, int, int),
	    void *);

const struct wsdisplay_accessops stifb_accessops = {
	.ioctl = stifb_ioctl,
	.mmap = stifb_mmap,
	.alloc_screen = stifb_alloc_screen,
	.free_screen = stifb_free_screen,
	.show_screen = stifb_show_screen
};

enum stifb_bmove_funcs {
	bmf_clear, bmf_copy, bmf_invert, bmf_underline
};

void	stifb_bmove(struct sti_rom *, struct sti_cfg *, int, int, int, int, int,
	    int, enum stifb_bmove_funcs);
int	stifb_init(struct sti_rom *, struct sti_cfg *, int);
#define	STI_TEXTMODE	0x01
#define	STI_CLEARSCR	0x02
#define	STI_FBMODE	0x04
int	stifb_inqcfg(struct sti_rom *, struct sti_cfg *,
	    struct sti_inqconfout *);
int	stifb_setcment(struct sti_rom *, struct sti_cfg *, u_int, u_char,
	    u_char, u_char);

int	sti_code_setup(struct sti_rom *, bus_space_tag_t, bus_space_handle_t,
	    const char *);
int	stifb_fetchromfont(struct stifb_softc *, bus_space_handle_t,
	    struct sti_inqconfout *, u_int32_t, u_int, const char *);
int	stifb_setupfont(struct stifb_softc *, bus_space_handle_t,
	    struct sti_inqconfout *, u_int32_t, u_int, const char *);
int32_t	stifb_gvid(void *, uint32_t, uint32_t *);
int	stifb_screen_setup_internal(struct sti_rom *, struct sti_cfg *,
	    struct sti_ecfg *, struct sti_inqconfout *,
	    struct sti_einqconfout *);
int	stifb_screen_setup(struct stifb_softc *, bus_space_handle_t,
	    struct sti_inqconfout *, struct sti_einqconfout *, int,
	    const char *);

int	ngle_default_putcmap(struct stifb_softc *, u_int, u_int);

void	ngle_artist_setupfb(struct stifb_softc *);
void	ngle_elk_setupfb(struct stifb_softc *);
void	ngle_timber_setupfb(struct stifb_softc *);
int	ngle_putcmap(struct stifb_softc *, u_int, u_int);

/*
 * Helper macros to control whether the STI ROM is accessible on PCI
 * devices.
 */
#define	STI_ENABLE_ROM(rom) \
do { \
	if ((rom)->rom_enable != NULL) \
		(*(rom)->rom_enable)((rom)->rom_cookie); \
} while (0)
#define	STI_DISABLE_ROM(rom) \
do { \
	if ((rom)->rom_disable != NULL) \
		(*(rom)->rom_disable)((rom)->rom_cookie); \
} while (0)

/* Macros to read larger than 8 bit values from byte roms */
#define	parseshort(o) \
	((bus_space_read_1(memt, romh, (o) + 3) <<  8) | \
	 (bus_space_read_1(memt, romh, (o) + 7)))
#define	parseword(o) \
	((bus_space_read_1(memt, romh, (o) +  3) << 24) | \
	 (bus_space_read_1(memt, romh, (o) +  7) << 16) | \
	 (bus_space_read_1(memt, romh, (o) + 11) <<  8) | \
	 (bus_space_read_1(memt, romh, (o) + 15)))

int
sti_code_setup(struct sti_rom *rom, bus_space_tag_t memt,
    bus_space_handle_t romh, const char *devname)
{
	struct sti_dd *dd = &rom->rom_dd;
	vaddr_t va;
	paddr_t pa;
	size_t size;
	unsigned int i;

#ifdef STIDEBUG
	printf(": code=%x,%x,%x,%x,%x,%x,%x,%x,%x,%x,%x,%x,%x,%x,%x,%x\n%s",
	    dd->dd_pacode[0x0], dd->dd_pacode[0x1], dd->dd_pacode[0x2],
	    dd->dd_pacode[0x3], dd->dd_pacode[0x4], dd->dd_pacode[0x5],
	    dd->dd_pacode[0x6], dd->dd_pacode[0x7], dd->dd_pacode[0x8],
	    dd->dd_pacode[0x9], dd->dd_pacode[0xa], dd->dd_pacode[0xb],
	    dd->dd_pacode[0xc], dd->dd_pacode[0xd], dd->dd_pacode[0xe],
	    dd->dd_pacode[0xf], devname);
#endif

	/*
	 * Figure out how much bytes we need for the STI code.
	 * Note there could be fewer than STI_END entries pointer
	 * entries populated, especially on older devices.
	 */

	for (i = STI_END; dd->dd_pacode[i] == 0 && i > STI_BEGIN; i--)
		continue;
	size = dd->dd_pacode[i] - dd->dd_pacode[STI_BEGIN];
	if (rom->rom_devtype == STI_DEVTYPE1)
		size = (size + 3) / 4;
	if (size == 0) {
		printf(": no code for the requested platform\n");
		return (EINVAL);
	}

	if (rom->rom_copy != NULL) {
		rom->rom_code = rom->rom_copy + dd->dd_pacode[STI_BEGIN];
	} else {
		if (!(rom->rom_code = km_alloc(round_page(size), &kv_any,
		    &kp_zero, &kd_waitok))) {
			printf(": cannot allocate %zu bytes for code\n", size);
			return (ENOMEM);
		}
#ifdef STIDEBUG
		printf(": code=%p[%zx]\n", rom->rom_code, size);
#endif

		/*
		 * Copy code into memory.
		 */

		STI_ENABLE_ROM(rom);
		if (rom->rom_devtype == STI_DEVTYPE1) {
			uint8_t *p = (uint8_t *)rom->rom_code;
			uint32_t addr, eaddr;

			for (addr = dd->dd_pacode[STI_BEGIN],
			    eaddr = addr + size * 4; addr < eaddr; addr += 4) {
				*p++ =
				    bus_space_read_4(memt, romh, addr) & 0xff;
			}
		} else {	/* STI_DEVTYPE4 */
			bus_space_read_raw_region_4(memt, romh,
			    dd->dd_pacode[STI_BEGIN], (uint8_t *)rom->rom_code,
			    size);
		}
		STI_DISABLE_ROM(rom);
	}
	rom->rom_code_size = size;

	/*
	 * Remap the ROM code as executable.  This happens to be the
	 * only place in the OpenBSD kernel where we need to do this.
	 * Since the kernel (deliberately) doesn't provide a
	 * high-level interface to map kernel memory as executable we
	 * use low-level pmap calls for this.
	 */
	for (va = trunc_page((vaddr_t)rom->rom_code);
	     va < round_page((vaddr_t)rom->rom_code + size);
	     va += PAGE_SIZE) {
		pmap_extract(pmap_kernel(), va, &pa);
		pmap_kenter_pa(va, pa, PROT_READ | PROT_EXEC);
	}
	pmap_update(pmap_kernel());

	/*
	 * Setup code function pointers.
	 */

#define	O(i) \
	(dd->dd_pacode[(i)] == 0 ? 0 : \
	    (rom->rom_code + (dd->dd_pacode[(i)] - dd->dd_pacode[0]) / \
	      (rom->rom_devtype == STI_DEVTYPE1? 4 : 1)))

	rom->init	= (sti_init_t)O(STI_INIT_GRAPH);
	rom->unpmv	= (sti_unpmv_t)O(STI_FONT_UNPMV);
	rom->blkmv	= (sti_blkmv_t)O(STI_BLOCK_MOVE);
	rom->inqconf	= (sti_inqconf_t)O(STI_INQ_CONF);
	rom->scment	= (sti_scment_t)O(STI_SCM_ENT);

#undef	O

	/*
	 * Set colormap entry is not implemented until 8.04, so force
	 * a NULL pointer here.
	 */
	if (dd->dd_grrev < STI_REVISION(8,4)) {
		rom->scment = NULL;
	}

	if (dd->dd_grid[0] == STI_DD_FIREGL)
		rom->init_flags = STI_INITF_RESET;

	return (0);
}

/*
 * ``gvid'' callback routine.
 *
 * The FireGL-UX board is using this interface, and will revert to direct
 * PDC calls if no gvid callback is set.
 * Unfortunately, under OpenBSD it is not possible to invoke PDC directly
 * from its physical address once the MMU is turned on, and no documentation
 * for the gvid interface (or for the particular PDC_PCI subroutines used
 * by the FireGL-UX rom) has been found.
 */
int32_t
stifb_gvid(void *v, uint32_t cmd, uint32_t *params)
{
	struct sti_rom *rom = (struct sti_rom *)v;

	/* paranoia */
	if (cmd != 0x000c0003)
		return -1;

	switch (params[0]) {
	case 4:
		/* PCI configuration space read */
		if ((params[1] & 0x03) != 0)
			return -1;
		if (rom->rom_conf_read != NULL) {
			if (params[1] >= 0x100)
				return -1;
			params[2] = (*rom->rom_conf_read)(rom->rom_conf_cookie,
			    params[1]);
		} else {
			/*
			 * Legacy devices are expected to have the equivalent
			 * of the PCI configuration space in region #2.
			 */
			params[2] = bus_space_read_4(rom->memt, rom->regh[2],
			    params[1]);
		}
		return 0;
	case 5:
		/* PCI configuration space write */
		if ((params[1] & 0x03) != 0)
			return -1;
		if (rom->rom_conf_write != NULL) {
			if (params[1] >= 0x100)
				return -1;
			(*rom->rom_conf_write)(rom->rom_conf_cookie, params[1],
			    params[2]);
		} else {
			/*
			 * Legacy devices are expected to have the equivalent
			 * of the PCI configuration space in region #2.
			 */
			bus_space_write_4(rom->memt, rom->regh[2], params[1],
			    params[2]);
		}
		return 0;
	default:
		return -1;
	}
}

int
stifb_screen_setup_internal(struct sti_rom *rom,
    struct sti_cfg *cc, struct sti_ecfg *ecc,
    struct sti_inqconfout *inq, struct sti_einqconfout *einq)
{
	struct sti_dd *dd = &rom->rom_dd;
	int error;

	bzero(cc, sizeof (*cc));
	cc->ext_cfg = ecc;
	memcpy(cc->regions, rom->regions, sizeof(rom->regions));

	bzero(ecc, sizeof(*ecc));
	if (dd->dd_stimemreq) {
		ecc->addr =
		    malloc(dd->dd_stimemreq, M_DEVBUF, M_NOWAIT | M_ZERO);
		if (ecc->addr == NULL) {
			printf(": cannot allocate %d bytes for STI\n",
			    dd->dd_stimemreq);
			return (ENOMEM);
		}
	}
	if (dd->dd_ebussup & STI_EBUSSUPPORT_GVID) {
		ecc->future.g.gvid_cmd_arg = rom;
		ecc->future.g.gvid_cmd = (int32_t (*)(void *, ...))stifb_gvid;
	}

	if ((error = stifb_init(rom, cc, 0))) {
		printf(": can not initialize (%d)\n", error);
		goto fail;
	}

	bzero(inq, sizeof(*inq));
	bzero(einq, sizeof(*einq));
	inq->ext = einq;
	if ((error = stifb_inqcfg(rom, cc, inq))) {
		printf(": error %d inquiring config\n", error);
		goto fail;
	}

	/*
	 * Older (rev 8.02) boards report wrong offset values,
	 * similar to the displayable area size, at least in m68k mode.
	 * Attempt to detect this and adjust here.
	 */
	if (inq->owidth == inq->width && inq->oheight == inq->height) {
		inq->owidth = inq->fbwidth - inq->width;
		inq->oheight = inq->fbheight - inq->height;
	}

	return (0);

fail:
	free(ecc->addr, M_DEVBUF, dd->dd_stimemreq);
	ecc->addr = NULL;

	return (ENXIO);
}

int
stifb_screen_setup(struct stifb_softc *sc, bus_space_handle_t romh,
    struct sti_inqconfout *inq, struct sti_einqconfout *einq, int flags,
    const char *devname)
{
	struct sti_rom *rom = sc->sc_rom;
	bus_space_tag_t memt = rom->memt;
	struct sti_dd *dd = &rom->rom_dd;
	int error, i;
	u_int fontindex = 0;

	sc->fbaddr = rom->regions[1];
	sc->fblen = rom->sizes[1];

	if ((error = stifb_screen_setup_internal(rom,
	    &sc->sc_cfg, &sc->sc_ecfg, inq, einq)) != 0)
		return (error);

	/* update sc_cfg in case we had to rectify the geometry above */
	sc->sc_cfg.oscr_width = inq->owidth;
	sc->sc_cfg.oscr_height = inq->oheight;

	if ((error = stifb_init(rom, &sc->sc_cfg, STI_TEXTMODE | flags))) {
		printf(": can not initialize (%d)\n", error);
		goto fail;
	}
#ifdef STIDEBUG
	printf("%s: conf: bpp=%d planes=%d attr=%b\n"
	    "  crt=0x%x:0x%x:0x%x hw=0x%x:0x%x:0x%x\n%s",
	    devname, inq->bpp, inq->planes, inq->attributes, STI_INQCONF_BITS,
	    einq->crt_config[0], einq->crt_config[1], einq->crt_config[2],
	    einq->crt_hw[0], einq->crt_hw[1], einq->crt_hw[2], devname);
#endif

	/*
	 * Although sc->sc_ecfg.current_monitor is not filled by
	 * stifb_init() as expected, we can nevertheless walk the monitor
	 * list, if there is any, and if we find a mode matching our
	 * resolution, pick its font index.
	 */
	if (dd->dd_montbl != 0) {
		if (rom->rom_copy != NULL) {
			const struct sti_mon *mon = (const struct sti_mon *)
			    (rom->rom_copy + dd->dd_montbl);
			for (i = 0; i < dd->dd_nmon; i++, mon++) {
				if (mon->width == sc->sc_cfg.scr_width &&
				    mon->height == sc->sc_cfg.scr_height) {
					fontindex = mon->font;
					break;
				}
			}
		} else {
			STI_ENABLE_ROM(rom);
			for (i = 0; i < dd->dd_nmon; i++) {
				u_int offs = dd->dd_montbl + 8 * i;
				uint32_t m[2];
				sti_mon_t mon = (void *)m;
				if (rom->rom_devtype == STI_DEVTYPE1) {
					m[0] = parseword(4 * offs);
					m[1] = parseword(4 * (offs + 4));
				} else {
					bus_space_read_raw_region_4(memt, romh,
					    offs, (uint8_t *)mon, sizeof(*mon));
				}

				if (mon->width == sc->sc_cfg.scr_width &&
				    mon->height == sc->sc_cfg.scr_height) {
					fontindex = mon->font;
					break;
				}
			}
			STI_DISABLE_ROM(rom);
		}

#ifdef STIDEBUG
		printf(": font index: %d\n%s", fontindex, devname);
#endif
	}

	if ((error = stifb_setupfont(sc, romh, inq, dd->dd_fntaddr, fontindex,
	    devname)) != 0) {
		printf(": cannot fetch fonts (%d)\n", error);
		goto fail;
	}

	sc->sc_wsmode = WSDISPLAYIO_MODE_EMUL;

	/*
	 * setup screen descriptions:
	 *	figure number of fonts supported;
	 *	allocate wscons structures;
	 *	calculate dimensions.
	 */

	strlcpy(sc->sc_wsd.name, "std", sizeof(sc->sc_wsd.name));
	sc->sc_wsd.ncols = inq->width / sc->sc_font.width;
	sc->sc_wsd.nrows = inq->height / sc->sc_font.height;
	sc->sc_wsd.textops = &stifb_emulops;
	sc->sc_wsd.fontwidth = sc->sc_font.width;
	sc->sc_wsd.fontheight = sc->sc_font.height;
	sc->sc_wsd.capabilities = WSSCREEN_REVERSE;
	if (dd->dd_grid[0] != STI_DD_FIREGL)
		sc->sc_wsd.capabilities |= WSSCREEN_UNDERLINE;

	sc->sc_scrlist[0] = &sc->sc_wsd;
	sc->sc_screenlist.nscreens = 1;
	sc->sc_screenlist.screens =
	    (const struct wsscreen_descr **)sc->sc_scrlist;

#ifndef SMALL_KERNEL
	/*
	 * Decide which board-specific routines to use.
	 */

	switch (dd->dd_grid[0]) {
	case STI_DD_CRX:
		sc->setupfb = ngle_elk_setupfb;
		sc->putcmap = ngle_putcmap;

		sc->reg10_value = 0x13601000;
		if (sc->sc_bpp > 8)
			sc->reg12_value = NGLE_BUFF1_CMAP3;
		else
			sc->reg12_value = NGLE_BUFF1_CMAP0;
		sc->cmap_finish_register = NGLE_REG_1;
		break;

	case STI_DD_TIMBER:
		sc->setupfb = ngle_timber_setupfb;
		sc->putcmap = ngle_putcmap;

		sc->reg10_value = 0x13602000;
		sc->reg12_value = NGLE_BUFF1_CMAP0;
		sc->cmap_finish_register = NGLE_REG_1;
		break;

	case STI_DD_ARTIST:
		sc->setupfb = ngle_artist_setupfb;
		sc->putcmap = ngle_putcmap;

		sc->reg10_value = 0x13601000;
		sc->reg12_value = NGLE_ARTIST_CMAP0;
		sc->cmap_finish_register = NGLE_REG_26;
		break;

	case STI_DD_EG:
		sc->setupfb = ngle_artist_setupfb;
		sc->putcmap = ngle_putcmap;

		sc->reg10_value = 0x13601000;
		if (sc->sc_bpp > 8) {
			sc->reg12_value = NGLE_BUFF1_CMAP3;
			sc->cmap_finish_register = NGLE_REG_1;
		} else {
			sc->reg12_value = NGLE_ARTIST_CMAP0;
			sc->cmap_finish_register = NGLE_REG_26;
		}
		break;

	case STI_DD_GRX:
	case STI_DD_CRX24:
	case STI_DD_EVRX:
	case STI_DD_3X2V:
	case STI_DD_DUAL_CRX:
	case STI_DD_HCRX:
	case STI_DD_SUMMIT:
	case STI_DD_PINNACLE:
	case STI_DD_LEGO:
	case STI_DD_FIREGL:
	default:
		sc->setupfb = NULL;
		sc->putcmap =
		    rom->scment == NULL ? NULL : ngle_default_putcmap;
		break;
	}
#endif

	return (0);

fail:
	/* free resources */
	free(sc->sc_fontdata, M_DEVBUF, 0);
	sc->sc_fontdata = NULL;
	free(sc->sc_ecfg.addr, M_DEVBUF, dd->dd_stimemreq);
	sc->sc_ecfg.addr = NULL;

	return (ENXIO);
}

int
stifb_setupfont(struct stifb_softc *sc, bus_space_handle_t romh,
    struct sti_inqconfout *inq, u_int32_t baseaddr, u_int fontindex,
    const char *devname)
{
	struct sti_rom *rom = sc->sc_rom;
	struct sti_dd *dd = &rom->rom_dd;
	struct wsdisplay_font *font;
	int cookie = -1;
	int fontwidth;
	size_t fontsize;

	/*
	 * The FireGL STI ROM only exposes a VGA textmode. It does not make
	 * any sense to try to pick a different font, as the font data will
	 * be completely ignored.
	 */
	if (dd->dd_grid[0] != STI_DD_FIREGL) {
		/*
		 * Pick a font with the most appropriate size. This is roughly
		 * similar to the logic found in rasops_init(), but giving up
		 * in favor of the PROM font if we can't find a nice font.
		 */

		wsfont_init();
		if (inq->width >= 120 * 16)
			fontwidth = 16;
		else if (inq->width >= 80 * 12)
			fontwidth = 12;
		else
			fontwidth = 8;
		for (; fontwidth >= 8; fontwidth -= 4) {
			cookie = wsfont_find(NULL, fontwidth, 0, 0);
			if (cookie < 0)
				continue;
			if (wsfont_lock(cookie, &font, WSDISPLAY_FONTORDER_L2R,
			    WSDISPLAY_FONTORDER_L2R) < 0) {
				cookie = -1;
				continue;
			}
			if (font->encoding != WSDISPLAY_FONTENC_ISO) {
				wsfont_unlock(cookie);
				cookie = -1;
				continue;
			}
			break;
		}
	}

	/*
	 * If no wsfont found, fallback to the most suitable ROM font.
	 */
	if (cookie < 0) {
		return stifb_fetchromfont(sc, romh, inq, baseaddr, fontindex,
		    devname);
	}

	/*
	 * Allocate a copy of the font data, with a sti_font struct
	 * prepended, to match the ROM expectations.
	 */
	fontsize = font->stride * font->fontheight * font->numchars +
	    sizeof(struct sti_font);
	if (rom->rom_devtype == STI_DEVTYPE1)
		fontsize *= 4;
	sc->sc_fontdata = malloc(fontsize, M_DEVBUF, M_NOWAIT | M_ZERO);
	if (sc->sc_fontdata == NULL)
		return ENOMEM;

	sc->sc_font.first = font->firstchar;
	sc->sc_font.last = font->firstchar + font->numchars - 1;
	sc->sc_font.width = font->fontwidth;
	sc->sc_font.height = font->fontheight;
	/* put a valid font type in case ROM code checks its value */
	sc->sc_font.type = STI_FONT_HPROMAN8;
	sc->sc_font.bpc = font->stride * font->fontheight;
	sc->sc_font.uheight = 1;
	sc->sc_font.uoffset = font->fontheight - 1;
	memcpy(sc->sc_fontdata, &sc->sc_font, sizeof(struct sti_font));
	memcpy(sc->sc_fontdata + 1, font->data,
	    font->stride * font->fontheight * font->numchars);

	wsfont_unlock(cookie);

	/*
	 * If this is a byte ROM, stretch the font data to match
	 * its access pattern.
	 * This assumes the hardware we are running on is big-endian,
	 * which is so far the case of all hardware able to use STI
	 * devices with byte ROM.
	 */
	if (rom->rom_devtype == STI_DEVTYPE1) {
		uint32_t *to = (uint32_t *)sc->sc_fontdata;
		uint8_t *from = (uint8_t *)sc->sc_fontdata;
		fontsize /= 4;
		to += fontsize;
		from += fontsize;
		for (; fontsize != 0; fontsize--)
			*--to = *--from;
	}

	sc->sc_romfont = 0;
	return 0;
}

int
stifb_fetchromfont(struct stifb_softc *sc, bus_space_handle_t romh,
    struct sti_inqconfout *inq, u_int32_t baseaddr, u_int fontindex,
    const char *devname)
{
	struct sti_rom *rom = sc->sc_rom;
	bus_space_tag_t memt = rom->memt;
	struct sti_font *fp = &sc->sc_font;
	u_int32_t addr;
	int size;

	/*
	 * Get the first ROM font in memory
	 */

rescan:
	addr = baseaddr;
	do {
		if (rom->rom_copy != NULL) {
			memcpy(fp, rom->rom_copy + addr,
			    sizeof(struct sti_font));
		} else {
			STI_ENABLE_ROM(rom);
			if (rom->rom_devtype == STI_DEVTYPE1) {
				fp->first  = parseshort(addr + 0x00);
				fp->last   = parseshort(addr + 0x08);
				fp->width  = bus_space_read_1(memt, romh,
				    addr + 0x13);
				fp->height = bus_space_read_1(memt, romh,
				    addr + 0x17);
				fp->type   = bus_space_read_1(memt, romh,
				    addr + 0x1b);
				fp->bpc    = bus_space_read_1(memt, romh,
				    addr + 0x1f);
				fp->next   = parseword(addr + 0x20);
				fp->uheight= bus_space_read_1(memt, romh,
				    addr + 0x33);
				fp->uoffset= bus_space_read_1(memt, romh,
				    addr + 0x37);
			} else { /* STI_DEVTYPE4 */
				bus_space_read_raw_region_4(memt, romh, addr,
				    (u_int8_t *)fp, sizeof(struct sti_font));
			}
			STI_DISABLE_ROM(rom);
		}

#ifdef STIDEBUG
		printf(": font@%p: %d-%d, %dx%d, type %d, next %x\n%s",
		    (void *)addr, fp->first, fp->last, fp->width, fp->height,
		    fp->type, fp->next, devname);
#endif

		if (fontindex == 0) {
			if (rom->rom_copy != NULL) {
				sc->sc_fontdata =
				    (struct sti_font *)(rom->rom_copy + addr);
			} else {
				size = sizeof(struct sti_font) +
				    (fp->last - fp->first + 1) * fp->bpc;
				if (rom->rom_devtype == STI_DEVTYPE1)
					size *= 4;
				sc->sc_fontdata =
				    malloc(size, M_DEVBUF, M_NOWAIT);
				if (sc->sc_fontdata == NULL)
					return (ENOMEM);

				STI_ENABLE_ROM(rom);
				bus_space_read_raw_region_4(memt, romh, addr,
				    (u_int8_t *)sc->sc_fontdata, size);
				STI_DISABLE_ROM(rom);
			}
			break;
		}

		addr = baseaddr + fp->next;
		fontindex--;
	} while (fp->next != 0);

	/*
	 * If our font index was bogus, we did not find the expected font.
	 * In this case, pick the first one and be done with it.
	 */
	if (fp->next == 0 && sc->sc_fontdata == NULL) {
		fontindex = 0;
		goto rescan;
	}

	sc->sc_romfont = 1;
	return (0);
}

/*
 * Wrappers around STI code pointers
 */

int
stifb_init(struct sti_rom *rom, struct sti_cfg *cfg, int mode)
{
	struct {
		struct sti_initflags flags;
		struct sti_initin in;
		struct sti_einitin ein;
		struct sti_initout out;
	} a;

	bzero(&a, sizeof(a));

	a.flags.flags = STI_INITF_WAIT | STI_INITF_EBET;
	if (mode & STI_TEXTMODE) {
		a.flags.flags |= STI_INITF_TEXT /* | STI_INITF_PNTS */ |
		    STI_INITF_ICMT | STI_INITF_CMB;
		if (mode & STI_CLEARSCR)
			a.flags.flags |= STI_INITF_CLEAR;
	} else if (mode & STI_FBMODE) {
		a.flags.flags |= STI_INITF_NTEXT /* | STI_INITF_PTS */;
	} else {
		a.flags.flags |= rom->init_flags;
	}

	a.in.text_planes = 1;
	a.in.ext_in = &a.ein;
#ifdef STIDEBUG
	printf("stifb_init,%p(%x, %p, %p, %p)\n",
	    rom->init, a.flags.flags, &a.in, &a.out, cfg);
#endif
	(*rom->init)(&a.flags, &a.in, &a.out, cfg);
	if (a.out.text_planes != a.in.text_planes)
		return (-1);	/* not colliding with sti errno values */
	return (a.out.errno);
}

int
stifb_inqcfg(struct sti_rom *rom, struct sti_cfg *cfg,
    struct sti_inqconfout *out)
{
	struct {
		struct sti_inqconfflags flags;
		struct sti_inqconfin in;
	} a;

	bzero(&a, sizeof(a));

	a.flags.flags = STI_INQCONFF_WAIT;
	(*rom->inqconf)(&a.flags, &a.in, out, cfg);

	return out->errno;
}

void
stifb_bmove(struct sti_rom *rom, struct sti_cfg *cfg, int x1, int y1, int x2,
    int y2, int h, int w, enum stifb_bmove_funcs f)
{
	struct {
		struct sti_blkmvflags flags;
		struct sti_blkmvin in;
		struct sti_blkmvout out;
	} a;

	bzero(&a, sizeof(a));

	a.flags.flags = STI_BLKMVF_WAIT;
	switch (f) {
	case bmf_clear:
		a.flags.flags |= STI_BLKMVF_CLR;
		a.in.bg_colour = STI_COLOUR_BLACK;
		break;
	case bmf_underline:
		a.flags.flags |= STI_BLKMVF_CLR;
		a.in.bg_colour = STI_COLOUR_WHITE;
		break;
	case bmf_copy:
		a.in.fg_colour = STI_COLOUR_WHITE;
		a.in.bg_colour = STI_COLOUR_BLACK;
		break;
	case bmf_invert:
		a.flags.flags |= STI_BLKMVF_COLR;
		a.in.fg_colour = STI_COLOUR_BLACK;
		a.in.bg_colour = STI_COLOUR_WHITE;
		break;
	}
	a.in.srcx = x1;
	a.in.srcy = y1;
	a.in.dstx = x2;
	a.in.dsty = y2;
	a.in.height = h;
	a.in.width = w;

	(*rom->blkmv)(&a.flags, &a.in, &a.out, cfg);
#ifdef STIDEBUG
	if (a.out.errno)
		printf("sti_blkmv returned %d\n", a.out.errno);
#endif
}

int
stifb_setcment(struct sti_rom *rom, struct sti_cfg *cfg, u_int i, u_char r,
    u_char g, u_char b)
{
	struct {
		struct sti_scmentflags flags;
		struct sti_scmentin in;
		struct sti_scmentout out;
	} a;

	bzero(&a, sizeof(a));

	a.flags.flags = STI_SCMENTF_WAIT;
	a.in.entry = i;
	a.in.value = (r << 16) | (g << 8) | b;

	(*rom->scment)(&a.flags, &a.in, &a.out, cfg);
#ifdef STIDEBUG
	if (a.out.errno)
		printf("stifb_setcment(%d, %u, %u, %u): %d\n",
		    i, r, g, b, a.out.errno);
#endif

	return a.out.errno;
}

/*
 * wsdisplay accessops
 */

int
stifb_ioctl(void *v, u_long cmd, caddr_t data, int flag, struct proc *p)
{
	struct stifb_softc *sc = (struct stifb_softc *)v;
	struct wsdisplay_fbinfo *wdf;
	struct wsdisplay_cmap *cmapp;
	u_int mode, idx, count;
	int ret;

	ret = 0;
	switch (cmd) {
	case WSDISPLAYIO_SMODE:
		mode = *(u_int *)data;
		switch (mode) {
		case WSDISPLAYIO_MODE_EMUL:
			if (sc->sc_wsmode != WSDISPLAYIO_MODE_EMUL)
				ret = stifb_init(sc->sc_rom,
				    &sc->sc_cfg, STI_TEXTMODE);
			break;
		case WSDISPLAYIO_MODE_DUMBFB:
			if (sc->sc_wsmode != WSDISPLAYIO_MODE_DUMBFB) {
				if (sc->setupfb != NULL)
					sc->setupfb(sc);
				else
#if 0
					ret = stifb_init(sc->sc_rom,
					    &sc->sc_cfg, STI_FBMODE);
#else
					ret = EINVAL;
#endif
			}
			break;
		case WSDISPLAYIO_MODE_MAPPED:
			break;
		default:
			ret = EINVAL;
			break;
		}
		if (ret == 0)
			sc->sc_wsmode = mode;
		break;

	case WSDISPLAYIO_GTYPE:
		*(u_int *)data = WSDISPLAY_TYPE_STI;
		break;

	case WSDISPLAYIO_GINFO:
		wdf = (struct wsdisplay_fbinfo *)data;
		wdf->height = sc->sc_cfg.scr_height;
		wdf->width  = sc->sc_cfg.scr_width;
		wdf->depth  = sc->sc_bpp;
		if (sc->sc_bpp > 8)
			wdf->stride = sc->sc_cfg.fb_width * 4;
		else
			wdf->stride = sc->sc_cfg.fb_width;
		wdf->offset = 0;
		if (sc->putcmap == NULL || sc->sc_bpp > 8)
			wdf->cmsize = 0;
		else
			wdf->cmsize = STI_NCMAP;
		break;

	case WSDISPLAYIO_LINEBYTES:
		if (sc->sc_bpp > 8)
			*(u_int *)data = sc->sc_cfg.fb_width * 4;
		else
			*(u_int *)data = sc->sc_cfg.fb_width;
		break;

	case WSDISPLAYIO_GETSUPPORTEDDEPTH:
		if (sc->sc_bpp > 8)
			*(u_int *)data = WSDISPLAYIO_DEPTH_24_32;
		else
			*(u_int *)data = WSDISPLAYIO_DEPTH_8;
		break;

	case WSDISPLAYIO_GETCMAP:
		if (sc->putcmap == NULL || sc->sc_bpp > 8)
			return ENODEV;
		cmapp = (struct wsdisplay_cmap *)data;
		idx = cmapp->index;
		count = cmapp->count;
		if (idx >= STI_NCMAP || count > STI_NCMAP - idx)
			return EINVAL;
		if ((ret = copyout(&sc->sc_rcmap[idx], cmapp->red, count)))
			break;
		if ((ret = copyout(&sc->sc_gcmap[idx], cmapp->green, count)))
			break;
		if ((ret = copyout(&sc->sc_bcmap[idx], cmapp->blue, count)))
			break;
		break;

	case WSDISPLAYIO_PUTCMAP:
		if (sc->putcmap == NULL || sc->sc_bpp > 8)
			return ENODEV;
		cmapp = (struct wsdisplay_cmap *)data;
		idx = cmapp->index;
		count = cmapp->count;
		if (idx >= STI_NCMAP || count > STI_NCMAP - idx)
			return EINVAL;
		if ((ret = copyin(cmapp->red, &sc->sc_rcmap[idx], count)))
			break;
		if ((ret = copyin(cmapp->green, &sc->sc_gcmap[idx], count)))
			break;
		if ((ret = copyin(cmapp->blue, &sc->sc_bcmap[idx], count)))
			break;
		ret = sc->putcmap(sc, idx, count);
		break;

	case WSDISPLAYIO_SVIDEO:
	case WSDISPLAYIO_GVIDEO:
		break;

	default:
		return (-1);		/* not supported yet */
	}

	return (ret);
}

paddr_t
stifb_mmap(void *v, off_t offset, int prot)
{
	struct stifb_softc *sc = (struct stifb_softc *)v;
	struct sti_rom *rom = sc->sc_rom;
	paddr_t pa;
	unsigned int regno;

	if ((offset & PAGE_MASK) != 0)
		return -1;

	if (offset < 0)
		return -1;

	if (sc->sc_wsmode == WSDISPLAYIO_MODE_MAPPED) {
		/*
		 * In mapped mode, we expose all STI regions, on 256MB
		 * boundaries.
		 */
		if ((offset >> 28) >= STI_REGION_MAX)
			return -1;
		regno = offset >> 28;
		offset &= (1 << 28) - 1;
		if (offset >= rom->sizes[regno])
			return -1;
		if (regno == 0 && rom->rom_copy != NULL) {
			if (prot & PROT_WRITE)
				return -1;
			if (pmap_extract(pmap_kernel(),
			    (vaddr_t)rom->regions[0] + offset, &pa) == FALSE)
				return -1;
		} else {
#if 0 /* XXX not all platforms provide bus_space_mmap() yet */
			pa = bus_space_mmap(rom->memt, rom->regions[regno],
			    offset, prot, BUS_SPACE_MAP_LINEAR);
#else
			pa = rom->regions[regno] + offset;
#endif
		}
	} else {
		if (offset >= sc->fblen)
			return -1;
#if 0 /* XXX not all platforms provide bus_space_mmap() yet */
		pa = bus_space_mmap(rom->memt, sc->fbaddr, offset, prot,
		    BUS_SPACE_MAP_LINEAR);
#else
		pa = sc->fbaddr + offset;
#endif
	}

	return pa;
}

int
stifb_alloc_screen(void *v, const struct wsscreen_descr *type, void **cookiep,
    int *cxp, int *cyp, uint32_t *defattr)
{
	struct stifb_softc *sc = (struct stifb_softc *)v;

	if (sc->sc_nscreens > 0)
		return ENOMEM;

	*cookiep = sc;
	*cxp = 0;
	*cyp = 0;
	stifb_pack_attr(sc, 0, 0, 0, defattr);
	sc->sc_nscreens++;
	return 0;
}

void
stifb_free_screen(void *v, void *cookie)
{
	struct stifb_softc *sc = (struct stifb_softc *)v;

	sc->sc_nscreens--;
}

int
stifb_show_screen(void *v, void *cookie, int waitok,
    void (*cb)(void *, int, int), void *cbarg)
{
#if 0
	struct stifb_softc *sc = (struct stifb_softc *)v;
#endif

	return 0;
}

/*
 * wsdisplay emulops
 */

int
stifb_cursor(void *v, int on, int row, int col)
{
	struct stifb_softc *sc = (struct stifb_softc *)v;
	struct sti_font *fp = &sc->sc_font;

	stifb_bmove(sc->sc_rom, &sc->sc_cfg,
	    col * fp->width, row * fp->height,
	    col * fp->width, row * fp->height,
	    fp->height, fp->width, bmf_invert);

	return 0;
}

/*
 * ISO 8859-1 part of Unicode to HP Roman font index conversion array.
 */
static const u_int8_t
sti_unitoroman[0x100 - 0xa0] = {
	0xa0, 0xb8, 0xbf, 0xbb, 0xba, 0xbc,    0, 0xbd,
	0xab,    0, 0xf9, 0xfb,    0, 0xf6,    0, 0xb0,
	
	0xb3, 0xfe,    0,    0, 0xa8, 0xf3, 0xf4, 0xf2,
	   0,    0, 0xfa, 0xfd, 0xf7, 0xf8,    0, 0xb9,

	0xa1, 0xe0, 0xa2, 0xe1, 0xd8, 0xd0, 0xd3, 0xb4,
	0xa3, 0xdc, 0xa4, 0xa5, 0xe6, 0xe5, 0xa6, 0xa7,

	0xe3, 0xb6, 0xe8, 0xe7, 0xdf, 0xe9, 0xda,    0,
	0xd2, 0xad, 0xed, 0xae, 0xdb, 0xb1, 0xf0, 0xde,

	0xc8, 0xc4, 0xc0, 0xe2, 0xcc, 0xd4, 0xd7, 0xb5,
	0xc9, 0xc5, 0xc1, 0xcd, 0xd9, 0xd5, 0xd1, 0xdd,

	0xe4, 0xb7, 0xca, 0xc6, 0xc2, 0xea, 0xce,    0,
	0xd6, 0xcb, 0xc7, 0xc3, 0xcf, 0xb2, 0xf1, 0xef
};

int
stifb_mapchar(void *v, int uni, u_int *index)
{
	struct stifb_softc *sc = (struct stifb_softc *)v;
	struct sti_rom *rom = sc->sc_rom;
	struct sti_dd *dd = &rom->rom_dd;
	struct sti_font *fp = &sc->sc_font;
	int c;

	if (dd->dd_grid[0] == STI_DD_FIREGL) {
		/*
		 * The FireGL ROM apparently ignores the high bit of
		 * character numbers.
		 */
		if (uni >= 0x80)
			c = -1;
		else
			c = uni;
	} else if (sc->sc_romfont) {
		switch (fp->type) {
		case STI_FONT_HPROMAN8:
			if (uni >= 0x80 && uni < 0xa0)
				c = -1;
			else if (uni >= 0xa0 && uni < 0x100) {
				c = (int)sti_unitoroman[uni - 0xa0];
				if (c == 0)
					c = -1;
			} else
				c = uni;
			break;
		default:
			c = uni;
			break;
		}
	} else
		c = uni;

	if (c == -1 || c < fp->first || c > fp->last) {
		*index = '?';
		return (0);
	}

	*index = c;
	return (5);
}

int
stifb_putchar(void *v, int row, int col, u_int uc, uint32_t attr)
{
	struct stifb_softc *sc = (struct stifb_softc *)v;
	struct sti_rom *rom = sc->sc_rom;
	struct sti_font *fp = &sc->sc_font;
	int bg, fg, ul;

	stifb_unpack_attr(sc, attr, &fg, &bg, &ul);

	/*
	 * Font is in memory, use unpmv
	 */
	struct {
		struct sti_unpmvflags flags;
		struct sti_unpmvin in;
		struct sti_unpmvout out;
	} a;

	bzero(&a, sizeof(a));

	a.flags.flags = STI_UNPMVF_WAIT;
	a.in.fg_colour = fg;
	a.in.bg_colour = bg;

	a.in.x = col * fp->width;
	a.in.y = row * fp->height;
	a.in.font_addr = (const void *)sc->sc_fontdata;
	a.in.index = uc;

	(*rom->unpmv)(&a.flags, &a.in, &a.out, &sc->sc_cfg);

	if (ul) {
		int x = col * fp->width;
		int y = row * fp->height + fp->height - 1;
		stifb_bmove(rom, &sc->sc_cfg, x, y, x, y, 1, fp->width,
		    bmf_underline);
	}

	return 0;
}

int
stifb_copycols(void *v, int row, int srccol, int dstcol, int ncols)
{
	struct stifb_softc *sc = (struct stifb_softc *)v;
	struct sti_font *fp = &sc->sc_font;

	stifb_bmove(sc->sc_rom, &sc->sc_cfg,
	    srccol * fp->width, row * fp->height,
	    dstcol * fp->width, row * fp->height,
	    fp->height, ncols * fp->width, bmf_copy);

	return 0;
}

int
stifb_erasecols(void *v, int row, int startcol, int ncols, uint32_t attr)
{
	struct stifb_softc *sc = (struct stifb_softc *)v;
	struct sti_font *fp = &sc->sc_font;

	stifb_bmove(sc->sc_rom, &sc->sc_cfg,
	    startcol * fp->width, row * fp->height,
	    startcol * fp->width, row * fp->height,
	    fp->height, ncols * fp->width, bmf_clear);

	return 0;
}

int
stifb_copyrows(void *v, int srcrow, int dstrow, int nrows)
{
	struct stifb_softc *sc = (struct stifb_softc *)v;
	struct sti_font *fp = &sc->sc_font;

	stifb_bmove(sc->sc_rom, &sc->sc_cfg,
	    0, srcrow * fp->height, 0, dstrow * fp->height,
	    nrows * fp->height, sc->sc_cfg.scr_width, bmf_copy);

	return 0;
}

int
stifb_eraserows(void *v, int srcrow, int nrows, uint32_t attr)
{
	struct stifb_softc *sc = (struct stifb_softc *)v;
	struct sti_font *fp = &sc->sc_font;

	stifb_bmove(sc->sc_rom, &sc->sc_cfg,
	    0, srcrow * fp->height, 0, srcrow * fp->height,
	    nrows * fp->height, sc->sc_cfg.scr_width, bmf_clear);

	return 0;
}

int
stifb_pack_attr(void *v, int fg, int bg, int flags, uint32_t *pattr)
{
#if 0
	struct stifb_softc *sc = (struct stifb_softc *)v;
#endif

	*pattr = flags & (WSATTR_REVERSE | WSATTR_UNDERLINE);
	return 0;
}

void
stifb_unpack_attr(void *v, uint32_t attr, int *fg, int *bg, int *ul)
{
#if 0
	struct stifb_softc *sc = (struct stifb_softc *)v;
#endif

	if (attr & WSATTR_REVERSE) {
		*fg = STI_COLOUR_BLACK;
		*bg = STI_COLOUR_WHITE;
	} else {
		*fg = STI_COLOUR_WHITE;
		*bg = STI_COLOUR_BLACK;
	}
	if (ul != NULL)
		*ul = attr & WSATTR_UNDERLINE;
}

int
ngle_default_putcmap(struct stifb_softc *sc, u_int idx, u_int count)
{
	int i, ret;

	for (i = idx + count - 1; i >= (int)idx; i--)
		if ((ret = stifb_setcment(sc->sc_rom, &sc->sc_cfg, i,
		    sc->sc_rcmap[i], sc->sc_gcmap[i], sc->sc_bcmap[i])))
			return EINVAL;

	return 0;
}

#ifndef SMALL_KERNEL

void	ngle_setup_hw(bus_space_tag_t, bus_space_handle_t);
void	ngle_setup_fb(bus_space_tag_t, bus_space_handle_t, uint32_t);
void	ngle_setup_attr_planes(struct stifb_softc *sc);
void	ngle_setup_bt458(struct stifb_softc *sc);

#define	ngle_bt458_write(memt, memh, r, v) \
	bus_space_write_4(memt, memh, NGLE_REG_RAMDAC + ((r) << 2), (v) << 24)

void
ngle_artist_setupfb(struct stifb_softc *sc)
{
	struct sti_rom *rom = sc->sc_rom;
	bus_space_tag_t memt = rom->memt;
	bus_space_handle_t memh = rom->regh[2];

	ngle_setup_bt458(sc);

	ngle_setup_hw(memt, memh);
	ngle_setup_fb(memt, memh, sc->reg10_value);

	ngle_setup_attr_planes(sc);

	ngle_setup_hw(memt, memh);
	bus_space_write_4(memt, memh, NGLE_REG_21,
	    bus_space_read_4(memt, memh, NGLE_REG_21) | 0x0a000000);
	bus_space_write_4(memt, memh, NGLE_REG_27,
	    bus_space_read_4(memt, memh, NGLE_REG_27) | 0x00800000);
}

void
ngle_elk_setupfb(struct stifb_softc *sc)
{
	struct sti_rom *rom = sc->sc_rom;
	bus_space_tag_t memt = rom->memt;
	bus_space_handle_t memh = rom->regh[2];

	ngle_setup_bt458(sc);

	ngle_setup_hw(memt, memh);
	ngle_setup_fb(memt, memh, sc->reg10_value);

	ngle_setup_attr_planes(sc);

	ngle_setup_hw(memt, memh);
	/* enable overlay planes in Bt458 command register */
	ngle_bt458_write(memt, memh, 0x0c, 0x06);
	ngle_bt458_write(memt, memh, 0x0e, 0x43);
}

void
ngle_timber_setupfb(struct stifb_softc *sc)
{
	struct sti_rom *rom = sc->sc_rom;
	bus_space_tag_t memt = rom->memt;
	bus_space_handle_t memh = rom->regh[2];

	ngle_setup_bt458(sc);

	ngle_setup_hw(memt, memh);
	/* enable overlay planes in Bt458 command register */
	ngle_bt458_write(memt, memh, 0x0c, 0x06);
	ngle_bt458_write(memt, memh, 0x0e, 0x43);
}

void
ngle_setup_bt458(struct stifb_softc *sc)
{
	struct sti_rom *rom = sc->sc_rom;
	bus_space_tag_t memt = rom->memt;
	bus_space_handle_t memh = rom->regh[2];

	ngle_setup_hw(memt, memh);
	/* set Bt458 read mask register to all planes */
	ngle_bt458_write(memt, memh, 0x08, 0x04);
	ngle_bt458_write(memt, memh, 0x0a, 0xff);
}

void
ngle_setup_attr_planes(struct stifb_softc *sc)
{
	struct sti_rom *rom = sc->sc_rom;
	bus_space_tag_t memt = rom->memt;
	bus_space_handle_t memh = rom->regh[2];

	ngle_setup_hw(memt, memh);
	bus_space_write_4(memt, memh, NGLE_REG_11, 0x2ea0d000);
	bus_space_write_4(memt, memh, NGLE_REG_14, 0x23000302);
	bus_space_write_4(memt, memh, NGLE_REG_12, sc->reg12_value);
	bus_space_write_4(memt, memh, NGLE_REG_8, 0xffffffff);

	bus_space_write_4(memt, memh, NGLE_REG_6, 0x00000000);
	bus_space_write_4(memt, memh, NGLE_REG_9,
	    (sc->sc_cfg.scr_width << 16) | sc->sc_cfg.scr_height);
	bus_space_write_4(memt, memh, NGLE_REG_6, 0x05000000);
	bus_space_write_4(memt, memh, NGLE_REG_9, 0x00040001);

	ngle_setup_hw(memt, memh);
	bus_space_write_4(memt, memh, NGLE_REG_12, 0x00000000);

	ngle_setup_fb(memt, memh, sc->reg10_value);
}

int
ngle_putcmap(struct stifb_softc *sc, u_int idx, u_int count)
{
	struct sti_rom *rom = sc->sc_rom;
	bus_space_tag_t memt = rom->memt;
	bus_space_handle_t memh = rom->regh[2];
	uint8_t *r, *g, *b;
	uint32_t cmap_finish;

	if (sc->sc_bpp > 8)
		cmap_finish = 0x83000100;
	else
		cmap_finish = 0x80000100;

	r = sc->sc_rcmap + idx;
	g = sc->sc_gcmap + idx;
	b = sc->sc_bcmap + idx;

	ngle_setup_hw(memt, memh);
	bus_space_write_4(memt, memh, NGLE_REG_10, 0xbbe0f000);
	bus_space_write_4(memt, memh, NGLE_REG_14, 0x03000300);
	bus_space_write_4(memt, memh, NGLE_REG_13, 0xffffffff);

	while (count-- != 0) {
		ngle_setup_hw(memt, memh);
		bus_space_write_4(memt, memh, NGLE_REG_3, 0x400 | (idx << 2));
		bus_space_write_4(memt, memh, NGLE_REG_4,
		    (*r << 16) | (*g << 8) | *b);

		idx++;
		r++, g++, b++;
	}

	bus_space_write_4(memt, memh, NGLE_REG_2, 0x400);
	bus_space_write_4(memt, memh, sc->cmap_finish_register, cmap_finish);
	ngle_setup_fb(memt, memh, sc->reg10_value);


	return 0;
}

void
ngle_setup_hw(bus_space_tag_t memt, bus_space_handle_t memh)
{
	uint8_t stat;

	do {
		stat = bus_space_read_1(memt, memh, NGLE_REG_15b0);
		if (stat == 0)
			stat = bus_space_read_1(memt, memh, NGLE_REG_15b0);
	} while (stat != 0);
}

void
ngle_setup_fb(bus_space_tag_t memt, bus_space_handle_t memh, uint32_t reg10)
{
	ngle_setup_hw(memt, memh);
	bus_space_write_4(memt, memh, NGLE_REG_10, reg10);
	bus_space_write_4(memt, memh, NGLE_REG_14, 0x83000300);
	ngle_setup_hw(memt, memh);
	bus_space_write_1(memt, memh, NGLE_REG_16b1, 1);
}
#endif	/* SMALL_KERNEL */

int
stifb_match(struct device *parent, void *cf, void *aux)
{
	return (1);
}

void
stifb_attach(struct device *parent, struct device *self, void *aux)
{
	struct stifb_softc *sc = (struct stifb_softc *)self;
	struct sti_attach_args *saa = (struct sti_attach_args *)aux;
	struct sti_inqconfout inq;
	struct sti_einqconfout einq;
	int flags = saa->console ?  0 : STI_CLEARSCR;
	struct wsemuldisplaydev_attach_args waa = {};

	sc->sc_rom = saa->rom;
	if (sti_code_setup(saa->rom, saa->rom->memt, saa->romh,
	    self->dv_xname) != 0)
		return;
	if (stifb_screen_setup(sc, saa->romh, &inq, &einq, flags,
	    self->dv_xname) != 0)
		return;

	printf(": %s, %dx%dx%d frame buffer",
	    inq.name, inq.fbwidth, inq.fbheight, inq.bppu);
	if (inq.fbwidth != inq.width || inq.fbheight != inq.height ||
	    inq.bppu != inq.bpp)
		printf(", %dx%dx%d display", inq.width, inq.height, inq.bpp);
	printf("\n");

	sc->sc_bpp = inq.bppu;

	if (sc->sc_romfont) {
		struct sti_font *fp = &sc->sc_font;
		printf("%s: %dx%d font type %d, %d bpc, charset %d-%d\n",
		    self->dv_xname, fp->width, fp->height,
		    fp->type, fp->bpc, fp->first, fp->last);
	}

	/* attach as console if required */
	if (saa->console) {
		uint32_t defattr;
		int row;

		stifb_pack_attr(sc, 0, 0, 0, &defattr);
		if (sc->sc_romfont)
			row = sc->sc_wsd.nrows - 1;
		else {
			/* clear screen if switching font */
			stifb_bmove(sc->sc_rom, &sc->sc_cfg,
			    0, 0, 0, 0, inq.height, inq.width, bmf_clear);
			row = 0;
		}
		wsdisplay_cnattach(&sc->sc_wsd, sc, 0, row, defattr);
	}

	waa.console = saa->console;
	waa.scrdata = &sc->sc_screenlist;
	waa.accessops = &stifb_accessops;
	waa.accesscookie = sc;
	waa.defaultscreens = 0;
	config_found(self, &waa, wsemuldisplaydevprint);
}

/*
 * This routine is not really used by stifb, but lies here because it needs
 * the rom code setup code.
 * The only use of this routine is for other sti drivers to figure out the
 * display geometry, until a better way (i.e. figuring out the right hardware
 * registers to look at) is found.
 */
int
sti_inquire(struct sti_rom *rom, bus_space_handle_t romh,
    struct sti_inqconfout *inq, struct sti_einqconfout *einq,
    const char *devname)
{
	struct sti_dd *dd = &rom->rom_dd;
	struct sti_cfg cc;
	struct sti_ecfg ecc;
	vaddr_t va;
	paddr_t pa;
	int error;

	if ((error = sti_code_setup(rom, rom->memt, romh, devname)) != 0)
		return (error);

	error = stifb_screen_setup_internal(rom, &cc, &ecc, inq, einq);

	free(ecc.addr, M_DEVBUF, dd->dd_stimemreq);

	/* undo sti_code_setup */
	if (rom->rom_copy != NULL) {
		/* no memory to free, but remove X permission */
		for (va = trunc_page((vaddr_t)rom->rom_code);
		     va < round_page((vaddr_t)rom->rom_code +
		     rom->rom_code_size); va += PAGE_SIZE) {
			pmap_extract(pmap_kernel(), va, &pa);
			pmap_kenter_pa(va, pa, PROT_READ);
		}
		pmap_update(pmap_kernel());
	} else
		km_free((void *)rom->rom_code, round_page(rom->rom_code_size),
		    &kv_any, &kp_zero);
	rom->rom_code = NULL;
	rom->rom_code_size = 0;

	return (error);
}
