/*	$OpenBSD: x86_vm.c,v 1.31 2026/12/27 15:36:45 mlarkin Exp $	*/
/*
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

#include <sys/param.h>
#include <sys/stat.h>
#include <sys/types.h>

#include <dev/ic/i8042reg.h>
#include <dev/ic/i8253reg.h>
#include <dev/isa/isareg.h>

#include <machine/i82489reg.h>
#include <machine/pte.h>
#include <machine/psl.h>
#include <machine/specialreg.h>
#include <machine/vmmvar.h>

#include <errno.h>
#include <string.h>
#include <unistd.h>

#include <zlib.h>

#include "acpi.h"
#include "atomicio.h"
#include "fw_cfg.h"
#include "i82093aa.h"
#include "i8253.h"
#include "i8259.h"
#include "lapic.h"
#include "loadfile.h"
#include "mc146818.h"
#include "mmio.h"
#include "ns8250.h"
#include "pci.h"
#include "virtio.h"
#include "x86_mmio.h"
#include "x86_vm.h"

typedef uint8_t (*io_fn_t)(struct vm_run_params *);

#define LOWMEM_KB	576
#define MAX_PORTS	65536
#define PIIX_RESET_PORT	0xcf9
#define PIIX_RESET_FULL	0x06

io_fn_t	ioports_map[MAX_PORTS];

static int	loadfile_bios(gzFile, off_t, struct vcpu_reg_state *);
static int	vcpu_exit_reset(struct vm_run_params *);
static int	vcpu_exit_eptviolation(struct vm_run_params *);
static int	vcpu_exit_apicbase(struct vm_run_params *);
static int	vcpu_exit_lapic_accel(struct vm_run_params *);
static int	vcpu_exit_lapic(struct vm_run_params *);
static void	vcpu_exit_inout(struct vm_run_params *);
static int	unassigned_mmio(uint32_t, int, paddr_t, uint8_t, uint64_t *);

extern struct vmd_vm	*current_vm;
extern int		 con_fd;

static int
unassigned_mmio(uint32_t vcpu_id, int dir, paddr_t addr, uint8_t size,
    uint64_t *data)
{
	if (dir == MMIO_DIR_READ)
		*data = UINT64_MAX;

	return (0);
}

/*
 * Represents a standard register set for an OS to be booted
 * as a flat 64 bit address space.
 *
 * NOT set here are:
 *  RIP
 *  RSP
 *  GDTR BASE
 *
 * Specific bootloaders should clone this structure and override
 * those fields as needed.
 *
 * Note - CR3 and various bits in CR0 may be overridden by vmm(4) based on
 *        features of the CPU in use.
 */
static const struct vcpu_reg_state vcpu_init_flat64 = {
	.vrs_gprs[VCPU_REGS_RFLAGS] = 0x2,
	.vrs_gprs[VCPU_REGS_RIP] = 0x0,
	.vrs_gprs[VCPU_REGS_RSP] = 0x0,
	.vrs_crs[VCPU_REGS_CR0] = CR0_ET | CR0_PE | CR0_PG,
	.vrs_crs[VCPU_REGS_CR3] = PML4_PAGE,
	.vrs_crs[VCPU_REGS_CR4] = CR4_PAE | CR4_PSE,
	.vrs_crs[VCPU_REGS_PDPTE0] = 0ULL,
	.vrs_crs[VCPU_REGS_PDPTE1] = 0ULL,
	.vrs_crs[VCPU_REGS_PDPTE2] = 0ULL,
	.vrs_crs[VCPU_REGS_PDPTE3] = 0ULL,
	.vrs_sregs[VCPU_REGS_CS] = { 0x8, 0xFFFFFFFF, 0xC09F, 0x0},
	.vrs_sregs[VCPU_REGS_DS] = { 0x10, 0xFFFFFFFF, 0xC093, 0x0},
	.vrs_sregs[VCPU_REGS_ES] = { 0x10, 0xFFFFFFFF, 0xC093, 0x0},
	.vrs_sregs[VCPU_REGS_FS] = { 0x10, 0xFFFFFFFF, 0xC093, 0x0},
	.vrs_sregs[VCPU_REGS_GS] = { 0x10, 0xFFFFFFFF, 0xC093, 0x0},
	.vrs_sregs[VCPU_REGS_SS] = { 0x10, 0xFFFFFFFF, 0xC093, 0x0},
	.vrs_gdtr = { 0x0, 0xFFFF, 0x0, 0x0},
	.vrs_idtr = { 0x0, 0xFFFF, 0x0, 0x0},
	.vrs_sregs[VCPU_REGS_LDTR] = { 0x0, 0xFFFF, 0x0082, 0x0},
	.vrs_sregs[VCPU_REGS_TR] = { 0x0, 0xFFFF, 0x008B, 0x0},
	.vrs_msrs[VCPU_REGS_EFER] = EFER_LME | EFER_LMA,
	.vrs_drs[VCPU_REGS_DR0] = 0x0,
	.vrs_drs[VCPU_REGS_DR1] = 0x0,
	.vrs_drs[VCPU_REGS_DR2] = 0x0,
	.vrs_drs[VCPU_REGS_DR3] = 0x0,
	.vrs_drs[VCPU_REGS_DR6] = 0xFFFF0FF0,
	.vrs_drs[VCPU_REGS_DR7] = 0x400,
	.vrs_msrs[VCPU_REGS_STAR] = 0ULL,
	.vrs_msrs[VCPU_REGS_LSTAR] = 0ULL,
	.vrs_msrs[VCPU_REGS_CSTAR] = 0ULL,
	.vrs_msrs[VCPU_REGS_SFMASK] = 0ULL,
	.vrs_msrs[VCPU_REGS_KGSBASE] = 0ULL,
	.vrs_msrs[VCPU_REGS_MISC_ENABLE] = 0ULL,
	.vrs_crs[VCPU_REGS_XCR0] = XFEATURE_X87
};

/*
 * Represents a standard register set for an BIOS to be booted
 * as a flat 16 bit address space.
 */
static const struct vcpu_reg_state vcpu_init_flat16 = {
	.vrs_gprs[VCPU_REGS_RFLAGS] = 0x2,
	.vrs_gprs[VCPU_REGS_RIP] = 0xFFF0,
	.vrs_gprs[VCPU_REGS_RSP] = 0x0,
	.vrs_crs[VCPU_REGS_CR0] = 0x60000010,
	.vrs_crs[VCPU_REGS_CR3] = 0,
	.vrs_sregs[VCPU_REGS_CS] = { 0xF000, 0xFFFF, 0x809F, 0xF0000},
	.vrs_sregs[VCPU_REGS_DS] = { 0x0, 0xFFFF, 0x8093, 0x0},
	.vrs_sregs[VCPU_REGS_ES] = { 0x0, 0xFFFF, 0x8093, 0x0},
	.vrs_sregs[VCPU_REGS_FS] = { 0x0, 0xFFFF, 0x8093, 0x0},
	.vrs_sregs[VCPU_REGS_GS] = { 0x0, 0xFFFF, 0x8093, 0x0},
	.vrs_sregs[VCPU_REGS_SS] = { 0x0, 0xFFFF, 0x8093, 0x0},
	.vrs_gdtr = { 0x0, 0xFFFF, 0x0, 0x0},
	.vrs_idtr = { 0x0, 0xFFFF, 0x0, 0x0},
	.vrs_sregs[VCPU_REGS_LDTR] = { 0x0, 0xFFFF, 0x0082, 0x0},
	.vrs_sregs[VCPU_REGS_TR] = { 0x0, 0xFFFF, 0x008B, 0x0},
	.vrs_msrs[VCPU_REGS_EFER] = 0ULL,
	.vrs_drs[VCPU_REGS_DR0] = 0x0,
	.vrs_drs[VCPU_REGS_DR1] = 0x0,
	.vrs_drs[VCPU_REGS_DR2] = 0x0,
	.vrs_drs[VCPU_REGS_DR3] = 0x0,
	.vrs_drs[VCPU_REGS_DR6] = 0xFFFF0FF0,
	.vrs_drs[VCPU_REGS_DR7] = 0x400,
	.vrs_msrs[VCPU_REGS_STAR] = 0ULL,
	.vrs_msrs[VCPU_REGS_LSTAR] = 0ULL,
	.vrs_msrs[VCPU_REGS_CSTAR] = 0ULL,
	.vrs_msrs[VCPU_REGS_SFMASK] = 0ULL,
	.vrs_msrs[VCPU_REGS_KGSBASE] = 0ULL,
	.vrs_crs[VCPU_REGS_XCR0] = XFEATURE_X87
};

/*
 * Construct an inert real-mode register state for an application processor.
 * The AP remains parked in userspace after creation or INIT, so this state is
 * not executed; SIPI replaces its CS selector/base and RIP before it runs
 */
void
vcpu_init_ap(struct vcpu_reg_state *vrs)
{
	memcpy(vrs, &vcpu_init_flat16, sizeof(*vrs));
	vrs->vrs_gprs[VCPU_REGS_RIP] = 0;
	vrs->vrs_sregs[VCPU_REGS_CS].vsi_sel = 0;
	vrs->vrs_sregs[VCPU_REGS_CS].vsi_base = 0;
}

/* Construct the real-mode state selected by an xAPIC startup IPI */
void
vcpu_init_sipi(struct vcpu_reg_state *vrs, uint8_t vector)
{
	vcpu_init_ap(vrs);
	vrs->vrs_sregs[VCPU_REGS_CS].vsi_sel = (uint16_t)vector << 8;
	vrs->vrs_sregs[VCPU_REGS_CS].vsi_base = (uint64_t)vector << 12;
}

/*
 * create_memory_map
 *
 * Sets up the guest physical memory ranges that the VM can access.
 */
void
create_memory_map(struct vmd_vm *vm)
{
	struct vmop_create_params *vmc = &vm->vm_params;
	size_t i, len, mem_bytes;
	size_t above_1m = 0, above_4g = 0;
	paddr_t hole_start;

	mem_bytes = vmc->vmc_memranges[0].vmr_size;
	vmc->vmc_nmemranges = 0;
	if (mem_bytes == 0 || mem_bytes > VMM_MAX_VM_MEM_SIZE)
		return;

	/* First memory region: 0 - LOWMEM_KB (DOS low mem) */
	len = LOWMEM_KB * 1024;
	vmc->vmc_memranges[0].vmr_gpa = 0x0;
	vmc->vmc_memranges[0].vmr_size = len;
	vmc->vmc_memranges[0].vmr_type = VM_MEM_RAM;
	mem_bytes -= len;

	/*
	 * Second memory region: LOWMEM_KB - 1MB.
	 *
	 * N.B. - Normally ROMs or parts of video RAM are mapped here.
	 * We have to add this region, because some systems
	 * unconditionally write to 0xb8000 (VGA RAM), and
	 * we need to make sure that vmm(4) permits accesses
	 * to it. So allocate guest memory for it.
	 */
	len = MB(1) - (LOWMEM_KB * 1024);
	vmc->vmc_memranges[1].vmr_gpa = LOWMEM_KB * 1024;
	vmc->vmc_memranges[1].vmr_size = len;
	vmc->vmc_memranges[1].vmr_type = VM_MEM_RESERVED;
	mem_bytes -= len;

	/*
	 * If we have less than 4MB remaining to assign, still create a 2nd
	 * BIOS area.
	 */
	if (mem_bytes <= MB(4)) {
		vmc->vmc_memranges[2].vmr_gpa = VMD_ACPI_BASE_PADDR;
		vmc->vmc_memranges[2].vmr_size = VMD_ACPI_AREA_SIZE;
		vmc->vmc_memranges[2].vmr_type = VM_MEM_RESERVED;
		vmc->vmc_memranges[3].vmr_gpa = PCI_MMIO_BAR_END + 1;
		vmc->vmc_memranges[3].vmr_size = MB(4);
		vmc->vmc_memranges[3].vmr_type = VM_MEM_RESERVED;
		vmc->vmc_nmemranges = 4;
		return;
	}

	/*
	 * Calculate the how to split any remaining memory across the 4GB
	 * boundary while making sure we do not place physical memory into
	 * MMIO ranges or ACPI table area.
	 */
	if (mem_bytes > VMD_ACPI_BASE_PADDR - MB(1)) {
		above_1m = VMD_ACPI_BASE_PADDR - MB(1);
		above_4g = mem_bytes - above_1m;
	} else {
		above_1m = mem_bytes;
		above_4g = 0;
	}

	/* Third memory region: area above 1MB to MMIO region */
	vmc->vmc_memranges[2].vmr_gpa = MB(1);
	vmc->vmc_memranges[2].vmr_size = above_1m;
	vmc->vmc_memranges[2].vmr_type = VM_MEM_RAM;
	i = 3;

	/* Unassigned physical addresses behave as an open MMIO bus. */
	hole_start = MB(1) + above_1m;
	if (hole_start < VMD_ACPI_BASE_PADDR) {
		vmc->vmc_memranges[i].vmr_gpa = hole_start;
		vmc->vmc_memranges[i].vmr_size =
		    VMD_ACPI_BASE_PADDR - hole_start;
		vmc->vmc_memranges[i].vmr_type = VM_MEM_MMIO;
		i++;
	}

	/* ACPI payload tables */
	vmc->vmc_memranges[i].vmr_gpa = VMD_ACPI_BASE_PADDR;
	vmc->vmc_memranges[i].vmr_size = VMD_ACPI_AREA_SIZE;
	vmc->vmc_memranges[i].vmr_type = VM_MEM_RESERVED;
	i++;

	/* PCI MMIO range */
	vmc->vmc_memranges[i].vmr_gpa = PCI_MMIO_BAR_BASE;
	vmc->vmc_memranges[i].vmr_size = PCI_MMIO_BAR_END -
	    PCI_MMIO_BAR_BASE + 1;
	vmc->vmc_memranges[i].vmr_type = VM_MEM_MMIO;
	i++;

	/* 2nd copy of BIOS above MMIO ending at 4GB */
	vmc->vmc_memranges[i].vmr_gpa = PCI_MMIO_BAR_END + 1;
	vmc->vmc_memranges[i].vmr_size = MB(4);
	vmc->vmc_memranges[i].vmr_type = VM_MEM_RESERVED;
	i++;

	/* Any remainder above 4GB */
	if (above_4g > 0) {
		vmc->vmc_memranges[i].vmr_gpa = GB(4);
		vmc->vmc_memranges[i].vmr_size = above_4g;
		vmc->vmc_memranges[i].vmr_type = VM_MEM_RAM;
		i++;
	}
	vmc->vmc_nmemranges = i;
}

int
load_firmware(struct vmd_vm *vm, struct vcpu_reg_state *vrs)
{
	int		ret;
	gzFile		fp;
	struct stat	sb;

	/*
	 * Set up default "flat 64 bit" register state - RIP, RSP, and
	 * GDT info will be set in bootloader
	 */
	memcpy(vrs, &vcpu_init_flat64, sizeof(*vrs));

	/* Find and open kernel image */
	if ((fp = gzdopen(vm->vm_kernel, "r")) == NULL)
		fatalx("failed to open kernel - exiting");

	/* Load kernel image */
	ret = loadfile_elf(fp, vm, vrs, vm->vm_params.vmc_bootdevice);

	/*
	 * Try BIOS as a fallback (only if it was provided as an image
	 * with vm->vm_kernel and the file is not compressed)
	 */
	if (ret && errno == ENOEXEC && vm->vm_kernel != -1 &&
	    gzdirect(fp) && (ret = fstat(vm->vm_kernel, &sb)) == 0)
		ret = loadfile_bios(fp, sb.st_size, vrs);

	gzclose(fp);

	return (ret);
}


/*
 * loadfile_bios
 *
 * Alternatively to loadfile_elf, this function loads a non-ELF BIOS image
 * directly into memory.
 *
 * Parameters:
 *  fp: file of a kernel file to load
 *  size: uncompressed size of the image
 *  (out) vrs: register state to set on init for this kernel
 *
 * Return values:
 *  0 if successful
 *  various error codes returned from read(2) or loadelf functions
 */
int
loadfile_bios(gzFile fp, off_t size, struct vcpu_reg_state *vrs)
{
	off_t	 off = 0;
	size_t	 lower_sz = size;

	/*
	 * While a 15 byte firmware is most likely useless, given the
	 * reset vector on a PC is 15 bytes below 0xFFFFF, make sure
	 * we will at least align to that boundary.
	 */
	if (size < 15) {
		log_warnx("bios image too small");
		return (-1);
	}

	/* Assumptions elsewhere in memory layout limit to 4 MiB. */
	if (size > (off_t)MB(4)) {
		log_warnx("bios image too large (> 4 MiB)");
		return (-1);
	}

	/* Set up a "flat 16 bit" register state for BIOS. */
	memcpy(vrs, &vcpu_init_flat16, sizeof(*vrs));

	/* Read a full copy into BIOS area ending at 4 GiB. */
	if (gzrewind(fp) == -1)
		return (-1);

	off = GB(4) - size;
	if (mread(fp, off, size) != (size_t)size) {
		errno = EIO;
		return (-1);
	}

	/*
	 * Copy whatever fits of the upper part of the image
	 * into the lower BIOS area ending at 1 MiB.
	 */
	if (gzrewind(fp) == -1)
		return (-1);

	lower_sz = MB(1) - (LOWMEM_KB * 1024);
	lower_sz = MIN((off_t)lower_sz, size);
	if (gzseek(fp, size - lower_sz, SEEK_SET) == -1)
		return (-1);

	off = MB(1) - lower_sz;
	if (mread(fp, off, lower_sz) != lower_sz)
		return (-1);

	log_debug("%s: loaded BIOS image", __func__);

	return (0);
}

/*
 * init_emulated_hw
 *
 * Initializes the userspace hardware emulation.
 *
 * Returns 0 on success, 1 on failure.
 */
int
init_emulated_hw(struct vmd_vm *vm, int child_cdrom,
    int child_disks[][VM_MAX_BASE_PER_DISK], int *child_taps)
{
	struct vmop_create_params *vmc = &vm->vm_params;
	size_t i;
	uint64_t memlo, memhi;

	/* Calculate memory size for NVRAM registers */
	memlo = memhi = 0;
	for (i = 0; i < vmc->vmc_nmemranges; i++) {
		if (vmc->vmc_memranges[i].vmr_gpa == MB(1) &&
		    vmc->vmc_memranges[i].vmr_size > (15 * MB(1)))
			memlo = vmc->vmc_memranges[i].vmr_size - (15 * MB(1));
		else if (vmc->vmc_memranges[i].vmr_gpa == GB(4))
			memhi = vmc->vmc_memranges[i].vmr_size;
	}

	/* Reset the IO port map */
	memset(&ioports_map, 0, sizeof(io_fn_t) * MAX_PORTS);

	/* Init i8253 PIT */
	i8253_init(vm->vm_fd);
	ioports_map[TIMER_CTRL] = vcpu_exit_i8253;
	ioports_map[TIMER_BASE + TIMER_CNTR0] = vcpu_exit_i8253;
	ioports_map[TIMER_BASE + TIMER_CNTR1] = vcpu_exit_i8253;
	ioports_map[TIMER_BASE + TIMER_CNTR2] = vcpu_exit_i8253;
	ioports_map[PCKBC_AUX] = vcpu_exit_i8253_misc;

	/* Init mc146818 RTC */
	mc146818_init(vm->vm_fd, memlo, memhi);
	ioports_map[IO_RTC] = vcpu_exit_mc146818;
	ioports_map[IO_RTC + 1] = vcpu_exit_mc146818;

	/* Init master and slave PICs */
	i8259_init();
	ioports_map[IO_ICU1] = vcpu_exit_i8259;
	ioports_map[IO_ICU1 + 1] = vcpu_exit_i8259;
	ioports_map[IO_ICU2] = vcpu_exit_i8259;
	ioports_map[IO_ICU2 + 1] = vcpu_exit_i8259;
	ioports_map[ELCR0] = vcpu_exit_elcr;
	ioports_map[ELCR1] = vcpu_exit_elcr;

	/* Init ns8250 UART */
	ns8250_init(con_fd, vm->vm_fd);
	for (i = COM1_DATA; i <= COM1_SCR; i++)
		ioports_map[i] = vcpu_exit_com;

	/* Initialize PCI */
	for (i = VM_PCI_IO_BAR_BASE; i <= VM_PCI_IO_BAR_END; i++)
		ioports_map[i] = vcpu_exit_pci;

	ioports_map[PCI_MODE1_ADDRESS_REG] = vcpu_exit_pci;
	ioports_map[PCI_MODE1_DATA_REG] = vcpu_exit_pci;
	ioports_map[PCI_MODE1_DATA_REG + 1] = vcpu_exit_pci;
	ioports_map[PCI_MODE1_DATA_REG + 2] = vcpu_exit_pci;
	ioports_map[PCI_MODE1_DATA_REG + 3] = vcpu_exit_pci;
	pci_init();

	mmio_init();
	for (i = 0; i < vmc->vmc_nmemranges; i++) {
		if (vmc->vmc_memranges[i].vmr_type != VM_MEM_MMIO ||
		    vmc->vmc_memranges[i].vmr_gpa >= VMD_ACPI_BASE_PADDR)
			continue;
		if (mmio_dev_add(vmc->vmc_memranges[i].vmr_gpa,
		    vmc->vmc_memranges[i].vmr_gpa +
		    vmc->vmc_memranges[i].vmr_size - 1,
		    unassigned_mmio) != 0)
			fatalx("%s: cannot register unassigned MMIO window",
			    __func__);
	}
	if (mmio_dev_add(PCI_MMIO_BAR_BASE, PCI_MMIO_BAR_END,
	    pci_handle_mmio) != 0)
		fatalx("%s: cannot register PCI MMIO window", __func__);
	i82093aa_init(vmc->vmc_ncpus);
	for (i = 0; i < vmc->vmc_ncpus; i++)
		lapic_init(i);

	acpi_pm1_init();
	for (i = VMD_PM1A_EVT_BASE;
	    i < VMD_PM1A_EVT_BASE + VMD_PM1A_EVT_LEN; i++)
		ioports_map[i] = vcpu_exit_acpi_pm1;
	for (i = VMD_PM1A_CNT_BASE;
	    i < VMD_PM1A_CNT_BASE + VMD_PM1A_CNT_LEN; i++)
		ioports_map[i] = vcpu_exit_acpi_pm1;
	for (i = VMD_PM_TMR_BASE;
	    i < VMD_PM_TMR_BASE + VMD_PM_TMR_LEN; i++)
		ioports_map[i] = vcpu_exit_acpi_pm_timer;
	acpi_init(vmc->vmc_ncpus);

	/* Initialize virtio devices */
	if (virtio_init(current_vm, child_cdrom, child_disks, child_taps))
		return (1);

	/*
	 * Init QEMU fw_cfg interface. Must be done last for pci hardware
	 * detection.
	 */
	fw_cfg_init(vmc);
	ioports_map[FW_CFG_IO_SELECT] = vcpu_exit_fw_cfg;
	ioports_map[FW_CFG_IO_DATA] = vcpu_exit_fw_cfg;
	ioports_map[FW_CFG_IO_DMA_ADDR_HIGH] = vcpu_exit_fw_cfg_dma;
	ioports_map[FW_CFG_IO_DMA_ADDR_LOW] = vcpu_exit_fw_cfg_dma;

	return (0);
}

void
pause_vm_md(struct vmd_vm *vm)
{
	i8253_stop();
	mc146818_stop();
	ns8250_stop();
	virtio_stop(vm);
}

void
unpause_vm_md(struct vmd_vm *vm)
{
	i8253_start();
	mc146818_start();
	ns8250_start();
	virtio_start(vm);
}

/*
 * Recognize the conventional PC reset ports used by firmware and operating
 * systems. The caller turns a matching request into the same EAGAIN restart
 * path used for a guest triple fault.
 */
static int
vcpu_exit_reset(struct vm_run_params *vrp)
{
	struct vm_exit_inout *vei = &vrp->vrp_exit->vei;
	uint8_t data;

	if (vei->vei_dir != VEI_DIR_OUT || vei->vei_rep || vei->vei_string ||
	    vei->vei_size != 1)
		return (0);

	data = vei->vei_data;
	if (vei->vei_port == IO_KBD + KBCMDP && data == KBC_PULSE0)
		return (1);
	if (vei->vei_port == PIIX_RESET_PORT &&
	    (data & PIIX_RESET_FULL) == PIIX_RESET_FULL)
		return (1);

	return (0);
}

/*
 * vcpu_exit_inout
 *
 * Handle all I/O exits that need to be emulated in vmd. This includes the
 * i8253 PIT, the com1 ns8250 UART, and the MC146818 RTC/NVRAM device.
 *
 * Parameters:
 *  vrp: vcpu run parameters containing guest state for this exit
 */
void
vcpu_exit_inout(struct vm_run_params *vrp)
{
	struct vm_exit *vei = vrp->vrp_exit;
	uint8_t intr = 0xFF;

	if (vei->vei.vei_rep || vei->vei.vei_string) {
#ifdef MMIO_DEBUG
		log_info("%s: %s%s%s %d-byte, enc=%d, data=0x%08x, port=0x%04x",
		    __func__,
		    vei->vei.vei_rep == 0 ? "" : "REP ",
		    vei->vei.vei_dir == VEI_DIR_IN ? "IN" : "OUT",
		    vei->vei.vei_string == 0 ? "" : "S",
		    vei->vei.vei_size, vei->vei.vei_encoding,
		    vei->vei.vei_data, vei->vei.vei_port);
		log_info("%s: ECX = 0x%llx, RDX = 0x%llx, RSI = 0x%llx",
		    __func__,
		    vei->vrs.vrs_gprs[VCPU_REGS_RCX],
		    vei->vrs.vrs_gprs[VCPU_REGS_RDX],
		    vei->vrs.vrs_gprs[VCPU_REGS_RSI]);
#endif /* MMIO_DEBUG */
		fatalx("%s: can't emulate REP prefixed IN(S)/OUT(S)",
		    __func__);
	}

	if (ioports_map[vei->vei.vei_port] != NULL)
		intr = ioports_map[vei->vei.vei_port](vrp);
	else if (vei->vei.vei_dir == VEI_DIR_IN)
		set_return_data(vei, 0xFFFFFFFF);

	vei->vrs.vrs_gprs[VCPU_REGS_RIP] += vei->vei.vei_insn_len;

	if (intr != 0xFF)
		vcpu_assert_irq(current_vm->vm_fd, vrp->vrp_vcpu_id, intr);
}

static int
vcpu_exit_apicbase(struct vm_run_params *vrp)
{
	return (lapic_set_apicbase(vrp->vrp_vcpu_id,
	    vrp->vrp_exit->vea.vea_value));
}

static int
vcpu_exit_lapic_accel(struct vm_run_params *vrp)
{
	struct vm_exit_lapic_accel *vla = &vrp->vrp_exit->vla;

	switch (vla->vla_op) {
	case VMM_LAPIC_ACCEL_EXIT_IPI:
		lapic_accel_ipi(vrp->vrp_vcpu_id, vla->vla_icrhi,
		    vla->vla_icrlo, vla->vla_ipi_status, vla->vla_index,
		    vla->vla_mode);
		return (0);
	case VMM_LAPIC_ACCEL_EXIT_MMIO:
		return (vcpu_exit_eptviolation(vrp));
	case VMM_LAPIC_ACCEL_EXIT_WRITE:
		if (!vla->vla_write) {
			log_warnx("%s: unexpected accelerated read trap at "
			    "offset 0x%x", __func__, vla->vla_offset);
			return (EINVAL);
		}

		/* vmm completed the LAPIC EOI; finish IOAPIC side effects. */
		if (vla->vla_offset == LAPIC_EOI) {
			i82093aa_eoi(vla->vla_vector);
			return (0);
		}

		return (lapic_accel_write(vrp->vrp_vcpu_id, vla->vla_offset,
		    vla->vla_value, vla->vla_icrhi));
	default:
		return (EINVAL);
	}
}

static int
vcpu_exit_lapic(struct vm_run_params *vrp)
{
	struct vm_exit_lapic *vl = &vrp->vrp_exit->vl;
	int dir;

	switch (vl->vl_op) {
	case VMM_LAPIC_ACCEL_ACTIVATE:
		return (lapic_accel_activate(vrp->vrp_vcpu_id,
		    vl->vl_mode, vl->vl_old_mode, vl->vl_lapic));
	case VMM_LAPIC_ACCEL_DEACTIVATE:
		return (lapic_accel_deactivate(vrp->vrp_vcpu_id,
		    vl->vl_old_mode, vl->vl_lapic));
	case VMM_LAPIC_ACCESS:
		break;
	default:
		return (EINVAL);
	}

	dir = vl->vl_write ? MMIO_DIR_WRITE : MMIO_DIR_READ;
	return (lapic_x2apic(vrp->vrp_vcpu_id, dir, vl->vl_msr,
	    &vl->vl_data));
}

/*
 * vcpu_exit
 *
 * Handle a vcpu exit. This function is called when it is determined that
 * vmm(4) requires the assistance of vmd to support a particular guest
 * exit type (eg, accessing an I/O port or device). Guest state is contained
 * in 'vrp', and will be resent to vmm(4) on exit completion.
 *
 * Upon conclusion of handling the exit, the function determines if any
 * interrupts should be injected into the guest, and asserts the proper
 * IRQ line whose interrupt should be vectored.
 *
 * Parameters:
 *  vrp: vcpu run parameters containing guest state for this exit
 *
 * Return values:
 *  0: the exit was handled successfully
 *  1: an error occurred (eg, unknown exit reason passed in 'vrp')
 */
int
vcpu_exit(struct vm_run_params *vrp)
{
	int ret;

	switch (vrp->vrp_exit_reason) {
	case VMX_EXIT_INT_WINDOW:
	case SVM_VMEXIT_VINTR:
	case VMX_EXIT_CPUID:
	case VMX_EXIT_EXTINT:
	case SVM_VMEXIT_INTR:
	case SVM_VMEXIT_MSR:
	case SVM_VMEXIT_CPUID:
		/*
		 * We may be exiting to vmd to handle a pending interrupt but
		 * at the same time the last exit type may have been one of
		 * these. In this case, there's nothing extra to be done
		 * here (and falling through to the default case below results
		 * in more vmd log spam).
		 */
		break;
	case SVM_VMEXIT_NPF:
	case VMX_EXIT_EPT_VIOLATION:
		ret = vcpu_exit_eptviolation(vrp);
		if (ret)
			return (ret);
		break;
	case VM_EXIT_APICBASE:
		ret = vcpu_exit_apicbase(vrp);
		if (ret)
			return (ret);
		break;
	case VM_EXIT_LAPIC_ACCEL:
		ret = vcpu_exit_lapic_accel(vrp);
		if (ret)
			return (ret);
		break;
	case VM_EXIT_LAPIC:
		ret = vcpu_exit_lapic(vrp);
		if (ret)
			return (ret);
		break;
	case VMX_EXIT_IO:
	case SVM_VMEXIT_IOIO:
		if (vcpu_exit_reset(vrp))
			return (EAGAIN);
		vcpu_exit_inout(vrp);
		break;
	case VMX_EXIT_HLT:
	case SVM_VMEXIT_HLT:
		vcpu_halt(vrp->vrp_vcpu_id,
		    (vrp->vrp_exit->vrs.vrs_gprs[VCPU_REGS_RFLAGS] & PSL_I) != 0);
		break;
	case VMX_EXIT_TRIPLE_FAULT:
	case SVM_VMEXIT_SHUTDOWN:
		/* reset VM */
		return (EAGAIN);
	default:
		log_debug("unknown exit reason 0x%x", vrp->vrp_exit_reason);
	}

	return (0);
}

/*
 * vcpu_exit_eptviolation
 *
 * handle an EPT Violation
 *
 * Parameters:
 *  vrp: vcpu run parameters containing guest state for this exit
 *
 * Return values:
 *  0: no action required
 *  EFAULT: a protection fault occurred, kill the vm.
 */
static int
vcpu_exit_eptviolation(struct vm_run_params *vrp)
{
	struct vm_exit *ve = vrp->vrp_exit;
	int ret = 0;
	struct x86_insn insn;
	uint64_t va, pa;
	size_t len = 15;		/* Max instruction length in x86. */
	switch (ve->vee.vee_fault_type) {
	case VEE_FAULT_HANDLED:
		break;

	case VEE_FAULT_MMIO_ASSIST:
		/* Intel VMX might give us the length of the instruction. */
		if (ve->vee.vee_insn_info & VEE_LEN_VALID)
			len = ve->vee.vee_insn_len;

		if (len > 15)
			fatalx("%s: invalid instruction length %lu", __func__,
			    len);

		/* If we weren't given instruction bytes, we need to fetch. */
		if (!(ve->vee.vee_insn_info & VEE_BYTES_VALID)) {
			memset(ve->vee.vee_insn_bytes, 0,
			    sizeof(ve->vee.vee_insn_bytes));
			va = ve->vrs.vrs_gprs[VCPU_REGS_RIP];

			/* XXX Only support instructions that fit on 1 page. */
			if ((va & PAGE_MASK) + len > PAGE_SIZE) {
				log_warnx("%s: instruction might cross page "
				    "boundary", __func__);
				ret = EINVAL;
				break;
			}

			ret = translate_gva(ve, va, &pa, PROT_EXEC);
			if (ret != 0) {
				log_warnx("%s: failed gva translation",
				    __func__);
				break;
			}

			ret = read_mem(pa, ve->vee.vee_insn_bytes, len);
			if (ret != 0) {
				log_warnx("%s: failed to fetch instruction "
				    "bytes from 0x%llx", __func__, pa);
				break;
			}
			ve->vee.vee_insn_len = len;
		}

		ret = insn_decode(ve, &insn);
		if (ret == 0)
			ret = insn_emulate(ve, &insn, vrp->vrp_vcpu_id);
		break;

	case VEE_FAULT_PROTECT:
		log_debug("EPT Violation: rip=0x%llx",
		    ve->vrs.vrs_gprs[VCPU_REGS_RIP]);
		ret = EFAULT;
		break;

	default:
		fatalx("invalid fault_type %d", ve->vee.vee_fault_type);
		/* UNREACHED */
	}

	return (ret);
}

/*
 * vcpu_exit_pci
 *
 * Handle all I/O to the emulated PCI subsystem.
 *
 * Parameters:
 *  vrp: vcpu run parameters containing guest state for this exit
 *
 * Return value:
 *  Interrupt to inject to the guest VM, or 0xFF if no interrupt should
 *      be injected.
 */
uint8_t
vcpu_exit_pci(struct vm_run_params *vrp)
{
	struct vm_exit *vei = vrp->vrp_exit;
	uint8_t intr;

	intr = 0xFF;

	switch (vei->vei.vei_port) {
	case PCI_MODE1_ADDRESS_REG:
		pci_handle_address_reg(vrp);
		break;
	case PCI_MODE1_DATA_REG:
	case PCI_MODE1_DATA_REG + 1:
	case PCI_MODE1_DATA_REG + 2:
	case PCI_MODE1_DATA_REG + 3:
		pci_handle_data_reg(vrp);
		break;
	case VM_PCI_IO_BAR_BASE ... VM_PCI_IO_BAR_END:
		intr = pci_handle_io(vrp);
		break;
	default:
		log_warnx("unknown PCI register 0x%04x", vei->vei.vei_port);
		break;
	}

	return (intr);
}

/*
 * find_gpa_range
 *
 * Find the base memory range that provides contiguous memory for the given
 * starting gpa and spanning len bytes.
 *
 * Parameters:
 *  vcp: VM create parameters that contain the memory map to search
 *  gpa: the starting guest physical address
 *  len: the length of the requested span
 *
 * Return values:
 *  NULL: if no base memory range
 *  On success, a pointer to vm_mem_range that contains the start of the range.
 */
struct vm_mem_range *
find_gpa_range(struct vmop_create_params *vmc, paddr_t gpa, size_t len)
{
	size_t i, n, rest;
	paddr_t prev_end_gpa;
	struct vm_mem_range *vmr, *end_vmr;

	/* Find the first vm_mem_range that contains gpa */
	for (i = 0; i < vmc->vmc_nmemranges; i++) {
		vmr = &vmc->vmc_memranges[i];
		if (gpa >= vmr->vmr_gpa &&
		    gpa - vmr->vmr_gpa < vmr->vmr_size)
			break;
	}

	/* No range found. */
	if (i == vmc->vmc_nmemranges)
		return (NULL);

	/* Reject MMIO ranges or those with bogus host VAs. */
	if (vmr->vmr_type == VM_MEM_MMIO || vmr->vmr_va == 0)
		return (NULL);

	/* Does the requested span fit in the found range? */
	n = vmr->vmr_size - (gpa - vmr->vmr_gpa);
	if (len <= n)
		return (vmr);
	rest = len - n;

	/*
	 * vmr covers the range [gpa, gpa + len) partially. Make sure
	 * that the following vm_mem_ranges are contiguous without
	 * mmio holes and covers the remaining requested span.
	 */
	if (vmr->vmr_size - 1 > UINT64_MAX - vmr->vmr_gpa)
		return (NULL);
	prev_end_gpa = vmr->vmr_gpa + (vmr->vmr_size - 1);

	for (i = i + 1; rest > 0 && i < vmc->vmc_nmemranges; i++) {
		end_vmr = &vmc->vmc_memranges[i];

		/* Is the region valid memory and mapped in the host? */
		if (end_vmr->vmr_type == VM_MEM_MMIO || end_vmr->vmr_va == 0)
			return (NULL);

		/* Are the regions contiguous? */
		if (prev_end_gpa == UINT64_MAX)
			return (NULL);
		if (prev_end_gpa + 1 != end_vmr->vmr_gpa)
			return (NULL);

		/* Does the span end here or do we continue checking? */
		if (rest <= end_vmr->vmr_size) {
			rest = 0;
			break;
		}

		/* Check for if we'd overflow */
		if (end_vmr->vmr_size - 1 > UINT64_MAX - end_vmr->vmr_gpa)
			return (NULL);

		rest -= end_vmr->vmr_size;
		prev_end_gpa = end_vmr->vmr_gpa + (end_vmr->vmr_size - 1);
	}

	if (rest != 0)
		return (NULL);

	return (vmr);
}
/*
 * write_mem
 *
 * Copies data from 'buf' into the guest VM's memory at paddr 'dst'.
 *
 * Parameters:
 *  dst: the destination paddr_t in the guest VM
 *  buf: data to copy (or NULL to zero the data)
 *  len: number of bytes to copy
 *
 * Return values:
 *  0: success
 *  EINVAL: if the guest physical memory range [dst, dst + len) does not
 *      exist in the guest.
 */
int
write_mem(paddr_t dst, const void *buf, size_t len)
{
	const char *from = buf;
	char *to;
	size_t n, off;
	struct vm_mem_range *vmr;

	vmr = find_gpa_range(&current_vm->vm_params, dst, len);
	if (vmr == NULL) {
		errno = EINVAL;
		log_warn("%s: failed - invalid memory range dst = 0x%lx, "
		    "len = 0x%zx", __func__, dst, len);
		return (EINVAL);
	}

	off = dst - vmr->vmr_gpa;
	while (len != 0) {
		n = vmr->vmr_size - off;
		if (len < n)
			n = len;

		to = (char *)vmr->vmr_va + off;
		if (buf == NULL)
			memset(to, 0, n);
		else {
			memcpy(to, from, n);
			from += n;
		}
		len -= n;
		off = 0;
		vmr++;
	}

	return (0);
}

/*
 * read_mem
 *
 * Reads memory at guest paddr 'src' into 'buf'.
 *
 * Parameters:
 *  src: the source paddr_t in the guest VM to read from.
 *  buf: destination (local) buffer
 *  len: number of bytes to read
 *
 * Return values:
 *  0: success
 *  EINVAL: if the guest physical memory range [dst, dst + len) does not
 *      exist in the guest.
 */
int
read_mem(paddr_t src, void *buf, size_t len)
{
	char *from, *to = buf;
	size_t n, off;
	struct vm_mem_range *vmr;

	vmr = find_gpa_range(&current_vm->vm_params, src, len);
	if (vmr == NULL) {
		errno = EINVAL;
		log_warn("%s: failed - invalid memory range src = 0x%lx, "
		    "len = 0x%zx", __func__, src, len);
		return (EINVAL);
	}

	off = src - vmr->vmr_gpa;
	while (len != 0) {
		n = vmr->vmr_size - off;
		if (len < n)
			n = len;

		from = (char *)vmr->vmr_va + off;
		memcpy(to, from, n);

		to += n;
		len -= n;
		off = 0;
		vmr++;
	}

	return (0);
}

/*
 * hvaddr_mem
 *
 * Translate a guest physical address to a host virtual address, checking the
 * provided memory range length to confirm it's contiguous within the same
 * guest memory range (vm_mem_range).
 *
 * Parameters:
 *  gpa: guest physical address to translate
 *  len: number of bytes in the intended range
 *
 * Return values:
 *  void* to host virtual memory on success
 *  NULL on error, setting errno to:
 *    EFAULT: gpa falls outside guest memory ranges
 *    EINVAL: requested len extends beyond memory range
 */
void *
hvaddr_mem(paddr_t gpa, size_t len)
{
	struct vm_mem_range *vmr;
	size_t off;

	vmr = find_gpa_range(&current_vm->vm_params, gpa, len);
	if (vmr == NULL) {
		log_warnx("%s: failed - invalid gpa: 0x%lx", __func__, gpa);
		errno = EFAULT;
		return (NULL);
	}

	off = gpa - vmr->vmr_gpa;
	if (len > (vmr->vmr_size - off)) {
		log_warnx("%s: failed - invalid memory range: gpa=0x%lx, "
		    "len=%zu", __func__, gpa, len);
		errno = EINVAL;
		return (NULL);
	}

	return ((char *)vmr->vmr_va + off);
}

/*
 * vcpu_assert_irq
 *
 * Injects the specified IRQ on the supplied vcpu/vm
 *
 * Parameters:
 *  fd: vmm(4) vm file descriptor to inject to
 *  vcpu_id: VCPU ID to inject to
 *  irq: IRQ to inject
 */
void
vcpu_assert_irq(int fd, uint32_t vcpu_id, int irq)
{
	i8259_assert_irq(irq);
	i82093aa_assert_pin(irq);

	if (intr_pending(vcpu_id)) {
		if (vcpu_intr(fd, vcpu_id, 1))
			log_debug("%s: can't assert INTR", __func__);

		vcpu_unhalt(vcpu_id);
		vcpu_signal_run(vcpu_id);
	}
}

/*
 * vcpu_deassert_irq
 *
 * Clears the specified IRQ on the supplied vcpu/vm
 *
 * Parameters:
 *  fd: vmm(4) vm file descriptor to clear in
 *  vcpu_id: VCPU ID to clear in
 *  irq: IRQ to clear
 */
void
vcpu_deassert_irq(int fd, uint32_t vcpu_id, int irq)
{
	i8259_deassert_irq(irq);
	i82093aa_deassert_pin(irq);

	if (!intr_pending(vcpu_id)) {
		if (vcpu_intr(fd, vcpu_id, 0))
			fatalx("%s: can't deassert INTR for vm fd %d, "
			    "vcpu_id %d", __func__, fd, vcpu_id);
	}
}

/* Deliver an edge-triggered interrupt vector directly to a local APIC */
void
vcpu_assert_vector(int fd, uint32_t vcpu_id, uint8_t vector)
{
	if (vcpu_id >= current_vm->vm_params.vmc_ncpus) {
		log_debug("%s: invalid destination vcpu %u", __func__, vcpu_id);
		return;
	}

	if (lapic_vector_irq(vcpu_id, 0, vector, 0))
		return;

	if (intr_pending(vcpu_id)) {
		if (vcpu_intr(fd, vcpu_id, 1))
			fatalx("%s: can't assert vector %u on vcpu %u", __func__,
			    vector, vcpu_id);

		vcpu_unhalt(vcpu_id);
		vcpu_signal_run(vcpu_id);
	}
}

/*
 * set_return_data
 *
 * Utility function for manipulating register data in vm exit info structs. This
 * function ensures that the data is copied to the vei->vei.vei_data field with
 * the proper size for the operation being performed.
 *
 * Parameters:
 *  vei: exit information
 *  data: return data
 */
void
set_return_data(struct vm_exit *vei, uint32_t data)
{
	switch (vei->vei.vei_size) {
	case 1:
		vei->vei.vei_data &= ~0xFF;
		vei->vei.vei_data |= (uint8_t)data;
		break;
	case 2:
		vei->vei.vei_data &= ~0xFFFF;
		vei->vei.vei_data |= (uint16_t)data;
		break;
	case 4:
		vei->vei.vei_data = data;
		break;
	}
}

/*
 * get_input_data
 *
 * Utility function for manipulating register data in vm exit info
 * structs. This function ensures that the data is copied from the
 * vei->vei.vei_data field with the proper size for the operation being
 * performed.
 *
 * Parameters:
 *  vei: exit information
 *  data: location to store the result
 */
void
get_input_data(struct vm_exit *vei, uint32_t *data)
{
	switch (vei->vei.vei_size) {
	case 1:
		*data &= 0xFFFFFF00;
		*data |= (uint8_t)vei->vei.vei_data;
		break;
	case 2:
		*data &= 0xFFFF0000;
		*data |= (uint16_t)vei->vei.vei_data;
		break;
	case 4:
		*data = vei->vei.vei_data;
		break;
	default:
		log_warnx("%s: invalid i/o size %d", __func__,
		    vei->vei.vei_size);
	}

}

int
intr_pending(int vcpu_id)
{
	if (!lapic_accel_mode(vcpu_id) && lapic_is_pending(vcpu_id))
		return 1;
	if (!i8259_is_pending())
		return 0;

	/* A disabled LAPIC leaves the processor wired directly to the PIC. */
	if (!lapic_enabled(vcpu_id))
		return 1;

	/* With the LAPIC enabled, the PIC reaches the CPU only via LINT0. */
	return lapic_extint_enabled(vcpu_id);
}

int
intr_ack(int vcpu_id)
{
	int vec;

	if (!lapic_accel_mode(vcpu_id)) {
		vec = lapic_ack(vcpu_id);
		if (vec != 0xffff)
			return vec;
	}

	if (lapic_enabled(vcpu_id) && !lapic_extint_enabled(vcpu_id))
		return 0xffff;

	return i8259_ack();
}

void
intr_toggle_el(struct vmd_vm *vm, int irq, int val)
{
	/* XXX select active interrupt controller */
	pic_set_elcr(irq, val);
}
