/*	$OpenBSD: qcgpio_fdt.c,v 1.14 2026/12/08 23:06:30 tobhe Exp $	*/
/*
 * Copyright (c) 2022 Mark Kettenis <kettenis@openbsd.org>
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
#include <sys/malloc.h>
#include <sys/systm.h>

#include <machine/fdt.h>

#include <dev/ofw/openfirm.h>
#include <dev/ofw/ofw_gpio.h>
#include <dev/ofw/ofw_pinctrl.h>
#include <dev/ofw/fdt.h>

#define QCGPIO_FDT_DEBUG
#ifdef QCGPIO_FDT_DEBUG
int qcgpio_fdt_debug = 0;
#define DPRINTF(l, x...)						\
    do { if ((l) <= qcgpio_fdt_debug) printf(x); } while (0)
#else
#define DPRINTF(l, x...)
#endif

#ifdef SUSPEND
extern int cpu_suspended;
#endif

/* Registers. */
#define TLMM_GPIO_CFG(pin)		(0x0000 + 0x1000 * (pin))
#define  TLMM_GPIO_CFG_OUT_EN				(1 << 9)
#define  TLMM_GPIO_CFG_FUNC_SEL_MASK			(0x7 << 2)
#define  TLMM_GPIO_CFG_FUNC_SEL(n)			((n) << 2)
#define  TLMM_GPIO_CFG_DRV_STRENGTH_MASK		(0x7 << 6)
#define  TLMM_GPIO_CFG_DRV_STRENGTH(ma)			((((ma) / 2) - 1) << 6)
#define  TLMM_GPIO_CFG_PULL_MASK			(0x3 << 0)
#define  TLMM_GPIO_CFG_PULL_DISABLE			0
#define  TLMM_GPIO_CFG_PULL_DOWN			1
#define  TLMM_GPIO_CFG_PULL_KEEPER			2
#define  TLMM_GPIO_CFG_PULL_UP				3
#define TLMM_GPIO_IN_OUT(pin)		(0x0004 + 0x1000 * (pin))
#define  TLMM_GPIO_IN_OUT_GPIO_IN			(1 << 0)
#define  TLMM_GPIO_IN_OUT_GPIO_OUT			(1 << 1)
#define TLMM_GPIO_INTR_CFG(pin)		(0x0008 + 0x1000 * (pin))
#define  TLMM_GPIO_INTR_CFG_TARGET_PROC_MASK		(0x7 << 5)
#define  TLMM_GPIO_INTR_CFG_TARGET_PROC_RPM		(0x3 << 5)
#define  TLMM_GPIO_INTR_CFG_INTR_RAW_STATUS_EN		(1 << 4)
#define  TLMM_GPIO_INTR_CFG_INTR_DECT_CTL_MASK		(0x3 << 2)
#define  TLMM_GPIO_INTR_CFG_INTR_DECT_CTL_LEVEL		(0x0 << 2)
#define  TLMM_GPIO_INTR_CFG_INTR_DECT_CTL_EDGE_POS	(0x1 << 2)
#define  TLMM_GPIO_INTR_CFG_INTR_DECT_CTL_EDGE_NEG	(0x2 << 2)
#define  TLMM_GPIO_INTR_CFG_INTR_DECT_CTL_EDGE_BOTH	(0x3 << 2)
#define  TLMM_GPIO_INTR_CFG_INTR_POL_CTL		(1 << 1)
#define  TLMM_GPIO_INTR_CFG_INTR_ENABLE			(1 << 0)
#define TLMM_GPIO_INTR_STATUS(pin)	(0x000c + 0x1000 * (pin))
#define  TLMM_GPIO_INTR_STATUS_INTR_STATUS		(1 << 0)

#define HREAD4(sc, reg)							\
	(bus_space_read_4((sc)->sc_iot, (sc)->sc_ioh, (reg)))
#define HWRITE4(sc, reg, val)						\
	bus_space_write_4((sc)->sc_iot, (sc)->sc_ioh, (reg), (val))
#define HSET4(sc, reg, bits)						\
	HWRITE4((sc), (reg), HREAD4((sc), (reg)) | (bits))
#define HCLR4(sc, reg, bits)						\
	HWRITE4((sc), (reg), HREAD4((sc), (reg)) & ~(bits))

#define QCGPIO_FDT_NFUNC	8

struct qcgpio_fdt_pin {
	const char	*name;
	int		 pin;
	const char	*func[QCGPIO_FDT_NFUNC];
};

/*
 * XXX: Only the pins needed so far.
 * A pin that isn't listed is left as the firmware configured it.
 */
const struct qcgpio_fdt_pin qcgpio_fdt_x1e80100_pins[] = {
	{ "gpio80", 80, { "gpio", "qup2_se4" } },
	{ "gpio81", 81, { "gpio", "qup2_se4" } },
};

struct qcgpio_intrhand {
	int (*ih_func)(void *);
	void *ih_arg;
	void *ih_sc;
	int ih_pin;
	int ih_wakeup;
};

struct qcgpio_softc {
	struct device		sc_dev;

	bus_space_tag_t		sc_iot;
	bus_space_handle_t	sc_ioh;

	void			*sc_ih;

	uint32_t		sc_npins;
	struct qcgpio_intrhand	*sc_pin_ih;
	uint32_t		*sc_pin_intr_cfg;

	struct gpio_controller	sc_gc;
	struct interrupt_controller sc_ic;

	const struct qcgpio_fdt_pin	*sc_muxpins;
	u_int				 sc_nmuxpins;
};

int	qcgpio_fdt_match(struct device *, void *, void *);
void	qcgpio_fdt_attach(struct device *, struct device *, void *);
int	qcgpio_fdt_activate(struct device *, int);

const struct cfattach qcgpio_fdt_ca = {
	sizeof(struct qcgpio_softc), qcgpio_fdt_match, qcgpio_fdt_attach, NULL,
	qcgpio_fdt_activate
};

void	qcgpio_fdt_config_pin(void *, uint32_t *, int);
int	qcgpio_fdt_get_pin(void *, uint32_t *);
void	qcgpio_fdt_set_pin(void *, uint32_t *, int);
void	*qcgpio_fdt_intr_establish_pin(void *, uint32_t *, int,
	    struct cpu_info *, int (*)(void *), void *, char *);

void	*qcgpio_fdt_intr_establish(void *, int *, int, struct cpu_info *,
	    int (*)(void *), void *, char *);
void	qcgpio_fdt_intr_disestablish(void *);
void	qcgpio_fdt_intr_enable(void *);
void	qcgpio_fdt_intr_disable(void *);
void	qcgpio_fdt_intr_barrier(void *);
int	qcgpio_fdt_intr(void *);

void	qcgpio_fdt_pinctrl_config_pin(struct qcgpio_softc *, const char *,
	    const char *, int, int);
void	qcgpio_fdt_pinctrl_config(struct qcgpio_softc *, int);
int	qcgpio_fdt_pinctrl(uint32_t, void *);

int
qcgpio_fdt_match(struct device *parent, void *match, void *aux)
{
	struct fdt_attach_args *faa = aux;

	return (OF_is_compatible(faa->fa_node, "qcom,glymur-tlmm") ||
	    OF_is_compatible(faa->fa_node, "qcom,mahua-tlmm") ||
	    OF_is_compatible(faa->fa_node, "qcom,sc7280-pinctrl") ||
	    OF_is_compatible(faa->fa_node, "qcom,sc8280xp-tlmm") ||
	    OF_is_compatible(faa->fa_node, "qcom,x1e80100-tlmm"));
}

void
qcgpio_fdt_attach(struct device *parent, struct device *self, void *aux)
{
	struct fdt_attach_args *faa = aux;
	struct qcgpio_softc *sc = (struct qcgpio_softc *)self;

	sc->sc_iot = faa->fa_iot;
	if (bus_space_map(sc->sc_iot, faa->fa_reg[0].addr, faa->fa_reg[0].size,
	    0, &sc->sc_ioh)) {
		printf(": can't map registers\n");
		return;
	}

	if (OF_is_compatible(faa->fa_node, "qcom,sc7280-pinctrl"))
		sc->sc_npins = 175;
	else if (OF_is_compatible(faa->fa_node, "qcom,sc8280xp-tlmm"))
		sc->sc_npins = 230;
	else if (OF_is_compatible(faa->fa_node, "qcom,glymur-tlmm"))
		sc->sc_npins = 250;
	else
		sc->sc_npins = 239;
	sc->sc_pin_ih = mallocarray(sc->sc_npins,
	    sizeof(*sc->sc_pin_ih), M_DEVBUF, M_WAITOK | M_ZERO);
	sc->sc_pin_intr_cfg = mallocarray(sc->sc_npins,
	    sizeof(*sc->sc_pin_intr_cfg), M_DEVBUF, M_WAITOK | M_ZERO);

	sc->sc_ih = fdt_intr_establish(faa->fa_node, IPL_BIO, qcgpio_fdt_intr,
	    sc, sc->sc_dev.dv_xname);
	if (sc->sc_ih == NULL) {
		printf(": can't establish interrupt\n");
		goto unmap;
	}

	if (OF_is_compatible(faa->fa_node, "qcom,x1e80100-tlmm")) {
		sc->sc_muxpins = qcgpio_fdt_x1e80100_pins;
		sc->sc_nmuxpins = nitems(qcgpio_fdt_x1e80100_pins);
	}

	if (sc->sc_nmuxpins > 0)
		pinctrl_register(faa->fa_node, qcgpio_fdt_pinctrl, sc);

	sc->sc_gc.gc_node = faa->fa_node;
	sc->sc_gc.gc_cookie = sc;
	sc->sc_gc.gc_config_pin = qcgpio_fdt_config_pin;
	sc->sc_gc.gc_get_pin = qcgpio_fdt_get_pin;
	sc->sc_gc.gc_set_pin = qcgpio_fdt_set_pin;
	sc->sc_gc.gc_intr_establish = qcgpio_fdt_intr_establish_pin;
	gpio_controller_register(&sc->sc_gc);

	sc->sc_ic.ic_node = faa->fa_node;
	sc->sc_ic.ic_cookie = sc;
	sc->sc_ic.ic_establish = qcgpio_fdt_intr_establish;
	sc->sc_ic.ic_disestablish = qcgpio_fdt_intr_disestablish;
	sc->sc_ic.ic_enable = qcgpio_fdt_intr_enable;
	sc->sc_ic.ic_disable = qcgpio_fdt_intr_disable;
	sc->sc_ic.ic_barrier = qcgpio_fdt_intr_barrier;
	fdt_intr_register(&sc->sc_ic);

	printf("\n");
	return;

unmap:
	if (sc->sc_ih)
		fdt_intr_disestablish(sc->sc_ih);
	free(sc->sc_pin_ih, M_DEVBUF, sc->sc_npins * sizeof(*sc->sc_pin_ih));
	free(sc->sc_pin_intr_cfg, M_DEVBUF,
	    sc->sc_npins * sizeof(*sc->sc_pin_intr_cfg));
	bus_space_unmap(sc->sc_iot, sc->sc_ioh, faa->fa_reg[0].size);
}

int
qcgpio_fdt_activate(struct device *self, int act)
{
	struct qcgpio_softc *sc = (struct qcgpio_softc *)self;
	int pin, rv = 0;

	switch (act) {
	case DVACT_SUSPEND:
		for (pin = 0; pin < sc->sc_npins; pin++) {
			if (sc->sc_pin_ih[pin].ih_func == NULL)
				continue;

			sc->sc_pin_intr_cfg[pin] =
			    HREAD4(sc, TLMM_GPIO_INTR_CFG(pin));
			if (!sc->sc_pin_ih[pin].ih_wakeup) {
				HCLR4(sc, TLMM_GPIO_INTR_CFG(pin),
				    TLMM_GPIO_INTR_CFG_INTR_ENABLE);
			}
		}
		break;
	case DVACT_RESUME:
		for (pin = 0; pin < sc->sc_npins; pin++) {
			if (sc->sc_pin_ih[pin].ih_func == NULL)
				continue;

			HWRITE4(sc, TLMM_GPIO_INTR_CFG(pin),
			    sc->sc_pin_intr_cfg[pin]);
		}
		break;
	}

	return rv;
}

void
qcgpio_fdt_config_pin(void *cookie, uint32_t *cells, int config)
{
	struct qcgpio_softc *sc = cookie;
	uint32_t pin = cells[0];

	if (pin >= sc->sc_npins)
		return;

	if (config & GPIO_CONFIG_OUTPUT)
		HSET4(sc, TLMM_GPIO_CFG(pin), TLMM_GPIO_CFG_OUT_EN);
	else
		HCLR4(sc, TLMM_GPIO_CFG(pin), TLMM_GPIO_CFG_OUT_EN);
}

int
qcgpio_fdt_get_pin(void *cookie, uint32_t *cells)
{
	struct qcgpio_softc *sc = cookie;
	uint32_t pin = cells[0];
	uint32_t flags = cells[1];
	uint32_t reg;
	int val;

	if (pin >= sc->sc_npins)
		return 0;

	reg = HREAD4(sc, TLMM_GPIO_IN_OUT(pin));
	val = !!(reg & TLMM_GPIO_IN_OUT_GPIO_IN);
	if (flags & GPIO_ACTIVE_LOW)
		val = !val;
	return val;
}

void
qcgpio_fdt_set_pin(void *cookie, uint32_t *cells, int val)
{
	struct qcgpio_softc *sc = cookie;
	uint32_t pin = cells[0];
	uint32_t flags = cells[1];

	if (pin >= sc->sc_npins)
		return;

	if (flags & GPIO_ACTIVE_LOW)
		val = !val;

	if (val) {
		HSET4(sc, TLMM_GPIO_IN_OUT(pin),
		    TLMM_GPIO_IN_OUT_GPIO_OUT);
	} else {
		HCLR4(sc, TLMM_GPIO_IN_OUT(pin),
		    TLMM_GPIO_IN_OUT_GPIO_OUT);
	}
}

void *
qcgpio_fdt_intr_establish_pin(void *cookie, uint32_t *cells, int ipl,
    struct cpu_info *ci, int (*func)(void *), void *arg, char *name)
{
	struct qcgpio_softc *sc = cookie;
	uint32_t icells[2];

	icells[0] = cells[0];
	icells[1] = 3; /* both edges */

	return qcgpio_fdt_intr_establish(sc, icells, ipl, ci, func, arg, name);
}

void *
qcgpio_fdt_intr_establish(void *cookie, int *cells, int ipl,
    struct cpu_info *ci, int (*func)(void *), void *arg, char *name)
{
	struct qcgpio_softc *sc = cookie;
	uint32_t reg;
	int pin = cells[0];
	int level = cells[1];

	if (pin < 0 || pin >= sc->sc_npins)
		return NULL;

	sc->sc_pin_ih[pin].ih_func = func;
	sc->sc_pin_ih[pin].ih_arg = arg;
	sc->sc_pin_ih[pin].ih_pin = pin;
	sc->sc_pin_ih[pin].ih_sc = sc;

	if (ipl & IPL_WAKEUP) {
		sc->sc_pin_ih[pin].ih_wakeup = 1;
		intr_set_wakeup(sc->sc_ih);
	}

	reg = HREAD4(sc, TLMM_GPIO_INTR_CFG(pin));
	reg &= ~TLMM_GPIO_INTR_CFG_INTR_DECT_CTL_MASK;
	reg &= ~TLMM_GPIO_INTR_CFG_INTR_POL_CTL;
	switch (level) {
	case 1:
		reg |= TLMM_GPIO_INTR_CFG_INTR_DECT_CTL_EDGE_POS |
		    TLMM_GPIO_INTR_CFG_INTR_POL_CTL;
		break;
	case 2:
		reg |= TLMM_GPIO_INTR_CFG_INTR_DECT_CTL_EDGE_NEG |
		    TLMM_GPIO_INTR_CFG_INTR_POL_CTL;
		break;
	case 3:
		reg |= TLMM_GPIO_INTR_CFG_INTR_DECT_CTL_EDGE_BOTH;
		break;
	case 4:
		reg |= TLMM_GPIO_INTR_CFG_INTR_DECT_CTL_LEVEL |
		    TLMM_GPIO_INTR_CFG_INTR_POL_CTL;
		break;
	case 8:
		reg |= TLMM_GPIO_INTR_CFG_INTR_DECT_CTL_LEVEL;
		break;
	default:
		printf("%s: unsupported interrupt mode/polarity\n",
		    sc->sc_dev.dv_xname);
		break;
	}
	reg &= ~TLMM_GPIO_INTR_CFG_TARGET_PROC_MASK;
	reg |= TLMM_GPIO_INTR_CFG_TARGET_PROC_RPM;
	reg |= TLMM_GPIO_INTR_CFG_INTR_RAW_STATUS_EN;
	reg |= TLMM_GPIO_INTR_CFG_INTR_ENABLE;
	HWRITE4(sc, TLMM_GPIO_INTR_CFG(pin), reg);

	return &sc->sc_pin_ih[pin];
}

void
qcgpio_fdt_intr_disestablish(void *cookie)
{
	struct qcgpio_intrhand *ih = cookie;

	qcgpio_fdt_intr_disable(cookie);
	ih->ih_func = NULL;
}

void
qcgpio_fdt_intr_enable(void *cookie)
{
	struct qcgpio_intrhand *ih = cookie;
	struct qcgpio_softc *sc = ih->ih_sc;
	int pin = ih->ih_pin;

	if (pin < 0 || pin >= sc->sc_npins)
		return;

	HSET4(sc, TLMM_GPIO_INTR_CFG(pin),
	    TLMM_GPIO_INTR_CFG_INTR_ENABLE);
}

void
qcgpio_fdt_intr_disable(void *cookie)
{
	struct qcgpio_intrhand *ih = cookie;
	struct qcgpio_softc *sc = ih->ih_sc;
	int pin = ih->ih_pin;

	if (pin < 0 || pin >= sc->sc_npins)
		return;

	HCLR4(sc, TLMM_GPIO_INTR_CFG(pin),
	    TLMM_GPIO_INTR_CFG_INTR_ENABLE);
}

void
qcgpio_fdt_intr_barrier(void *cookie)
{
	struct qcgpio_intrhand *ih = cookie;
	struct qcgpio_softc *sc = ih->ih_sc;

	intr_barrier(sc->sc_ih);
}

int
qcgpio_fdt_intr(void *arg)
{
	struct qcgpio_softc *sc = arg;
	int pin, handled = 0;
	uint32_t stat;

	for (pin = 0; pin < sc->sc_npins; pin++) {
		if (sc->sc_pin_ih[pin].ih_func == NULL)
			continue;
#ifdef SUSPEND
		/*
		 * If we're suspend and this is not a wakeup pin,
		 * ignore the event and stay suspended.
		 */
		if (cpu_suspended && !sc->sc_pin_ih[pin].ih_wakeup)
			continue;
#endif

		stat = HREAD4(sc, TLMM_GPIO_INTR_STATUS(pin));
		if (stat & TLMM_GPIO_INTR_STATUS_INTR_STATUS) {
			sc->sc_pin_ih[pin].ih_func(sc->sc_pin_ih[pin].ih_arg);
			handled = 1;
		}
		HWRITE4(sc, TLMM_GPIO_INTR_STATUS(pin),
		    stat & ~TLMM_GPIO_INTR_STATUS_INTR_STATUS);
	}

	return handled;
}

void
qcgpio_fdt_pinctrl_config_pin(struct qcgpio_softc *sc, const char *name,
    const char *function, int bias, int drive)
{
	uint32_t reg;
	int i, func;

	for (i = 0; i < sc->sc_nmuxpins; i++) {
		if (strcmp(name, sc->sc_muxpins[i].name) == 0)
			break;
	}
	if (i == sc->sc_nmuxpins) {
		DPRINTF(1, "%s: unknown pin %s\n", sc->sc_dev.dv_xname, name);
		return;
	}

	reg = HREAD4(sc, TLMM_GPIO_CFG(sc->sc_muxpins[i].pin));

	if (strlen(function) > 0) {
		for (func = 0; func < QCGPIO_FDT_NFUNC; func++) {
			if (sc->sc_muxpins[i].func[func] &&
			    strcmp(function, sc->sc_muxpins[i].func[func]) == 0)
				break;
		}
		if (func == QCGPIO_FDT_NFUNC) {
			printf("%s: unknown function %s for %s\n",
			    sc->sc_dev.dv_xname, function, name);
			return;
		}
		reg &= ~TLMM_GPIO_CFG_FUNC_SEL_MASK;
		reg |= TLMM_GPIO_CFG_FUNC_SEL(func);
	}

	reg &= ~TLMM_GPIO_CFG_PULL_MASK;
	reg |= bias;

	if (drive >= 2) {
		reg &= ~TLMM_GPIO_CFG_DRV_STRENGTH_MASK;
		reg |= TLMM_GPIO_CFG_DRV_STRENGTH(drive);
	}

	HWRITE4(sc, TLMM_GPIO_CFG(sc->sc_muxpins[i].pin), reg);
}

void
qcgpio_fdt_pinctrl_config(struct qcgpio_softc *sc, int node)
{
	char function[32];
	char *pins, *pin;
	int bias, drive, len;

	memset(function, 0, sizeof(function));
	OF_getprop(node, "function", function, sizeof(function));
	function[sizeof(function) - 1] = 0;

	if (OF_getpropbool(node, "bias-pull-up"))
		bias = TLMM_GPIO_CFG_PULL_UP;
	else if (OF_getpropbool(node, "bias-pull-down"))
		bias = TLMM_GPIO_CFG_PULL_DOWN;
	else if (OF_getpropbool(node, "bias-bus-hold"))
		bias = TLMM_GPIO_CFG_PULL_KEEPER;
	else
		bias = TLMM_GPIO_CFG_PULL_DISABLE;

	drive = OF_getpropint(node, "drive-strength", 0);

	len = OF_getproplen(node, "pins");
	if (len <= 0)
		return;

	pins = malloc(len, M_TEMP, M_WAITOK);
	OF_getprop(node, "pins", pins, len);

	pin = pins;
	while (pin < pins + len) {
		qcgpio_fdt_pinctrl_config_pin(sc, pin, function, bias, drive);
		pin += strlen(pin) + 1;
	}

	free(pins, M_TEMP, len);
}

int
qcgpio_fdt_pinctrl(uint32_t phandle, void *cookie)
{
	struct qcgpio_softc *sc = cookie;
	int node, child;

	node = OF_getnodebyphandle(phandle);
	if (node == 0)
		return -1;

	if (OF_getproplen(node, "pins") > 0) {
		/* Single node. */
		qcgpio_fdt_pinctrl_config(sc, node);
	} else {
		/* Grouping of multiple nodes. */
		for (child = OF_child(node); child; child = OF_peer(child))
			qcgpio_fdt_pinctrl_config(sc, child);
	}

	return 0;
}
