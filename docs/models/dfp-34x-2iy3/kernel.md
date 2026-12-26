# What the kernel proves (2IY3)

How `odi`'s RTDRV calls ([rtdrv.md](../../design/rtdrv.md)) were settled. The
kernel (Linux 2.6.30.9, V1.1.4-250620) dispatches the gets at 80164880, the
sets at 801703f0, and the RG calls at 80179a48 (get) and 8017c6c0 (set). Each
call below was settled by running that code, from the handler down to the
register accesses, on the bytes `odi` builds, after the kernel's own switch and
RG init: direction, option number, length, each offset, and what the value
means. The address is where the handler makes the call. For a set, proven means
the layout and what it writes to the switch. What it then does to a live link
stays a run-time question.

| Call | Kernel | What it showed |
|---|---|---|
| `rtk_ponmac_mode_get` | 80166fa8 | the mode the last `rtk_ponmac_mode_set` gave (806f0eb4); GPON is 0 (80183860) |
| `rtk_ponmac_linkState_get` | 80167004 | in GPON mode sd is no LOS, sync neither LOS nor LOM, from register 0x701008 (801376b4) |
| `rtk_gpon_globalCounter_get` | 80169884 | the type @0 picks the group (8018102c); numbered registers came back in the fields the kernel's own `rtk_gpon_globalCounter_show` (80181228) names |
| `rtk_gpon_tcontCounter_get` | 80169934 | type 2 reads the T-CONT's u64 at 0x706c00 + 8n; 0 and 1 answer 0 |
| `rtk_gpon_flowCounter_get` | 801699dc | types 0..3, flows 0..127 (80180b44); upstream bytes are the u64 at 0x706800 + 8n less 5 a block |
| `rtk_gpon_usFlow_get`, `rtk_gpon_dsFlow_get` | 801823b0, 801825c0 | the driver's flow tables in the order its own listing prints them (8017f8b4, 8017fa94); a flow not set up is 1 |
| `rtk_gpon_rdi_get` | 80181934 | the driver's RDI word |
| `rtk_gpon_dsFecSts_get`, `rtk_gpon_usFecSts_get` | 801806d8, 80180634 | bit 2 of 0x701008 and of 0x705008 |
| `rtk_gpon_berInterval_get` | 8017ef8c | the BER timer's period in ms (80186ad0) |
| `rtk_gpon_rogueSdCnt_get` | 8017e3e8 | two words the interrupt handler counts up (80184918, 80184978); the read leaves them |
| `rtk_ponmac_queue_get` | 80166eb0 | the queue's settings (8013726c); a queue the scheduler lacks is 0x1c |
| `rtk_ponmac_flow2Queue_get` | 80166f04 | the flow's scheduler and queue (80137020) |
| `rtk_port_macForceAbility_get/set` | 80168848, 801739f0 | port 0's ability word at 0x180 (80116a9c, 80116264) |
| `rtk_port_macForceAbilityState_get/set` | 80168898, 80173a5c | 0x1b4: the get is 1 when the word is not 0 (80117750), the set writes 0xfff or 0 (801177b8) |
| `rtk_switch_deviceInfo_get` | 80166a00 | the meter count @0xb4 is 16, the learning maximum @0x160 1088; meter 16 and a limit of 1089 are refused |
| `rtk_rg_aclFilterAndQos_find` | 8017a800 | every rule added comes back byte for byte with its index; librtk d140c |
| `rtk_port_adminEnable_get` | 8016857c | reads back what the set wrote; the SFP host side's admin state, odi daemon's host link drop |
| `rtusr_reg_address_get` | 80168eac | one load from the address @0, into @4 |
| `rtk_rg_portBasedCVlanId_get` | 8017b9e8 | the VID `rtk_rg_portBasedCVlanId_set` gave the port |
| `rtk_vlan_port_get` | 801673a0 | the masks written by RG and by `rtk_vlan_port_set` |
| `rtk_vlan_fid_get` | 801672f4 | the one FID bit of the VLAN entry |
| `rtk_vlan_vlanFunctionEnable_get` | 80167644 | reads back what the set wrote |
| `rtk_rg_cvlan_get` | 8017a374 | what `rtk_rg_cvlan_add` wrote; no such VLAN is 0x100a6 |
| `rtk_l2_addr_get` | 8016c3cc | finds an entry added with each field changed in turn |
| `rtk_rg_stormControl_find` | 8017b52c | two rules added come back in order; past the last, 0x1006b and index -1 |
| `rtk_rg_shareMeter_get` | 8017b58c | reads back what the set wrote |
| `rtk_vlan_portAcceptFrameType_get` | 801675f4 | 2 bits a port at 0x13000; diag (4d7f78) names 0 all, 1 tag only, 2 untag only, 3 priority tag and tag |
| `rtk_vlan_portIgrFilterEnable_get` | 8016769c | reads back what its set wrote |
| `rtk_acl_igrRuleEntry_get` | 80168b20 | an entry added comes back with its index, template, ports, action and valid |
| `rtk_acl_igrState_get` | 80168bc8 | reads back what its set wrote |
| `rtk_ponmac_serdesCdr_reset` | 801729c0 | takes no argument; drops and raises two SerDes reset fields (8013760c) |
| `rtk_stat_port_reset` | 80178a0c | resets that port's counters alone |
| `rtk_rate_shareMeter_set` | 80174ca4 | rate / 8 (bit mode) and ifg land in the meter at the index |
| `rtk_rate_shareMeterMode_set` | 80174d54 | the meter's mode bit, 0 bits, 1 packets |
| `rtk_rate_stormControlPortEnable_set` | 80174bf0 | the port's enable bit of each type 0..6 |
| `rtk_rate_stormControlMeterIdx_set` | 80174bb0 | the port's meter index of each type 0..6 |
| `rtk_switch_maxPktLenByPort_set` | 80172774 | the port's length register |
| `rtk_port_adminEnable_set` | 80173864 | 0 forces the port's link down (0x180, 0x1b4 bit 4), 1 lets it go |
| `rtk_gpon_deActivate` | 801740b0 | takes no argument; stops the GPON state machine (801897e4), state O1 |
| `rtk_gpon_activate` | 80174078 | the state to start from, 0 O1, 1 O7 (80189938) |
| `rtk_rg_softwareSourceAddrLearningLimit_set` | 8017cbdc | limit and action per port; an action other than 2 is refused (0x10007) |
| `rtk_gpio_databit_set` | 80174fa8 | the pin's bit of the GPIO data register (b800330c) |
| `rtusr_reg_address_set` | 80173f30 | one store of @4 to the address @0 |
| `rtk_acl_igrRuleField_add` | 80173c58 | the field @0x130 joins the list of the entry @0x30 |
| `rtk_acl_igrRuleEntry_add` | 80173cac | a DMAC trap in template 0 gives the hardware rule RG's own trap gives |
| `rtk_acl_igrRuleEntry_del` | 80173cf4 | the entry at the index is no longer valid |
| `rtk_vlan_port_set` | 80172c84 | the VLAN entry's member and untag masks |
| `rtk_vlan_portPvid_set` | 80172f9c | the port's PVID; a VID with no VLAN entry is refused (0x10005) |
| `rtk_vlan_vlanFunctionEnable_set` | 80172e6c | the VLAN function's enable bit |
| `rtk_rg_initParam_set` | 80179c8c | the get returns it; the kernel prints word 0's flags and the five VLANs by name (8024ca60..8024cb04) |
| `rtk_rg_lanInterface_add` | 80179cc8 | each field changed in turn changes the MAC, routing, VLAN or MTU tables as named (replace_subnet: none) |
| `rtk_rg_gatewayServicePortRegister_add` | 8017bc20 | type 0 traps the port as a frame's destination, 1 as its source (8020faac) |
| `rtk_rg_aclFilterAndQos_add` | 8017a7a0 | each field changed in turn changes that part of the hardware rule; the higher weight goes first |
| `rtk_rg_shareMeter_set` | 8017cf3c | the switch meter at the index takes the rate and ifg |
| `rtk_rg_interface_del` | 8017c75c | the interface is gone and its VLAN too |
| `rtk_rg_cvlan_add` | 8017a310 | the masks land in the VLAN entry |
| `rtk_rg_cvlan_del` | 8017c808 | the VLAN entry goes; an interface's VLAN is refused (0x1005f) |
| `rtk_rg_aclFilterAndQos_del` | 8017c920 | the rule at the index is gone |
