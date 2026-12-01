/*	$OpenBSD: stivar.h,v 1.34 2026/12/01 18:32:42 miod Exp $	*/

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

#ifndef _IC_STIVAR_H_
#define _IC_STIVAR_H_

struct sti_softc;

/*
 * STI ROM information - one per device
 */
struct sti_rom {
	int			 rom_devtype;

	bus_space_tag_t		 memt;
	bus_space_handle_t	 regh[STI_REGION_MAX];
	bus_addr_t		 regions[STI_REGION_MAX];
	size_t			 sizes[STI_REGION_MAX];

	struct sti_dd		 rom_dd;	/* in word format */
	const uint8_t		*rom_code;
	size_t			 rom_code_size;

	const uint8_t		*rom_copy;	/* rom image if needed */

	void			*rom_cookie;
	void			(*rom_enable)(void *);
	void			(*rom_disable)(void *);

	void			*rom_conf_cookie;
	uint32_t		(*rom_conf_read)(void *, uint32_t);
	void			(*rom_conf_write)(void *, uint32_t, uint32_t);

	/*
	 * ROM-provided function pointers (if rom_code valid)
	 */
	sti_init_t		 init;
	sti_unpmv_t		 unpmv;
	sti_blkmv_t		 blkmv;
	sti_inqconf_t		 inqconf;
	sti_scment_t		 scment;

	u_int			 init_flags;
};

/*
 * STI device state
 */
struct sti_softc {
	struct device		 sc_dev;
#ifdef notyet
	void			*sc_ih;
#endif

	u_int			 sc_flags;
#define	STI_CONSOLE		0x0001	/* first head is console */

	bus_addr_t		 bases[STI_REGION_MAX];
	struct sti_rom		*sc_rom;

	/* optional, required for PCI */
	void			*sc_rom_cookie;
	void			(*sc_enable_rom)(void *);
	void			(*sc_disable_rom)(void *);
	void			*sc_conf_cookie;
	uint32_t		(*sc_conf_read)(void *, uint32_t);
	void			(*sc_conf_write)(void *, uint32_t, uint32_t);
};

struct sti_attach_args {
	struct sti_rom		*rom;
	bus_space_handle_t	 romh;
	int			 console;
};

void	sti_attach_common(struct sti_softc *, bus_space_tag_t,
	    bus_space_handle_t, const uint8_t *, u_int);
int	sti_inquire(struct sti_rom *, bus_space_handle_t,
	    struct sti_inqconfout *, struct sti_einqconfout *, const char *);
u_int	sti_rom_size(bus_space_tag_t, bus_space_handle_t);

#endif /* _IC_STIVAR_H_ */
