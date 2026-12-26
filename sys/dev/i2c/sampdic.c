/*	$OpenBSD: sampdic.c,v 1.4 2026/12/26 05:41:15 mglocker Exp $ */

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
 * Driver for the Samsung S2MM006 PDIC (Power Delivery Integrated Circuit)
 * found at I2C address 0x33.
 *
 * The register map and the Power Delivery request sequence were derived
 * from the samsung-emuec Linux driver by Antheas Kapenekakis.
 */

#include <sys/param.h>
#include <sys/systm.h>
#include <sys/device.h>
#include <sys/types.h>
#include <sys/sensors.h>

#include <dev/i2c/i2cvar.h>

//#define SAMPDIC_DEBUG
#ifdef SAMPDIC_DEBUG
int sampdic_debug = 1;
#define DPRINTF(l, x...) do { if ((l) <= sampdic_debug) printf(x); } while (0)
#else
#define DPRINTF(l, x...)
#endif

/*
 * Registers.
 *
 * 2-byte big-endian register address;
 * all registers of interest so far have a high byte of 0x00.
 */

/*
 * CC status.  The upper nibble carries the cable orientation.  Only the
 * two values below mean a partner is attached; the PDIC parks the nibble
 * at 4 until the driver starts polling and reports 0 once it has settled.
 */
#define SAMPDIC_REG_CC_STATUS			0x0011
#define  SAMPDIC_REG_CC_ORIENTATION_SHIFT	4
#define  SAMPDIC_REG_CC_ORIENTATION_NORMAL	1
#define  SAMPDIC_REG_CC_ORIENTATION_REVERSE	2

/* Negotiated power role.  Set when this port supplies the partner. */
#define SAMPDIC_REG_PD_STATUS2			0x0014
#define  SAMPDIC_REG_PD_STATUS2_SOURCE		(1 << 3)

/* Consumer/provider/discharge switch readback. */
#define SAMPDIC_REG_SWITCH_STATUS		0x001C
#define  SAMPDIC_REG_SWITCH_PROVIDER		(1 << 0)
#define  SAMPDIC_REG_SWITCH_CONSUMER		(1 << 1)

/*
 * Command register.  Only the values below are known to be safe.
 * Writing 0xff wedged the charging path on both ports until the
 * battery was power cycled from UEFI.  The value sits next to a
 * W33_PDIC_Set_Firmware_Download string in the Windows driver.
 *
 * Do not probe this register!
 */
#define SAMPDIC_REG_CMD				0x004E
#define  SAMPDIC_REG_CMD_PROVIDER_SWITCH_ON	0x09
#define  SAMPDIC_REG_CMD_CONSUMER_SWITCH_ON	0x12

/* TX mailbox. */
#define SAMPDIC_REG_TX_STATUS			0x0050
#define  SAMPDIC_REG_TX_STATUS_REQUEST		(1 << 6)
#define SAMPDIC_REG_TX_BUFFER			0x0080

/* PD request message header, one data object. */
#define SAMPDIC_PD_HDR_REQUEST			0x1002

/* Active request data object. */
#define SAMPDIC_REG_ACTIVE_RDO			0x06A4

/* Source capabilities: PD header in the first 4 bytes, then the PDOs. */
#define SAMPDIC_REG_SRC_CAPS			0x0900
#define SAMPDIC_PD_NPDO				7

/* PD message header. */
#define SAMPDIC_PD_HDR_TYPE(h)			((h) & 0x1f)
#define  SAMPDIC_PD_HDR_TYPE_SRC_CAP		1
#define SAMPDIC_PD_HDR_CNT(h)			(((h) >> 12) & 0x7)

/* Power Data Object. */
#define SAMPDIC_PDO_TYPE(p)			(((p) >> 30) & 0x3)
#define  SAMPDIC_PDO_TYPE_FIXED			0
#define SAMPDIC_PDO_FIXED_VOLT(p)		((((p) >> 10) & 0x3ff) * 50)
#define SAMPDIC_PDO_FIXED_CURR(p)		(((p) & 0x3ff) * 10)

/* Request Data Object. */
#define SAMPDIC_RDO_INDEX(r)			(((r) >> 28) & 0x7)
#define SAMPDIC_RDO_OP_CURR(r)			((((r) >> 10) & 0x3ff) * 10)
#define SAMPDIC_RDO_MAX_CURR(r)			(((r) & 0x3ff) * 10)
#define SAMPDIC_RDO_USB_COMM			(1 << 25)
#define SAMPDIC_RDO_NO_SUSPEND			(1 << 24)

/*
 * Sink limits.  The driver asks a source for the most power it offers up
 * to SAMPDIC_PD_MAX_MW; what the charger then draws from the contract in
 * force is capped separately by islchg(4).
 */
#define SAMPDIC_PD_MAX_MV			20000
#define SAMPDIC_PD_MAX_MW			65000
#define SAMPDIC_PD_ATTEMPTS			5

/* Command limits. */
#define SAMPDIC_CMD_MAX_XFER			32

#define SAMPDIC_REFRESH_INTERVAL		2	/* seconds */

/* Sensor indices. */
enum sampdic_sensors {
	SAMPDIC_SENSOR_ATTACHED,
	SAMPDIC_SENSOR_PD_VOLTAGE,
	SAMPDIC_SENSOR_PD_CURRENT,
	SAMPDIC_NSENSORS
};

struct sampdic_softc {
	struct device		sc_dev;
	i2c_tag_t		sc_tag;
	int			sc_addr;

	struct ksensor		sc_sensor[SAMPDIC_NSENSORS];
	struct ksensordev	sc_sensordev;
	int			sc_attached;
	int			sc_source;
	int			sc_pd_attempts;
	int			sc_provider_tried;
};

int		sampdic_match(struct device *, void *, void *);
void		sampdic_attach(struct device *, struct device *, void *);

int		sampdic_read(struct sampdic_softc *, uint16_t, void *, size_t);
int		sampdic_read_le32(struct sampdic_softc *, uint16_t, uint32_t *);
int		sampdic_write(struct sampdic_softc *, uint16_t, const void *,
		    size_t);
int		sampdic_port_state(struct sampdic_softc *, int *, int *);
int		sampdic_source_caps(struct sampdic_softc *, uint32_t *, int *);
uint32_t	sampdic_make_rdo(int, uint32_t);
int		sampdic_choose_pdo(uint32_t *, int, uint32_t *);
int		sampdic_request_pdo(struct sampdic_softc *, uint32_t);
void		sampdic_update_pd(struct sampdic_softc *);
void		sampdic_refresh(void *);

const struct cfattach sampdic_ca = {
	sizeof(struct sampdic_softc), sampdic_match, sampdic_attach
};

struct cfdriver sampdic_cd = {
	NULL, "sampdic", DV_DULL
};

int
sampdic_match(struct device *parent, void *match, void *aux)
{
	struct i2c_attach_args *ia = aux;

	if (strcmp(ia->ia_name, "samsung,s2mm006") == 0)
		return 1;

	return 0;
}

void
sampdic_attach(struct device *parent, struct device *self, void *aux)
{
	struct sampdic_softc *sc = (struct sampdic_softc *)self;
	struct i2c_attach_args *ia = aux;
	int i, attached, source;

	sc->sc_tag = ia->ia_tag;
	sc->sc_addr = ia->ia_addr;

	/*
	 * Record whether a partner is attached at boot, so the first refresh
	 * does not report a transition.
	 */
	if (sampdic_port_state(sc, &attached, &source))
		attached = 0;
	sc->sc_attached = attached;
	sc->sc_source = -1;

	/* Sensor framework setup. */
	strlcpy(sc->sc_sensor[SAMPDIC_SENSOR_ATTACHED].desc,
	    "attached", sizeof(sc->sc_sensor[0].desc));
	sc->sc_sensor[SAMPDIC_SENSOR_ATTACHED].type = SENSOR_INDICATOR;

	strlcpy(sc->sc_sensor[SAMPDIC_SENSOR_PD_VOLTAGE].desc,
	    "power delivery voltage", sizeof(sc->sc_sensor[0].desc));
	sc->sc_sensor[SAMPDIC_SENSOR_PD_VOLTAGE].type = SENSOR_VOLTS_DC;

	strlcpy(sc->sc_sensor[SAMPDIC_SENSOR_PD_CURRENT].desc,
	    "power delivery current", sizeof(sc->sc_sensor[0].desc));
	sc->sc_sensor[SAMPDIC_SENSOR_PD_CURRENT].type = SENSOR_AMPS;

	strlcpy(sc->sc_sensordev.xname, sc->sc_dev.dv_xname,
	    sizeof(sc->sc_sensordev.xname));
	for (i = 0; i < SAMPDIC_NSENSORS; i++) {
		sc->sc_sensor[i].flags |= SENSOR_FINVALID;
		sensor_attach(&sc->sc_sensordev, &sc->sc_sensor[i]);
	}
	sensordev_install(&sc->sc_sensordev);

	if (sensor_task_register(sc, sampdic_refresh,
	    SAMPDIC_REFRESH_INTERVAL) == NULL) {
		printf(": can't register update task\n");
		return;
	}

	printf("\n");

	DPRINTF(1, "%s: %s during boot\n", sc->sc_dev.dv_xname,
	    attached ? "attached" : "nothing attached");
}

int
sampdic_read(struct sampdic_softc *sc, uint16_t reg, void *buf, size_t len)
{
	uint8_t cmd[2];
	int error;

	cmd[0] = reg >> 8;
	cmd[1] = reg & 0xff;

	iic_acquire_bus(sc->sc_tag, 0);
	error = iic_exec(sc->sc_tag, I2C_OP_READ_WITH_STOP, sc->sc_addr,
	    cmd, sizeof(cmd), buf, len, 0);
	iic_release_bus(sc->sc_tag, 0);

	if (error) {
		DPRINTF(1, "%s: can't read register 0x%04x (error=%d)\n",
		    sc->sc_dev.dv_xname, reg, error);
	}

	return error;
}

int
sampdic_read_le32(struct sampdic_softc *sc, uint16_t reg, uint32_t *val)
{
	uint8_t buf[4];
	int error;

	error = sampdic_read(sc, reg, buf, sizeof(buf));
	if (error)
		return error;

	*val = buf[0] | (buf[1] << 8) | (buf[2] << 16) | (buf[3] << 24);

	return 0;
}

int
sampdic_write(struct sampdic_softc *sc, uint16_t reg, const void *buf,
    size_t len)
{
	uint8_t cmd[SAMPDIC_CMD_MAX_XFER + 2];
	int error;

	if (len > SAMPDIC_CMD_MAX_XFER)
		return EINVAL;

	cmd[0] = reg >> 8;
	cmd[1] = reg & 0xff;
	memcpy(cmd + 2, buf, len);

	iic_acquire_bus(sc->sc_tag, 0);
	error = iic_exec(sc->sc_tag, I2C_OP_WRITE_WITH_STOP, sc->sc_addr,
	    cmd, len + 2, NULL, 0, 0);
	iic_release_bus(sc->sc_tag, 0);

	if (error) {
		DPRINTF(1, "%s: can't write register 0x%04x (error=%d)\n",
		    sc->sc_dev.dv_xname, reg, error);
	}

	return error;
}

int
sampdic_port_state(struct sampdic_softc *sc, int *attached, int *source)
{
	uint8_t cc, pd = 0;
	int error, orientation;

	*attached = 0;
	*source = 0;

	error = sampdic_read(sc, SAMPDIC_REG_CC_STATUS, &cc, sizeof(cc));
	if (error)
		return error;

	orientation = cc >> SAMPDIC_REG_CC_ORIENTATION_SHIFT;

	*attached = (orientation == SAMPDIC_REG_CC_ORIENTATION_NORMAL ||
	    orientation == SAMPDIC_REG_CC_ORIENTATION_REVERSE);

	if (*attached) {
		error = sampdic_read(sc, SAMPDIC_REG_PD_STATUS2, &pd,
		    sizeof(pd));
		if (error)
			return error;
		*source = (pd & SAMPDIC_REG_PD_STATUS2_SOURCE) ? 1 : 0;
	}

	DPRINTF(2, "%s: cc=0x%02x pd=0x%02x\n", sc->sc_dev.dv_xname, cc, pd);

	return 0;
}

int
sampdic_source_caps(struct sampdic_softc *sc, uint32_t *pdos, int *count)
{
	uint8_t buf[4];
	uint16_t hdr;
	int i, n, error;

	error = sampdic_read(sc, SAMPDIC_REG_SRC_CAPS, buf, sizeof(buf));
	if (error)
		return error;

	hdr = buf[0] | (buf[1] << 8);
	if (SAMPDIC_PD_HDR_TYPE(hdr) != SAMPDIC_PD_HDR_TYPE_SRC_CAP)
		return ENODEV;

	n = SAMPDIC_PD_HDR_CNT(hdr);
	if (n == 0 || n > SAMPDIC_PD_NPDO)
		return ENODEV;

	for (i = 0; i < n; i++) {
		error = sampdic_read_le32(sc, SAMPDIC_REG_SRC_CAPS + 4 + i * 4,
		    &pdos[i]);
		if (error)
			return error;
	}

	*count = n;

	return 0;
}

uint32_t
sampdic_make_rdo(int idx, uint32_t ma)
{
	uint32_t curr = (ma / 10) & 0x3ff;

	return ((idx & 0x7) << 28) | SAMPDIC_RDO_USB_COMM |
	    SAMPDIC_RDO_NO_SUSPEND | (curr << 10) | curr;

}

int
sampdic_choose_pdo(uint32_t *pdos, int count, uint32_t *rdo)
{
	uint32_t volt, curr, limit, power, best_power = 0;
	int i, best = 0;

	for (i = 0; i < count; i++) {
		if (SAMPDIC_PDO_TYPE(pdos[i]) != SAMPDIC_PDO_TYPE_FIXED)
			continue;
		volt = SAMPDIC_PDO_FIXED_VOLT(pdos[i]);
		if (volt == 0 || volt > SAMPDIC_PD_MAX_MV)
			continue;
		curr = SAMPDIC_PDO_FIXED_CURR(pdos[i]);
		limit = SAMPDIC_PD_MAX_MW * 1000 / volt;
		if (curr > limit)
			curr = limit;
		curr -= curr % 10;
		if (curr == 0)
			continue;
		power = volt * curr / 1000;
		if (power > best_power) {
			best_power = power;
			best = i + 1;
			*rdo = sampdic_make_rdo(best, curr);
		}
	}

	return best;
}

int
sampdic_request_pdo(struct sampdic_softc *sc, uint32_t rdo)
{
	uint8_t req[8], status;
	uint32_t active;
	int i, error;

	error = sampdic_read(sc, SAMPDIC_REG_TX_STATUS, &status,
	    sizeof(status));
	if (error)
		return error;
	if (status & SAMPDIC_REG_TX_STATUS_REQUEST)
		return EBUSY;

	/* PD message header, a reserved halfword, then the RDO. */
	req[0] = SAMPDIC_PD_HDR_REQUEST & 0xff;
	req[1] = SAMPDIC_PD_HDR_REQUEST >> 8;
	req[2] = 0;
	req[3] = 0;
	req[4] = rdo & 0xff;
	req[5] = (rdo >> 8) & 0xff;
	req[6] = (rdo >> 16) & 0xff;
	req[7] = (rdo >> 24) & 0xff;

	error = sampdic_write(sc, SAMPDIC_REG_TX_BUFFER, req, sizeof(req));
	if (error)
		return error;

	status |= SAMPDIC_REG_TX_STATUS_REQUEST;
	error = sampdic_write(sc, SAMPDIC_REG_TX_STATUS, &status,
	    sizeof(status));
	if (error)
		return error;

	for (i = 0; i < 20; i++) {
		tsleep_nsec(&nowake, PWAIT, "sampdic", MSEC_TO_NSEC(100));
		error = sampdic_read_le32(sc, SAMPDIC_REG_ACTIVE_RDO, &active);
		if (error)
			return error;
		if (SAMPDIC_RDO_INDEX(active) == SAMPDIC_RDO_INDEX(rdo) &&
		    SAMPDIC_RDO_OP_CURR(active) == SAMPDIC_RDO_OP_CURR(rdo))
			return 0;
	}

	return ETIMEDOUT;
}

void
sampdic_update_pd(struct sampdic_softc *sc)
{
	uint32_t pdos[SAMPDIC_PD_NPDO], want = 0, active;
	int count, idx, error;

	if (sampdic_source_caps(sc, pdos, &count))
		return;
	if (sampdic_read_le32(sc, SAMPDIC_REG_ACTIVE_RDO, &active))
		return;

	/* Report the contract in force, whatever we decide below. */
	idx = SAMPDIC_RDO_INDEX(active);
	if (idx >= 1 && idx <= count &&
	    SAMPDIC_PDO_TYPE(pdos[idx - 1]) == SAMPDIC_PDO_TYPE_FIXED) {
		sc->sc_sensor[SAMPDIC_SENSOR_PD_VOLTAGE].value =
		    SAMPDIC_PDO_FIXED_VOLT(pdos[idx - 1]) * 1000;
		sc->sc_sensor[SAMPDIC_SENSOR_PD_VOLTAGE].flags &=
		    ~SENSOR_FINVALID;
		sc->sc_sensor[SAMPDIC_SENSOR_PD_CURRENT].value =
		    SAMPDIC_RDO_OP_CURR(active) * 1000;
		sc->sc_sensor[SAMPDIC_SENSOR_PD_CURRENT].flags &=
		    ~SENSOR_FINVALID;
	}

	if (sampdic_choose_pdo(pdos, count, &want) == 0)
		return;

	/* The contract in force is already the one we would ask for. */
	if (SAMPDIC_RDO_INDEX(active) == SAMPDIC_RDO_INDEX(want) &&
	    SAMPDIC_RDO_OP_CURR(active) == SAMPDIC_RDO_OP_CURR(want))
		return;

	/* Leave a PPS contract the firmware negotiated alone. */
	if (idx >= 1 && idx <= count &&
	    SAMPDIC_PDO_TYPE(pdos[idx - 1]) != SAMPDIC_PDO_TYPE_FIXED)
		return;

	if (sc->sc_pd_attempts >= SAMPDIC_PD_ATTEMPTS)
		return;
	sc->sc_pd_attempts++;

	error = sampdic_request_pdo(sc, want);
	if (error) {
		DPRINTF(1, "%s: pd request %d failed (error=%d)\n",
		    sc->sc_dev.dv_xname, sc->sc_pd_attempts, error);
		return;
	}

	DPRINTF(1, "%s: pd contract rdo=0x%08x pdo %u, %u mV %u mA\n",
	    sc->sc_dev.dv_xname, want, SAMPDIC_RDO_INDEX(want),
	    SAMPDIC_PDO_FIXED_VOLT(pdos[SAMPDIC_RDO_INDEX(want) - 1]),
	    SAMPDIC_RDO_OP_CURR(want));
}

void
sampdic_refresh(void *arg)
{
	struct sampdic_softc *sc = arg;
	uint8_t status, cmd;
	int attached, source;

	if (sampdic_port_state(sc, &attached, &source))
		return;

	if (attached != sc->sc_attached) {
		sc->sc_attached = attached;
		sc->sc_pd_attempts = 0;
		sc->sc_source = -1;
		DPRINTF(1, "%s: %s\n", sc->sc_dev.dv_xname,
		    attached ? "attached" : "detached");
	}

	sc->sc_sensor[SAMPDIC_SENSOR_ATTACHED].value = attached;
	sc->sc_sensor[SAMPDIC_SENSOR_ATTACHED].flags &= ~SENSOR_FINVALID;

	if (attached == 0) {
		sc->sc_provider_tried = 0;
		sc->sc_sensor[SAMPDIC_SENSOR_PD_VOLTAGE].flags |=
		    SENSOR_FINVALID;
		sc->sc_sensor[SAMPDIC_SENSOR_PD_CURRENT].flags |=
		    SENSOR_FINVALID;
		return;
	}

	/* Route the port's power path to match the negotiated role. */
	if (sampdic_read(sc, SAMPDIC_REG_SWITCH_STATUS, &status,
	    sizeof(status)))
		return;

	/*
	 * A partner that draws power needs the provider path.  Unlike the
	 * consumer path below this is attempted once per attach, to keep
	 * writes to the command register sparse.
	 */
	if (source) {
		if (sc->sc_source != 1) {
			sc->sc_source = 1;
			DPRINTF(1, "%s: device attached\n",
			    sc->sc_dev.dv_xname);
		}
		if ((status & SAMPDIC_REG_SWITCH_PROVIDER) == 0 &&
		    !sc->sc_provider_tried) {
			cmd = SAMPDIC_REG_CMD_PROVIDER_SWITCH_ON;
			(void)sampdic_write(sc, SAMPDIC_REG_CMD, &cmd,
			    sizeof(cmd));
			sc->sc_provider_tried = 1;
		}
		return;
	}

	/*
	 * A source supplies us: switch the negotiated bus voltage through
	 * to the charger.  Checked on every refresh rather than only on
	 * attach, so a write that does not land is retried instead of
	 * leaving the port dead.
	 */
	if ((status & SAMPDIC_REG_SWITCH_CONSUMER) == 0) {
		cmd = SAMPDIC_REG_CMD_CONSUMER_SWITCH_ON;
		(void)sampdic_write(sc, SAMPDIC_REG_CMD, &cmd, sizeof(cmd));
		return;
	}

	/*
	 * Only now is a source confirmed: PD_STATUS2 reads back as a sink
	 * both for a negotiated sink role and for a partner that has not
	 * negotiated one yet.
	 */
	if (sc->sc_source != 0) {
		sc->sc_source = 0;
		DPRINTF(1, "%s: power source attached\n", sc->sc_dev.dv_xname);
	}

	sampdic_update_pd(sc);
}
