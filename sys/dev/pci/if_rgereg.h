/*	$OpenBSD: if_rgereg.h,v 1.24 2026/12/16 00:50:15 kevlo Exp $	*/

/*
 * Copyright (c) 2019, 2020, 2025, 2026
 *	Kevin Lo <kevlo@openbsd.org>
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

#ifdef _KERNEL

#define RGE_PCI_BAR0		PCI_MAPREG_START
#define RGE_PCI_BAR1		(PCI_MAPREG_START + 4)
#define RGE_PCI_BAR2		(PCI_MAPREG_START + 8)

#define RGE_MAC0			0x0000
#define RGE_MAC4			0x0004
#define RGE_MAR0			0x0008
#define RGE_MAR4			0x000c
#define RGE_TXDESC_ADDR_LO		0x0020
#define RGE_TXDESC_ADDR_HI		0x0024
#define RGE_INT_CFG0			0x0034
#define RGE_CMD				0x0037
#define RGE_IMR				0x0038
#define RGE_ISR				0x003c
#define RGE_TXCFG			0x0040
#define RGE_RXCFG			0x0044
#define RGE_TIMERCNT			0x0048
#define RGE_EECMD			0x0050
#define RGE_CFG0			0x0051
#define RGE_CFG1			0x0052
#define RGE_CFG2			0x0053
#define RGE_CFG3			0x0054
#define RGE_CFG4			0x0055
#define RGE_CFG5			0x0056
#define RGE_TDFNR			0x0057
#define RGE_TIMERINT0			0x0058
#define RGE_TIMERINT1			0x005c
#define RGE_CSIDR			0x0064
#define RGE_CSIAR			0x0068
#define RGE_PHYSTAT			0x006c
#define RGE_PMCH			0x006f
#define RGE_INT_CFG1			0x007a
#define RGE_EPHYAR			0x0080
#define RGE_TIMERINT2			0x008c
#define RGE_TXSTART			0x0090
#define RGE_MACOCP			0x00b0
#define RGE_PHYOCP			0x00b8
#define RGE_DLLPR			0x00d0
#define RGE_TWICMD			0x00d2
#define RGE_MCUCMD			0x00d3
#define RGE_RXDESC_TYPE_CTRL		0x00d8
#define RGE_RXMAXSIZE			0x00da
#define RGE_CPLUSCMD			0x00e0
#define RGE_IM				0x00e2
#define RGE_RXDESC_ADDR_LO		0x00e4
#define RGE_RXDESC_ADDR_HI		0x00e8
#define RGE_PPSW			0x00f2
#define RGE_TIMERINT3			0x00f4
#define RGE_RADMFIFO_PROTECT		0x0402
#define RGE_INTMITI(i)			(0x0a00 + (i) * 4)
#define RGE_RX_MULTIVEC_INTMITI(i)	(0x0a00 + (i) * 8)
#define RGE_TX_MULTIVEC_INTMITI(i)	(0x0a02 + (i) * 8)
#define RGE_PHYBASE			0x0a40
#define RGE_IMR_CLR_V2			0x0d00
#define RGE_ISR_V2			0x0d04
#define RGE_IMR_SET_V2			0x0d0c
#define RGE_IMR_V4			0x0d10
#define RGE_ISR_V4			0x0d14
#define RGE_EPHYAR_EXT_ADDR		0x0ffe
#define RGE_ADDR0			0x19e0
#define RGE_ADDR1			0x19e4
#define RGE_TXDESC_ADDR_LO_V2(i)	(0x2100 + ((i) - 1) * 8)
#define RGE_TXDESC_ADDR_HI_V2(i)	(0x2104 + ((i) - 1) * 8)
#define RGE_RXDESC_ADDR_LO_V2(i)	(0x4000 + ((i) - 1) * 8)
#define RGE_RXDESC_ADDR_HI_V2(i)	(0x4004 + ((i) - 1) * 8)
#define RGE_RSS_CTRL			0x4500
#define RGE_RSS_KEY(i)			(0x4600 + (i) * 4)
#define RGE_RSS_INDTBL(i)		(0x4700 + (i) * 4)
#define RGE_RXQUEUE_CTRL		0x4800
#define RGE_EEE_TXIDLE_TIMER		0x6048
#define RGE_INT_HW_ID			0xd006

#define RGE_SDS_CMD			0x2348
#define RGE_SDS_ADDR			0x234a
#define RGE_SDS_DATA_IN			0x234c
#define RGE_SDS_DATA_OUT		0x234e
#define RGE_SDS_MOD_ABS			0x2400
#define RGE_SDS_I2C_CON			0xe200
#define RGE_SDS_I2C_TAR			0xe204
#define RGE_SDS_I2C_CMD			0xe210
#define RGE_SDS_I2C_FS_SCL_HCNT		0xe21c
#define RGE_SDS_I2C_FS_SCL_LCNT		0xe220
#define RGE_SDS_I2C_EN			0xe26c
#define RGE_SDS_I2C_STS			0xe270

/* Flags for register RGE_INT_CFG0 */
#define RGE_INT_CFG0_EN			0x01
#define RGE_INT_CFG0_TIMEOUT_BYPASS	0x02
#define RGE_INT_CFG0_MITIGATION_BYPASS	0x04
#define RGE_INT_CFG0_RDU_BYPASS_8126	0x10
#define RGE_INT_CFG0_AUTO_CLEAR_IMR	0x20
#define RGE_INT_CFG0_AVOID_MISS_INTR	0x40

/* Flags for register RGE_CMD */
#define RGE_CMD_RXBUF_EMPTY	0x01
#define RGE_CMD_TXENB		0x04
#define RGE_CMD_RXENB		0x08
#define RGE_CMD_RESET		0x10
#define RGE_CMD_STOPREQ		0x80

/* Flags for register RGE_ISR */
#define RGE_ISR_RX_OK		0x00000001
#define RGE_ISR_RX_ERR		0x00000002
#define RGE_ISR_TX_OK		0x00000004
#define RGE_ISR_TX_ERR		0x00000008
#define RGE_ISR_RX_DESC_UNAVAIL	0x00000010
#define RGE_ISR_LINKCHG		0x00000020
#define RGE_ISR_RX_FIFO_OFLOW	0x00000040
#define RGE_ISR_TX_DESC_UNAVAIL	0x00000080
#define RGE_ISR_SWI		0x00000100
#define RGE_ISR_PCS_TIMEOUT	0x00004000
#define RGE_ISR_SYSTEM_ERR	0x00008000

#define RGE_INTRS		\
	(RGE_ISR_RX_OK | RGE_ISR_RX_ERR | RGE_ISR_TX_OK |		\
	RGE_ISR_TX_ERR | RGE_ISR_LINKCHG | RGE_ISR_TX_DESC_UNAVAIL |	\
	RGE_ISR_PCS_TIMEOUT | RGE_ISR_SYSTEM_ERR)

#define RGE_INTRS_TIMER		\
	(RGE_ISR_RX_ERR | RGE_ISR_TX_ERR | RGE_ISR_PCS_TIMEOUT |	\
	RGE_ISR_SYSTEM_ERR)

/* Flags for register RGE_TXCFG */
#define RGE_TXCFG_NOCLOSE	0x00000040
#define RGE_TXCFG_HWREV		0x7cf00000

/* Flags for register RGE_RXCFG */
#define RGE_RXCFG_ALLPHYS	0x00000001
#define RGE_RXCFG_INDIV		0x00000002
#define RGE_RXCFG_MULTI		0x00000004
#define RGE_RXCFG_BROAD		0x00000008
#define RGE_RXCFG_RUNT		0x00000010
#define RGE_RXCFG_ERRPKT	0x00000020
#define RGE_RXCFG_VLANPHYS	0x00008000
#define RGE_RXCFG_VLANSTRIP	0x00c00000
#define RGE_RXCFG_ENBDESCV1	0x01000000

/* Flags for register RGE_EECMD */
#define RGE_EECMD_WRITECFG	0xc0

/* Flags for register RGE_CFG1 */
#define RGE_CFG1_PM_EN		0x01
#define RGE_CFG1_SPEED_DOWN	0x10

/* Flags for register RGE_CFG2 */
#define RGE_CFG2_PMSTS_EN	0x20
#define RGE_CFG2_CLKREQ_EN	0x80

/* Flags for register RGE_CFG3 */
#define RGE_CFG3_RDY_TO_L23	0x02
#define RGE_CFG3_WOL_LINK	0x10
#define RGE_CFG3_WOL_MAGIC	0x20

/* Flags for register RGE_CFG5 */
#define RGE_CFG5_PME_STS	0x01
#define RGE_CFG5_WOL_LANWAKE	0x02
#define RGE_CFG5_WOL_UCAST	0x10
#define RGE_CFG5_WOL_MCAST	0x20
#define RGE_CFG5_WOL_BCAST	0x40

/* Flags for register RGE_CSIAR */
#define RGE_CSIAR_BYTE_EN	0x0000000f
#define RGE_CSIAR_BYTE_EN_SHIFT	12
#define RGE_CSIAR_ADDR_MASK	0x00000fff
#define RGE_CSIAR_BUSY		0x80000000

/* Flags for register RGE_PHYSTAT */
#define RGE_PHYSTAT_FDX		0x0001
#define RGE_PHYSTAT_LINK	0x0002
#define RGE_PHYSTAT_10MBPS	0x0004
#define RGE_PHYSTAT_100MBPS	0x0008
#define RGE_PHYSTAT_1000MBPS	0x0010
#define RGE_PHYSTAT_RXFLOW	0x0020
#define RGE_PHYSTAT_TXFLOW	0x0040
#define RGE_PHYSTAT_2500MBPS	0x0400
#define RGE_PHYSTAT_5000MBPS	0x1000
#define RGE_PHYSTAT_10000MBPS	0x4000

/* Flags for register RGE_EPHYAR */
#define RGE_EPHYAR_DATA_MASK	0x0000ffff
#define RGE_EPHYAR_BUSY		0x80000000
#define RGE_EPHYAR_ADDR_MASK	0x0000007f
#define RGE_EPHYAR_ADDR_SHIFT	16

/* Flags for register RGE_TXSTART */
#define RGE_TXSTART_START	0x0001

/* Flags for register RGE_MACOCP */
#define RGE_MACOCP_DATA_MASK	0x0000ffff
#define RGE_MACOCP_BUSY		0x80000000
#define RGE_MACOCP_ADDR_SHIFT	16

/* Flags for register RGE_PHYOCP */
#define RGE_PHYOCP_DATA_MASK	0x0000ffff
#define RGE_PHYOCP_BUSY		0x80000000
#define RGE_PHYOCP_ADDR_SHIFT	16

/* Flags for register RGE_DLLPR. */
#define RGE_DLLPR_PFM_EN	0x40
#define RGE_DLLPR_TX_10M_PS_EN	0x80

/* Flags for register RGE_MCUCMD */
#define RGE_MCUCMD_RXFIFO_EMPTY	0x10
#define RGE_MCUCMD_TXFIFO_EMPTY	0x20
#define RGE_MCUCMD_IS_OOB	0x80

/* Flags for register RGE_RXDESC_TYPE_CTRL */
#define RGE_RXDESC_TYPE_CTRL_DROP_CRC_EN	0x01

/* Flags for register RGE_CPLUSCMD */
#define RGE_CPLUSCMD_RXCSUM	0x0020

/* Flags for register RGE_RSS_CTRL */
#define RGE_RSS_CTRL_TCP_IPV4		0x00000001
#define RGE_RSS_CTRL_IPV4		0x00000002
#define RGE_RSS_CTRL_TCP_IPV6		0x00000004
#define RGE_RSS_CTRL_IPV6		0x00000008
#define RGE_RSS_CTRL_IPV6_EXT		0x00000010
#define RGE_RSS_CTRL_TCP_IPV6_EXT	0x00000020

/* Flags for register RGE_INT_HW_ID */
#define RGE_INT_HW_ID_MASK	0x00ff

/* Flags for register RGE_SDS_CMD */
#define RGE_SDS_CMD_EXEC	0x0001
#define RGE_SDS_CMD_WE		0x0002

/* Flags for register RGE_SDS_MOD_ABS */
#define RGE_SDS_MOD_ABS_ABSENT	0x1000
#define RGE_SDS_MOD_ABS_ENABLE	0x2000

/* Flags for register RGE_SDS_I2C_CMD */
#define RGE_SDS_I2C_CMD_READ	0x0100
#define RGE_SDS_I2C_CMD_STOP	0x0200
#define RGE_SDS_I2C_CMD_RESTART	0x0400

/* Flags for register RGE_SDS_I2C_STS */
#define RGE_SDS_I2C_STS_TXFIFO_NOT_FULL		0x0002
#define RGE_SDS_I2C_STS_RXFIFO_NOT_EMPTY	0x0008

#define RGE_TX_NSEGS		32
#define RGE_TX_LIST_CNT		1024
#define RGE_RX_LIST_CNT		1024
#define RGE_ALIGN		256
#define RGE_NEXT_TX_DESC(x)	(((x) + 1) % RGE_TX_LIST_CNT)
#define RGE_NEXT_RX_DESC(x)	(((x) + 1) % RGE_RX_LIST_CNT)
#define RGE_ADDR_LO(y)		((uint64_t) (y) & 0xffffffff)
#define RGE_ADDR_HI(y)		((uint64_t) (y) >> 32)

#define RGE_ADV_2500TFDX	0x0080
#define RGE_ADV_5000TFDX	0x0100
#define RGE_ADV_10000TFDX	0x1000

/* EEPROM byte offsets */
#define RGE_SFF_10GBE_COMP	0x03
#define RGE_SFF_1GBE_COMP	0x06
#define RGE_SFF_CABLE		0x08
#define RGE_SFF_NOMINAL		0x0c

/* RGE_SFF_10GBE_COMP bitmasks */
#define RGE_SFF_10GBASESR_CAPABLE	0x10
#define RGE_SFF_10GBASELR_CAPABLE	0x20
#define RGE_SFF_10GBASELRM_CAPABLE	0x40
#define RGE_SFF_10GBASEER_CAPABLE	0x80

/* RGE_SFF_1GBE_COMP bitmasks */
#define RGE_SFF_1GBASESX_CAPABLE	0x01
#define RGE_SFF_1GBASELX_CAPABLE	0x02
#define RGE_SFF_1GBASECX_CAPABLE	0x04
#define RGE_SFF_1GBASET_CAPABLE		0x08

/* RGE_SFF_CABLE bitmasks */
#define RGE_SFF_DA_PASSIVE_CABLE	0x04
#define RGE_SFF_DA_ACTIVE_CABLE		0x08

/* Tx descriptor */
struct rge_tx_desc {
	uint32_t		rge_cmdsts;
	uint32_t		rge_extsts;
	uint64_t		rge_addr;
	uint32_t		reserved[4];
} __packed __aligned(16);

#define RGE_TDCMDSTS_COLL		0x000f0000
#define RGE_TDCMDSTS_EXCESSCOLL		0x00100000
#define RGE_TDCMDSTS_TXERR		0x00800000
#define RGE_TDCMDSTS_TSOIPV6		0x02000000
#define RGE_TDCMDSTS_TSOIPV4		0x04000000
#define RGE_TDCMDSTS_EOF		0x10000000
#define RGE_TDCMDSTS_SOF		0x20000000
#define RGE_TDCMDSTS_EOR		0x40000000
#define RGE_TDCMDSTS_OWN		0x80000000

#define RGE_TDEXTSTS_VTAG		0x00020000
#define RGE_TDEXTSTS_IPV6CSUM		0x10000000
#define RGE_TDEXTSTS_IPCSUM		0x20000000
#define RGE_TDEXTSTS_TCPCSUM		0x40000000
#define RGE_TDEXTSTS_UDPCSUM		0x80000000
#define RGE_TDEXTSTS_TCPHO_SHIFT	18

/* V2 Tx descriptor */
struct rge_tx_desc_v2 {
	uint32_t		rge_cmdsts;
	uint32_t		rge_extsts;
	uint64_t		rge_addr;
} __packed __aligned(16);

#define RGE_TDCMDSTS_TCPHO_SHIFT	18
#define RGE_TDCMDSTS_TCPHO_MAX		112

#define RGE_TDEXTSTS_TSOIPV6_V2		0x00000000
#define RGE_TDEXTSTS_TSOENB_V2		0x00010000
#define RGE_TDEXTSTS_TSOIPV4_V2		0x20000000
#define RGE_TDEXTSTS_TSOTCP_V2		0x40000000
#define RGE_TDEXTSTS_MSS_SHIFT		18
#define RGE_TDEXTSTS_MAX_MSS		2047

/* Rx descriptor */
struct rge_rx_desc {
	union {
		struct {
			uint32_t	rsvd0;
			uint32_t	rsvd1;
		} rx_qword0;
	} lo_qword0;

	union {
		struct {
			uint32_t	rge_rss;
			uint16_t	rge_length;
			uint16_t	rge_hdr_info;
		} rx_qword1;

		struct {
			uint32_t	rsvd2;
			uint32_t	rsvd3;
		} rx_qword2;
	} lo_qword1;

	union {
		uint64_t		rge_addr;

		struct {
			uint64_t	timestamp;
		} rx_timestamp;

		struct {
			uint32_t	rsvd4;
			uint32_t	rsvd5;
		} rx_qword3;
	} hi_qword0;

	union {
		struct {
			uint32_t	rge_extsts;
			uint32_t	rge_cmdsts;
		} rx_qword4;

		struct {
			uint16_t	rsvd6;
			uint16_t	rsvd7;
			uint32_t	rsvd8;
		} rx_ptp;
	} hi_qword1;
} __packed __aligned(16);

#define RGE_RDHDRINFO_RSSTYPE_NONE	0x00000000
#define RGE_RDHDRINFO_RSSTYPE_MASK	0x1400

#define RGE_RDCMDSTS_RXERRSUM		0x00100000
#define RGE_RDCMDSTS_EOF		0x01000000
#define RGE_RDCMDSTS_SOF		0x02000000
#define RGE_RDCMDSTS_EOR		0x40000000
#define RGE_RDCMDSTS_OWN		0x80000000
#define RGE_RDCMDSTS_FRAGLEN		0x00003fff

#define RGE_RDEXTSTS_VTAG		0x00010000
#define RGE_RDEXTSTS_VLAN_MASK		0x0000ffff
#define RGE_RDEXTSTS_TCPCSUMERR		0x01000000
#define RGE_RDEXTSTS_UDPCSUMERR		0x02000000
#define RGE_RDEXTSTS_IPCSUMERR		0x04000000
#define RGE_RDEXTSTS_TCPPKT		0x10000000
#define RGE_RDEXTSTS_UDPPKT		0x20000000
#define RGE_RDEXTSTS_IPV4		0x40000000
#define RGE_RDEXTSTS_IPV6		0x80000000

/* V2 Rx descriptor */
struct rge_rx_desc_v2 {
	union {
		uint64_t		rge_addr;

		struct {
			uint32_t	rge_hdr_info;
			uint32_t	rge_rss;
		} rx_rss;
	} qword0;

	struct {
		uint32_t	rge_extsts;
		uint32_t	rge_cmdsts;
	} rx_qword0;
} __packed __aligned(16);

#define RGE_RDHDRINFO_RSSTYPE_MASK_V2	0x30000000

#define RGE_RDCMDSTS_TCPCSUMERR_V2	0x00008000
#define RGE_RDCMDSTS_UDPCSUMERR_V2	0x00010000
#define RGE_RDCMDSTS_IPCSUMERR_V2	0x00020000
#define RGE_RDCMDSTS_TCPPKT_V2		0x00040000
#define RGE_RDCMDSTS_UDPPKT_V2		0x00080000
#define RGE_RDCMDSTS_RXERRSUM_V2	0x00400000
#define RGE_RDCMDSTS_EOF_V2		0x10000000
#define RGE_RDCMDSTS_SOF_V2		0x20000000

enum {
	CMDSTS_EOF,
	CMDSTS_RXERRSUM,
	CMDSTS_SOF
};

struct rge_pair {
	uint16_t	reg;
	uint16_t	val;
};

/*
 * Statistics counter structure
 */
struct rge_stats {
	uint64_t		rge_tx_ok;
	uint64_t		rge_rx_ok;
	uint64_t		rge_tx_er;
	uint32_t		rge_rx_er;
	uint16_t		rge_miss_pkt;
	uint16_t		rge_fae;
	uint32_t		rge_tx_1col;
	uint32_t		rge_tx_mcol;
	uint64_t		rge_rx_ok_phy;
	uint64_t		rge_rx_ok_brd;
	uint32_t		rge_rx_ok_mul;
	uint16_t		rge_tx_abt;
	uint16_t		rge_tx_undrn;
} __packed __aligned(sizeof(uint64_t));

#define RGE_STATS_ALIGNMENT	64

struct rge_txq {
	struct mbuf		*txq_mbuf;
	bus_dmamap_t		txq_dmamap;
	int			txq_descidx;
};

struct rge_rxq {
	struct mbuf		*rxq_mbuf;
	bus_dmamap_t		rxq_dmamap;
};

struct rge_tx {
	struct rge_txq		rge_txq[RGE_TX_LIST_CNT];
	int			rge_txq_prodidx;
	int			rge_txq_considx;

	struct ifqueue		*rge_tx_ifq;
	bus_dma_segment_t	rge_tx_listseg;
	int			rge_tx_listnseg;
	bus_dmamap_t		rge_tx_list_map;
	struct rge_tx_desc	*rge_tx_list;
	struct rge_tx_desc_v2	*rge_tx_list_v2;
};

struct rge_rx {
	struct rge_rxq		rge_rxq[RGE_RX_LIST_CNT];
	int			rge_rxq_prodidx;
	int			rge_rxq_considx;

	struct ifiqueue		*rge_rx_ifiq;
	struct if_rxring	rge_rx_ring;
	bus_dma_segment_t	rge_rx_listseg;
	int			rge_rx_listnseg;
	bus_dmamap_t		rge_rx_list_map;
	struct rge_rx_desc	*rge_rx_list;
	struct rge_rx_desc_v2	*rge_rx_list_v2;

	struct mbuf		*rge_head;
	struct mbuf		**rge_tail;
};

struct rge_queues {
	struct rge_softc	*q_sc;
	void			*q_ihc;
	void			*q_tx_ihc;
	int			q_index;
	int			q_tx_index;
	char			q_name[16];
	char			q_tx_name[16];
	struct rge_tx		q_tx;
	struct rge_rx		q_rx;
	struct task		q_task;
};

#define RGE_MAX_VECTORS_8126		4
#define RGE_MAX_VECTORS_8127		8

#define RGE_TX_VECTOR_8125B(i)		(16 + (i) * 2)
#define RGE_TX_VECTOR_8125D(i)		(16 + (i))
#define RGE_TX_VECTOR_8127(i)		(8 + (i))
#define RGE_LINK_VECTOR_8125D		18
#define RGE_LINK_VECTOR_8126		21
#define RGE_LINK_VECTOR_8127		29
#define RGE_MIN_MSIX_VECTORS_8125D	20
#define RGE_MIN_MSIX_VECTORS_8126	22
#define RGE_MIN_MSIX_VECTORS_8127	30
#define RGE_MIN_MSIX_VECTORS_8125BP	32

/* Ram version */
#define RGE_MAC_R25D_1_RCODE_VER	0x0027
#define RGE_MAC_R25D_2_RCODE_VER	0x0034
#define RGE_MAC_R26_1_RCODE_VER		0x0033
#define RGE_MAC_R26_2_RCODE_VER		0x0060
#define RGE_MAC_R27_RCODE_VER		0x0051
#define RGE_MAC_R25_RCODE_VER		0x0b33
#define RGE_MAC_R25B_RCODE_VER		0x0b99

enum rge_mac_type {
	MAC_UNKNOWN = 1,
	MAC_R25,
	MAC_R25B,
	MAC_R25BP,
	MAC_R25D_1,
	MAC_R25D_2,
	MAC_R26_1,
	MAC_R26_2,
	MAC_R27,
	MAC_R27ATF
};

#define RGE_TYPE_R25D(sc)						\
	((sc)->rge_type == MAC_R25D_1 || (sc)->rge_type == MAC_R25D_2)

#define RGE_TYPE_R26(sc)						\
	((sc)->rge_type == MAC_R26_1 || (sc)->rge_type == MAC_R26_2)

#define RGE_TYPE_R27(sc)						\
	((sc)->rge_type == MAC_R27 || (sc)->rge_type == MAC_R27ATF)

#define RGE_TIMEOUT		100
#define RGE_TIMER_VALUE		38
#define RGE_TIMER_VALUE_V2	19

#define RGE_RSS_KEY_SIZE	40
#define RGE_RSS_MAX_INDTBL_SIZE	128

#define RGE_JUMBO_FRAMELEN	16384
#define RGE_JUMBO_MTU							\
	(RGE_JUMBO_FRAMELEN - ETHER_HDR_LEN - ETHER_CRC_LEN - 		\
	ETHER_VLAN_ENCAP_LEN)
#define RGE_MIN_FRAMELEN	(ETHER_MIN_LEN - ETHER_CRC_LEN)
#define RGE_MIN_PATCHLEN	47	/* Vendor magic */

#define RGE_TXCFG_CONFIG	0x03000700
#define RGE_RXCFG_CONFIG	0x41000400
#define RGE_RXCFG_CONFIG_8125B	0x41000c00
#define RGE_RXCFG_CONFIG_8125D	0x41200c00
#define RGE_RXCFG_CONFIG_8126	0x41200d00

struct kstat;

struct rge_softc {
	struct device		sc_dev;
	struct arpcom		sc_arpcom;	/* Ethernet common data */
	void			*sc_ih;		/* interrupt vectoring */
	bus_space_handle_t	rge_bhandle;	/* bus space handle */
	bus_space_tag_t		rge_btag;	/* bus space tag */
	bus_size_t		rge_bsize;
	bus_dma_tag_t		sc_dmat;
	pci_chipset_tag_t	sc_pc;
	pcitag_t		sc_tag;
	struct pci_attach_args	sc_pa;
	struct ifmedia		sc_media;	/* media info */
	struct intrmap		*sc_intrmap;
	const char		*sc_fwname;
	enum rge_mac_type	rge_type;

	struct rge_queues	*sc_queues;
	int			sc_nqueues;
	int			sc_ntxqs;
	uint32_t		sc_linkvec;

	const struct rge_pair	*rge_macp;
	const struct rge_pair	*rge_phyp;
	int			rge_nmac;
	int			rge_nphy;

	struct timeout		sc_timeout;	/* tick timeout */

	uint8_t			rge_sfp_cable;
	uint8_t			rge_sfp_comp10g;
	uint8_t			rge_sfp_comp1g;
	uint8_t			rge_sfp_nominal;
	uint32_t		rge_sfp_speed;
	int			rge_sfp_present;

	uint64_t		rge_mcodever;
	uint16_t		rge_rcodever;
	uint32_t		rge_flags;
#define RGE_FLAG_RXDESCV2	0x00000001
#define RGE_FLAG_TXDESCV2	0x00000002
#define RGE_FLAG_MSI		0x00000004
#define RGE_FLAG_MULTIVEC	0x00000008

	uint32_t		rge_intrs;
	int			rge_timerintr;
#define RGE_IMTYPE_NONE		0
#define RGE_IMTYPE_SIM		1

	struct kstat		*sc_kstat;
};

/*
 * Register space access macros.
 */
#define RGE_WRITE_4(sc, reg, val)	\
	bus_space_write_4(sc->rge_btag, sc->rge_bhandle, reg, val)
#define RGE_WRITE_2(sc, reg, val)	\
	bus_space_write_2(sc->rge_btag, sc->rge_bhandle, reg, val)
#define RGE_WRITE_1(sc, reg, val)	\
	bus_space_write_1(sc->rge_btag, sc->rge_bhandle, reg, val)

#define RGE_READ_4(sc, reg)		\
	bus_space_read_4(sc->rge_btag, sc->rge_bhandle, reg)
#define RGE_READ_2(sc, reg)		\
	bus_space_read_2(sc->rge_btag, sc->rge_bhandle, reg)
#define RGE_READ_1(sc, reg)		\
	bus_space_read_1(sc->rge_btag, sc->rge_bhandle, reg)

#define RGE_SETBIT_4(sc, reg, val)	\
	RGE_WRITE_4(sc, reg, RGE_READ_4(sc, reg) | (val))
#define RGE_SETBIT_2(sc, reg, val)	\
	RGE_WRITE_2(sc, reg, RGE_READ_2(sc, reg) | (val))
#define RGE_SETBIT_1(sc, reg, val)	\
	RGE_WRITE_1(sc, reg, RGE_READ_1(sc, reg) | (val))

#define RGE_CLRBIT_4(sc, reg, val)	\
	RGE_WRITE_4(sc, reg, RGE_READ_4(sc, reg) & ~(val))
#define RGE_CLRBIT_2(sc, reg, val)	\
	RGE_WRITE_2(sc, reg, RGE_READ_2(sc, reg) & ~(val))
#define RGE_CLRBIT_1(sc, reg, val)	\
	RGE_WRITE_1(sc, reg, RGE_READ_1(sc, reg) & ~(val))

#define RGE_EPHY_SETBIT(sc, reg, val)	\
	rge_write_ephy(sc, reg, rge_read_ephy(sc, reg) | (val))

#define RGE_EPHY_CLRBIT(sc, reg, val)	\
	rge_write_ephy(sc, reg, rge_read_ephy(sc, reg) & ~(val))

#define RGE_PHY_SETBIT(sc, reg, val)	\
	rge_write_phy_ocp(sc, reg, rge_read_phy_ocp(sc, reg) | (val))

#define RGE_PHY_CLRBIT(sc, reg, val)	\
	rge_write_phy_ocp(sc, reg, rge_read_phy_ocp(sc, reg) & ~(val))

#define RGE_MAC_SETBIT(sc, reg, val)	\
	rge_write_mac_ocp(sc, reg, rge_read_mac_ocp(sc, reg) | (val))

#define RGE_MAC_CLRBIT(sc, reg, val)	\
	rge_write_mac_ocp(sc, reg, rge_read_mac_ocp(sc, reg) & ~(val))

static const struct {
	uint16_t	reg;
	uint16_t	val;
} mac_r25_ephy[] = {
	{ 0x0004, 0xd000 }, { 0x000a, 0x8653 }, { 0x0023, 0xab66 },
	{ 0x0020, 0x9455 }, { 0x0021, 0x99ff }, { 0x0029, 0xfe04 },
	{ 0x0044, 0xd000 }, { 0x004a, 0x8653 }, { 0x0063, 0xab66 },
	{ 0x0060, 0x9455 }, { 0x0061, 0x99ff }, { 0x0069, 0xfe04 }
}, mac_r25b_ephy[] = {
	{ 0x000b, 0xa908 }, { 0x001e, 0x20eb }, { 0x0022, 0x0023 },
	{ 0x0002, 0x60c2 }, { 0x0029, 0xff00 }, { 0x004b, 0xa908 },
	{ 0x005e, 0x28eb }, { 0x0062, 0x0023 }, { 0x0042, 0x60c2 },
	{ 0x0069, 0xff00 }
}, mac_r27_ephy[] = {
	{ 0x8088, 0x0064 }, { 0x8488, 0x0064 }, { 0x8888, 0x0064 },
	{ 0x8c88, 0x0064 }, { 0x8188, 0x0064 }, { 0x8588, 0x0064 },
	{ 0x8988, 0x0064 }, { 0x8d88, 0x0064 }, { 0x808c, 0x09b0 },
	{ 0x848c, 0x09b0 }, { 0x888c, 0x0f90 }, { 0x8c8c, 0x0f90 },
	{ 0x818c, 0x09b0 }, { 0x858c, 0x09b0 }, { 0x898c, 0x0f90 },
	{ 0x8d8c, 0x0f90 }, { 0x808a, 0x09b8 }, { 0x848a, 0x09b8 },
	{ 0x888a, 0x0f98 }, { 0x8c8a, 0x0f98 }, { 0x818a, 0x09b8 },
	{ 0x858a, 0x09b8 }, { 0x898a, 0x0f98 }, { 0x8d8a, 0x0f98 },
	{ 0x9020, 0x0080 }, { 0x9420, 0x0080 }, { 0x9820, 0x0080 },
	{ 0x9c20, 0x0080 }, { 0x901e, 0x0190 }, { 0x941e, 0x0190 },
	{ 0x981e, 0x0140 }, { 0x9c1e, 0x0140 }, { 0x901c, 0x0190 },
	{ 0x941c, 0x0190 }, { 0x981c, 0x0140 }, { 0x9c1c, 0x0140 }
};
#endif /* _KERNEL */

#define RGE_RTL8125_FW		"rge-rtl8125"
#define RGE_RTL8125B_FW		"rge-rtl8125b"
#define RGE_RTL8125BP_FW	"rge-rtl8125bp"
#define RGE_RTL8125D_1_FW	"rge-rtl8125d-1"
#define RGE_RTL8125D_2_FW	"rge-rtl8125d-2"
#define RGE_RTL8126_1_FW	"rge-rtl8126-1"
#define RGE_RTL8126_2_FW	"rge-rtl8126-2"
#define RGE_RTL8127_FW		"rge-rtl8127"

struct rge_fw_hdr {
	uint32_t	rge_maclen;
	uint32_t	rge_phylen;
} __packed;
