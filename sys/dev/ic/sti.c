/*	$OpenBSD: sti.c,v 1.90 2026/11/30 06:06:45 miod Exp $	*/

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

#include <sys/param.h>
#include <sys/systm.h>
#include <sys/device.h>
#include <sys/malloc.h>

#include <uvm/uvm_extern.h>

#include <machine/bus.h>

#include <dev/ic/stireg.h>
#include <dev/ic/stivar.h>

struct cfdriver sti_cd = {
	NULL, "sti", DV_DULL
};

int	stiprint(void *aux, const char *pnp);

void	sti_region_setup(struct sti_rom *, bus_space_handle_t,
	    bus_addr_t *, const char *);
void	sti_rom_setup(struct sti_rom *, bus_space_tag_t, bus_space_handle_t,
	    u_int, const char *);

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

/* invoked with the device name already printed */
void
sti_attach_common(struct sti_softc *sc, bus_space_tag_t memt,
    bus_space_handle_t romh, const uint8_t *rom_copy, u_int codebase)
{
	struct sti_rom *rom;
	struct sti_dd *dd;
	struct sti_attach_args saa = {};

	rom = (struct sti_rom *)malloc(sizeof(*rom), M_DEVBUF,
	    M_NOWAIT | M_ZERO);
	if (rom == NULL) {
		printf(": cannot allocate rom data\n");
		return;
	}

	rom->rom_copy = rom_copy;	/* may be NULL */
	rom->rom_cookie = sc->sc_rom_cookie;
	rom->rom_enable = sc->sc_enable_rom;
	rom->rom_disable = sc->sc_disable_rom;
	rom->rom_conf_cookie = sc->sc_conf_cookie;
	rom->rom_conf_read = sc->sc_conf_read;
	rom->rom_conf_write = sc->sc_conf_write;

	sti_rom_setup(rom, memt, romh, codebase, sc->sc_dev.dv_xname);
	sti_region_setup(rom, romh, sc->bases, sc->sc_dev.dv_xname);

	sc->sc_rom = rom;

	dd = &rom->rom_dd;
	printf(": rev %d.%02d;%d, ID 0x%08X%08X\n",
	    dd->dd_grrev >> 4, dd->dd_grrev & 0xf,
	    dd->dd_lrrev, dd->dd_grid[0], dd->dd_grid[1]);

	saa.rom = sc->sc_rom;
	saa.romh = romh;
	saa.console = sc->sc_flags & STI_CONSOLE ? 1 : 0;
	config_found(&sc->sc_dev, &saa, stiprint);
}

int
stiprint(void *aux, const char *pnp)
{
	if (pnp != NULL)
		printf("stifb at %s", pnp);

	return (UNCONF);
}

/* invoked with the device name already printed */
void
sti_rom_setup(struct sti_rom *rom, bus_space_tag_t memt,
    bus_space_handle_t romh, u_int codebase, const char *devname)
{
	struct sti_dd *dd;

	rom->memt = memt;

	/*
	 * Get ROM header and code function pointers.
	 */

	dd = &rom->rom_dd;
	if (rom->rom_copy != NULL) {
		rom->rom_devtype = STI_DEVTYPE4;
		memcpy(dd, rom->rom_copy, sizeof(*dd));
		/* fix pacode... */
		memcpy(dd->dd_pacode, rom->rom_copy + codebase,
		    sizeof(dd->dd_pacode));
	} else {
		STI_ENABLE_ROM(rom);
		rom->rom_devtype = bus_space_read_1(memt, romh, 3);
		if (rom->rom_devtype == STI_DEVTYPE1) {
			dd->dd_type      = bus_space_read_1(memt, romh, 0x03);
			dd->dd_nmon      = bus_space_read_1(memt, romh, 0x07);
			dd->dd_grrev     = bus_space_read_1(memt, romh, 0x0b);
			dd->dd_lrrev     = bus_space_read_1(memt, romh, 0x0f);
			dd->dd_grid[0]   = parseword(0x10);
			dd->dd_grid[1]   = parseword(0x20);
			dd->dd_fntaddr   = parseword(0x30) & ~3;
			dd->dd_maxst     = parseword(0x40);
			dd->dd_romend    = parseword(0x50) & ~3;
			dd->dd_reglst    = parseword(0x60) & ~3;
			dd->dd_maxreent  = parseshort(0x70);
			dd->dd_maxtimo   = parseshort(0x78);
			dd->dd_montbl    = parseword(0x80) & ~3;
			dd->dd_udaddr    = parseword(0x90) & ~3;
			dd->dd_stimemreq = parseword(0xa0);
			dd->dd_udsize    = parseword(0xb0);
			dd->dd_pwruse    = parseshort(0xc0);
			dd->dd_bussup    = bus_space_read_1(memt, romh, 0xcb);
			dd->dd_ebussup   = bus_space_read_1(memt, romh, 0xcf);
			dd->dd_altcodet  = bus_space_read_1(memt, romh, 0xd3);
			dd->dd_eddst[0]  = bus_space_read_1(memt, romh, 0xd7);
			dd->dd_eddst[1]  = bus_space_read_1(memt, romh, 0xdb);
			dd->dd_eddst[2]  = bus_space_read_1(memt, romh, 0xdf);
			dd->dd_cfbaddr   = parseword(0xe0) & ~3;

			codebase <<= 2;
			dd->dd_pacode[0x0] = parseword(codebase + 0x000) & ~3;
			dd->dd_pacode[0x1] = parseword(codebase + 0x010) & ~3;
			dd->dd_pacode[0x2] = parseword(codebase + 0x020) & ~3;
			dd->dd_pacode[0x3] = parseword(codebase + 0x030) & ~3;
			dd->dd_pacode[0x4] = parseword(codebase + 0x040) & ~3;
			dd->dd_pacode[0x5] = parseword(codebase + 0x050) & ~3;
			dd->dd_pacode[0x6] = parseword(codebase + 0x060) & ~3;
			dd->dd_pacode[0x7] = parseword(codebase + 0x070) & ~3;
			dd->dd_pacode[0x8] = parseword(codebase + 0x080) & ~3;
			dd->dd_pacode[0x9] = parseword(codebase + 0x090) & ~3;
			dd->dd_pacode[0xa] = parseword(codebase + 0x0a0) & ~3;
			dd->dd_pacode[0xb] = parseword(codebase + 0x0b0) & ~3;
			dd->dd_pacode[0xc] = parseword(codebase + 0x0c0) & ~3;
			dd->dd_pacode[0xd] = parseword(codebase + 0x0d0) & ~3;
			dd->dd_pacode[0xe] = parseword(codebase + 0x0e0) & ~3;
			dd->dd_pacode[0xf] = parseword(codebase + 0x0f0) & ~3;
		} else {	/* STI_DEVTYPE4 */
			bus_space_read_raw_region_4(memt, romh, 0,
			    (u_int8_t *)dd, sizeof(*dd));
			/* fix pacode... */
			bus_space_read_raw_region_4(memt, romh, codebase,
			    (u_int8_t *)dd->dd_pacode, sizeof(dd->dd_pacode));
		}
		STI_DISABLE_ROM(rom);
	}

#ifdef STIDEBUG
	printf(": "
	    "devtype=%x, rev=%x;%d, altt=%x, gid=%08x%08x, font=%x, mss=%x\n"
	    "end=%x, regions=%x, msto=%x, timo=%d, mont=%x, user=%x[%x]\n"
	    "memrq=%x, pwr=%d, bus=%x, ebus=%x, cfb=%x\n%s",
	    dd->dd_type & 0xff, dd->dd_grrev, dd->dd_lrrev, dd->dd_altcodet,
	    dd->dd_grid[0], dd->dd_grid[1], dd->dd_fntaddr, dd->dd_maxst,
	    dd->dd_romend, dd->dd_reglst, dd->dd_maxreent, dd->dd_maxtimo,
	    dd->dd_montbl, dd->dd_udaddr, dd->dd_udsize, dd->dd_stimemreq,
	    dd->dd_pwruse, dd->dd_bussup, dd->dd_ebussup, dd->dd_cfbaddr,
	    devname);
#endif
}

/*
 * Map all regions.
 */
void
sti_region_setup(struct sti_rom *rom, bus_space_handle_t romh,
    bus_addr_t *bases, const char *devname)
{
	bus_space_tag_t memt = rom->memt;
	struct sti_dd *dd = &rom->rom_dd;
	struct sti_region regions[STI_REGION_MAX], *r;
	u_int regno, regcnt;
	bus_addr_t addr;
	bus_size_t size;

#ifdef STIDEBUG
	printf(": regions @%p:\n", (void *)dd->dd_reglst);
#endif

	/*
	 * Read the region information.
	 */

	if (rom->rom_copy != NULL) {
		memcpy(regions, rom->rom_copy + dd->dd_reglst, sizeof regions);
	} else {
		STI_ENABLE_ROM(rom);
		if (rom->rom_devtype == STI_DEVTYPE1) {
			for (regno = 0; regno < STI_REGION_MAX; regno++)
				*(u_int *)(regions + regno) =
				    parseword(dd->dd_reglst + regno * 0x10);
		} else {
			bus_space_read_raw_region_4(memt, romh, dd->dd_reglst,
			    (u_int8_t *)regions, sizeof regions);
		}
		STI_DISABLE_ROM(rom);
	}

	/*
	 * Count them.
	 */

	for (regcnt = 0, r = regions; regcnt < STI_REGION_MAX; regcnt++, r++)
		if (r->last)
			break;
	regcnt++;

	/*
	 * Map them.
	 */

	for (regno = 0, r = regions; regno < regcnt; regno++, r++) {
		if (r->length == 0)
			continue;

		addr = bases[regno] + (r->offset << STI_PGSHIFT);
		size = r->length << STI_PGSHIFT;

#ifdef STIDEBUG
		printf("  %08lx @ 0x%08lx%s%s%s%s",
		    size, addr, r->sys_only ? " sys" : "",
		    r->cache ? " cache" : "", r->btlb ? " btlb" : "",
		    r->last ? " last" : "");
#endif

		/*
		 * Region #0 is always the rom, and it should have been
		 * mapped already.
		 *
		 * However, if we are attaching a PCI device, then either
		 * STI_BUSSUPPORT_ROMMAP is set in dd->dd_bussup, and we
		 * use a copy of the ROM image in memory, or it isn't set,
		 * in which case we want to access the rom through a regular
		 * BAR instead of the PCI ROM BAR anymway.
		 */
		if (regno == 0) {
			if (rom->rom_copy != NULL) {
				rom->regions[0] = bases[0];
#ifdef STIDEBUG
				printf(" -> 0x%08lx (ram copy)\n", bases[0]);
#endif
				continue;
			} else {
				if (romh == bases[0]) {
					/*
					 * XXX This expects a 1:1 mapping...
					 */
					rom->regions[0] = addr;
#ifdef STIDEBUG
					printf(" -> 0x%08lx (in rom mapping)\n",
					    addr);
#endif
					continue;
				}
			}
		}

		if (bus_space_map(memt, addr, size, BUS_SPACE_MAP_LINEAR |
		    (r->cache ?  BUS_SPACE_MAP_CACHEABLE : 0),
		    &rom->regh[regno]) != 0) {
			/*
			 * If bus_space_map() fails, we are probably
			 * overlapping the existing ROM mapping, so use it
			 * anyway.
			 * This is unlikely to occur on PCI devices, due to
			 * the ROM being mapped separately at attach time.
			 *
			 * XXX only do this is the return value is EAGAIN,
			 * XXX fail hard for any other value?
			 */
			rom->regh[regno] = romh;
#ifdef STIDEBUG
			printf(" -> 0x%08lx (already mapped region)\n", romh);
#endif
		} else {
			addr = (bus_addr_t)
			    bus_space_vaddr(memt, rom->regh[regno]);
#ifdef STIDEBUG
			printf(" -> 0x%08lx\n", addr);
#endif
		}

		rom->regions[regno] = addr;
		rom->sizes[regno] = size;
	}

#ifdef STIDEBUG
	/*
	 * Make sure we'll trap accessing unmapped regions
	 */
	for (regno = 0; regno < STI_REGION_MAX; regno++)
		if (rom->regions[regno] == 0)
		    rom->regions[regno] = 0x81234567;

	printf("%s", devname);
#endif
}

u_int
sti_rom_size(bus_space_tag_t memt, bus_space_handle_t romh)
{
	int devtype;
	u_int romend;

	devtype = bus_space_read_1(memt, romh, 3);
	if (devtype == STI_DEVTYPE4) {
		bus_space_read_raw_region_4(memt, romh, 0x18,
		    (u_int8_t *)&romend, 4);
	} else {
		romend = parseword(0x50);
	}

	return (round_page(romend));
}
