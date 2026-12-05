/*	$OpenBSD: vioblk.c,v 1.40 2026/12/05 02:02:12 dv Exp $	*/

/*
 * Copyright (c) 2023 Dave Voutila <dv@openbsd.org>
 * Copyright (c) 2015 Mike Larkin <mlarkin@openbsd.org>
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
#include <stdint.h>

#include <dev/pci/virtio_pcireg.h>
#include <dev/pv/vioblkreg.h>
#include <dev/pv/virtioreg.h>

#include <errno.h>
#include <event.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "atomicio.h"
#include "pci.h"
#include "virtio.h"
#include "vmd.h"

extern struct vmd_vm *current_vm;
struct iovec io_v[VIRTIO_QUEUE_SIZE_MAX];

static const char *disk_type(enum vm_disk_fmt);
static uint32_t vioblk_read(struct virtio_dev *, struct viodev_msg *, int *);
static void vioblk_write(struct virtio_dev *, struct viodev_msg *);
static uint32_t vioblk_dev_read(struct virtio_dev *, struct viodev_msg *);

static int vioblk_handler(struct virtio_dev *, struct virtio_desc_chain *,
    uint32_t *);
static ssize_t vioblk_io(struct vioblk_dev *, struct iovec *, int, uint64_t,
    int);

static void dev_dispatch_vm(int, short, void *);
static void handle_sync_io(int, short, void *);

static const char *
disk_type(enum vm_disk_fmt type)
{
	switch (type) {
	case VMDF_AUTO: return "auto";
	case VMDF_RAW: return "raw";
	case VMDF_QCOW2: return "qcow2";
	case VMDF_INVALID: return "invalid";
	}
	return "unknown";
}

__dead void
vioblk_main(int fd, int vm_fd)
{
	struct virtio_dev	 dev;
	struct vioblk_dev	*vioblk = NULL;
	struct viodev_msg 	 msg;
	struct vmd_vm		 vm;
	ssize_t			 sz;
	off_t			 szp = 0;
	enum vm_disk_fmt	 type;
	int			 i, ret;

	/*
	 * stdio - needed for read/write to disk fds and channels to the vm.
	 * vmm + proc - needed to create shared vm mappings.
	 */
	if (pledge("stdio vmm proc", NULL) == -1)
		fatal("pledge");

	/* Zero and initialize io work queue. */
	memset(io_v, 0, nitems(io_v)*sizeof(io_v[0]));

	/* Receive our virtio_dev, mostly preconfigured. */
	memset(&dev, 0, sizeof(dev));
	sz = atomicio(read, fd, &dev, sizeof(dev));
	if (sz != sizeof(dev)) {
		ret = errno;
		log_warn("failed to receive vioblk");
		goto fail;
	}
	if (dev.dev_type != VMD_DEVTYPE_DISK) {
		ret = EINVAL;
		log_warn("received invalid device type");
		goto fail;
	}
	dev.sync_fd = fd;
	vioblk = &dev.vioblk;

	log_debug("%s: got viblk dev. num disk fds = %d, sync fd = %d, "
	    "async fd = %d, capacity = %lld seg_max = %u, vm fd = %d",
	    __func__, vioblk->ndisk_fd, dev.sync_fd, dev.async_fd,
	    vioblk->capacity, vioblk->seg_max, vm_fd);

	/* Receive our vm information from the vm process. */
	memset(&vm, 0, sizeof(vm));
	sz = atomicio(read, dev.sync_fd, &vm, sizeof(vm));
	if (sz != sizeof(vm)) {
		ret = EIO;
		log_warnx("failed to receive vm details");
		goto fail;
	}
	current_vm = &vm;

	setproctitle("%s/vioblk%d", vm.vm_params.vmc_name, vioblk->idx);
	log_procinit("vm/%s/vioblk%d", vm.vm_params.vmc_name, vioblk->idx);

	/* Now that we have our vm information, we can remap memory. */
	ret = remap_guest_mem(&vm, vm_fd);
	if (ret) {
		log_warnx("failed to remap guest memory");
		goto fail;
	}

	/*
	 * We no longer need VM fd access.
	 */
	close_fd(vm_fd);
	if (pledge("stdio", NULL) == -1)
		fatal("pledge2");

	/* Initialize the virtio block abstractions. */
	type = vm.vm_params.vmc_disktypes[vioblk->idx];
	switch (type) {
	case VMDF_RAW:
		ret = virtio_raw_init(&vioblk->file, &szp, vioblk->disk_fd,
		    vioblk->ndisk_fd);
		break;
	case VMDF_QCOW2:
		ret = virtio_qcow2_init(&vioblk->file, &szp, vioblk->disk_fd,
		    vioblk->ndisk_fd);
		break;
	default:
		log_warnx("invalid disk image type");
		goto fail;
	}
	if (ret || szp < 0) {
		log_warnx("failed to init disk %s image", disk_type(type));
		goto fail;
	}
	vioblk->capacity = szp / 512;
	log_debug("%s: initialized vioblk%d with %s image (capacity=%lld)",
	    __func__, vioblk->idx, disk_type(type), vioblk->capacity);

	/* Wire up virtqueue handler. */
	dev.vq[0].handler = vioblk_handler;

	/* Initialize libevent so we can start wiring event handlers. */
	event_init();

	/* Wire up an async imsg channel. */
	log_debug("%s: wiring in async vm event handler (fd=%d)", __func__,
		dev.async_fd);
	if (vm_device_pipe(&dev, dev_dispatch_vm, NULL)) {
		ret = EIO;
		log_warnx("vm_device_pipe");
		goto fail;
	}

	/* Configure our sync channel event handler. */
	log_debug("%s: wiring in sync channel handler (fd=%d)", __func__,
		dev.sync_fd);
	if (imsgbuf_init(&dev.sync_iev.ibuf, dev.sync_fd) == -1) {
		log_warn("imsgbuf_init");
		goto fail;
	}
	imsgbuf_allow_fdpass(&dev.sync_iev.ibuf);
	dev.sync_iev.handler = handle_sync_io;
	dev.sync_iev.data = &dev;
	dev.sync_iev.events = EV_READ;
	imsg_event_add(&dev.sync_iev);

	/* Send a ready message over the sync channel. */
	log_debug("%s: telling vm %s device is ready", __func__,
	    vm.vm_params.vmc_name);
	memset(&msg, 0, sizeof(msg));
	msg.type = VIODEV_MSG_READY;
	imsg_compose_event(&dev.sync_iev, IMSG_DEVOP_MSG, 0, 0, -1, &msg,
	    sizeof(msg));

	/* Send a ready message over the async channel. */
	log_debug("%s: sending heartbeat", __func__);
	ret = imsg_compose_event(&dev.async_iev, IMSG_DEVOP_MSG, 0, 0, -1,
	    &msg, sizeof(msg));
	if (ret == -1) {
		log_warnx("%s: failed to send async ready message!", __func__);
		goto fail;
	}

	/* Engage the event loop! */
	ret = event_dispatch();

	if (ret == 0) {
		/* Clean shutdown. */
		close_fd(dev.sync_fd);
		close_fd(dev.async_fd);
		for (i = 0; i < vioblk->ndisk_fd; i++)
			close_fd(vioblk->disk_fd[i]);
		_exit(0);
		/* NOTREACHED */
	}

fail:
	/* Try letting the vm know we've failed something. */
	memset(&msg, 0, sizeof(msg));
	msg.type = VIODEV_MSG_ERROR;
	msg.data = ret;
	imsg_compose(&dev.sync_iev.ibuf, IMSG_DEVOP_MSG, 0, 0, -1, &msg,
	    sizeof(msg));
	imsgbuf_flush(&dev.sync_iev.ibuf);

	close_fd(dev.sync_fd);
	close_fd(dev.async_fd);
	if (vioblk != NULL) {
		for (i = 0; i < vioblk->ndisk_fd; i++)
			close_fd(vioblk->disk_fd[i]);
	}
	_exit(ret);
	/* NOTREACHED */
}

const char *
vioblk_cmd_name(uint32_t type)
{
	switch (type) {
	case VIRTIO_BLK_T_IN: return "read";
	case VIRTIO_BLK_T_OUT: return "write";
	case VIRTIO_BLK_T_SCSI_CMD: return "scsi read";
	case VIRTIO_BLK_T_SCSI_CMD_OUT: return "scsi write";
	case VIRTIO_BLK_T_FLUSH: return "flush";
	case VIRTIO_BLK_T_FLUSH_OUT: return "flush out";
	case VIRTIO_BLK_T_GET_ID: return "get id";
	default: return "unknown";
	}
}

/*
 * Process a block request.
 *
 * Sets *len to the number of bytes written from the start of the first
 * writable buffer supplied to the device. (*len may be zero when no data
 * was transferrable to the guest memory even while writing a status byte.)
 *
 * Returns 0 on success, -1 on error indicating the device needs a reset.
 */
static int
vioblk_handler(struct virtio_dev *dev, struct virtio_desc_chain *chain,
    uint32_t *len)
{
	uint8_t *status;
	ssize_t sz;
	int is_write;
	size_t i, iov_len, iov_sz;
	struct iovec *iov;
	struct vring_desc *desc;
	struct virtio_blk_req_hdr cmd;
	struct vioblk_dev *vioblk = &dev->vioblk;

	*len = 0;

	/* At minimum, virtio block uses 2 descriptors: command & status. */
	if (chain->len < 2) {
		log_warnx("descriptor chain too short");
		return (-1);
	}

	/* The last descriptor must always be writable and at least 1 byte. */
	desc = &chain->desc[chain->len - 1];
	if (!(desc->flags & VRING_DESC_F_WRITE) || desc->len == 0)
		return (-1);
	status = hvaddr_mem(desc->addr, sizeof(*status));
	if (status == NULL)
		return (-1);

	/* Extract the command from the first descriptor. */
	desc = &chain->desc[0];
	if (desc->flags & VRING_DESC_F_WRITE) {
		log_warnx("invalid cmd descriptor flags");
		return (-1);
	}
	if (desc->len != sizeof(cmd)) {
		log_warnx("invalid cmd descriptor size");
		return (-1);
	}
	if (read_mem(desc->addr, &cmd, sizeof(cmd)))
		return (-1);

	/* Process the command. */
	switch (cmd.type) {
	case VIRTIO_BLK_T_IN:
	case VIRTIO_BLK_T_OUT:
		/* Read (IN) & Write (OUT) */
		is_write = (cmd.type == VIRTIO_BLK_T_OUT) ? 1 : 0;
		if (chain->len < 3) {
			log_warnx("descriptor chain too short for '%s' command",
			    is_write ? "out" : "in");
			return (-1);
		}

		/*
		 * Convert the data descriptors to an iovec, skipping the
		 * command descriptor and ignoring the status descriptor at
		 * the end of the chain. */
		iov_sz = 0;
		iov_len = 0;
		for (i = 1; i < chain->len - 1; i++) {
			desc = &chain->desc[i];
			iov = &io_v[i - 1];

			/* OUT need readable descriptors, IN need writable. */
			if ((is_write && (desc->flags & VRING_DESC_F_WRITE)) ||
			    (!is_write && !(desc->flags & VRING_DESC_F_WRITE)))
			{
				log_warnx("invalid data descriptor flags");
				return (-1);
			}

			iov->iov_len = (size_t)desc->len;
			iov->iov_base = hvaddr_mem(desc->addr, desc->len);
			if (iov->iov_base == NULL) {
				log_warn("invalid descriptor address");
				return (-1);
			}
			iov_sz += iov->iov_len;
			iov_len++;
		}

		/* Reject reads that violate virtio sizing. */
		if (!is_write && iov_sz >= UINT32_MAX)
			return (-1);

		sz = vioblk_io(vioblk, io_v, iov_len, cmd.sector, is_write);
		if (sz >= 0 && (size_t)sz == iov_sz) {
			*status = VIRTIO_BLK_S_OK;
			*len = is_write ? 1 : sz + 1;
		} else if (sz >= 0) {
			/* Under-read or under-write. */
			*status = VIRTIO_BLK_S_IOERR;
			*len = is_write ? 1 : sz;
		} else {
			*status = VIRTIO_BLK_S_IOERR;
			*len = is_write ? 1 : 0;
		}
		break;
	case VIRTIO_BLK_T_GET_ID:
		/* Fallthrough */
	default:
		/*
		 * Assume guest is writing data unless we see a writable
		 * data descriptor. Technically, all data descriptors
		 * should be either readable or writable, but since this
		 * is an unsupported command we will ignore that issue.
		 */
		is_write = 1;
		if (chain->len > 2) {
			for (i = 1; i < chain->len - 1; i++) {
				desc = &chain->desc[i];
				if (desc->flags & VRING_DESC_F_WRITE) {
					is_write = 0;
					break;
				}
			}
		}
		*status = VIRTIO_BLK_S_UNSUPP;
		*len = is_write ? 1 : 0;
		break;
	}

	return (0);
}

static void
dev_dispatch_vm(int fd, short event, void *arg)
{
	struct virtio_dev	*dev = (struct virtio_dev *)arg;
	struct imsgev		*iev = &dev->async_iev;
	struct imsgbuf		*ibuf = &iev->ibuf;
	struct imsg	 	 imsg;
	int			 n, verbose;
	uint32_t		 type;

	if (event & EV_READ) {
		if ((n = imsgbuf_read(ibuf)) == -1)
			fatal("%s: imsgbuf_read", __func__);
		if (n == 0) {
			/* this pipe is dead, so remove the event handler */
			log_debug("%s: pipe dead (EV_READ)", __func__);
			event_del(&iev->ev);
			event_loopexit(NULL);
			return;
		}
	}

	if (event & EV_WRITE) {
		if (imsgbuf_write(ibuf) == -1) {
			if (errno == EPIPE) {
				/* this pipe is dead, remove the handler */
				log_debug("%s: pipe dead (EV_WRITE)", __func__);
				event_del(&iev->ev);
				event_loopexit(NULL);
				return;
			}
			fatal("%s: imsgbuf_write", __func__);
		}
	}

	for (;;) {
		if ((n = imsgbuf_get(ibuf, &imsg)) == -1)
			fatal("%s: imsgbuf_get", __func__);
		if (n == 0)
			break;

		type = imsg_get_type(&imsg);
		switch (type) {
		case IMSG_VMDOP_PAUSE_VM:
			log_debug("%s: pausing", __func__);
			break;
		case IMSG_VMDOP_UNPAUSE_VM:
			log_debug("%s: unpausing", __func__);
			break;
		case IMSG_CTL_VERBOSE:
			verbose = imsg_int_read(&imsg);
			log_setverbose(verbose);
			break;
		default:
			log_warnx("%s: unhandled imsg type %d", __func__, type);
			break;
		}
		imsg_free(&imsg);
	}
	imsg_event_add(iev);
}

/*
 * Synchronous IO handler.
 *
 */
static void
handle_sync_io(int fd, short event, void *arg)
{
	struct virtio_dev *dev = (struct virtio_dev *)arg;
	struct imsgev *iev = &dev->sync_iev;
	struct imsgbuf *ibuf = &iev->ibuf;
	struct viodev_msg msg;
	struct imsg imsg;
	int n, deassert = 0;

	if (event & EV_READ) {
		if ((n = imsgbuf_read(ibuf)) == -1)
			fatal("%s: imsgbuf_read", __func__);
		if (n == 0) {
			/* this pipe is dead, so remove the event handler */
			log_debug("%s: vioblk pipe dead (EV_READ)", __func__);
			event_del(&iev->ev);
			event_loopexit(NULL);
			return;
		}
	}

	if (event & EV_WRITE) {
		if (imsgbuf_write(ibuf) == -1) {
			if (errno == EPIPE) {
				/* this pipe is dead, remove the handler */
				log_debug("%s: pipe dead (EV_WRITE)", __func__);
				event_del(&iev->ev);
				event_loopexit(NULL);
				return;
			}
			fatal("%s: imsgbuf_write", __func__);
		}
	}

	for (;;) {
		if ((n = imsgbuf_get(ibuf, &imsg)) == -1)
			fatal("%s: imsgbuf_get", __func__);
		if (n == 0)
			break;

		/* Unpack our message. They ALL should be dev messages! */
		viodev_msg_read(&imsg, &msg);
		imsg_free(&imsg);

		switch (msg.type) {
		case VIODEV_MSG_IO_READ:
			/* Read IO: make sure to send a reply */
			msg.data = vioblk_read(dev, &msg, &deassert);
			msg.data_valid = 1;
			if (deassert) {
				/* Inline any interrupt deassertions. */
				msg.state = INTR_STATE_DEASSERT;
			}
			imsg_compose_event(iev, IMSG_DEVOP_MSG, 0, 0, -1, &msg,
			    sizeof(msg));
			break;
		case VIODEV_MSG_IO_WRITE:
			/* Write IO: no reply needed, but maybe an irq assert */
			vioblk_write(dev, &msg);
			break;
		case VIODEV_MSG_SHUTDOWN:
			event_del(&dev->sync_iev.ev);
			event_loopbreak();
			return;
		default:
			fatalx("%s: invalid msg type %d", __func__, msg.type);
		}
	}
	imsg_event_add(iev);
}

static void
vioblk_write(struct virtio_dev *dev, struct viodev_msg *msg)
{
	int rv;
	uint32_t data = msg->data;
	uint16_t reg = msg->reg, vq_idx;
	uint8_t sz = msg->io_sz;

	switch (reg & 0xFF00) {
	case VIO1_CFG_BAR_OFFSET:
		(void)virtio_io_cfg(dev, VEI_DIR_OUT, (reg & 0x00FF), data, sz);
		break;
	case VIO1_DEV_BAR_OFFSET:
		/* Ignore all writes to device configuration registers. */
		break;
	case VIO1_NOTIFY_BAR_OFFSET:
		vq_idx = (uint16_t)msg->data;
		rv = virtio_notifyq(dev, vq_idx);
		if (rv == 1) {
			dev->isr |= 1;
			virtio_assert_irq(dev, 0, vq_idx);
		} else if (rv == -1) {
			dev->status |= DEVICE_NEEDS_RESET;
			dev->isr |= VIRTIO_CONFIG_ISR_CONFIG_CHANGE;
			virtio_assert_irq(dev, 0, VIODEV_QUEUE_CONFIG);
		}
		break;
	case VIO1_ISR_BAR_OFFSET:
		/* Ignore writes to ISR. */
		break;
	default:
		log_debug("%s: no handler for reg 0x%04x", __func__, reg);
	}
}

static uint32_t
vioblk_read(struct virtio_dev *dev, struct viodev_msg *msg, int *deassert)
{
	uint32_t data = 0;
	uint16_t reg = msg->reg;
	uint8_t sz = msg->io_sz;

	switch (reg & 0xFF00) {
	case VIO1_CFG_BAR_OFFSET:
		data = virtio_io_cfg(dev, VEI_DIR_IN, (uint8_t)reg, 0, sz);
		break;
	case VIO1_DEV_BAR_OFFSET:
		data = vioblk_dev_read(dev, msg);
		break;
	case VIO1_NOTIFY_BAR_OFFSET:
		/* Reads of notify register return all 1's. */
		break;
	case VIO1_ISR_BAR_OFFSET:
		data = dev->isr;
		dev->isr = 0;
		*deassert = 1;
		break;
	default:
		log_debug("%s: no handler for reg 0x%04x", __func__, reg);
	}

	return (data);
}

static uint32_t
vioblk_dev_read(struct virtio_dev *dev, struct viodev_msg *msg)
{
	struct vioblk_dev *vioblk = (struct vioblk_dev *)&dev->vioblk;
	uint32_t data = 0;
	uint16_t reg = msg->reg;
	uint8_t sz = msg->io_sz;

	switch (reg & 0xFF) {
	case VIRTIO_BLK_CONFIG_CAPACITY:
		if (sz != 4) {
			log_warnx("%s: unaligned read from capacity register",
			    __func__);
			break;
		}
		data = (uint32_t)(0xFFFFFFFF & vioblk->capacity);
		break;
	case VIRTIO_BLK_CONFIG_CAPACITY + 4:
		if (sz != 4) {
			log_warnx("%s: unaligned read from capacity register",
			    __func__);
			break;
		}
		data = (uint32_t)(vioblk->capacity >> 32);
		break;
	case VIRTIO_BLK_CONFIG_SEG_MAX:
		if (sz != 4) {
			log_warnx("%s: unaligned read from segment max "
			    "register", __func__);
			break;
		}
		data = vioblk->seg_max;
		break;
	case VIRTIO_BLK_CONFIG_GEOMETRY_C:
	case VIRTIO_BLK_CONFIG_GEOMETRY_H:
	case VIRTIO_BLK_CONFIG_GEOMETRY_S:
		/*
		 * SeaBIOS unconditionally reads without checking the
		 * geometry feature flag.
		 */
		break;
	default:
		log_warnx("%s: invalid register 0x%04x", __func__, reg);
	}

	return (data);
}

/*
 * Emulate io based on the type of disk backend (raw or qcow2).
 *
 * Returns the number of bytes transferred, which may be less than
 * requested, or -1 on error.
 */
static ssize_t
vioblk_io(struct vioblk_dev *dev, struct iovec *iov, int iovcnt,
    uint64_t sector, int is_write)
{
	off_t offset;
	size_t xfer_sz;
	ssize_t sz;

	xfer_sz = 0;
	for (int i = 0; i < iovcnt; i++)
		xfer_sz += iov[i].iov_len;

	if (sector > dev->capacity ||
	    xfer_sz > (dev->capacity - sector) * VIRTIO_BLK_SECTOR_SIZE) {
		log_warnx("%s: request exceeds disk capacity", __func__);
		return (-1);
	}
	offset = sector * VIRTIO_BLK_SECTOR_SIZE;

	/* Validate the requested block io operation alignment and size. */
	if (xfer_sz % VIRTIO_BLK_SECTOR_SIZE != 0) {
		log_warnx("%s: unaligned %s", __func__,
		    is_write ? "write" : "read");
		return (-1);
	}
	if (xfer_sz > SSIZE_MAX) {	/* iovec_copyin limit */
		log_warnx("%s: invalid %s size: %zu", __func__,
		    is_write ? "write" : "read", xfer_sz);
		return (-1);
	}

	/* Emulate the Read or Write operation. */
	if (is_write)
		sz = dev->file.pwritev(dev->file.p, iov, iovcnt, offset);
	else
		sz = dev->file.preadv(dev->file.p, iov, iovcnt, offset);
	if (sz != (ssize_t)xfer_sz) {
		log_warnx("%s: %s failure at offset 0x%llx, xfer_sz=%zu, "
		    "sz=%ld", __func__, (is_write ? "write" : "read"), offset,
		    xfer_sz, sz);
	}

	return (sz);
}
