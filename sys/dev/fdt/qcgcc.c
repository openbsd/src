/*	$OpenBSD: qcgcc.c,v 1.1 2026/12/02 04:39:17 mglocker Exp $ */

/*
 * Copyright (c) 2026 Marcus Glocker <mglocker@openbsd.org>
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

/*
 * Minimal driver for the Qualcomm Global Clock Controller (GCC).
 *
 * Only the QUPV3 WRAP2 clocks are handled, which is what the i2c20
 * serial engine needs; the firmware leaves them off because it doesn't
 * use that bus itself.  Everything else the GCC provides is ignored,
 * and no rates are reported.
 */

#include <sys/param.h>
#include <sys/systm.h>
#include <sys/device.h>

#include <machine/bus.h>
#include <machine/fdt.h>

#include <dev/ofw/openfirm.h>
#include <dev/ofw/ofw_clock.h>
#include <dev/ofw/fdt.h>

#define QCGCC_DEBUG
#ifdef QCGCC_DEBUG
int qcgcc_debug = 0;
#define DPRINTF(l, x...) do { if ((l) <= qcgcc_debug) printf(x); } while (0)
#else
#define DPRINTF(l, x...)
#endif

/* Bus space macros */
#define HREAD4(sc, reg)							\
	(bus_space_read_4((sc)->sc_iot, (sc)->sc_ioh, (reg)))
#define HWRITE4(sc, reg, val)						\
	bus_space_write_4((sc)->sc_iot, (sc)->sc_ioh, (reg), (val))
#define HSET4(sc, reg, bits)						\
	HWRITE4((sc), (reg), HREAD4((sc), (reg)) | (bits))
#define HCLR4(sc, reg, bits)						\
	HWRITE4((sc), (reg), HREAD4((sc), (reg)) & ~(bits))

/* Registers */
#define QCGCC_QUPV3_WRAP2_CLK_EN		0x52010
#define  QCGCC_QUPV3_WRAP2_S4_CLK_ENABLE	(1 << 8)
#define  QCGCC_QUPV3_WRAP2_M_AHB_CLK_ENABLE	(1 << 2)
#define  QCGCC_QUPV3_WRAP2_S_AHB_CLK_ENABLE	(1 << 1)

/* Device tree clock indices */
#define QCGCC_QUPV3_WRAP2_S4_CLK_ID		216
#define QCGCC_QUPV3_WRAP2_M_AHB_CLK_ID		228
#define QCGCC_QUPV3_WRAP2_S_AHB_CLK_ID		229

struct qcgcc_softc {
	struct device		sc_dev;
	bus_space_tag_t		sc_iot;
	bus_space_handle_t	sc_ioh;

	struct clock_device	sc_cd;
};

int	qcgcc_match(struct device *, void *, void *);
void	qcgcc_attach(struct device *, struct device *, void *);
void	qcgcc_enable(void *, uint32_t *, int);

const struct cfattach qcgcc_ca = {
	sizeof(struct qcgcc_softc), qcgcc_match, qcgcc_attach
};

struct cfdriver qcgcc_cd = {
	NULL, "qcgcc", DV_DULL
};

int
qcgcc_match(struct device *parent, void *match, void *aux)
{
	struct fdt_attach_args *faa = aux;

	if (OF_is_compatible(faa->fa_node, "qcom,x1e80100-gcc"))
		return 1;

	return 0;
}

void
qcgcc_attach(struct device *parent, struct device *self, void *aux)
{
	struct qcgcc_softc *sc = (struct qcgcc_softc *)self;
	struct fdt_attach_args *faa = aux;

	if (faa->fa_nreg < 1) {
		printf(": no registers\n");
		return;
	}

	sc->sc_iot = faa->fa_iot;
	if (bus_space_map(sc->sc_iot, faa->fa_reg[0].addr, faa->fa_reg[0].size,
	    0, &sc->sc_ioh)) {
		printf(": can't map registers\n");
		return;
	}

	printf("\n");

	sc->sc_cd.cd_node = faa->fa_node;
	sc->sc_cd.cd_cookie = sc;
	sc->sc_cd.cd_enable = qcgcc_enable;
	clock_register(&sc->sc_cd);
}

void
qcgcc_enable(void *cookie, uint32_t *cells, int on)
{
	struct qcgcc_softc *sc = cookie;
	uint32_t bit;

	switch (cells[0]) {
	case QCGCC_QUPV3_WRAP2_S4_CLK_ID:
		bit = QCGCC_QUPV3_WRAP2_S4_CLK_ENABLE;
		break;
	case QCGCC_QUPV3_WRAP2_M_AHB_CLK_ID:
		bit = QCGCC_QUPV3_WRAP2_M_AHB_CLK_ENABLE;
		break;
	case QCGCC_QUPV3_WRAP2_S_AHB_CLK_ID:
		bit = QCGCC_QUPV3_WRAP2_S_AHB_CLK_ENABLE;
		break;
	default:
		DPRINTF(2, "%s: %s: unknown clock %u\n",
		    sc->sc_dev.dv_xname, __func__, cells[0]);
		return;
	}

	DPRINTF(2, "%s: %s: clock id=%u on=%d\n",
	    sc->sc_dev.dv_xname, __func__, cells[0], on);

	if (on)
		HSET4(sc, QCGCC_QUPV3_WRAP2_CLK_EN, bit);
	else
		HCLR4(sc, QCGCC_QUPV3_WRAP2_CLK_EN, bit);
}
