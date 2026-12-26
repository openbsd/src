/*	$OpenBSD: isl9241.c,v 1.2 2026/12/26 05:41:15 mglocker Exp $ */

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
 * Driver for the Renesas ISL9241 battery charger.  The charge parameters are
 * read from the SBS (Smart Battery System) gauge sitting on the same bus.
 * The gauge is required: without it there is nothing to derive the charge
 * current from, so the driver does not attach.
 *
 * The system firmware shares this bus and owns the charge voltage ceiling,
 * which it holds below the pack's rated charge voltage.  This driver only
 * reads that register.
 *
 * Based on the Renesas ISL9241 data sheet.
 */

#include <sys/param.h>
#include <sys/systm.h>
#include <sys/device.h>
#include <sys/types.h>
#include <sys/sensors.h>

#include <dev/i2c/i2cvar.h>

//#define ISLCHG_DEBUG
#ifdef ISLCHG_DEBUG
int islchg_debug = 1;
#define DPRINTF(l, x...) do { if ((l) <= islchg_debug) printf(x); } while (0)
#else
#define DPRINTF(l, x...)
#endif

/*
 * ISL9241 registers.
 */
#define ISLCHG_ISL9241_REG_CHARGE_CURR_LIMIT	0x14	/* RW */
#define ISLCHG_ISL9241_REG_MAX_SYS_VOLT		0x15	/* RW */
#define ISLCHG_ISL9241_REG_ADAPTER_CURR_LIMIT2	0x3b	/* RW */
#define ISLCHG_ISL9241_REG_MIN_SYS_VOLT		0x3e	/* RW */
#define ISLCHG_ISL9241_REG_ADAPTER_CURR_LIMIT1	0x3f	/* RW */
#define ISLCHG_ISL9241_REG_MAN_ID		0xfe	/* RO */
#define ISLCHG_ISL9241_REG_DEV_ID		0xff	/* RO */

/*
 * SBS battery registers.
 * The SMBus Smart Battery specification assigns the battery address 0x0b.
 */
#define ISLCHG_SBS_ADDR				0x0b
#define ISLCHG_SBS_REG_TEMPERATURE		0x08	/* RO */
#define ISLCHG_SBS_REG_CHARGING_CURRENT		0x14	/* RO */
#define ISLCHG_SBS_REG_CHARGING_VOLTAGE		0x15	/* RO */

/*
 * MinSystemVoltage, in mV.  The register defaults to 0, which disables
 * charging altogether.
 * XXX Derive from the pack's design voltage.
 */
#define ISLCHG_SYS_VOLT_MIN	12032	/* four cells at 3.0 V, 64 mV step */

/*
 * Adapter input current limit, in mA.  2848 mA at 20 V is 57 W, which fits
 * inside the 60 W contract sampdic(4) negotiates with the stock adapter.
 * A source offering less is not accounted for.
 * XXX Derive from the PD contract sampdic(4) negotiated.
 */
#define ISLCHG_ADAPTER_CURR	2848

/*
 * Plausibility bounds on the gauge reply.  A value outside these is a
 * mis-clocked transfer, not a request from the pack.  Zero is excepted:
 * SBS uses it to ask for charging to stop.
 */
#define ISLCHG_TEMP_MIN		2500	/* 0.1 K, -23 C */
#define ISLCHG_TEMP_MAX		3500	/* 0.1 K, +77 C */
#define ISLCHG_CURR_PLAUSIBLE	6000	/* mA, above any real pack request */

/* Stop charging above this pack temperature. */
#define ISLCHG_TEMP_LIMIT	3182	/* 0.1 K, +45 C */

/* Register programming steps. */
#define ISLCHG_CURR_STEP	4	/* mA, ChargeCurrentLimit bits 12:2 */

#define ISLCHG_REFRESH_INTERVAL	5	/* seconds */
#define ISLCHG_RETRIES		3

/* Sensor indices. */
enum islchg_sensors {
	ISLCHG_SENSOR_ISL9241_LIMIT,
	ISLCHG_SENSOR_ISL9241_VOLTAGE,
	ISLCHG_SENSOR_ISL9241_ADAPTER,
	ISLCHG_SENSOR_SBS_TEMP,
	ISLCHG_NSENSORS
};

struct islchg_softc {
	struct device		sc_dev;
	i2c_tag_t		sc_tag;
	int			sc_addr;

	struct ksensor		sc_sensor[ISLCHG_NSENSORS];
	struct ksensordev	sc_sensordev;
};

int	islchg_match(struct device *, void *, void *);
void	islchg_attach(struct device *, struct device *, void *);
int	islchg_read_word(struct islchg_softc *, int, uint8_t, uint16_t *);
int	islchg_write_word(struct islchg_softc *, int, uint8_t, uint16_t);
void	islchg_set_min_voltage(struct islchg_softc *);
void	islchg_set_adapter_limit(struct islchg_softc *);
void	islchg_set_charge_params(struct islchg_softc *);
void	islchg_update_sensors(struct islchg_softc *);
void	islchg_refresh(void *);

const struct cfattach islchg_ca = {
	sizeof(struct islchg_softc), islchg_match, islchg_attach
};

struct cfdriver islchg_cd = {
	NULL, "islchg", DV_DULL
};

int
islchg_match(struct device *parent, void *match, void *aux)
{
	struct i2c_attach_args *ia = aux;

	if (strcmp(ia->ia_name, "isil,isl9241") == 0)
		return 1;

	return 0;
}

void
islchg_attach(struct device *parent, struct device *self, void *aux)
{
	struct islchg_softc *sc = (struct islchg_softc *)self;
	struct i2c_attach_args *ia = aux;
	uint16_t man, dev, sbs_temp;
	int i;

	sc->sc_tag = ia->ia_tag;
	sc->sc_addr = ia->ia_addr;

	if (islchg_read_word(sc, sc->sc_addr, ISLCHG_ISL9241_REG_MAN_ID,
	    &man) || islchg_read_word(sc, sc->sc_addr,
	    ISLCHG_ISL9241_REG_DEV_ID, &dev)) {
		printf(": can't read device id\n");
		return;
	}

	if (islchg_read_word(sc, ISLCHG_SBS_ADDR, ISLCHG_SBS_REG_TEMPERATURE,
	    &sbs_temp)) {
		printf(": no SBS battery at 0x%02x\n", ISLCHG_SBS_ADDR);
		return;
	}

	/* Sensor framework setup. */
	strlcpy(sc->sc_sensor[ISLCHG_SENSOR_ISL9241_LIMIT].desc,
	    "charge current limit", sizeof(sc->sc_sensor[0].desc));
	sc->sc_sensor[ISLCHG_SENSOR_ISL9241_LIMIT].type = SENSOR_AMPS;

	strlcpy(sc->sc_sensor[ISLCHG_SENSOR_ISL9241_VOLTAGE].desc,
	    "max system voltage", sizeof(sc->sc_sensor[0].desc));
	sc->sc_sensor[ISLCHG_SENSOR_ISL9241_VOLTAGE].type = SENSOR_VOLTS_DC;

	strlcpy(sc->sc_sensor[ISLCHG_SENSOR_ISL9241_ADAPTER].desc,
	    "adapter current limit", sizeof(sc->sc_sensor[0].desc));
	sc->sc_sensor[ISLCHG_SENSOR_ISL9241_ADAPTER].type = SENSOR_AMPS;

	strlcpy(sc->sc_sensor[ISLCHG_SENSOR_SBS_TEMP].desc,
	    "battery temperature", sizeof(sc->sc_sensor[0].desc));
	sc->sc_sensor[ISLCHG_SENSOR_SBS_TEMP].type = SENSOR_TEMP;

	strlcpy(sc->sc_sensordev.xname, sc->sc_dev.dv_xname,
	    sizeof(sc->sc_sensordev.xname));
	for (i = 0; i < ISLCHG_NSENSORS; i++) {
		sc->sc_sensor[i].flags |= SENSOR_FINVALID;
		sensor_attach(&sc->sc_sensordev, &sc->sc_sensor[i]);
	}
	sensordev_install(&sc->sc_sensordev);

	if (sensor_task_register(sc, islchg_refresh,
	    ISLCHG_REFRESH_INTERVAL) == NULL) {
		printf(": can't register update task\n");
		return;
	}

	printf("\n");

	DPRINTF(1, "%s: manufacturer id 0x%04x, device id 0x%04x\n",
	    sc->sc_dev.dv_xname, man, dev);
}

int
islchg_read_word(struct islchg_softc *sc, int addr, uint8_t reg, uint16_t *val)
{
	uint8_t cmd = reg;
	uint16_t rsp;
	int error = 0, i;

	for (i = 0; i < ISLCHG_RETRIES; i++) {
		if (i > 0)
			delay(1000);
		iic_acquire_bus(sc->sc_tag, I2C_F_POLL);
		error = iic_exec(sc->sc_tag, I2C_OP_READ_WITH_STOP, addr,
		    &cmd, sizeof(cmd), &rsp, sizeof(rsp), I2C_F_POLL);
		iic_release_bus(sc->sc_tag, I2C_F_POLL);
		if (error == 0)
			break;
	}

	if (error) {
		DPRINTF(1, "%s: can't read register 0x%02x at 0x%02x "
		    "(error=%d)\n", sc->sc_dev.dv_xname, reg, addr, error);
		return error;
	}

	*val = rsp;

	return 0;
}

int
islchg_write_word(struct islchg_softc *sc, int addr, uint8_t reg, uint16_t val)
{
	uint8_t cmd[3];
	int error = 0, i;

	cmd[0] = reg;
	cmd[1] = val & 0xff;
	cmd[2] = val >> 8;

	for (i = 0; i < ISLCHG_RETRIES; i++) {
		if (i > 0)
			delay(1000);
		iic_acquire_bus(sc->sc_tag, I2C_F_POLL);
		error = iic_exec(sc->sc_tag, I2C_OP_WRITE_WITH_STOP, addr,
		    cmd, sizeof(cmd), NULL, 0, I2C_F_POLL);
		iic_release_bus(sc->sc_tag, I2C_F_POLL);
		if (error == 0)
			break;
	}

	if (error) {
		DPRINTF(1, "%s: can't write register 0x%02x at 0x%02x "
		    "(error=%d)\n", sc->sc_dev.dv_xname, reg, addr, error);
		return error;
	}

	return 0;
}

void
islchg_set_min_voltage(struct islchg_softc *sc)
{
	/*
	 * MinSystemVoltage defaults to 0, which disables charging
	 * altogether, so it has to be programmed.
	 */
	islchg_write_word(sc, sc->sc_addr,
	    ISLCHG_ISL9241_REG_MIN_SYS_VOLT, ISLCHG_SYS_VOLT_MIN);
}

void
islchg_set_adapter_limit(struct islchg_softc *sc)
{
	/*
	 * Two limits exist; the charger picks between them on the ACOK edge,
	 * and which one is live depends on how the firmware left Control3
	 * bit 14.  Program both so it doesn't matter.
	 */
	islchg_write_word(sc, sc->sc_addr,
	    ISLCHG_ISL9241_REG_ADAPTER_CURR_LIMIT1, ISLCHG_ADAPTER_CURR);
	islchg_write_word(sc, sc->sc_addr,
	    ISLCHG_ISL9241_REG_ADAPTER_CURR_LIMIT2, ISLCHG_ADAPTER_CURR);
}

void
islchg_set_charge_params(struct islchg_softc *sc)
{
	uint16_t sbs_temp, sbs_volt, sbs_curr;

	/*
	 * The SBS gauge is a second chip on the same bus.  It NAKs reads
	 * while it is busy, which is routine and says nothing about the
	 * charger, so a failure here only costs us this refresh.
	 */
	if (islchg_read_word(sc, ISLCHG_SBS_ADDR,
	    ISLCHG_SBS_REG_TEMPERATURE, &sbs_temp) != 0 ||
	    islchg_read_word(sc, ISLCHG_SBS_ADDR,
	    ISLCHG_SBS_REG_CHARGING_VOLTAGE, &sbs_volt) != 0 ||
	    islchg_read_word(sc, ISLCHG_SBS_ADDR,
	    ISLCHG_SBS_REG_CHARGING_CURRENT, &sbs_curr) != 0)
		goto invalid;

	if (sbs_temp < ISLCHG_TEMP_MIN || sbs_temp > ISLCHG_TEMP_MAX) {
		DPRINTF(1, "%s: implausible temperature %u, skipping\n",
		    sc->sc_dev.dv_xname, sbs_temp);
		goto invalid;
	}

	sc->sc_sensor[ISLCHG_SENSOR_SBS_TEMP].value = sbs_temp * 100000;
	sc->sc_sensor[ISLCHG_SENSOR_SBS_TEMP].flags &= ~SENSOR_FINVALID;

	/*
	 * SBS defines zero in either register as "don't charge me", which a
	 * full pack reports.  Honour it rather than treating it as a bad
	 * transfer.
	 */
	if (sbs_volt == 0 || sbs_curr == 0) {
		sbs_curr = 0;
	} else if (sbs_curr > ISLCHG_CURR_PLAUSIBLE) {
		DPRINTF(1, "%s: implausible charge current %u mA, skipping\n",
		    sc->sc_dev.dv_xname, sbs_curr);
		goto invalid;
	}

	/*
	 * Don't charge the battery if its temperature is too high.  Zeroing
	 * the charge current stops charging.
	 */
	if (sbs_temp > ISLCHG_TEMP_LIMIT) {
		DPRINTF(1, "%s: battery too hot, not charging\n",
		    sc->sc_dev.dv_xname);
		sbs_curr = 0;
	}

	/* The charger drops the bits below its programming step. */
	sbs_curr &= ~(ISLCHG_CURR_STEP - 1);
	islchg_write_word(sc, sc->sc_addr,
	    ISLCHG_ISL9241_REG_CHARGE_CURR_LIMIT, sbs_curr);

	return;

invalid:
	sc->sc_sensor[ISLCHG_SENSOR_SBS_TEMP].flags |= SENSOR_FINVALID;
}

void
islchg_update_sensors(struct islchg_softc *sc)
{
	static const struct {
		uint8_t	reg;
		int	idx;
	} map[] = {
		{ ISLCHG_ISL9241_REG_MAX_SYS_VOLT,
		  ISLCHG_SENSOR_ISL9241_VOLTAGE },
		{ ISLCHG_ISL9241_REG_CHARGE_CURR_LIMIT,
		  ISLCHG_SENSOR_ISL9241_LIMIT },
		{ ISLCHG_ISL9241_REG_ADAPTER_CURR_LIMIT1,
		  ISLCHG_SENSOR_ISL9241_ADAPTER },
	};
	uint16_t val;
	int i;

	for (i = 0; i < nitems(map); i++) {
		if (islchg_read_word(sc, sc->sc_addr, map[i].reg, &val)) {
			sc->sc_sensor[map[i].idx].flags |= SENSOR_FINVALID;
			continue;
		}
		sc->sc_sensor[map[i].idx].value = val * 1000;
		sc->sc_sensor[map[i].idx].flags &= ~SENSOR_FINVALID;
	}
}

void
islchg_refresh(void *arg)
{
	struct islchg_softc *sc = arg;

	/*
	 * Neither the minimum system voltage nor the adapter input current
	 * limit depends on the battery.  Program them first and
	 * unconditionally, so a gauge that doesn't answer cannot leave the
	 * charger at a default that disables charging.
	 */
	islchg_set_min_voltage(sc);
	islchg_set_adapter_limit(sc);

	islchg_set_charge_params(sc);
	islchg_update_sensors(sc);
}
