/* RTDRV struct layouts; see rtdrv.h. The comment on each encoder or
 * decoder names the librtk.so instructions the offsets come from
 * (addresses in the stock V1.1.4-250620 library). */
#include "rtdrv.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

const struct rtcall rt_calls[RT_NCALLS] = {
	/* A comment that starts with "kernel" is the proof from the 2IY3's own
	 * kernel (docs/models/dfp-34x-2iy3/kernel.md, "What the kernel proves"): where its
	 * sockopt handler makes the call, then what running that code on odi's bytes showed. */
	/* Verified below without one: `odi probe` matched stock diag on a 2IY3
	 * running yMod (trial 7; docs/design/stick-tests.md "Testing on a
	 * stick"). The alarms all read clear there; odi daemon logged LOS,
	 * LOF and LOM raised before ranging and cleared after, so the status
	 * word reads 1 too. The transceiver's layout is one for every type:
	 * vendor, part, voltage, tx and rx power matched; diag's temperature
	 * is made up after the call (librtk 3c780, rt_trcv_value) and its
	 * bias is the same word x 2 uA, read a moment apart. Counters, PVID,
	 * max length and storm control matched on ports 0 and 2 (port 2's
	 * storm values differ from port 0's), the meters on 0..2 and 13, the
	 * RG limit on port 0 (its port word 0). Trial 8: the meter bucket
	 * equalled diag's burst on meters 0..2 and 13 (16383). */
	[RT_PON_STATUS] = { "rtk_gpon_ponStatus_get", 'g', 12519, 4, 1 },
	[RT_ALARM] = { "rtk_gpon_alarmStatus_get", 'g', 12520, 8, 1 },
	[RT_SERIAL] = { "rtk_gpon_serialNumber_get", 'g', 12517, 8, 1 },
	/* Verified from the 2IY3 kernel (diag has no command for them):
	 * getsockopt 11322 goes to 80166f88 (mode @0x40), 11323 to 80166fd4
	 * (mode @0x40, sd @0x44, sync @0x48). In mode 0 (GPON) 801376b4
	 * reads GPON_GTC_DS_INTR_STS (0x701008): sd = no LOS (bit 0), sync =
	 * neither LOS nor LOM (bit 3), the bits the kernel's own LOS and LOM
	 * alarms come from (8017d7f8, 801845f0..8018477c). On working fibre
	 * a stick read mode 0, sd 1, sync 1. */
	[RT_PON_MODE] = { "rtk_ponmac_mode_get", 'g', 11322, 100, 1 },
	[RT_LINK] = { "rtk_ponmac_linkState_get", 'g', 11323, 100, 1 },
	[RT_TRCV] = { "rtk_ponmac_transceiver_get", 'g', 11321, 100, 1 },
	[RT_STAT_GET] = { "rtk_stat_port_get", 'g', 11822, 376, 1 },
	[RT_PVID_GET] = { "rtk_vlan_portPvid_get", 'g', 12434, 132, 1 },
	[RT_METER_GET] = { "rtk_rate_shareMeter_get", 'g', 12729, 64, 1 },
	[RT_METER_MODE_GET] = { "rtk_rate_shareMeterMode_get", 'g', 12732, 64, 1 },
	[RT_METER_BUCKET_GET] = { "rtk_rate_shareMeterBucket_get", 'g', 12730, 64, 1 },
	[RT_STORM_PORT_GET] = { "rtk_rate_stormControlPortEnable_get", 'g', 12726, 64, 1 },
	[RT_STORM_IDX_GET] = { "rtk_rate_stormControlMeterIdx_get", 'g', 12725, 64, 1 },
	[RT_MAXPKT_GET] = { "rtk_switch_maxPktLenByPort_get", 'g', 12127, 656, 1 },
	/* kernel 80166a00: @0xb4 is 16 and @0x160 is 1088; meter 16 and a limit of
	 * 1089 are refused */
	[RT_DEVINFO] = { "rtk_switch_deviceInfo_get", 'g', 12119, 656, 1 },
	/* RG: librtk issues every rtk_rg_* call as a getsockopt, the mutating
	 * ones too ('r' below). Verified on yMod: diag's `rg get init`
	 * matched the four flags @0x0.. and the three callback pointers
	 * @0x5c..0x64 (diag prints no fwd_vlan words, @0x4..0x14, between
	 * them); `rg get intf entry 0` the LAN interface (all but the
	 * gateway MAC), entry 1 the same RG error, 0x10012. */
	[RT_RG_INIT_GET] = { "rtk_rg_initParam_get", 'g', 13218, 156, 1 },
	[RT_RG_INTF_FIND] = { "rtk_rg_intfInfo_find", 'g', 13235, 396, 1 },
	/* kernel 8017a800: every rule added comes back byte for byte with its index;
	 * librtk d140c */
	[RT_RG_ACL_FIND] = { "rtk_rg_aclFilterAndQos_find", 'g', 13251, 424, 1 },
	/* kernel 8016857c: reads back what the set wrote; the SFP host side's admin
	 * state, odi daemon's host link drop */
	[RT_PORT_ADMIN_GET] = { "rtk_port_adminEnable_get", 'g', 11442, 260, 1 },
	/* The switch's MAC table settings, for `odi probe` (RG owns them:
	 * rtdrv.h, rt_enc_rg_salimit_set). Verified: both sticks' librtk.so
	 * agree, and both sticks' diag issue all four (`l2-table get
	 * aging-time`, `limit-learning port ... count`, `... action`,
	 * `link-down-flush state`); on a 2IY3 odi probe matched them too. */
	[RT_L2_AGING_GET] = { "rtk_l2_aging_get", 'g', 10830, 516, 1 },
	[RT_L2_LIMIT_GET] = { "rtk_l2_portLimitLearningCnt_get", 'g', 10828, 516, 1 },
	[RT_L2_LIMACT_GET] = { "rtk_l2_portLimitLearningCntAction_get", 'g', 10829, 516, 1 },
	[RT_L2_FLUSH_GET] = { "rtk_l2_flushLinkDownPortAddrEnable_get", 'g', 10819, 516, 1 },
	/* host.speed/duplex/flow_control. Verified: both librtk.so agree,
	 * the 2C3's diag issues all four (`port get/set mac-force`), and the
	 * 2IY3 kernel settles its side: getsockopt 11450 goes to 80168848
	 * (port @0, ability @0xcc), 11451 to 80168898 (state @0x18),
	 * setsockopt 11445 and 11446 to 801739f0 and 80173a5c (the same
	 * offsets). They end in registers 0x180 (80116a9c, 80116264) and
	 * 0x1b4 (80117750: state = word != 0; 801177b8 writes 0xfff or 0),
	 * a word a port. In 0x180: speed bits 1:0, duplex 2, fiber 3, link 4,
	 * rx pause 5, tx pause 6, nway 7, master 8, fault 9, LPI 100 10, LPI
	 * 1000 11. Port 0's speed 2 reads as 5 (2.5G) when bit 19 of 0x2d8b8
	 * (LINE_RATE_2500M) is set. A stick in LAN_SDS_MODE 7 read what the
	 * kernel sets there: state 1, 1000 full, link up. */
	[RT_MACFORCE_GET] = { "rtk_port_macForceAbility_get", 'g', 11450, 260, 1 },
	[RT_MACFORCE_ST_GET] = { "rtk_port_macForceAbilityState_get", 'g', 11451, 260, 1 },
	/* the SFP host link, for host.sds_mode = auto (what stock boa reads
	 * through libmib's rtk_port_get_lan_phyStatus). Verified: both
	 * sticks' librtk.so agree, and both diags issue it (`port get status
	 * port`). */
	[RT_PORT_LINK_GET] = { "rtk_port_link_get", 'g', 11419, 260, 1 },
	/* a switch register, for the host SerDes status stock boa reads
	 * besides the port link (its sfp_port_linkstatus_get, 2IY3 boa
	 * 40b2c4, runs `diag register get 0x00021a78`). diag's handler
	 * (4cd500) calls ioal_mem32_read, which adds swcore_base
	 * (0xbb000000, ioal_init from rtk_core_init, which diag's main
	 * calls) and ends in rtusr_reg_address_get (2IY3 librtk 91bf0):
	 * getsockopt 12822, 8 bytes, the address @0, the value back @4. */
	/* kernel 80168eac: one load from the address @0, into @4 */
	[RT_REG_GET] = { "rtusr_reg_address_get", 'g', 12822, 8, 1 },
	/* Read only, for what bridge mode does to management when the PON
	 * comes up (odi probe; the debug image's fast window). Options,
	 * lengths and offsets from the 2IY3's stock librtk.so wrappers.
	 * rtk_rg_portBasedCVlanId_get: port @0,
	 * pvid @4. rtk_vlan_port_get: vid @0, member @0x10, untag @0x14.
	 * rtk_vlan_fid_get: vid @0, fid @0x8. vlanFunctionEnable: @0x2c.
	 * rtk_rg_cvlan_get: vid @0, isIVL @4, member @8, untag @12
	 * (addedAsCustomerVLAN @24 is never written). rtk_l2_addr_get:
	 * rtk_l2_ucastAddr_t @0x140 (vid, mac @0x144, fid @0x150, flags @0x15c, index @0x16c). The RG finds
	 * take the index to start at and return the entry found:
	 * stormControl (valid @0, port @4, type @8, meter @0xc, index
	 * @0x10), aclFilterAndQos (index @0x1a0). rtk_rg_shareMeter_get: idx
	 * @0, rate @4, ifg @8. */
	/* kernel 8017b9e8: the VID rtk_rg_portBasedCVlanId_set gave the port */
	[RT_RG_PVID_GET] = { "rtk_rg_portBasedCVlanId_get", 'g', 13301, 8, 1 },
	/* kernel 801673a0: the masks written by RG and by vlan_port_set */
	[RT_VLAN_PORT_GET] = { "rtk_vlan_port_get", 'g', 12421, 132, 1 },
	/* kernel 801672f4: the one FID bit of the VLAN entry */
	[RT_VLAN_FID_GET] = { "rtk_vlan_fid_get", 'g', 12419, 132, 1 },
	/* kernel 80167644: reads back what the set wrote */
	[RT_VLAN_EN_GET] = { "rtk_vlan_vlanFunctionEnable_get", 'g', 12429, 132, 1 },
	/* kernel 8017a374: what cvlan_add wrote; no such VLAN is 0x100a6 */
	[RT_RG_CVLAN_GET] = { "rtk_rg_cvlan_get", 'g', 13239, 28, 1 },
	/* kernel 8016c3cc: finds an entry added with each field changed in turn */
	[RT_L2_ADDR_GET] = { "rtk_l2_addr_get", 'g', 10841, 516, 1 },
	/* kernel 8017b52c: two rules added come back in order; past the last, 0x1006b
	 * and index -1 */
	[RT_RG_STORM_FIND] = { "rtk_rg_stormControl_find", 'g', 13288, 20, 1 },
	/* kernel 8017b58c: reads back what the set wrote */
	[RT_RG_METER_GET] = { "rtk_rg_shareMeter_get", 'g', 13289, 12, 1 },
	/* The O5 capture (the debug image's pon-<n>.log): per port, which
	 * frames VLAN ingress accepts and whether it filters on membership
	 * (2IY3 librtk 9aee8, 9ad28: getsockopt, buffer sp+36, port
	 * @0x34, type @0x38, enable @0x2c). The switch ACL entry and a
	 * port's ACL state (9c22c, 9c06c): getsockopt 10221 and 10223, 500
	 * bytes, the entry @0x30, the port @0x15c and state @0x164. */
	/* kernel 801675f4: 2 bits a port at 0x13000; diag (4d7f78) names 0 all, 1 tag
	 * only, 2 untag only, 3 priority tag and tag */
	[RT_VLAN_ACCEPT_GET] = { "rtk_vlan_portAcceptFrameType_get", 'g', 12428, 132, 1 },
	/* kernel 8016769c: reads back what its set wrote */
	[RT_VLAN_IGRFLT_GET] = { "rtk_vlan_portIgrFilterEnable_get", 'g', 12430, 132, 1 },
	/* kernel 80168b20: an entry added comes back with its index, template, ports,
	 * action and valid */
	[RT_ACL_ENTRY_GET] = { "rtk_acl_igrRuleEntry_get", 'g', 10221, 500, 1 },
	/* kernel 80168bc8: reads back what its set wrote */
	[RT_ACL_STATE_GET] = { "rtk_acl_igrState_get", 'g', 10223, 500, 1 },
	/* switch.learning_limit (rt_enc_rg_salimit_set): the 2IY3's librtk
	 * wrappers c9f9c (set) and cf494 (get), which its diag imports for
	 * `rg add/get softwareSourceAddrLearningLimit`. The get matched diag
	 * on a 2IY3 (port 0: -1, action 2). */
	[RT_RG_SALIMIT_GET] = { "rtk_rg_softwareSourceAddrLearningLimit_get", 'g', 13275, 12, 1 },
	/* odi show pon and odi show counters gpon. Kernel: the 2IY3's code run
	 * on these bytes settles option, length and offsets; both sticks'
	 * librtk.so and kernels have the same code. No stick has shown odi's
	 * values yet, so they print as [unverified]. */
	/* kernel 80169884: 8018102c switches on the type @0; the counters @4 */
	[RT_GPON_CTR_GET] = { "rtk_gpon_globalCounter_get", 'g', 12545, 52, 0 },
	/* kernel 80169934: 80180e3c; type 2 only, 0 and 1 answer zeroes */
	[RT_GPON_TCONT_CTR_GET] = { "rtk_gpon_tcontCounter_get", 'g', 12547, 16, 0 },
	/* kernel 801699dc: 80180b44; types 0..3, flows 0..127 */
	[RT_GPON_FLOW_CTR_GET] = { "rtk_gpon_flowCounter_get", 'g', 12549, 24, 0 },
	/* kernel 801825c0, 80188988: the driver's flow table; columns from diag
	 * (549088) and the kernel's own table (8017fac4) */
	[RT_GPON_DSFLOW_GET] = { "rtk_gpon_dsFlow_get", 'g', 12523, 20, 0 },
	/* kernel 801823b0, 80187eac: the same, the T-CONT @0xc (8017f8e4) */
	[RT_GPON_USFLOW_GET] = { "rtk_gpon_usFlow_get", 'g', 12524, 20, 0 },
	/* kernel 80181934: the driver's RDI word */
	[RT_GPON_RDI_GET] = { "rtk_gpon_rdi_get", 'g', 12531, 4, 0 },
	/* kernel 801806d8: bit 2 of 0x701008; 80180634: bit 2 of 0x705008 */
	[RT_GPON_DSFEC_GET] = { "rtk_gpon_dsFecSts_get", 'g', 12536, 4, 0 },
	[RT_GPON_USFEC_GET] = { "rtk_gpon_usFecSts_get", 'g', 12557, 4, 0 },
	/* kernel 8017ef8c: the BER timer's period, in ms (80186ad0) */
	[RT_GPON_BER_GET] = { "rtk_gpon_berInterval_get", 'g', 12556, 4, 0 },
	/* kernel 8017e3e8: two words the driver's interrupt counts up */
	[RT_GPON_ROGUE_GET] = { "rtk_gpon_rogueSdCnt_get", 'g', 12559, 8, 0 },
	/* kernel 8013726c: a queue the PON scheduler lacks answers 0x1c */
	[RT_PON_QUEUE_GET] = { "rtk_ponmac_queue_get", 'g', 11319, 100, 0 },
	/* kernel 80137020 */
	[RT_PON_FLOWQ_GET] = { "rtk_ponmac_flow2Queue_get", 'g', 11320, 100, 0 },
	/* kernel 801729c0: takes no argument; drops and raises two SerDes reset fields
	 * (8013760c) */
	[RT_CDR_RESET] = { "rtk_ponmac_serdesCdr_reset", 's', 11325, 100, 1 },
	/* kernel 80178a0c: resets that port's counters alone */
	[RT_STAT_RESET] = { "rtk_stat_port_reset", 's', 11821, 376, 1 },
	/* kernel 80174ca4: rate / 8 (bit mode) and ifg land in the meter at the index */
	[RT_METER_SET] = { "rtk_rate_shareMeter_set", 's', 12729, 64, 1 },
	/* kernel 80174d54: the meter's mode bit, 0 bits, 1 packets */
	[RT_METER_MODE_SET] = { "rtk_rate_shareMeterMode_set", 's', 12732, 64, 1 },
	/* kernel 80174bf0: the port's enable bit of each type 0..6 */
	[RT_STORM_PORT_SET] = { "rtk_rate_stormControlPortEnable_set", 's', 12726, 64, 1 },
	/* kernel 80174bb0: the port's meter index of each type 0..6 */
	[RT_STORM_IDX_SET] = { "rtk_rate_stormControlMeterIdx_set", 's', 12725, 64, 1 },
	/* kernel 80172774: the port's length register */
	[RT_MAXPKT_SET] = { "rtk_switch_maxPktLenByPort_set", 's', 12127, 656, 1 },
	/* kernel 80173864: 0 forces the port's link down (0x180, 0x1b4 bit 4), 1 lets
	 * it go */
	[RT_PORT_ADMIN_SET] = { "rtk_port_adminEnable_set", 's', 11439, 260, 1 },
	/* odi daemon's PON stall recovery: what stock boa does after a
	 * PLOAM password or serial change (deActivate, then activate O1) */
	/* kernel 801740b0: takes no argument; stops the GPON state machine (801897e4),
	 * state O1 */
	[RT_GPON_DEACT] = { "rtk_gpon_deActivate", 's', 12520, 4, 1 },
	/* kernel 80174078: the state to start from, 0 O1, 1 O7 (80189938) */
	[RT_GPON_ACT] = { "rtk_gpon_activate", 's', 12519, 4, 1 },
	/* kernel 8017cbdc: limit and action per port; an action other than 2 is
	 * refused (0x10007) */
	[RT_RG_SALIMIT_SET] = { "rtk_rg_softwareSourceAddrLearningLimit_set", 's', 13239, 12, 1 },
	[RT_MACFORCE_SET] = { "rtk_port_macForceAbility_set", 's', 11445, 260, 1 },
	[RT_MACFORCE_ST_SET] = { "rtk_port_macForceAbilityState_set", 's', 11446, 260, 1 },
	/* only the two laser pin writes stock startup makes (board_2iy3.c) */
	/* kernel 80174fa8: the pin's bit of the GPIO data register (b800330c) */
	[RT_GPIO_DATA_SET] = { "rtk_gpio_databit_set", 's', 12920, 20, 1 },
	/* stock startup's IPv4 multicast lookup-miss writes (board_2iy3.c).
	 * Verified: both sticks' librtk.so agree, and both sticks' stock
	 * binaries issue it (2IY3 diag via startup, 2C3 startup itself). */
	[RT_L2_LMISS_SET] = { "rtk_l2_portLookupMissAction_set", 's', 10832, 516, 1 },
	/* stock startup's PON LED spec write (board_2iy3.c). Verified: both
	 * sticks' librtk.so agree, and both sticks' startup call it. */
	[RT_PON_LED_SET] = { "rtk_pon_led_SpecType_set", 's', 13719, 12, 1 },
	/* diag's `register set` (cparser_cmd_register_set_address_value,
	 * 4cd464): ioal_mem32_write, the same base, then
	 * rtusr_reg_address_set: setsockopt 12819, 8 bytes, the address @0,
	 * the value @4. Stock boa's host SerDes search makes one write with
	 * LAN_SDS_MODE 1. */
	/* kernel 80173f30: one store of @4 to the address @0 */
	[RT_REG_SET] = { "rtusr_reg_address_set", 's', 12819, 8, 1 },
	/* The switch's own ACL (rtk_acl_igrRuleEntry_add, 2IY3 librtk
	 * 9cd2c: setsockopt 10222 per field, then 10223, 500 bytes; _del,
	 * 9cc9c: 10224, the index @0x158): no caller adds one, as RG owns
	 * the table (rtdrv.h). The debug image's ladder
	 * uses these VLAN sets (9961c, 98cf4, 9907c:
	 * setsockopt 12425, 12438, 12433, 132 bytes; vlan_port_set the vid
	 * @0, member @0x18, untag @0x1c; portPvid_set the port @0x34, pvid
	 * @0x44; vlanFunctionEnable_set the enable @0x2c), encoded in
	 * ladder.c: a debug-only build has their only callers. */
	/* kernel 80173c58: the field @0x130 joins the list of the entry @0x30 */
	[RT_ACL_FIELD_ADD] = { "rtk_acl_igrRuleField_add", 's', 10222, 500, 1 },
	/* kernel 80173cac: a DMAC trap in template 0 gives the hardware rule RG's own
	 * trap gives */
	[RT_ACL_ENTRY_ADD] = { "rtk_acl_igrRuleEntry_add", 's', 10223, 500, 1 },
	/* kernel 80173cf4: the entry at the index is no longer valid */
	[RT_ACL_ENTRY_DEL] = { "rtk_acl_igrRuleEntry_del", 's', 10224, 500, 1 },
	/* kernel 80172c84: the VLAN entry's member and untag masks */
	[RT_VLAN_PORT_SET] = { "rtk_vlan_port_set", 's', 12425, 132, 1 },
	/* kernel 80172f9c: the port's PVID; a VID with no VLAN entry is refused
	 * (0x10005) */
	[RT_PVID_SET] = { "rtk_vlan_portPvid_set", 's', 12438, 132, 1 },
	/* kernel 80172e6c: the VLAN function's enable bit */
	[RT_VLAN_EN_SET] = { "rtk_vlan_vlanFunctionEnable_set", 's', 12433, 132, 1 },
	/* stock Init_rg_api and Init_RG_ELan, and startup's gateway service
	 * ports (board_2iy3.c). The librtk wrappers (2IY3 d38a8, d3448, cd348)
	 * copy the caller's struct in whole, getsockopt, and copy it back. */
	/* kernel 80179c8c: the get returns it; the kernel prints word 0's flags and
	 * the five VLANs by name (8024ca60..8024cb04) */
	[RT_RG_INIT_SET] = { "rtk_rg_initParam_set", 'r', 13219, 156, 1 },
	/* kernel 80179cc8: each field changed in turn changes the MAC, routing, VLAN
	 * or MTU tables as named (replace_subnet: none) */
	[RT_RG_LAN_ADD] = { "rtk_rg_lanInterface_add", 'r', 13220, 76, 1 },
	/* kernel 8017bc20: type 0 traps the port as a frame's destination, 1 as its
	 * source (8020faac) */
	[RT_RG_GWSVC_ADD] = { "rtk_rg_gatewayServicePortRegister_add", 'r', 13308, 16, 1 },
	/* Init_rg_api's control-packet ACLs (board_2iy3.c): the wrapper (2IY3
	 * d1570) copies the 416-byte rule in with the index @0x1a0,
	 * getsockopt 13250 with length 424, and copies both back */
	/* kernel 8017a7a0: each field changed in turn changes that part of the
	 * hardware rule; the higher weight goes first */
	[RT_RG_ACL_ADD] = { "rtk_rg_aclFilterAndQos_add", 'r', 13250, 424, 1 },
	/* rtk_rg_shareMeter_set(index, rate, ifg): setsockopt 13253, 12
	 * bytes, the three arguments in order (2IY3 c956c) */
	/* kernel 8017cf3c: the switch meter at the index takes the rate and ifg */
	[RT_RG_METER_SET] = { "rtk_rg_shareMeter_set", 's', 13253, 12, 1 },
	/* rtk_rg_interface_del(idx): the wrapper (2IY3 cad1c) stores idx at
	 * the start of its buffer and calls setsockopt (the same GOT slot
	 * as shareMeter_set's) with 13219 and length 4: a set, whose
	 * number the get side gives initParam_set. libmib's
	 * RG_Del_All_LAN_Interfaces (334f0) calls it for every index
	 * Init_RG_ELan recorded in /var/rg_lan_inf_idx. */
	/* kernel 8017c75c: the interface is gone and its VLAN too */
	[RT_RG_INTF_DEL] = { "rtk_rg_interface_del", 's', 13219, 4, 1 },
	/* rtk_rg_cvlan_add(&info): the wrapper (2IY3 d1f3c) sends
	 * rtk_rg_cvlan_get's 28 bytes, getsockopt 13238, and copies them
	 * back. The kernel writes the masks and marks the VLAN a customer's */
	/* kernel 8017a310: the masks land in the VLAN entry */
	[RT_RG_CVLAN_ADD] = { "rtk_rg_cvlan_add", 'r', 13238, 28, 1 },
	/* rtk_rg_cvlan_del(vid): the wrapper (2IY3 cab08) is interface_del's
	 * with 13222. The kernel deletes only a VLAN rtk_rg_cvlan_add wrote. */
	/* kernel 8017c808: the VLAN entry goes; an interface's VLAN is refused
	 * (0x1005f) */
	[RT_RG_CVLAN_DEL] = { "rtk_rg_cvlan_del", 's', 13222, 4, 1 },
	/* rtk_rg_aclFilterAndQos_del(idx): the wrapper (2IY3 ca8f8) stores
	 * idx at the start of its buffer and calls setsockopt with 13227
	 * and length 4, as interface_del. The debug build's ladder undoes
	 * its own rule with it. */
	/* kernel 8017c920: the rule at the index is gone */
	[RT_RG_ACL_DEL] = { "rtk_rg_aclFilterAndQos_del", 's', 13227, 4, 1 },
};

const char *const rt_mib_names[RT_MIB_NCOUNTERS] = {
	"ifInOctets",
	"ifInUcastPkts",
	"ifInMulticastPkts",
	"ifInBroadcastPkts",
	"ifInDiscards",
	"ifOutOctets",
	"ifOutDiscards",
	"ifOutUcastPkts",
	"ifOutMulticastPkts",
	"ifOutBroadcastPkts",
	"dot1dPortDelayExceedDiscards",
	"dot1dTpPortInDiscards",
	"dot1dTpHcPortInDiscards",
	"dot3InPauseFrames",
	"dot3OutPauseFrames",
	"dot3OutPauseOnFrames",
	"dot3StatsAlignmentErrors",
	"dot3StatsFcsErrors",
	"dot3StatsSingleCollisionFrames",
	"dot3StatsMultipleCollisionFrames",
	"dot3StatsDeferredTransmissions",
	"dot3StatsLateCollisions",
	"dot3StatsExcessiveCollisions",
	"dot3StatsFrameTooLongs",
	"dot3StatsSymbolErrors",
	"dot3ControlInUnknownOpcodes",
	"etherStatsDropEvents",
	"etherStatsOctets",
	"etherStatsBroadcastPkts",
	"etherStatsMulticastPkts",
	"etherStatsUndersizePkts",
	"etherStatsOversizePkts",
	"etherStatsFragments",
	"etherStatsJabbers",
	"etherStatsCollisions",
	"etherStatsCRCAlignErrors",
	"etherStatsPkts64Octets",
	"etherStatsPkts65to127Octets",
	"etherStatsPkts128to255Octets",
	"etherStatsPkts256to511Octets",
	"etherStatsPkts512to1023Octets",
	"etherStatsPkts1024to1518Octets",
	"etherStatsTxOctets",
	"etherStatsTxUndersizePkts",
	"etherStatsTxOversizePkts",
	"etherStatsTxPkts64Octets",
	"etherStatsTxPkts65to127Octets",
	"etherStatsTxPkts128to255Octets",
	"etherStatsTxPkts256to511Octets",
	"etherStatsTxPkts512to1023Octets",
	"etherStatsTxPkts1024to1518Octets",
	"etherStatsTxPkts1519toMaxOctets",
	"etherStatsTxBroadcastPkts",
	"etherStatsTxMulticastPkts",
	"etherStatsTxFragments",
	"etherStatsTxJabbers",
	"etherStatsTxCRCAlignErrors",
	"etherStatsRxUndersizePkts",
	"etherStatsRxUndersizeDropPkts",
	"etherStatsRxOversizePkts",
	"etherStatsRxPkts64Octets",
	"etherStatsRxPkts65to127Octets",
	"etherStatsRxPkts128to255Octets",
	"etherStatsRxPkts256to511Octets",
	"etherStatsRxPkts512to1023Octets",
	"etherStatsRxPkts1024to1518Octets",
	"etherStatsRxPkts1519toMaxOctets",
	"inOamPduPkts",
	"outOamPduPkts",
};

int rt_mib_supported(int idx)
{
	/* dal_rtl9602c_stat_port_get's jump table (librtk 0x4a2fc): these
	 * types go to its "return 1" (4a3cc), RT_ERR_INPUT, the code its
	 * port and index checks return too (RT_ERR_FAILED is -1) */
	static const unsigned char none[] = { 4,  10, 12, 15, 16, 17, 23, 27, 28, 29, 30, 31,
					      36, 37, 38, 39, 40, 41, 42, 54, 55, 56, 58 };
	unsigned i;

	if (idx < 0 || idx >= RT_MIB_NCOUNTERS)
		return 0;
	for (i = 0; i < sizeof(none); i++)
		if (idx == none[i])
			return 0;
	return 1;
}

const char *const rt_pon_state_names[8] = {
	"unknown",    "O1 initial",   "O2 standby", "O3 serial number",
	"O4 ranging", "O5 operation", "O6 popup",   "O7 emergency stop",
};

const char *const rt_alarm_names[8] = {
	"none", "LOS", "LOF", "LOM", "SF", "SD", "TX too long", "TX mismatch",
};

uint32_t rt_be32(const uint8_t *p)
{
	return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
}

void rt_put32(uint8_t *p, uint32_t v)
{
	p[0] = (uint8_t)(v >> 24);
	p[1] = (uint8_t)(v >> 16);
	p[2] = (uint8_t)(v >> 8);
	p[3] = (uint8_t)v;
}

static void rt_put16(uint8_t *p, uint16_t v)
{
	p[0] = (uint8_t)(v >> 8);
	p[1] = (uint8_t)v;
}

void rt_enc(uint8_t *buf, enum rt_call c)
{
	memset(buf, 0, rt_calls[c].len);
}

/* alarmStatus_get: sw a0,0x24(sp) at 93114, buffer sp+0x24 (93154);
 * status read back from 0x28(sp) at 93170. */
void rt_enc_alarm(uint8_t *buf, int type)
{
	rt_enc(buf, RT_ALARM);
	rt_put32(buf + 0, (uint32_t)type);
}

uint32_t rt_dec_alarm(const uint8_t *buf)
{
	return rt_be32(buf + 4);
}

/* ponStatus_get: the caller's int is the buffer (a3 = a0 at 93c6c). */
uint32_t rt_dec_pon_status(const uint8_t *buf)
{
	return rt_be32(buf);
}

/* serialNumber_get: the caller's 8-byte struct is the buffer (93ddc):
 * 4 vendor characters, then 4 bytes of vendor-specific serial. */
void rt_dec_serial(const uint8_t *buf, char out[13])
{
	int k;

	for (k = 0; k < 4; k++)
		out[k] = (char)(buf[k] >= 0x20 && buf[k] < 0x7f ? buf[k] : '?'); /* ASCII */
	snprintf(out + 4, 9, "%02X%02X%02X%02X", buf[4], buf[5], buf[6], buf[7]);
}

/* ponmac_mode_get: buffer sp+0x24, mode read from 0x64(sp) (a21b0). */
uint32_t rt_dec_pon_mode(const uint8_t *buf)
{
	return rt_be32(buf + 0x40);
}

/* ponmac_linkState_get: buffer sp+0x24 (a1fdc); mode stored at
 * 0x64(sp) (a1f98); sd and sync read from 0x68/0x6c(sp) (a1ff8). */
void rt_enc_link(uint8_t *buf, int mode)
{
	rt_enc(buf, RT_LINK);
	rt_put32(buf + 0x40, (uint32_t)mode);
}

void rt_dec_link(const uint8_t *buf, uint32_t *sd, uint32_t *sync)
{
	*sd = rt_be32(buf + 0x44);
	*sync = rt_be32(buf + 0x48);
}

/* ponmac_transceiver_get: memset 100 at sp+0x24 (a2cf4); type at
 * 0x48(sp) (a2d18); 24 bytes copied out from 0x4c..0x63(sp) (a2d78). */
void rt_enc_trcv(uint8_t *buf, int type)
{
	rt_enc(buf, RT_TRCV);
	rt_put32(buf + 0x24, (uint32_t)type);
}

const uint8_t *rt_dec_trcv(const uint8_t *buf)
{
	return buf + 0x28;
}

/* stat_port_get: buffer sp+0x28 (c0b3c); port at 0x28(sp) (c0af4),
 * counter index at 0x48(sp) (c0afc); the u64 is read as the words at
 * 0x38 and 0x3c(sp), high word first (c0b58). */
void rt_enc_stat_get(uint8_t *buf, int port, int idx)
{
	rt_enc(buf, RT_STAT_GET);
	rt_put32(buf + 0, (uint32_t)port);
	rt_put32(buf + 0x20, (uint32_t)idx);
}

uint64_t rt_dec_stat(const uint8_t *buf)
{
	return (uint64_t)rt_be32(buf + 0x10) << 32 | rt_be32(buf + 0x14);
}

/* stat_port_reset: buffer sp+0x20, port at 0x20(sp) (bff74). */
void rt_enc_stat_reset(uint8_t *buf, int port)
{
	rt_enc(buf, RT_STAT_RESET);
	rt_put32(buf, (uint32_t)port);
}

/* vlan_portPvid_get: buffer sp+0x24 (9aa3c); port at 0x58(sp)
 * (9a9f8); pvid read from 0x68(sp) (9aa58). */
void rt_enc_pvid_get(uint8_t *buf, int port)
{
	rt_enc(buf, RT_PVID_GET);
	rt_put32(buf + 0x34, (uint32_t)port);
}

uint32_t rt_dec_pvid(const uint8_t *buf)
{
	return rt_be32(buf + 0x44);
}

/* rate_shareMeter_get: buffer sp+0x24; index at 0x40(sp) (974a0);
 * rate and ifg read from 0x28/0x2c(sp) (97514). The set variant uses
 * the same offsets (rtk_abi: idx@0x1c, rate@0x4, ifg@0x8). */
void rt_enc_meter_get(uint8_t *buf, int idx)
{
	rt_enc(buf, RT_METER_GET);
	rt_put32(buf + 0x1c, (uint32_t)idx);
}

void rt_dec_meter(const uint8_t *buf, uint32_t *rate, uint32_t *ifg)
{
	*rate = rt_be32(buf + 4);
	*ifg = rt_be32(buf + 8);
}

void rt_enc_meter_set(uint8_t *buf, int idx, uint32_t rate, int ifg)
{
	rt_enc(buf, RT_METER_SET);
	rt_put32(buf + 4, rate);
	rt_put32(buf + 8, (uint32_t)ifg);
	rt_put32(buf + 0x1c, (uint32_t)idx);
}

/* rate_shareMeterMode_get: buffer sp+0x24; index at 0x40(sp) (971cc);
 * mode read from 0x58(sp) (9722c). 0 = bits, 1 = packets. */
void rt_enc_meter_mode_get(uint8_t *buf, int idx)
{
	rt_enc(buf, RT_METER_MODE_GET);
	rt_put32(buf + 0x1c, (uint32_t)idx);
}

uint32_t rt_dec_meter_mode(const uint8_t *buf)
{
	return rt_be32(buf + 0x34);
}

/* rate_shareMeterBucket_get: buffer sp+0x24; index at 0x40(sp) (97394);
 * bucket read from 0x50(sp) (973f8). */
void rt_enc_meter_bucket_get(uint8_t *buf, int idx)
{
	rt_enc(buf, RT_METER_BUCKET_GET);
	rt_put32(buf + 0x1c, (uint32_t)idx);
}

uint32_t rt_dec_meter_bucket(const uint8_t *buf)
{
	return rt_be32(buf + 0x2c);
}

void rt_enc_meter_mode_set(uint8_t *buf, int idx, int mode)
{
	rt_enc(buf, RT_METER_MODE_SET);
	rt_put32(buf + 0x1c, (uint32_t)idx);
	rt_put32(buf + 0x34, (uint32_t)mode);
}

/* stormControlPortEnable_get: buffer sp+0x24; port at 0x24(sp)
 * (977fc), type at 0x3c(sp) (97804); enable read from 0x30(sp) (97868). */
void rt_enc_storm_port_get(uint8_t *buf, int port, int type)
{
	rt_enc(buf, RT_STORM_PORT_GET);
	rt_put32(buf + 0, (uint32_t)port);
	rt_put32(buf + 0x18, (uint32_t)type);
}

uint32_t rt_dec_storm_port(const uint8_t *buf)
{
	return rt_be32(buf + 0xc);
}

void rt_enc_storm_port_set(uint8_t *buf, int port, int type, int enable)
{
	rt_enc(buf, RT_STORM_PORT_SET);
	rt_put32(buf + 0, (uint32_t)port);
	rt_put32(buf + 0xc, (uint32_t)enable);
	rt_put32(buf + 0x18, (uint32_t)type);
}

/* stormControlMeterIdx_get: buffer sp+0x24; port 0x24(sp) (9790c),
 * type 0x3c(sp) (97914); index read from 0x40(sp) (97978). */
void rt_enc_storm_idx_get(uint8_t *buf, int port, int type)
{
	rt_enc(buf, RT_STORM_IDX_GET);
	rt_put32(buf + 0, (uint32_t)port);
	rt_put32(buf + 0x18, (uint32_t)type);
}

uint32_t rt_dec_storm_idx(const uint8_t *buf)
{
	return rt_be32(buf + 0x1c);
}

void rt_enc_storm_idx_set(uint8_t *buf, int port, int type, int idx)
{
	rt_enc(buf, RT_STORM_IDX_SET);
	rt_put32(buf + 0, (uint32_t)port);
	rt_put32(buf + 0x18, (uint32_t)type);
	rt_put32(buf + 0x1c, (uint32_t)idx);
}

/* switch_maxPktLenByPort_get: buffer sp+0x24; port at 0x264(sp)
 * (a3a24); length read from 0x270(sp) (a3a84). The set: buffer
 * sp+0x20, port 0x260(sp), length 0x26c(sp) (a31ec, a31f4). */
void rt_enc_maxpkt_get(uint8_t *buf, int port)
{
	rt_enc(buf, RT_MAXPKT_GET);
	rt_put32(buf + 0x240, (uint32_t)port);
}

uint32_t rt_dec_maxpkt(const uint8_t *buf)
{
	return rt_be32(buf + 0x24c);
}

void rt_enc_maxpkt_set(uint8_t *buf, int port, uint32_t len)
{
	rt_enc(buf, RT_MAXPKT_SET);
	rt_put32(buf + 0x240, (uint32_t)port);
	rt_put32(buf + 0x24c, len);
}

/* switch_deviceInfo_get: the caller's struct is copied in and out at
 * offset 0 (a441c..a4500). libmib's RTK_Setup_Storm_Control reads the
 * shared-meter count from that struct at 0xd4 - 0x20 = 0xb4 (2dab0)
 * and uses the last meter. */
uint32_t rt_dec_devinfo_meters(const uint8_t *buf)
{
	return rt_be32(buf + 0xb4);
}

/* port_adminEnable_get: buffer sp+0x24, port stored at 0x24(sp)
 * (b7e48), enable read from 0x3c(sp) (b7ea8). The set: buffer sp+0x20,
 * port 0x20(sp) (b9cfc), enable 0x38(sp) (b9d04). */
void rt_enc_port_admin_get(uint8_t *buf, int port)
{
	rt_enc(buf, RT_PORT_ADMIN_GET);
	rt_put32(buf, (uint32_t)port);
}

uint32_t rt_dec_port_admin(const uint8_t *buf)
{
	return rt_be32(buf + 0x18);
}

void rt_enc_port_admin_set(uint8_t *buf, int port, int enable)
{
	rt_enc(buf, RT_PORT_ADMIN_SET);
	rt_put32(buf, (uint32_t)port);
	rt_put32(buf + 0x18, (uint32_t)enable);
}

/* port_link_get: buffer sp+0x24, port stored at 0x24(sp) (b9384),
 * the link read from 0x28(sp) = 0x4 (b93e4); the 2C3's (b64cc) is the
 * same. */
void rt_enc_port_link_get(uint8_t *buf, int port)
{
	rt_enc(buf, RT_PORT_LINK_GET);
	rt_put32(buf, (uint32_t)port);
}

uint32_t rt_dec_port_link(const uint8_t *buf)
{
	return rt_be32(buf + 4);
}

void rt_enc_reg_get(uint8_t *buf, uint32_t addr)
{
	rt_enc(buf, RT_REG_GET);
	rt_put32(buf, addr);
}

void rt_enc_reg_set(uint8_t *buf, uint32_t addr, uint32_t value)
{
	rt_enc(buf, RT_REG_SET);
	rt_put32(buf, addr);
	rt_put32(buf + 4, value);
}

uint32_t rt_dec_reg(const uint8_t *buf)
{
	return rt_be32(buf + 4);
}

/* gpon_deActivate (953a8): a 4-byte buffer at sp+0x20, never written.
 * gpon_activate (95454): initState stored at 0x30(sp), the buffer; stock
 * boa calls it with 0 (41c48c: move a0,zero), after printing "GPON
 * Activate again.". */
void rt_enc_gpon_activate(uint8_t *buf, uint32_t init_state)
{
	rt_enc(buf, RT_GPON_ACT);
	rt_put32(buf, init_state);
}

/* The largest learning limit, which the chip takes as "unlimited":
 * rtk_switch_devInfo_t's L2 learning maximum. Each stick's OMCI module
 * compares the OLT's limit with it to mean "no limit"
 * (pf_rtl96xx_SetMacLearnLimit): the 2IY3's pf_rg.ko reads 0x180(sp)
 * with the struct at sp+0x20, the 2C3's pf_rtk.ko 0x170(sp) with it at
 * sp+0x10; both 0x160. The RTDRV buffer is that struct. Both sticks'
 * diag write the chip maximum for `limit-learning count unlimited`. */
uint32_t rt_dec_devinfo_learn_max(const uint8_t *buf)
{
	return rt_be32(buf + 0x160);
}

/* L2 gets (516 bytes, buffer sp+0x24), read by `odi probe` only.
 * aging_get reads 0x5c(sp) (b02f4) -> 0x38, in 0.1 s: the 2IY3's
 * pf_rg.ko (pf_rtl96xx_GetBridgeTblPerPort) reports an entry's age as
 * age * (aging / 70), seconds per step of the 3-bit age (its fallback,
 * 42, is 300 s / 7). */
uint32_t rt_dec_l2_aging(const uint8_t *buf)
{
	return rt_be32(buf + 0x38);
}

/* portLimitLearningCnt_get: port 0x58(sp) (b0454) -> 0x34, count read
 * from 0x50(sp) (b04b4) -> 0x2c. The action get: port 0x58(sp) (b0374),
 * action from 0x54(sp) (b03d4) -> 0x30. */
void rt_enc_l2_limit_get(uint8_t *buf, enum rt_call c, int port)
{
	rt_enc(buf, c);
	rt_put32(buf + 0x34, (uint32_t)port);
}
uint32_t rt_dec_l2_limit(const uint8_t *buf)
{
	return rt_be32(buf + 0x2c);
}
uint32_t rt_dec_l2_limact(const uint8_t *buf)
{
	return rt_be32(buf + 0x30);
}

/* flushLinkDownPortAddrEnable_get reads 0x24(sp) (b0db0) -> 0. */
uint32_t rt_dec_l2_flush(const uint8_t *buf)
{
	return rt_be32(buf);
}

/* rtk_rg_softwareSourceAddrLearningLimit_set(info, port) (2IY3 librtk
 * c9f9c): the struct comes by value in a0/a1 and is stored at 0x20(sp)
 * and 0x24(sp), the port from a2 at 0x28(sp), then setsockopt 13239
 * with sp+0x20 and length 12. The _get (cf494) stores the struct's two
 * words at 0x24(sp) and 0x28(sp) and the port at 0x2c(sp), getsockopt
 * 13275 with sp+0x24 and length 12, and copies @0 and @4 back. */
void rt_enc_rg_salimit_set(uint8_t *buf, int port, int32_t limit)
{
	rt_enc(buf, RT_RG_SALIMIT_SET);
	rt_put32(buf, (uint32_t)limit);
	rt_put32(buf + 4, RT_RG_SA_DROP);
	rt_put32(buf + 8, (uint32_t)port);
}
void rt_enc_rg_salimit_get(uint8_t *buf, int port)
{
	rt_enc(buf, RT_RG_SALIMIT_GET);
	rt_put32(buf + 8, (uint32_t)port);
}
void rt_dec_rg_salimit(const uint8_t *buf, int32_t *limit, uint32_t *action)
{
	*limit = (int32_t)rt_be32(buf);
	*action = rt_be32(buf + 4);
}

/* port_macForceAbility_get: buffer sp+0x24, port at 0x24(sp) (b75f0);
 * the 44-byte rtk_port_macAbility_t copied out from 0xf0(sp) = buffer
 * 0xcc (b7650..b769c). The set copies the struct, passed by value, to
 * 0xec(sp) with the buffer at sp+0x20: also 0xcc (b97b4..b9824), port at
 * 0x20(sp). Field order: the columns of the 2C3 diag's `port get
 * mac-force` (Speed Duplex Fiber1G Link TX_FC RX_FC NWAY MASTER FAULT
 * LPI-100M LPI-Giga), read from the words 0x58..0x80 of its frame;
 * its `port set mac-force ... ability 1000f` writes speed 2 duplex 1
 * and `flow-control enable` TX_FC and RX_FC (508140..5086d8). */
void rt_enc_macforce_get(uint8_t *buf, int port)
{
	rt_enc(buf, RT_MACFORCE_GET);
	rt_put32(buf, (uint32_t)port);
}

void rt_dec_macforce(const uint8_t *buf, struct rt_macab *m)
{
	int k;

	for (k = 0; k < RT_MACAB_WORDS; k++)
		m->w[k] = rt_be32(buf + 0xcc + 4 * (size_t)k);
}

void rt_enc_macforce_set(uint8_t *buf, int port, const struct rt_macab *m)
{
	int k;

	rt_enc(buf, RT_MACFORCE_SET);
	rt_put32(buf, (uint32_t)port);
	for (k = 0; k < RT_MACAB_WORDS; k++)
		rt_put32(buf + 0xcc + 4 * (size_t)k, m->w[k]);
}

/* port_macForceAbilityState_get: buffer sp+0x24, port 0x24(sp)
 * (b7510), state read from 0x18 (rtk_abi). The set: buffer sp+0x20,
 * port 0x20(sp), state 0x38(sp) = 0x18 (b9708, b9710). */
void rt_enc_macforce_st_get(uint8_t *buf, int port)
{
	rt_enc(buf, RT_MACFORCE_ST_GET);
	rt_put32(buf, (uint32_t)port);
}

uint32_t rt_dec_macforce_st(const uint8_t *buf)
{
	return rt_be32(buf + 0x18);
}

void rt_enc_macforce_st_set(uint8_t *buf, int port, int enable)
{
	rt_enc(buf, RT_MACFORCE_ST_SET);
	rt_put32(buf, (uint32_t)port);
	rt_put32(buf + 0x18, (uint32_t)enable);
}

const char *const rt_gpon_groups[RT_GPON_NGROUPS] = {
	"active", "ds-phy", "ds-plm", "ds-bw",  "ds-gem", "ds-eth",  "ds-omci",
	"us-phy", "us-dbr", "us-plm", "us-gem", "us-eth", "us-omci",
};

/* gpon_globalCounter_get (958f0): type @0, the 48 bytes @4. The fields
 * and names are those of the kernel's rtk_gpon_globalCounter_show
 * (80181228); running the get on numbered registers gave the widths. The
 * driver fills nothing in for us-eth. */
const struct rt_gpon_ctr rt_gpon_ctrs[] = {
	{ "serial number requests", 0, 0, 2 },
	{ "ranging requests", 0, 2, 2 },
	{ "BIP error blocks", 1, 16, 4 },
	{ "BIP error bits", 1, 20, 4 },
	{ "FEC corrected bits", 1, 0, 4 },
	{ "FEC corrected bytes", 1, 4, 4 },
	{ "FEC corrected codewords", 1, 8, 4 },
	{ "FEC uncorrected codewords", 1, 12, 4 },
	{ "superframe LOS", 1, 24, 2 },
	{ "PLEN fail", 1, 26, 2 },
	{ "PLEN correct", 1, 28, 4 },
	{ "PLOAMs received", 2, 0, 4 },
	{ "PLOAM CRC errors", 2, 8, 2 },
	{ "PLOAMs processed", 2, 10, 2 },
	{ "PLOAM overflows", 2, 12, 2 },
	{ "unknown PLOAMs", 2, 14, 2 },
	{ "BW maps received", 3, 0, 4 },
	{ "BW map CRC errors", 3, 4, 2 },
	{ "BW map overflows", 3, 6, 2 },
	{ "invalid BW maps 0", 3, 8, 2 },
	{ "invalid BW maps 1", 3, 10, 2 },
	{ "GEM LOS", 4, 0, 4 },
	{ "HEC corrected", 4, 4, 4 },
	{ "idle GEM frames", 4, 8, 4 },
	{ "non-idle GEM frames", 4, 12, 4 },
	{ "over interleave", 4, 16, 4 },
	{ "GEM length mismatches", 4, 20, 2 },
	{ "multi-flow matches", 4, 22, 2 },
	{ "unicast frames", 5, 0, 4 },
	{ "multicast frames", 5, 4, 4 },
	{ "multicast forwarded", 5, 8, 4 },
	{ "multicast leaked", 5, 12, 4 },
	{ "FCS errors", 5, 16, 4 },
	{ "OMCI received", 6, 0, 4 },
	{ "OMCI CRC errors", 6, 4, 4 },
	{ "OMCI dropped", 6, 8, 4 },
	{ "OMCI processed", 6, 12, 4 },
	{ "OMCI bytes", 6, 16, 4 },
	{ "burst overheads sent", 7, 0, 2 },
	{ "DBRu sent", 8, 0, 2 },
	{ "PLOAMs sent", 9, 0, 2 },
	{ "PLOAMs processed", 9, 2, 2 },
	{ "urgent sent", 9, 4, 2 },
	{ "urgent processed", 9, 6, 2 },
	{ "normal sent", 9, 8, 2 },
	{ "normal processed", 9, 10, 2 },
	{ "serial number sent", 9, 12, 2 },
	{ "no message sent", 9, 14, 2 },
	{ "GEM blocks", 10, 0, 2 },
	{ "GEM bytes", 10, 4, 4 },
	{ "OMCI processed", 12, 8, 4 },
	{ "OMCI sent", 12, 20, 4 },
	{ "OMCI bytes", 12, 24, 4 },
};
const int rt_gpon_nctrs = (int)(sizeof(rt_gpon_ctrs) / sizeof(rt_gpon_ctrs[0]));

void rt_enc_gpon_ctr(uint8_t *buf, int group)
{
	rt_enc(buf, RT_GPON_CTR_GET);
	rt_put32(buf, (uint32_t)group);
}

uint32_t rt_dec_gpon_ctr(const uint8_t *buf, const struct rt_gpon_ctr *c)
{
	const uint8_t *p = buf + 4 + c->off;

	return c->size == 2 ? (uint32_t)p[0] << 8 | p[1] : rt_be32(p);
}

/* gpon_flowCounter_get (95664): flow @0, type @4, the 16 bytes @8. The
 * upstream GEM byte count is a u64 @0x10, the rest are words. */
void rt_enc_flow_ctr(uint8_t *buf, int flow, enum rt_flow_ctr type)
{
	rt_enc(buf, RT_GPON_FLOW_CTR_GET);
	rt_put32(buf, (uint32_t)flow);
	rt_put32(buf + 4, (uint32_t)type);
}

void rt_dec_flow_ctr(const uint8_t *buf, enum rt_flow_ctr type, uint64_t v[2])
{
	v[0] = rt_be32(buf + 8);
	v[1] = type == RT_FLOW_US_GEM ? (uint64_t)rt_be32(buf + 0x10) << 32 | rt_be32(buf + 0x14)
				      : rt_be32(buf + 0xc);
}

/* gpon_tcontCounter_get (957a4): T-CONT @0, type @4 (2, idle bytes), a
 * u64 @8. */
void rt_enc_tcont_ctr(uint8_t *buf, int tcont)
{
	rt_enc(buf, RT_GPON_TCONT_CTR_GET);
	rt_put32(buf, (uint32_t)tcont);
	rt_put32(buf + 4, 2);
}

uint64_t rt_dec_tcont_ctr(const uint8_t *buf)
{
	return (uint64_t)rt_be32(buf + 8) << 32 | rt_be32(buf + 0xc);
}

/* gpon_dsFlow_get (93a00) and usFlow_get (938ec): flow @0; GEM port @4,
 * type @8, then multicast @0xc and AES @0x10, or the T-CONT @0xc. */
void rt_enc_gpon_flow(uint8_t *buf, enum rt_call c, int flow)
{
	rt_enc(buf, c);
	rt_put32(buf, (uint32_t)flow);
}

void rt_dec_gpon_flow(const uint8_t *buf, enum rt_call c, struct rt_gpon_flow *f)
{
	memset(f, 0, sizeof(*f));
	f->port = rt_be32(buf + 4);
	f->type = rt_be32(buf + 8);
	if (c == RT_GPON_USFLOW_GET) {
		f->tcont = rt_be32(buf + 0xc);
	} else {
		f->multicast = rt_be32(buf + 0xc);
		f->aes = rt_be32(buf + 0x10);
	}
}

/* diag's diagStr_gponFlowType */
const char *rt_gpon_flow_type(uint32_t type)
{
	return type == 0 ? "OMCI" : type == 1 ? "ETH" : type == 2 ? "TDM" : "?";
}

/* ponmac_flow2Queue_get (a21d8): flow @0x1c; scheduler @0, queue @4. */
void rt_enc_flowq(uint8_t *buf, int flow)
{
	rt_enc(buf, RT_PON_FLOWQ_GET);
	rt_put32(buf + 0x1c, (uint32_t)flow);
}

void rt_dec_flowq(const uint8_t *buf, uint32_t *sched, uint32_t *queue)
{
	*sched = rt_be32(buf);
	*queue = rt_be32(buf + 4);
}

/* ponmac_queue_get (a22c0): scheduler @0, queue @4; CIR @8, PIR @0xc,
 * type @0x10 (diagStr_queueType: 0 WFQ, 1 strict), weight @0x14. */
void rt_enc_pon_queue(uint8_t *buf, uint32_t sched, uint32_t queue)
{
	rt_enc(buf, RT_PON_QUEUE_GET);
	rt_put32(buf, sched);
	rt_put32(buf + 4, queue);
}

void rt_dec_pon_queue(const uint8_t *buf, struct rt_pon_queue *q)
{
	q->cir = rt_be32(buf + 8);
	q->pir = rt_be32(buf + 0xc);
	q->strict = rt_be32(buf + 0x10);
	q->weight = rt_be32(buf + 0x14);
}

uint32_t rt_eqd_bits(uint32_t eqd_reg, uint32_t fixed_reg)
{
	uint32_t v = (eqd_reg >> 24 & 7) * RT_US_FRAME_BITS + (eqd_reg & 0x3ffff);
	uint32_t fixed = fixed_reg & 0xff80;

	return v > fixed ? v - fixed : 0;
}

/* SFF-8472 A2h scaling; librtk's _get_data_by_type does the same for
 * voltage, bias and power (3c804, 3c898, 3cb44), but replaces the
 * temperature with banded values plus rand() (3c9c4..), so its
 * temperature is not comparable. */
int rt_trcv_value(int type, const uint8_t *raw, double *v)
{
	unsigned w = (unsigned)raw[0] << 8 | raw[1];

	switch (type) {
	case RT_TRCV_TEMP:
		*v = (double)(int16_t)w / 256.0; /* deg C */
		return 0;
	case RT_TRCV_VOLT:
		*v = w / 10000.0; /* V */
		return 0;
	case RT_TRCV_BIAS:
		*v = w * 2 / 1000.0; /* mA */
		return 0;
	case RT_TRCV_TXPWR:
	case RT_TRCV_RXPWR:
		if (!w) {
			*v = -40.0;
			return 0;
		}
		*v = 10.0 * log10(w / 10000.0); /* dBm */
		return 0;
	default: return -1;
	}
}

int rt_do_get(const struct rtio *io, enum rt_call c, uint8_t *buf)
{
	if (rt_calls[c].dir != 'g')
		return -22;
	return io->get(io->ctx, rt_calls[c].opt, buf, rt_calls[c].len);
}

int rt_do_set(const struct rtio_rw *io, enum rt_call c, const uint8_t *buf)
{
	if (rt_calls[c].dir != 's')
		return -22;
	return io->set(io->ro.ctx, rt_calls[c].opt, buf, rt_calls[c].len);
}

int rt_do_rg(const struct rtio_rw *io, enum rt_call c, uint8_t *buf)
{
	if (rt_calls[c].dir != 'r')
		return -22;
	return io->ro.get(io->ro.ctx, rt_calls[c].opt, buf, rt_calls[c].len);
}

int rt_pvid_get(const struct rtio *io, int port, uint32_t *vid)
{
	uint8_t b[RT_BUF_MAX];
	int rc;

	*vid = 0;
	rt_enc_pvid_get(b, port);
	if (!(rc = rt_do_get(io, RT_PVID_GET, b)))
		*vid = rt_dec_pvid(b);
	return rc;
}

int rt_pvid_set(const struct rtio_rw *io, int port, uint32_t vid)
{
	uint8_t b[RT_BUF_MAX];

	rt_enc(b, RT_PVID_SET);
	rt_put32(b + 0x34, (uint32_t)port);
	rt_put32(b + 0x44, vid);
	return rt_do_set(io, RT_PVID_SET, b);
}

int rt_rg_cvlan_join(const struct rtio_rw *io, int vid, uint32_t ports)
{
	uint8_t b[RT_BUF_MAX];
	int rc;

	rt_enc(b, RT_RG_CVLAN_GET);
	rt_put32(b, (uint32_t)vid);
	if ((rc = rt_do_get(&io->ro, RT_RG_CVLAN_GET, b)))
		return rc;
	rt_put32(b + 8, rt_be32(b + 8) | ports);
	return rt_do_rg(io, RT_RG_CVLAN_ADD, b);
}

int rt_pon_status(const struct rtio *io, uint32_t *st)
{
	uint8_t b[4];
	int rc;

	rt_enc(b, RT_PON_STATUS);
	if (!(rc = rt_do_get(io, RT_PON_STATUS, b)))
		*st = rt_dec_pon_status(b);
	return rc;
}

int rt_alarm(const struct rtio *io, int type, uint32_t *st)
{
	uint8_t b[8];
	int rc;

	rt_enc_alarm(b, type);
	if (!(rc = rt_do_get(io, RT_ALARM, b)))
		*st = rt_dec_alarm(b);
	return rc;
}

int rt_serial(const struct rtio *io, char out[13])
{
	uint8_t b[8];
	int rc;

	rt_enc(b, RT_SERIAL);
	if (!(rc = rt_do_get(io, RT_SERIAL, b)))
		rt_dec_serial(b, out);
	return rc;
}

int rt_link(const struct rtio *io, uint32_t *mode, uint32_t *sd, uint32_t *sync)
{
	uint8_t b[100];
	int rc;

	rt_enc(b, RT_PON_MODE);
	if ((rc = rt_do_get(io, RT_PON_MODE, b)))
		return rc;
	*mode = rt_dec_pon_mode(b);
	rt_enc_link(b, (int)*mode);
	if (!(rc = rt_do_get(io, RT_LINK, b)))
		rt_dec_link(b, sd, sync);
	return rc;
}

int rt_trcv(const struct rtio *io, int type, uint8_t raw[24])
{
	uint8_t b[100];
	int rc;

	rt_enc_trcv(b, type);
	if (!(rc = rt_do_get(io, RT_TRCV, b)))
		memcpy(raw, rt_dec_trcv(b), 24);
	return rc;
}

int rt_stat(const struct rtio *io, int port, int idx, uint64_t *v)
{
	uint8_t b[376];
	int rc;

	rt_enc_stat_get(b, port, idx);
	if (!(rc = rt_do_get(io, RT_STAT_GET, b)))
		*v = rt_dec_stat(b);
	return rc;
}

int rt_meters(const struct rtio *io, uint32_t *n)
{
	uint8_t b[656];
	int rc;

	rt_enc(b, RT_DEVINFO);
	if (!(rc = rt_do_get(io, RT_DEVINFO, b)))
		*n = rt_dec_devinfo_meters(b);
	return rc;
}

int rt_host_port(const struct rtio *io, int *up)
{
	uint8_t b[RT_BUF_MAX];
	int rc;

	rt_enc_port_link_get(b, RT_PORT_LAN);
	if (!(rc = rt_do_get(io, RT_PORT_LINK_GET, b)))
		*up = rt_dec_port_link(b) != 0;
	return rc;
}

int rt_host_sds(const struct rtio *io, uint32_t *v)
{
	uint8_t b[RT_BUF_MAX];
	int k, rc = 0;

	*v = 0;
	for (k = 0; k < 2 && !rc; k++) {
		rt_enc_reg_get(b, RT_SDS_LINK_REG);
		rc = rt_do_get(io, RT_REG_GET, b);
	}
	if (!rc)
		*v = rt_dec_reg(b);
	return rc;
}

int rt_host_frames(const struct rtio *io, uint64_t *n)
{
	/* ifInUcastPkts, ifInMulticastPkts, ifInBroadcastPkts */
	uint64_t v;
	int k, rc;

	*n = 0;
	for (k = 1; k <= 3; k++) {
		if ((rc = rt_stat(io, RT_PORT_LAN, k, &v)))
			return rc;
		*n += v;
	}
	return 0;
}

int rt_host_link(const struct rtio *io, char *why, size_t cap)
{
	uint32_t v;
	int up = 0;

	if (rt_host_port(io, &up)) {
		snprintf(why, cap, "port unreadable");
		return 0;
	}
	if (!up) {
		snprintf(why, cap, "port down");
		return 0;
	}
	if (rt_host_sds(io, &v)) {
		snprintf(why, cap, "port up, SerDes status unreadable");
		return 0;
	}
	snprintf(why, cap, "port up, SerDes status 0x%08x", (unsigned)v);
	return v == RT_SDS_LINK_UP;
}

int rt_walk_next(int32_t got, int32_t *idx)
{
	if (got == INT32_MAX)
		return 0;
	*idx = got + 1;
	return 1;
}

const char *rt_strerr(int rc, char *buf, unsigned cap)
{
	if (!rc)
		snprintf(buf, cap, "ok");
	else if (rc < 0)
		snprintf(buf, cap, "%s", strerror(-rc));
	else
		snprintf(buf, cap, "RT_ERR 0x%x", (unsigned)rc);
	return buf;
}

/* gpio_databit_set: buffer sp+32; pin stored at 0x20(sp) (9f948), value
 * at 0x2c(sp) (9f950). The 2C3's wrapper (9cac0) is instruction for
 * instruction the same. */
void rt_enc_gpio_data_set(uint8_t *buf, int pin, int value)
{
	rt_enc(buf, RT_GPIO_DATA_SET);
	rt_put32(buf + 0, (uint32_t)pin);
	rt_put32(buf + 12, (uint32_t)value);
}

/* l2_portLookupMissAction_set: buffer sp+0x20; port 0x54(sp) (ada48)
 * -> 0x34, type 0x5c(sp) (ada50) -> 0x3c, action 0x60(sp) (ada58) ->
 * 0x40. The 2C3's wrapper (aabc4) is instruction for instruction the
 * same. */
void rt_enc_l2_lmiss_set(uint8_t *buf, int port, int type, int action)
{
	rt_enc(buf, RT_L2_LMISS_SET);
	rt_put32(buf + 0x34, (uint32_t)port);
	rt_put32(buf + 0x3c, (uint32_t)type);
	rt_put32(buf + 0x40, (uint32_t)action);
}

/* pon_led_SpecType_set: buffer sp+0x20, 12 bytes; type stored at
 * 0x20(sp) (2IY3 c4670) -> 0. The 2C3's wrapper (c17e4) is instruction
 * for instruction the same. Stock leaves bytes 4-11 as stack garbage;
 * rt_enc zeroes them. */
void rt_enc_pon_led_set(uint8_t *buf, uint32_t type)
{
	rt_enc(buf, RT_PON_LED_SET);
	rt_put32(buf + 0, type);
}

/* initParam_set: libmib Init_rg_api (2IY3) memsets the 156 bytes at
 * sp+36 (37198), then: bit 29 from MAC_BASED_TAG_DECISION & 1 (371c8..
 * 37200), the five VLAN ids at @4..@0x14 (sw 40..56(sp), 3723c..372b0),
 * bit 28 set or cleared by PON_MODE == 1 (372b8..372f8), bits 31:30 = 1
 * or 0 by MP_MODE & 4 (3730c..3734c). diag's `rg init callback`
 * handlers store the same fields the same way (56212c: igmpSnooping
 * <<30 masked 0x3fffffff, macBasedTag <<29, wanPortGponMode <<28,
 * ivlMulticastSupport bit 27; 562cf8: fwdVlan_CPU, _CPU_SVLAN,
 * _Proto_Block, _BD_Int, _BD_Oth at @4..@0x14). */
void rt_enc_rg_init(uint8_t *buf, const struct rt_rg_init *p)
{
	rt_enc(buf, RT_RG_INIT_SET);
	rt_put32(buf, (p->igmp_snooping & 3) << 30 | (p->mac_based_tag & 1) << 29 |
			  (p->wan_gpon_mode & 1) << 28 | (p->ivl_multicast & 1) << 27);
	rt_put32(buf + 0x04, p->fwd_vlan_cpu);
	rt_put32(buf + 0x08, p->fwd_vlan_cpu_svlan);
	rt_put32(buf + 0x0c, p->fwd_vlan_proto_block);
	rt_put32(buf + 0x10, p->fwd_vlan_bind_internet);
	rt_put32(buf + 0x14, p->fwd_vlan_bind_other);
}

void rt_dec_rg_init(const uint8_t *buf, struct rt_rg_init *p)
{
	uint32_t w = rt_be32(buf);

	p->igmp_snooping = w >> 30;
	p->mac_based_tag = w >> 29 & 1;
	p->wan_gpon_mode = w >> 28 & 1;
	p->ivl_multicast = w >> 27 & 1;
	p->fwd_vlan_cpu = rt_be32(buf + 0x04);
	p->fwd_vlan_cpu_svlan = rt_be32(buf + 0x08);
	p->fwd_vlan_proto_block = rt_be32(buf + 0x0c);
	p->fwd_vlan_bind_internet = rt_be32(buf + 0x10);
	p->fwd_vlan_bind_other = rt_be32(buf + 0x14);
}

/* lanInterface_add: libmib Init_RG_ELan (2IY3) memsets 72 bytes at
 * sp+200 (367e8) and fills @0 ip_version (36818), @0x14 the IPv6
 * address and @0x24 its prefix (36888.., 368e0..), @0xc and @0x10 the
 * IPv4 address and mask (36a2c, 36a50), @4..9 the MAC (36a74..36a9c),
 * @0x30 the VLAN (36ac0), @0x38 -1 and @0x3c 1500 (36acc, 36ad8), @0x2c
 * the untagged ports and @0x28 the same | 0x18 (36b24, 36b2c). The
 * librtk wrapper (d3448) sends those 72 bytes and the caller's index
 * at @0x48 (d34f8: Init_RG_ELan passes -1), getsockopt 13220, and
 * hands the index back from @0x48. */
void rt_enc_rg_lan(uint8_t *buf, const struct rt_rg_lan *c, int32_t idx)
{
	rt_enc(buf, RT_RG_LAN_ADD);
	rt_put32(buf + 0x00, c->ip_version);
	memcpy(buf + 0x04, c->gmac, 6);
	rt_put32(buf + 0x0c, c->ip);
	rt_put32(buf + 0x10, c->mask);
	memcpy(buf + 0x14, c->ipv6, 16);
	rt_put32(buf + 0x24, c->ipv6_prefix);
	rt_put32(buf + 0x28, c->port_mask);
	rt_put32(buf + 0x2c, c->untag_mask);
	rt_put32(buf + 0x30, c->vlan);
	rt_put32(buf + 0x34, c->vlan_pri_enable);
	rt_put32(buf + 0x38, (uint32_t)c->vlan_pri);
	rt_put32(buf + 0x3c, c->mtu);
	rt_put32(buf + 0x40, c->ivl);
	rt_put32(buf + 0x44, c->replace_subnet);
	rt_put32(buf + RT_RG_LAN_CONF, (uint32_t)idx);
}

void rt_dec_rg_lan(const uint8_t *conf, struct rt_rg_lan *c)
{
	c->ip_version = rt_be32(conf);
	memcpy(c->gmac, conf + 0x04, 6);
	c->ip = rt_be32(conf + 0x0c);
	c->mask = rt_be32(conf + 0x10);
	memcpy(c->ipv6, conf + 0x14, 16);
	c->ipv6_prefix = rt_be32(conf + 0x24);
	c->port_mask = rt_be32(conf + 0x28);
	c->untag_mask = rt_be32(conf + 0x2c);
	c->vlan = rt_be32(conf + 0x30);
	c->vlan_pri_enable = rt_be32(conf + 0x34);
	c->vlan_pri = (int32_t)rt_be32(conf + 0x38);
	c->mtu = rt_be32(conf + 0x3c);
	c->ivl = rt_be32(conf + 0x40);
	c->replace_subnet = rt_be32(conf + 0x44);
}

int32_t rt_dec_rg_lan_idx(const uint8_t *buf)
{
	return (int32_t)rt_be32(buf + RT_RG_LAN_CONF);
}

void rt_enc_rg_intf_find(uint8_t *buf, int32_t idx)
{
	rt_enc(buf, RT_RG_INTF_FIND);
	rt_put32(buf + 0x188, (uint32_t)idx);
}

int32_t rt_dec_rg_intf_idx(const uint8_t *buf)
{
	return (int32_t)rt_be32(buf + 0x188);
}

int rt_dec_rg_intf_is_wan(const uint8_t *buf)
{
	return rt_be32(buf + RT_RG_INTF_IS_WAN) != 0;
}

const char *const rt_wan_type_names[8] = {
	"static", "dhcp", "pppoe", "bridge", "pptp", "l2tp", "dslite", "pppoe-dslite",
};

void rt_dec_rg_wan(const uint8_t *buf, uint32_t *type, uint8_t mac[6])
{
	*type = rt_be32(buf + 0x24);
	memcpy(mac, buf + 0x28, 6);
}

void rt_enc_rg_intf_del(uint8_t *buf, int32_t idx)
{
	rt_enc(buf, RT_RG_INTF_DEL);
	rt_put32(buf, (uint32_t)idx);
}

void rt_enc_rg_cvlan_del(uint8_t *buf, int vid)
{
	rt_enc(buf, RT_RG_CVLAN_DEL);
	rt_put32(buf, (uint32_t)vid);
}

/* gatewayServicePortRegister_add: libmib RTK_RG_gatewayService_add
 * (2IY3 2de18..) fills valid = 1 @0 (sw 36(sp)), the port as a u16 @4
 * (sh 40(sp)) and type 1 @8 (sw 44(sp)); the wrapper (cd348) adds the
 * caller's index word @0xc, which stock leaves uninitialised (odi: 0),
 * getsockopt 13308. */
void rt_enc_rg_gwsvc(uint8_t *buf, unsigned port, uint32_t type)
{
	rt_enc(buf, RT_RG_GWSVC_ADD);
	rt_put32(buf, 1);
	rt_put16(buf + 4, (uint16_t)port);
	rt_put32(buf + 8, type);
}

/* aclFilterAndQos_add: libmib RTK_RG_Control_Packet_Ingress/Egress_ACL_Rule_set
 * (2IY3 2f408, 2d0bc) memset the 416 bytes and fill these fields; the
 * offsets and bits match diag's `rg set acl-filter` handlers (filter
 * bits: ingress_port_mask 0x1 @0x10, ethertype 0x8 @0x34 with its mask
 * @0x124, dmac 0x80 @0x6a with its mask @0x11a, l4 protocol 0x200 tcp
 * 0x400 udp, l4 source range 0x8000 @0xc0, destination range 0x10000
 * @0xc4; high word: ipv4_tagif 0x40 @0x10c, ipv6_tagif 0x80 @0x10e,
 * destination IPv6 0x10 @0xf6; action_type @0x154, qos_actions @0x158,
 * share meter @0x160, acl priority @0x163; acl_weight @0xc). The
 * index stock passes in is 0. */
static uint16_t rt_be16(const uint8_t *p)
{
	return (uint16_t)(p[0] << 8 | p[1]);
}

void rt_enc_rg_acl(uint8_t *buf, const struct rt_rg_acl *a)
{
	rt_enc(buf, RT_RG_ACL_ADD);
	rt_put32(buf + 0x00, a->fields_hi);
	rt_put32(buf + 0x04, a->fields_lo);
	rt_put32(buf + 0x0c, a->weight);
	rt_put32(buf + 0x10, a->port_mask);
	rt_put32(buf + 0x34, a->ethertype);
	memcpy(buf + 0x6a, a->dmac, 6);
	rt_put16(buf + 0xc0, a->sport_lo);
	rt_put16(buf + 0xc2, a->sport_hi);
	rt_put16(buf + 0xc4, a->dport_lo);
	rt_put16(buf + 0xc6, a->dport_hi);
	memcpy(buf + 0xf6, a->dip6, 16);
	rt_put16(buf + 0x10c, a->ipv4_tagif);
	rt_put16(buf + 0x10e, a->ipv6_tagif);
	memcpy(buf + 0x11a, a->dmac_mask, 6);
	rt_put32(buf + 0x124, a->ethertype_mask);
	memcpy(buf + 0x140, a->dip6_mask, 16);
	rt_put32(buf + 0x154, a->action);
	rt_put32(buf + 0x158, a->qos_actions);
	buf[0x160] = a->share_meter;
	buf[0x163] = a->priority;
}

void rt_enc_rg_acl_find(uint8_t *buf, int32_t idx)
{
	rt_enc(buf, RT_RG_ACL_FIND);
	rt_put32(buf + RT_RG_ACL_IDX, (uint32_t)idx);
}

void rt_dec_rg_acl(const uint8_t *buf, struct rt_rg_acl *a)
{
	memset(a, 0, sizeof(*a));
	a->fields_hi = rt_be32(buf + 0x00);
	a->fields_lo = rt_be32(buf + 0x04);
	a->weight = rt_be32(buf + 0x0c);
	a->port_mask = rt_be32(buf + 0x10);
	a->ethertype = rt_be32(buf + 0x34);
	memcpy(a->dmac, buf + 0x6a, 6);
	a->sport_lo = rt_be16(buf + 0xc0);
	a->sport_hi = rt_be16(buf + 0xc2);
	a->dport_lo = rt_be16(buf + 0xc4);
	a->dport_hi = rt_be16(buf + 0xc6);
	memcpy(a->dip6, buf + 0xf6, 16);
	a->ipv4_tagif = rt_be16(buf + 0x10c);
	a->ipv6_tagif = rt_be16(buf + 0x10e);
	memcpy(a->dmac_mask, buf + 0x11a, 6);
	a->ethertype_mask = rt_be32(buf + 0x124);
	memcpy(a->dip6_mask, buf + 0x140, 16);
	a->action = rt_be32(buf + 0x154);
	a->qos_actions = rt_be32(buf + 0x158);
	a->share_meter = buf[0x160];
	a->priority = buf[0x163];
}

int32_t rt_dec_rg_acl_idx(const uint8_t *buf)
{
	return (int32_t)rt_be32(buf + RT_RG_ACL_IDX);
}

void rt_enc_rg_meter(uint8_t *buf, uint32_t idx, uint32_t rate, uint32_t ifg)
{
	rt_enc(buf, RT_RG_METER_SET);
	rt_put32(buf, idx);
	rt_put32(buf + 4, rate);
	rt_put32(buf + 8, ifg);
}

/* vlan_port_set (9961c): buffer sp+32, vid @0 (sw a0 -> 32(sp)), the
 * caller's member and untag words to 56(sp) and 60(sp). */
void rt_enc_vlan_port_word(uint8_t *buf, enum rt_call c, int port)
{
	rt_enc(buf, c);
	rt_put32(buf + 0x34, (uint32_t)port);
}

uint32_t rt_dec_vlan_accept(const uint8_t *buf)
{
	return rt_be32(buf + 0x38);
}

uint32_t rt_dec_vlan_igrflt(const uint8_t *buf)
{
	return rt_be32(buf + 0x2c);
}

/* rtk_acl_ingress_entry_t: diag's `acl add entry index` (4d2180)
 * stores the index as a halfword @0; `acl set rule template entry`
 * (4d4948) a halfword @0x48; `acl set rule port` (4d4818) the port mask
 * @0x84; `acl set action trap-to-cpu` (4d623c) 1 @0x98 and 3 @0xd0,
 * `copy-to-cpu` (4d629c) 1 @0x98, 0 @0xd0 and 1 << cpu port @0xd4;
 * `acl get entry` (4d73a4) reads valid @0xfc. odi only reads entries
 * (rtdrv.h). */
/* What an entry get answers (its field list stays in the kernel). */
void rt_dec_acl(const uint8_t *buf, struct rt_acl_entry *a)
{
	const uint8_t *e = buf + RT_ACL_ENTRY;

	memset(a, 0, sizeof(*a));
	a->index = rt_be16(e);
	a->tmpl = rt_be16(e + 0x48);
	a->ports = rt_be32(e + 0x84);
	a->fwd_en = rt_be32(e + 0x98);
	a->fwd_act = rt_be32(e + 0xd0);
	a->fwd_ports = rt_be32(e + 0xd4);
	a->valid = rt_be32(e + 0xfc);
}

/* igrRuleEntry_get (9c22c) copies the caller's entry in @0x30: the
 * index is all it needs. */
void rt_enc_acl_get(uint8_t *buf, uint32_t index)
{
	rt_enc(buf, RT_ACL_ENTRY_GET);
	rt_put16(buf + RT_ACL_ENTRY, (uint16_t)index);
}

/* igrState_get (9c06c): buffer sp+36, port 384(sp), state 392(sp). */
void rt_enc_acl_state_get(uint8_t *buf, int port)
{
	rt_enc(buf, RT_ACL_STATE_GET);
	rt_put32(buf + 0x15c, (uint32_t)port);
}

uint32_t rt_dec_acl_state(const uint8_t *buf)
{
	return rt_be32(buf + 0x164);
}
