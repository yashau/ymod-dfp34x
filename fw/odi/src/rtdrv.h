/* The Realtek RTDRV interface: librtk.so's rtk_* wrappers re-done as
 * fixed-size structs passed through getsockopt/setsockopt(IPPROTO_IP)
 * on a raw socket (docs/design/rtdrv.md, "How the userland reaches the
 * hardware").
 *
 * Every offset below was read from the stock V1.1.4-250620 librtk.so
 * disassembly (the wrapper's stores before the call and loads after
 * it). A call is `verified` when one of these settles it for the 2IY3:
 * - its own kernel's code, run on odi's bytes: the option, direction,
 *   length, offsets and value meaning (docs/models/dfp-34x-2iy3/kernel.md, "What the kernel
 *   proves"; for a set that is the layout and what it writes to the
 *   switch, not what it does to a live link);
 * - `odi probe` matching its stock diag (docs/design/stick-tests.md,
 *   "Testing on a stick");
 * - the same option, length and layout in both sticks' librtk.so, with
 *   each stick's own stock binaries issuing the call.
 * The 2C3's librtk.so and kernel have the same options, lengths and layouts.
 * The GPON MAC's gets are 0 but the rogue counts: the kernel settles their
 * layout, but what the MAC's registers and the driver's tables mean has not
 * been held against another source. `odi show` marks a 0's values
 * "unverified".
 *
 * The stick is big-endian MIPS: every field is a big-endian 32-bit word
 * (the u64 counter is two of them, high word first). The encoders write
 * bytes explicitly so the host tests see the exact on-wire buffer.
 */
#ifndef ODI_RTDRV_H
#define ODI_RTDRV_H

#include <stddef.h>
#include <stdint.h>

#define RT_BUF_MAX 656

/* Read-only transport: all `odi probe` gets. There is deliberately no
 * set function in it. */
struct rtio {
	void *ctx;
	/* 0 ok; <0 -errno; >0 the RT_ERR code the kernel returned */
	int (*get)(void *ctx, int opt, void *buf, unsigned len);
};

struct rtio_rw {
	struct rtio ro;
	int (*set)(void *ctx, int opt, const void *buf, unsigned len);
};

enum rt_call {
	/* gets */
	RT_PON_STATUS,
	RT_ALARM,
	RT_SERIAL,
	RT_PON_MODE,
	RT_LINK,
	RT_TRCV,
	RT_STAT_GET,
	RT_PVID_GET,
	RT_METER_GET,
	RT_METER_MODE_GET,
	RT_METER_BUCKET_GET,
	RT_STORM_PORT_GET,
	RT_STORM_IDX_GET,
	RT_MAXPKT_GET,
	RT_DEVINFO,
	RT_PORT_ADMIN_GET,
	RT_L2_AGING_GET,
	RT_L2_LIMIT_GET,
	RT_L2_LIMACT_GET,
	RT_L2_FLUSH_GET,
	RT_MACFORCE_GET,
	RT_MACFORCE_ST_GET,
	RT_PORT_LINK_GET,
	RT_REG_GET,
	/* the bridge-mode capture (odi probe, the debug image's fast window) */
	RT_VLAN_PORT_GET,
	RT_VLAN_FID_GET,
	RT_VLAN_EN_GET,
	RT_L2_ADDR_GET,
	/* the O5 capture */
	RT_VLAN_ACCEPT_GET,
	RT_VLAN_IGRFLT_GET,
	RT_ACL_ENTRY_GET,
	RT_ACL_STATE_GET,
	/* odi show pon and odi show counters gpon. The three counter gets
	 * clear what they read (rt_gpon_groups). */
	RT_GPON_CTR_GET,
	RT_GPON_TCONT_CTR_GET,
	RT_GPON_FLOW_CTR_GET,
	RT_GPON_DSFLOW_GET,
	RT_GPON_USFLOW_GET,
	RT_GPON_RDI_GET,
	RT_GPON_DSFEC_GET,
	RT_GPON_USFEC_GET,
	RT_GPON_BER_GET,
	RT_GPON_ROGUE_GET,
	RT_PON_QUEUE_GET,
	RT_PON_FLOWQ_GET,
	/* sets */
	RT_CDR_RESET,
	RT_STAT_RESET,
	RT_METER_SET,
	RT_METER_MODE_SET,
	RT_STORM_PORT_SET,
	RT_STORM_IDX_SET,
	RT_MAXPKT_SET,
	RT_PORT_ADMIN_SET,
	RT_GPON_DEACT,
	RT_GPON_ACT,
	RT_MACFORCE_SET,
	RT_MACFORCE_ST_SET,
	RT_GPIO_DATA_SET,
	RT_L2_LMISS_SET,
	RT_PON_LED_SET,
	RT_REG_SET,
	/* the debug image's ladder */
	RT_ACL_FIELD_ADD,
	RT_ACL_ENTRY_ADD,
	RT_ACL_ENTRY_DEL,
	RT_VLAN_PORT_SET,
	RT_PVID_SET,
	RT_VLAN_EN_SET,
	RT_NCALLS
};

struct rtcall {
	const char *name; /* the librtk.so wrapper */
	char dir; /* 'g' getsockopt, 's' setsockopt, 'r' getsockopt that sets (dp_rg_calls.h) */
	unsigned short opt, len;
	unsigned char verified;
};

/* The calls every datapath's kernel has; an engine's own are its (dp_*). */
extern const struct rtcall rt_calls[RT_NCALLS];

/* Switch ports (docs/design/rtdrv.md): 0 LAN, 2 PON, 3 CPU. */
enum { RT_PORT_LAN = 0, RT_PORT_PON = 2, RT_PORT_CPU = 3 };

/* Lookup-miss type and rtk_action_t, from both diags: their parser
 * (2IY3 4ed9b8) maps ip-mcast to type 0, and their action names table
 * starts Forward, Drop, Trap to CPU. */
enum { RT_LMISS_IPMC = 0 };
enum { RT_ACTION_FORWARD = 0 };

/* rtk_rate_storm_group_t, from diag's parser. */
enum {
	RT_STORM_UNKNOWN_UC,
	RT_STORM_UNKNOWN_MC,
	RT_STORM_MC,
	RT_STORM_BC,
	RT_STORM_DHCP,
	RT_STORM_ARP,
	RT_STORM_IGMP,
	RT_STORM_NTYPES
};

/* Transceiver data types, from diag's parser. */
enum {
	RT_TRCV_VENDOR,
	RT_TRCV_PART,
	RT_TRCV_TEMP,
	RT_TRCV_VOLT,
	RT_TRCV_BIAS,
	RT_TRCV_TXPWR,
	RT_TRCV_RXPWR,
	RT_TRCV_NTYPES
};

/* Port MIB counter indices 0..68 (diag's diagStr_mibName). */
#define RT_MIB_NCOUNTERS 69
extern const char *const rt_mib_names[RT_MIB_NCOUNTERS];
/* 1 if the chip keeps counter idx: stock librtk's
 * dal_rtl9602c_stat_port_get answers RT_ERR_INPUT (1) for the rest
 * (ifInDiscards, dot3StatsFcsErrors, FrameTooLongs, etherStats
 * Undersize/Oversize, the rx size bins, ...). */
int rt_mib_supported(int idx);
/* diagStr_gponFsmStatus: 0 unknown, 1..7 = O1..O7 */
extern const char *const rt_pon_state_names[8];
/* diagStr_gponAlarmType: 0 none, 1 LOS ... 7 */
extern const char *const rt_alarm_names[8];

uint32_t rt_be32(const uint8_t *p);
void rt_put32(uint8_t *p, uint32_t v);
uint16_t rt_be16(const uint8_t *p);
void rt_put16(uint8_t *p, uint16_t v);

/* Encoders: zero buf (rt_calls[c].len bytes) and fill the inputs. */
void rt_enc(uint8_t *buf, enum rt_call c);
void rt_enc_alarm(uint8_t *buf, int type);
void rt_enc_link(uint8_t *buf, int mode);
void rt_enc_trcv(uint8_t *buf, int type);
void rt_enc_stat_get(uint8_t *buf, int port, int idx);
void rt_enc_stat_reset(uint8_t *buf, int port);
void rt_enc_pvid_get(uint8_t *buf, int port);
void rt_enc_meter_get(uint8_t *buf, int idx);
void rt_enc_meter_mode_get(uint8_t *buf, int idx);
void rt_enc_meter_bucket_get(uint8_t *buf, int idx);
void rt_enc_storm_port_get(uint8_t *buf, int port, int type);
void rt_enc_storm_idx_get(uint8_t *buf, int port, int type);
void rt_enc_maxpkt_get(uint8_t *buf, int port);
void rt_enc_meter_set(uint8_t *buf, int idx, uint32_t rate, int ifg);
void rt_enc_meter_mode_set(uint8_t *buf, int idx, int mode);
void rt_enc_storm_port_set(uint8_t *buf, int port, int type, int enable);
void rt_enc_storm_idx_set(uint8_t *buf, int port, int type, int idx);
void rt_enc_maxpkt_set(uint8_t *buf, int port, uint32_t len);
/* rtk_port_macAbility_t: 11 words, indexed by RT_MA_*. */
enum {
	RT_MA_SPEED,
	RT_MA_DUPLEX,
	RT_MA_FIBER,
	RT_MA_LINK,
	RT_MA_TXFC,
	RT_MA_RXFC,
	RT_MA_NWAY,
	RT_MA_MASTER,
	RT_MA_FAULT,
	RT_MA_LPI100,
	RT_MA_LPIGIGA,
	RT_MACAB_WORDS
};
struct rt_macab {
	uint32_t w[RT_MACAB_WORDS];
};
/* speed codes, from the 2C3 diag's mac-force parser */
enum {
	RT_SPEED_10,
	RT_SPEED_100,
	RT_SPEED_1000,
	RT_SPEED_500,
	RT_SPEED_10G,
	RT_SPEED_2500,
	RT_SPEED_5G,
	RT_SPEED_2500L,
	RT_SPEED_5GL
};
void rt_enc_macforce_get(uint8_t *buf, int port);
void rt_dec_macforce(const uint8_t *buf, struct rt_macab *m);
void rt_enc_macforce_set(uint8_t *buf, int port, const struct rt_macab *m);
void rt_enc_macforce_st_get(uint8_t *buf, int port);
uint32_t rt_dec_macforce_st(const uint8_t *buf);
void rt_enc_macforce_st_set(uint8_t *buf, int port, int enable);
void rt_enc_port_admin_get(uint8_t *buf, int port);
void rt_enc_port_admin_set(uint8_t *buf, int port, int enable);
void rt_enc_port_link_get(uint8_t *buf, int port);
/* A switch register, as diag's `register get/set <address>` reaches it:
 * librtk adds the switch core base (0xbb000000) to the address diag
 * prints. Stock boa's host SerDes search reads RT_SDS_LINK_REG (the host
 * link is up when it holds RT_SDS_LINK_UP) and writes RT_SDS_FIBER_VAL
 * to RT_SDS_FIBER_REG with LAN_SDS_MODE 1. */
#define RT_SDS_LINK_REG 0xbb021a78u
#define RT_SDS_LINK_UP 0x111u
#define RT_SDS_FIBER_REG 0xbb021808u
#define RT_SDS_FIBER_VAL 0x70e0u
/* What LAN_SDS_MODE 4..6 leave behind (2IY3 kernel 8018de9c..8018e064)
 * and 1..3 do not undo, besides port 0's MAC force. */
#define RT_LINERATE_REG 0xbb02d8b8u
#define RT_LINERATE_2500M (1u << 19)
void rt_enc_reg_get(uint8_t *buf, uint32_t addr);
void rt_enc_reg_set(uint8_t *buf, uint32_t addr, uint32_t value);
/* rtk_gpon_activate(initState): 0 = O1, what stock boa passes. */
enum { RT_GPON_INIT_O1 = 0 };
void rt_enc_gpon_activate(uint8_t *buf, uint32_t init_state);
void rt_enc_l2_limit_get(uint8_t *buf, enum rt_call c, int port); /* LIMIT_GET, LIMACT_GET */
void rt_enc_gpio_data_set(uint8_t *buf, int pin, int value);
void rt_enc_l2_lmiss_set(uint8_t *buf, int port, int type, int action);
void rt_enc_pon_led_set(uint8_t *buf, uint32_t type);

/* VLANs (switch). rtk_vlan_port_get answers member @0x10 and untag
 * @0x14, but rtk_vlan_port_set takes them @0x18 and @0x1c: each as
 * its librtk wrapper has it. */
/* portAcceptFrameType_get and portIgrFilterEnable_get: port @0x34 */
void rt_enc_vlan_port_word(uint8_t *buf, enum rt_call c, int port);
uint32_t rt_dec_vlan_accept(const uint8_t *buf); /* @0x38 */
uint32_t rt_dec_vlan_igrflt(const uint8_t *buf); /* @0x2c */

/* rtk_l2_ucastAddr_t, 52 bytes at @0x140 of the rtk_l2_addr_get buffer:
 * vid @0, MAC @4, fid @0xc, port @0x14, flags @0x1c (0x4 static, 0x40
 * look up by VLAN), index @0x2c (diag's `l2-table` mac-ucast handlers,
 * 2IY3 4e4e94, 4e5630, 4e536c). */
#define RT_L2_UCAST 0x140

/* The switch's own ingress ACL (rtk_acl_igrRuleEntry_*): a 500-byte
 * buffer with rtk_acl_ingress_entry_t (256 bytes) @0x30 and one
 * rtk_acl_field_t (40 bytes) @0x130. librtk sends each field of the
 * entry's list with RT_ACL_FIELD_ADD, then the entry with
 * RT_ACL_ENTRY_ADD, the same buffer each time. odi only reads it: RG owns
 * the table, and no stock 2IY3 program but diag adds a raw rule (pf_rg.ko,
 * libmib and omci_app use rtk_rg_aclFilterAndQos_*). A rule's template must
 * hold its fields, or the add answers RT_ERR_FAILED (-1, so EPERM). After
 * RG's init template 0 holds the MACs, for one, and template 1 the
 * ethertype, so an ethertype rule in template 0 is refused (seen on a
 * stick, 2026-12-18). The management trap and the ladder use RG ACLs. */
#define RT_ACL_ENTRY 0x30
#define RT_ACL_FIELD 0x130
#define RT_ACL_MAX 128 /* indices a walk tries */
struct rt_acl_entry {
	uint32_t index; /* u16 @0x0 */
	uint32_t tmpl; /* u16 @0x48 */
	uint32_t ports; /* activePorts @0x84 */
	uint32_t fwd_en; /* enableAct[forward] @0x98 */
	uint32_t fwd_act; /* @0xd0: 0 copy to the port mask @0xd4, 3 trap */
	uint32_t fwd_ports; /* @0xd4 */
	uint32_t valid; /* @0xfc */
};
void rt_dec_acl(const uint8_t *buf, struct rt_acl_entry *a);
void rt_enc_acl_get(uint8_t *buf, uint32_t index);
void rt_enc_acl_state_get(uint8_t *buf, int port); /* port @0x15c */
uint32_t rt_dec_acl_state(const uint8_t *buf); /* @0x164 */

/* Decoders. */
uint32_t rt_dec_pon_status(const uint8_t *buf);
uint32_t rt_dec_alarm(const uint8_t *buf);
void rt_dec_serial(const uint8_t *buf, char out[13]); /* "ABCD1234abcd" */
uint32_t rt_dec_pon_mode(const uint8_t *buf);
void rt_dec_link(const uint8_t *buf, uint32_t *sd, uint32_t *sync);
const uint8_t *rt_dec_trcv(const uint8_t *buf); /* 24 raw bytes */
uint64_t rt_dec_stat(const uint8_t *buf);
uint32_t rt_dec_pvid(const uint8_t *buf);
void rt_dec_meter(const uint8_t *buf, uint32_t *rate, uint32_t *ifg);
uint32_t rt_dec_meter_mode(const uint8_t *buf);
uint32_t rt_dec_meter_bucket(const uint8_t *buf);
uint32_t rt_dec_storm_port(const uint8_t *buf);
uint32_t rt_dec_storm_idx(const uint8_t *buf);
uint32_t rt_dec_maxpkt(const uint8_t *buf);
uint32_t rt_dec_devinfo_meters(const uint8_t *buf);
uint32_t rt_dec_port_admin(const uint8_t *buf);
/* 1 link up, 0 down */
uint32_t rt_dec_port_link(const uint8_t *buf);
uint32_t rt_dec_reg(const uint8_t *buf);
uint32_t rt_dec_devinfo_learn_max(const uint8_t *buf);
uint32_t rt_dec_l2_aging(const uint8_t *buf); /* 0.1 s units */
uint32_t rt_dec_l2_limit(const uint8_t *buf);
uint32_t rt_dec_l2_limact(const uint8_t *buf);
uint32_t rt_dec_l2_flush(const uint8_t *buf);

/* ---- GPON MAC counters and state (odi show counters gpon, show pon) ----
 *
 * Reading a counter clears it: the driver itself zeroes them at init by
 * reading each one and dropping the value (2IY3 kernel 8018a530..8018a670),
 * and rtk_gpon_globalCounter_get also writes 0 to the driver's own words
 * of a group (8017ffd8 and on). docs/design/rtdrv.md, "GPON counters". */
#define RT_GPON_NGROUPS 13
#define RT_GPON_FLOWS 128
/* Something else on the stick counts from it: a read takes counts away. */
#define RT_GPON_SHARED(g) ((g) == RT_GPON_DS_PHY)
#define RT_GPON_DS_PHY 1
#define RT_GPON_US_OMCI 12
/* the groups in the order of rtk_gpon_globalCounter_get's type */
extern const char *const rt_gpon_groups[RT_GPON_NGROUPS];
struct rt_gpon_ctr {
	const char *name;
	unsigned char group, off, size; /* offset in the 48 bytes @4; 2 or 4 */
};
extern const struct rt_gpon_ctr rt_gpon_ctrs[];
extern const int rt_gpon_nctrs;
void rt_enc_gpon_ctr(uint8_t *buf, int group);
uint32_t rt_dec_gpon_ctr(const uint8_t *buf, const struct rt_gpon_ctr *c);

/* rtk_gpon_flowCounter_get's types. The GEM ones are the OLT's GEM port
 * history (pf_rg.ko GetDsFlowStat, GetUsFlowStat). */
enum rt_flow_ctr {
	RT_FLOW_DS_GEM, /* v[0] GEM blocks, v[1] bytes */
	RT_FLOW_DS_ETH, /* v[0] frames received, v[1] forwarded */
	RT_FLOW_US_GEM, /* v[0] GEM blocks, v[1] bytes */
	RT_FLOW_US_ETH, /* v[0] frames */
};
void rt_enc_flow_ctr(uint8_t *buf, int flow, enum rt_flow_ctr type);
void rt_dec_flow_ctr(const uint8_t *buf, enum rt_flow_ctr type, uint64_t v[2]);
/* A T-CONT's idle GEM bytes */
void rt_enc_tcont_ctr(uint8_t *buf, int tcont);
uint64_t rt_dec_tcont_ctr(const uint8_t *buf);

/* A GEM flow; type: rt_gpon_flow_type. The get answers 1 for a flow the
 * OLT has not set up. */
struct rt_gpon_flow {
	uint32_t port, type;
	uint32_t tcont; /* upstream only */
	uint32_t multicast, aes; /* downstream only */
};
void rt_enc_gpon_flow(uint8_t *buf, enum rt_call c, int flow);
void rt_dec_gpon_flow(const uint8_t *buf, enum rt_call c, struct rt_gpon_flow *f);
const char *rt_gpon_flow_type(uint32_t type);

/* The PON queue an upstream flow goes to, and a queue's settings */
void rt_enc_flowq(uint8_t *buf, int flow);
void rt_dec_flowq(const uint8_t *buf, uint32_t *sched, uint32_t *queue);
struct rt_pon_queue {
	uint32_t cir, pir; /* in 8 kbit/s */
	uint32_t strict; /* 1 strict priority, 0 WFQ with the weight */
	uint32_t weight;
};
void rt_enc_pon_queue(uint8_t *buf, uint32_t sched, uint32_t queue);
void rt_dec_pon_queue(const uint8_t *buf, struct rt_pon_queue *q);

/* The equalisation delay: no rtk call returns it. The driver writes it to
 * the MAC with its own fixed delay added (rtk_gpon_eqd_set, 8013d318):
 * RT_EQD_REG has whole upstream frames in bits 24-26 and the rest, in
 * bits, in 0-17; RT_EQD_FIXED_REG the fixed delay in bits 7-15. */
#define RT_EQD_REG 0xbb705044u
#define RT_EQD_FIXED_REG 0xbb705040u
#define RT_US_FRAME_BITS 155520u /* 125 us at 1.24416 Gbit/s */
uint32_t rt_eqd_bits(uint32_t eqd_reg, uint32_t fixed_reg); /* 0: none */

/* The mask of the MAC's upstream interrupts: a bit that is on has the driver
 * count, and raise its alarm for, bursts that do not match the grant. */
#define RT_USINTR_MASK_REG 0xbb705004u
#define RT_USINTR_TOOLONG 0x100u
#define RT_USINTR_MISMATCH 0x200u

/* Transceiver words as SFF-8472 values (the 2-byte word at the start
 * of the 24 bytes). Returns 0 and sets *v, or -1 if not applicable. */
int rt_trcv_value(int type, const uint8_t *raw, double *v);

/* One call through the transport: buf already encoded. */
int rt_do_get(const struct rtio *io, enum rt_call c, uint8_t *buf);
int rt_do_set(const struct rtio_rw *io, enum rt_call c, const uint8_t *buf);
/* The same for a call of an engine's own table. */
int rt_call_get(const struct rtio *io, const struct rtcall *c, uint8_t *buf);
int rt_call_set(const struct rtio_rw *io, const struct rtcall *c, const uint8_t *buf);

/* A port's PVID: rtk_vlan_portPvid_get and _set. */
int rt_pvid_get(const struct rtio *io, int port, uint32_t *vid);
int rt_pvid_set(const struct rtio_rw *io, int port, uint32_t vid);
/* Convenience wrappers (encode, call, decode). Return as rt_do_*. */
int rt_pon_status(const struct rtio *io, uint32_t *st);
/* The upstream bursts whose transmitter signal detect was on too long
 * (RT_ROGUE_TOOLONG) or did not match the grant, counted since the driver
 * started; and whether the MAC watches for each, without which a 0 says
 * nothing. mask_rc: the result of that second read, watched 0 if it failed. */
enum { RT_ROGUE_TOOLONG, RT_ROGUE_MISMATCH, RT_ROGUE_N };
struct rt_rogue {
	uint32_t n[RT_ROGUE_N];
	int watched[RT_ROGUE_N];
	int mask_rc;
};
int rt_rogue(const struct rtio *io, struct rt_rogue *r);
/* The GPON alarms by type (1..7), a bit each: *raised, and *unknown, which odi
 * cannot tell. The driver's own words for 6 and 7 say too much: deactivating
 * the PON raises both, burst or none, and nothing lowers them until it starts
 * again. So those two are what rt_rogue has. Returns the first of the other
 * reads that failed, with the types from there on unknown. */
int rt_alarms(const struct rtio *io, unsigned *raised, unsigned *unknown);
int rt_serial(const struct rtio *io, char out[13]);
int rt_link(const struct rtio *io, uint32_t *mode, uint32_t *sd, uint32_t *sync);
int rt_trcv(const struct rtio *io, int type, uint8_t raw[24]);
int rt_stat(const struct rtio *io, int port, int idx, uint64_t *v);
int rt_meters(const struct rtio *io, uint32_t *n);

/* The host link as stock boa reads it (2IY3 40c110..40c148), for the
 * daemon's SerDes search and the trial guard. rt_host_port: port 0's
 * link (libmib rtk_port_get_lan_phyStatus: PORT_REMAPPING's first byte,
 * 0), *up 1 or 0. rt_host_sds: boa's sfp_port_linkstatus_get (40b2c4),
 * the SerDes status register read twice, *v the second read (the first
 * clears a latched state); linked when it holds RT_SDS_LINK_UP.
 * rt_host_link: both, the register only when the port says up; 1
 * linked, 0 not (a failed read counts as no link, as in boa), what it
 * saw into why. */
int rt_host_port(const struct rtio *io, int *up);
int rt_host_sds(const struct rtio *io, uint32_t *v);
int rt_host_link(const struct rtio *io, char *why, size_t cap);
/* The frames received from the host: port 0's unicast, multicast and
 * broadcast counters, whole frames all (the octet counter is not used:
 * nothing shows that it leaves out broken ones). */
int rt_host_frames(const struct rtio *io, uint64_t *n);

/* "ok", "errno text" or "RT_ERR 0x..": for messages. */
const char *rt_strerr(int rc, char *buf, unsigned cap);

#endif
