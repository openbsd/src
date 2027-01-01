/*	$OpenBSD: smtusbphy.c,v 1.1 2027/01/01 15:38:46 kettenis Exp $	*/
/*
 * Copyright (c) 2026 Timothée Leclaire-Fournier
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
#include <machine/fdt.h>

#include <dev/ofw/openfirm.h>
#include <dev/ofw/ofw_clock.h>
#include <dev/ofw/ofw_misc.h>
#include <dev/ofw/fdt.h>

/* Registers */
#define USB2PHY_CTRL			0x0004
#define  USB2PHY_CTRL_PLL_RDY		(1U << 0)
#define  USB2PHY_CTRL_CDR_EN		(1U << 1)
#define  USB2PHY_CTRL_PLL_EN		(1U << 2)
#define  USB2PHY_CTRL_MAC_EN		(1U << 3)
#define  USB2PHY_CTRL_MAC_RSTN		(1U << 5)
#define  USB2PHY_CTRL_CDR_RSTN		(1U << 6)
#define  USB2PHY_CTRL_PLL_RSTN		(1U << 7)
#define  USB2PHY_CTRL_HS_LINE_TX	(1U << 13)
#define  USB2PHY_CTRL_FS_LINE_TX	(1U << 14)
#define USB2PHY_TX_HOST			0x0010
#define  USB2PHY_TX_HOST_DISC_AUTO_CLR	(1U << 2)
#define USB2PHY_HSTXP			0x0034
#define  USB2PHY_HSTXP_RSTN		(1U << 2)
#define  USB2PHY_HSTXP_CLK_EN		(1U << 3)
#define  USB2PHY_HSTXP_MODE		(1U << 4)
#define USB2PHY_PLL_DIV			0x0098
#define  USB2PHY_PLL_DIV_FDIV_24M	(0x1ec4 << 0)
#define  USB2PHY_PLL_DIV_FREQ_24M	(0x1 << 13)
#define  USB2PHY_PLL_DIV_LOCAL_EN	(1U << 15)

#define HREAD4(sc, reg)							\
	(bus_space_read_4((sc)->sc_iot, (sc)->sc_ioh, (reg)))
#define HWRITE4(sc, reg, val)						\
	bus_space_write_4((sc)->sc_iot, (sc)->sc_ioh, (reg), (val))
#define HSET4(sc, reg, bits)						\
	HWRITE4((sc), (reg), HREAD4((sc), (reg)) | (bits))

struct smtusbphy_softc {
	struct device		sc_dev;
	bus_space_tag_t		sc_iot;
	bus_space_handle_t	sc_ioh;
	int			sc_node;

	struct phy_device	sc_pd;
};

int	smtusbphy_match(struct device *, void *, void *);
void	smtusbphy_attach(struct device *, struct device *, void *);

const struct cfattach smtusbphy_ca = {
	sizeof (struct smtusbphy_softc), smtusbphy_match, smtusbphy_attach
};

struct cfdriver smtusbphy_cd = {
	NULL, "smtusbphy", DV_DULL
};

int	smtusbphy_enable(void *, uint32_t *);

int
smtusbphy_match(struct device *parent, void *match, void *aux)
{
	struct fdt_attach_args *faa = aux;

	return OF_is_compatible(faa->fa_node, "spacemit,k3-usb2-phy");
}

void
smtusbphy_attach(struct device *parent, struct device *self, void *aux)
{
	struct smtusbphy_softc *sc = (struct smtusbphy_softc *)self;
	struct fdt_attach_args *faa = aux;

	if (faa->fa_nreg < 1) {
		printf(": no registers\n");
		return;
	}

	sc->sc_iot = faa->fa_iot;
	if (bus_space_map(sc->sc_iot, faa->fa_reg[0].addr,
	    faa->fa_reg[0].size, 0, &sc->sc_ioh)) {
		printf(": can't map registers\n");
		return;
	}
	sc->sc_node = faa->fa_node;

	printf("\n");

	/*
	 * The PHY shares its clock and resets with the USB controller.
	 * Don't touch the hardware until the controller asks for it.
	 */
	sc->sc_pd.pd_node = sc->sc_node;
	sc->sc_pd.pd_cookie = sc;
	sc->sc_pd.pd_enable = smtusbphy_enable;
	phy_register(&sc->sc_pd);
}

int
smtusbphy_enable(void *cookie, uint32_t *cells)
{
	struct smtusbphy_softc *sc = cookie;
	int timo;

	clock_enable_all(sc->sc_node);
	delay(200);

	/* The reference clock runs at 24 MHz. */
	HWRITE4(sc, USB2PHY_PLL_DIV, USB2PHY_PLL_DIV_FDIV_24M |
	    USB2PHY_PLL_DIV_FREQ_24M | USB2PHY_PLL_DIV_LOCAL_EN);

	for (timo = 100; timo > 0; timo--) {
		if (HREAD4(sc, USB2PHY_CTRL) & USB2PHY_CTRL_PLL_RDY)
			break;
		delay(500);
	}
	if (timo == 0) {
		printf("%s: PLL lock timeout\n", sc->sc_dev.dv_xname);
		return ETIMEDOUT;
	}

	/* Enable clocks and release resets. */
	HWRITE4(sc, USB2PHY_CTRL,
	    USB2PHY_CTRL_FS_LINE_TX | USB2PHY_CTRL_HS_LINE_TX |
	    USB2PHY_CTRL_PLL_EN | USB2PHY_CTRL_CDR_EN | USB2PHY_CTRL_MAC_EN |
	    USB2PHY_CTRL_PLL_RSTN | USB2PHY_CTRL_CDR_RSTN |
	    USB2PHY_CTRL_MAC_RSTN);
	HWRITE4(sc, USB2PHY_HSTXP, USB2PHY_HSTXP_RSTN |
	    USB2PHY_HSTXP_CLK_EN | USB2PHY_HSTXP_MODE);

	/* Clear the disconnect state when a device is plugged in again. */
	HSET4(sc, USB2PHY_TX_HOST, USB2PHY_TX_HOST_DISC_AUTO_CLR);

	return 0;
}
