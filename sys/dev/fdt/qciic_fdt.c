/*	$OpenBSD: qciic_fdt.c,v 1.8 2026/12/16 22:24:49 kettenis Exp $	*/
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
#include <sys/systm.h>
#include <sys/device.h>
#include <sys/malloc.h>

#include <machine/bus.h>
#include <machine/intr.h>
#include <machine/fdt.h>

#include <dev/ofw/openfirm.h>
#include <dev/ofw/ofw_clock.h>
#include <dev/ofw/ofw_gpio.h>
#include <dev/ofw/ofw_pinctrl.h>
#include <dev/ofw/fdt.h>

#define _I2C_PRIVATE
#include <dev/i2c/i2cvar.h>

/* Registers */
#define GENI_SER_M_CLK_CFG		0x048
#define  GENI_SER_M_CLK_EN		(1 << 0)
#define  GENI_SER_M_CLK_DIV_SHIFT	4
#define GENI_CLK_SEL			0x07c
#define GENI_I2C_TX_TRANS_LEN		0x26c
#define GENI_I2C_RX_TRANS_LEN		0x270
#define GENI_I2C_SCL_COUNTERS		0x278
#define  GENI_I2C_SCL_HIGH_SHIFT	20
#define  GENI_I2C_SCL_LOW_SHIFT		10
#define GENI_RX_PACKING_CFG0		0x284
#define  GENI_RX_PACKING_CFG0_BYTE	0x0007f8fe
#define GENI_M_CMD0			0x600
#define  GENI_M_CMD0_OPCODE_I2C_WRITE	(0x1 << 27)
#define  GENI_M_CMD0_OPCODE_I2C_READ	(0x2 << 27)
#define  GENI_M_CMD0_SLV_ADDR_SHIFT	9
#define  GENI_M_CMD0_STOP_STRETCH	(1 << 2)
#define GENI_M_IRQ_STATUS		0x610
#define GENI_M_IRQ_CLEAR		0x618
#define  GENI_M_IRQ_CMD_DONE		(1 << 0)
#define  GENI_M_IRQ_NACK		(1 << 10)
#define  GENI_M_IRQ_BUS_PROTO		(1 << 12)
#define  GENI_M_IRQ_ARB_LOST		(1 << 13)
#define  GENI_M_IRQ_ERROR		(GENI_M_IRQ_NACK | \
					 GENI_M_IRQ_BUS_PROTO | \
					 GENI_M_IRQ_ARB_LOST)
#define GENI_TX_FIFO			0x700
#define GENI_RX_FIFO			0x780
#define GENI_TX_FIFO_STATUS		0x800
#define GENI_RX_FIFO_STATUS		0x804
#define  GENI_RX_FIFO_STATUS_WC(val)	((val) & 0xffffff)

/*
 * SE timing for a 100 kHz bus off the 19.2 MHz serial clock.  The counters
 * are in divided clock ticks, so t_cycle * div / 19.2 MHz is the bit period.
 */
#define GENI_I2C_100KHZ_CLK_DIV		7
#define GENI_I2C_100KHZ_SCL_HIGH	10
#define GENI_I2C_100KHZ_SCL_LOW		12
#define GENI_I2C_100KHZ_SCL_CYCLE	26

#define HREAD4(sc, reg)							\
	(bus_space_read_4((sc)->sc_iot, (sc)->sc_ioh, (reg)))
#define HWRITE4(sc, reg, val)						\
	bus_space_write_4((sc)->sc_iot, (sc)->sc_ioh, (reg), (val))

struct qciic_fdt_softc {
	struct device		sc_dev;
	bus_space_tag_t		sc_iot;
	bus_space_handle_t	sc_ioh;

	int			sc_node;
	struct device		*sc_iic;

	struct i2c_controller	sc_ic;
};

int	qciic_fdt_match(struct device *, void *, void *);
void	qciic_fdt_attach(struct device *, struct device *, void *);

const struct cfattach qciic_fdt_ca = {
	sizeof (struct qciic_fdt_softc), qciic_fdt_match, qciic_fdt_attach
};

int	qciic_fdt_acquire_bus(void *, int);
void	qciic_fdt_release_bus(void *, int);
int	qciic_fdt_exec(void *, i2c_op_t, i2c_addr_t, const void *, size_t,
	    void *, size_t, int);

void	*qciic_fdt_i2c_intr_establish(void *, void *, int, int (*)(void *),
	    void *, const char *);
void	qciic_fdt_i2c_intr_disestablish(void *, void *);
const char *qciic_fdt_i2c_intr_string(void *, void *);

void	qciic_fdt_bus_scan(struct device *, struct i2cbus_attach_args *,
	    void *);

int
qciic_fdt_match(struct device *parent, void *match, void *aux)
{
	struct fdt_attach_args *faa = aux;

	return OF_is_compatible(faa->fa_node, "qcom,geni-i2c");
}

void
qciic_fdt_attach(struct device *parent, struct device *self, void *aux)
{
	struct qciic_fdt_softc *sc = (struct qciic_fdt_softc *)self;
	struct fdt_attach_args *faa = aux;
	struct i2cbus_attach_args iba;
	uint32_t freq;

	sc->sc_node = faa->fa_node;

	sc->sc_iot = faa->fa_iot;
	if (bus_space_map(sc->sc_iot, faa->fa_reg[0].addr, faa->fa_reg[0].size,
	    0, &sc->sc_ioh)) {
		printf(": can't map registers\n");
		return;
	}

	printf("\n");

	pinctrl_byname(sc->sc_node, "default");

	sc->sc_ic.ic_cookie = sc;
	sc->sc_ic.ic_acquire_bus = qciic_fdt_acquire_bus;
	sc->sc_ic.ic_release_bus = qciic_fdt_release_bus;
	sc->sc_ic.ic_exec = qciic_fdt_exec;
	sc->sc_ic.ic_intr_establish = qciic_fdt_i2c_intr_establish;
	sc->sc_ic.ic_intr_disestablish = qciic_fdt_i2c_intr_disestablish;
	sc->sc_ic.ic_intr_string = qciic_fdt_i2c_intr_string;

	clock_enable(sc->sc_node, "se");

	/*
	 * The firmware only configures the SEs it uses itself.  If RX packing
	 * is not set up for byte transfers, this SE has been left
	 * unconfigured, so program the clock source, divider, SCL timing and
	 * packing ourselves.  Only 100 kHz is implemented; an SE asking for
	 * anything else is left alone.
	 */
	if (HREAD4(sc, GENI_RX_PACKING_CFG0) != GENI_RX_PACKING_CFG0_BYTE) {
		freq = OF_getpropint(sc->sc_node, "clock-frequency", 100000);
		if (freq != 100000) {
			printf("%s: unconfigured SE wants %u Hz\n",
			    sc->sc_dev.dv_xname, freq);
			return;
		}
		HWRITE4(sc, GENI_CLK_SEL, 0);
		HWRITE4(sc, GENI_SER_M_CLK_CFG,
		    (GENI_I2C_100KHZ_CLK_DIV << GENI_SER_M_CLK_DIV_SHIFT) |
		    GENI_SER_M_CLK_EN);
		HWRITE4(sc, GENI_I2C_SCL_COUNTERS,
		    (GENI_I2C_100KHZ_SCL_HIGH << GENI_I2C_SCL_HIGH_SHIFT) |
		    (GENI_I2C_100KHZ_SCL_LOW << GENI_I2C_SCL_LOW_SHIFT) |
		    GENI_I2C_100KHZ_SCL_CYCLE);
		HWRITE4(sc, GENI_RX_PACKING_CFG0, GENI_RX_PACKING_CFG0_BYTE);
	}

	memset(&iba, 0, sizeof(iba));
	iba.iba_name = "iic";
	iba.iba_tag = &sc->sc_ic;
	iba.iba_bus_scan = qciic_fdt_bus_scan;
	iba.iba_bus_scan_arg = &sc->sc_node;
	config_found(&sc->sc_dev, &iba, iicbus_print);
}

int
qciic_fdt_acquire_bus(void *cookie, int flags)
{
	return 0;
}

void
qciic_fdt_release_bus(void *cookie, int flags)
{
}

void
qciic_fdt_rx_fifo_drain(struct qciic_fdt_softc *sc)
{
	uint32_t stat;
	int n;

	for (n = 0; n < 64; n++) {
		stat = HREAD4(sc, GENI_RX_FIFO_STATUS);
		if (GENI_RX_FIFO_STATUS_WC(stat) == 0)
			break;
		(void)HREAD4(sc, GENI_RX_FIFO);
	}
}

int
qciic_fdt_wait(struct qciic_fdt_softc *sc, uint32_t bits)
{
	uint32_t stat, err = 0;
	int timo;

	for (timo = 50000; timo > 0; timo--) {
		stat = HREAD4(sc, GENI_M_IRQ_STATUS);
		err = stat & GENI_M_IRQ_ERROR;
		if (err || (stat & bits))
			break;
		delay(10);
	}
	if (timo == 0)
		return ETIMEDOUT;

	/*
	 * An error can arrive before the command finishes.  Give it a
	 * moment to settle rather than leaving the serial engine busy.
	 */
	if (err) {
		for (timo = 1000; timo > 0; timo--) {
			stat = HREAD4(sc, GENI_M_IRQ_STATUS);
			if (stat & bits)
				break;
			delay(10);
		}

		if (err & GENI_M_IRQ_NACK)
			return ENXIO;

		return EIO;
	}

	return 0;
}

int
qciic_fdt_read(struct qciic_fdt_softc *sc, uint8_t *buf, size_t len)
{
	uint32_t stat, word;
	int timo, i;

	word = 0;
	for (i = 0; i < len; i++) {
		if ((i % 4) == 0) {
			for (timo = 50000; timo > 0; timo--) {
				stat = HREAD4(sc, GENI_RX_FIFO_STATUS);
				if (GENI_RX_FIFO_STATUS_WC(stat) > 0)
					break;
				delay(10);
			}
			if (timo == 0)
				return ETIMEDOUT;
			word = HREAD4(sc, GENI_RX_FIFO);
		}
		buf[i] = word >> ((i % 4) * 8);
	}

	return 0;
}

int
qciic_fdt_write(struct qciic_fdt_softc *sc, const uint8_t *buf, size_t len)
{
	uint32_t stat, word;
	int timo, i;

	word = 0;
	for (i = 0; i < len; i++) {
		word |= buf[i] << ((i % 4) * 8);
		if ((i % 4) == 3 || i == (len - 1)) {
			for (timo = 50000; timo > 0; timo--) {
				stat = HREAD4(sc, GENI_TX_FIFO_STATUS);
				if (stat < 16)
					break;
				delay(10);
			}
			if (timo == 0)
				return ETIMEDOUT;
			HWRITE4(sc, GENI_TX_FIFO, word);
			word = 0;
		}
	}

	return 0;
}

int
qciic_fdt_exec(void *cookie, i2c_op_t op, i2c_addr_t addr, const void *cmd,
    size_t cmdlen, void *buf, size_t buflen, int flags)
{
	struct qciic_fdt_softc *sc = cookie;
	uint32_t m_cmd, m_param, stat;
	const uint8_t *data;
	size_t len, tmplen;
	uint8_t tmpbuf[4];
	int error;

	/* A previous failed transfer can leave data in the FIFO. */
	qciic_fdt_rx_fifo_drain(sc);

	m_param = addr << GENI_M_CMD0_SLV_ADDR_SHIFT;
	m_param |= GENI_M_CMD0_STOP_STRETCH;

	/*
	 * For write operations we need to write all data in a single
	 * operation.
	 */
	len = cmdlen;
	if (I2C_OP_WRITE_P(op)) {
		len += buflen;
		buflen = 0;
	}

	if (buflen == 0 && I2C_OP_STOP_P(op))
		m_param &= ~GENI_M_CMD0_STOP_STRETCH;

	if (len > 0) {
		stat = HREAD4(sc, GENI_M_IRQ_STATUS);
		HWRITE4(sc, GENI_M_IRQ_CLEAR, stat);
		HWRITE4(sc, GENI_I2C_TX_TRANS_LEN, len);
		m_cmd = GENI_M_CMD0_OPCODE_I2C_WRITE | m_param;
		HWRITE4(sc, GENI_M_CMD0, m_cmd);

		/* Write as many complete words as we can. */
		data = cmd;
		while (cmdlen > 4) {
			error = qciic_fdt_write(sc, data, 4);
			if (error)
				return error;
			data += 4;
			cmdlen -= 4;
			len -= 4;
		}

		/* Stick remaining bytes in a word-sized temporary buffer. */
		tmplen = 0;
		while (cmdlen > 0) {
			tmpbuf[tmplen++] = *data++;
			cmdlen--;
			len--;
		}

		/* Switch buffers and top-up the temporary buffer. */
		data = buf;
		while (len > 0 && tmplen < 4) {
			tmpbuf[tmplen++] = *data++;
			len--;
		}

		/* Write the temporary buffer. */
		error = qciic_fdt_write(sc, tmpbuf, tmplen);
		if (error)
			return error;

		/* Write remaining data. */
		error = qciic_fdt_write(sc, data, len);
		if (error)
			return error;

		error = qciic_fdt_wait(sc, GENI_M_IRQ_CMD_DONE);
		if (error)
			return error;
	}

	if (buflen == 0)
		return 0;

	if (I2C_OP_STOP_P(op))
		m_param &= ~GENI_M_CMD0_STOP_STRETCH;

	KASSERT(I2C_OP_READ_P(op));

	stat = HREAD4(sc, GENI_M_IRQ_STATUS);
	HWRITE4(sc, GENI_M_IRQ_CLEAR, stat);
	HWRITE4(sc, GENI_I2C_RX_TRANS_LEN, buflen);
	m_cmd = GENI_M_CMD0_OPCODE_I2C_READ | m_param;
	HWRITE4(sc, GENI_M_CMD0, m_cmd);

	error = qciic_fdt_read(sc, buf, buflen);
	if (error)
		return error;

	return qciic_fdt_wait(sc, GENI_M_IRQ_CMD_DONE);
}

void *
qciic_fdt_i2c_intr_establish(void *cookie, void *ih, int level,
    int (*func)(void *), void *arg, const char *name)
{
	int node = *(int *)ih;

	return fdt_intr_establish(node, level, func, arg, (char *)name);
}

void
qciic_fdt_i2c_intr_disestablish(void *cookie, void *ih)
{
	fdt_intr_disestablish(ih);
}

const char *
qciic_fdt_i2c_intr_string(void *cookie, void *ih)
{
	static char irqstr[64];

	snprintf(irqstr, sizeof(irqstr), "irq");

	return irqstr;
}

void
qciic_fdt_bus_scan(struct device *self, struct i2cbus_attach_args *iba, void *aux)
{
	int iba_node = *(int *)aux;
	extern int iic_print(void *, const char *);
	struct i2c_attach_args ia;
	char *compat;
	uint32_t reg[1];
	int node;
	int len;

	for (node = OF_child(iba_node); node; node = OF_peer(node)) {
		if (!OF_is_enabled(node))
			continue;

		memset(reg, 0, sizeof(reg));
		if (OF_getprop(node, "reg", &reg, sizeof(reg)) != sizeof(reg))
			continue;

		if (OF_getpropstr(node, "compatible", &compat, &len) == -1)
			continue;

		memset(&ia, 0, sizeof(ia));
		ia.ia_tag = iba->iba_tag;
		ia.ia_addr = bemtoh32(&reg[0]);
		ia.ia_name = compat;
		ia.ia_namelen = len - 1;
		ia.ia_cookie = &node;
		ia.ia_intr = &node;

		/* Quirk for ihidev(4) */
		if (strcmp(compat, "hid-over-i2c") == 0) {
			ia.ia_name = "ihidev";
			ia.ia_namelen = 0;
			ia.ia_size = OF_getpropint(node, "hid-descr-addr", 0);
			ia.ia_cookie = compat;
		}

		config_found(self, &ia, iic_print);

		OF_freepropstr(compat, len);
	}
}
