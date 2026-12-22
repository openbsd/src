/*	$OpenBSD: ukclnk.c,v 1.1 2026/12/22 12:47:35 jan Exp $	*/
/*
 * Copyright (c) 2026 Jan Klemkow <j.klemkow@wemelug.de>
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
#include <sys/sensors.h>

#include <dev/usb/usb.h>
#include <dev/usb/usbhid.h>
#include <dev/usb/usbdi.h>
#include <dev/usb/usbdevs.h>
#include <dev/usb/uhidev.h>

#ifdef UKCLNK_DEBUG
#define DPRINTF(x...)	printf(x)
#else
#define DPRINTF(x...)
#endif

#define UKCLNK_REPORT_ID	84
#define UKCLNK_REPORT_LEN	20
#define UKCLNK_EVENT_BATTERY	0xe2
#define UKCLNK_STATUS_EVENT	0
#define UKCLNK_STATUS_BATTERY	4

struct ukclnk_softc {
	struct uhidev		sc_hdev;
	struct ksensor		sc_sensor;
	struct ksensordev	sc_sensordev;
};

int	ukclnk_match(struct device *, void *, void *);
void	ukclnk_attach(struct device *, struct device *, void *);
int	ukclnk_detach(struct device *, int);
void	ukclnk_intr(struct uhidev *, void *, u_int);

struct cfdriver ukclnk_cd = {
	NULL, "ukclnk", DV_DULL
};

const struct cfattach ukclnk_ca = {
	sizeof(struct ukclnk_softc),
	ukclnk_match,
	ukclnk_attach,
	ukclnk_detach
};

const struct usb_devno ukclnk_devs[] = {
	{ USB_VENDOR_KEYCHRON, USB_PRODUCT_KEYCHRON_LINK_A },
	{ USB_VENDOR_KEYCHRON, USB_PRODUCT_KEYCHRON_LINK_C }
};

int
ukclnk_match(struct device *parent, void *match, void *aux)
{
	struct uhidev_attach_arg *uha = aux;

	if (usb_lookup(ukclnk_devs, uha->uaa->vendor, uha->uaa->product) &&
	    uha->reportid == UKCLNK_REPORT_ID)
		return UMATCH_VENDOR_PRODUCT;

	return UMATCH_NONE;
}

void
ukclnk_attach(struct device *parent, struct device *self, void *aux)
{
	struct ukclnk_softc		*sc = (struct ukclnk_softc *)self;
	struct uhidev_attach_arg	*uha = aux;
	int				 err;

	sc->sc_hdev.sc_intr = ukclnk_intr;
	sc->sc_hdev.sc_parent = uha->parent;
	sc->sc_hdev.sc_report_id = uha->reportid;

	err = uhidev_open(&sc->sc_hdev);
	if (err) {
		printf(": uhidev_open %d\n", err);
		return;
	}

	sc->sc_sensor.type = SENSOR_PERCENT;
	sc->sc_sensor.flags = SENSOR_FINVALID;

	strlcpy(sc->sc_sensordev.xname, sc->sc_hdev.sc_dev.dv_xname,
	    sizeof(sc->sc_sensordev.xname));
	strlcpy(sc->sc_sensor.desc, "battery", sizeof(sc->sc_sensor.desc));
	sensor_attach(&sc->sc_sensordev, &sc->sc_sensor);
	sensordev_install(&sc->sc_sensordev);

	printf("\n");
}

int
ukclnk_detach(struct device *self, int flags)
{
	struct ukclnk_softc *sc = (struct ukclnk_softc *)self;

	if (sc->sc_hdev.sc_state & UHIDEV_OPEN) {
		uhidev_close(&sc->sc_hdev);
		sensordev_deinstall(&sc->sc_sensordev);
	}

	return 0;
}

void
ukclnk_intr(struct uhidev *addr, void *buf, u_int len)
{
	struct ukclnk_softc *sc = (struct ukclnk_softc *)addr;
	uint8_t *status = buf;

	if (len != UKCLNK_REPORT_LEN) {
		DPRINTF("%s: unexpected status length: %u\n",
		    sc->sc_hdev.sc_dev.dv_xname, len);
		return;
	}

	/* ignore non-battery events */
	if (status[UKCLNK_STATUS_EVENT] != UKCLNK_EVENT_BATTERY)
		return;

	if (status[UKCLNK_STATUS_BATTERY] > 100) {
		DPRINTF("%s: illegal battery value: 0x%02x\n",
		    sc->sc_hdev.sc_dev.dv_xname, status[UKCLNK_STATUS_BATTERY]);
		return;
	}

	/* unit: 1/1000 % */
	sc->sc_sensor.value = status[UKCLNK_STATUS_BATTERY] * 1000;
	CLR(sc->sc_sensor.flags, SENSOR_FINVALID);
}
