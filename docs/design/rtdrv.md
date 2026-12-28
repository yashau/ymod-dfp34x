# How the userland reaches the hardware

There is no `/dev` node for the switch SDK (only `/dev/omcidrv` and
`/dev/rtk_tr142`). Every `rtk_*` call in `librtk.so` is the same stub: open a
raw socket, pass a fixed-size struct through `getsockopt` or `setsockopt` on
level `IPPROTO_IP`, close the socket. The kernel side is a netfilter sockopt
handler (the Realtek "RTDRV" interface). Example, `rtk_vlan_portPvid_set(port,
pvid)`:

```
socket(AF_INET, SOCK_RAW, IPPROTO_RAW)        ; 2, 3, 255
setsockopt(fd, 0, 12438, &buf, 132)            ; buf+0x34 = port, buf+0x44 = pvid
close(fd)
```

So `odi` can make the same calls with a few lines of C and no Realtek library:
no 1 MB shared library mapped, no fork, no exec. Get and set use separate
option-number spaces (the same number can mean different calls). All 1,182
wrappers of the 2IY3's library were extracted (601 get, 581 set); the numbers
and lengths are the same on the [other stick
read](models.md#the-2c3-against-the-2iy3); the ones the design needs:

| Call | Dir | Opt | Len | Layout (byte offsets) |
|---|---|---|---|---|
| `rtk_gpon_ponStatus_get(&state)` | get | 12519 | 4 | the int itself; O1..O7 |
| `rtk_gpon_alarmStatus_get(type, &st)` | get | 12520 | 8 | type @0, status @4 |
| `rtk_gpon_serialNumber_get(&sn)` | get | 12517 | 8 | 4 vendor characters @0, 4 serial bytes @4 |
| `rtk_gpon_activate(state)`, `rtk_gpon_deActivate()` | set | 12519, 12520 | 4 | the initial state @0 (activate); the [PON stall recovery](daemon.md#pon-stall-recovery)'s reset |
| `rtk_gpon_globalCounter_get(type, &c)` | get | 12545 | 52 | type @0 (the group), 48 bytes @4; [clears](#gpon-counters) |
| `rtk_gpon_flowCounter_get(flow, type, &c)` | get | 12549 | 24 | flow @0, type @4 (0 downstream GEM, 1 downstream Ethernet, 2 upstream GEM, 3 upstream Ethernet), 16 bytes @8: two words, but type 2 has its byte count as a u64 @0x10; [clears](#gpon-counters) |
| `rtk_gpon_tcontCounter_get(tcont, type, &c)` | get | 12547 | 16 | T-CONT @0, type @4 (2, idle bytes; 0 and 1 are always 0), u64 @8; [clears](#gpon-counters) |
| `rtk_gpon_usFlow_get(flow, &f)` | get | 12524 | 20 | flow @0, GEM port @4, type @8 (0 OMCI, 1 ETH, 2 TDM), T-CONT @0xc, channel (one byte) @0x10; 1 for a flow not set up |
| `rtk_gpon_dsFlow_get(flow, &f)` | get | 12523 | 20 | flow @0, GEM port @4, type @8, multicast @0xc, AES @0x10; 1 for a flow not set up |
| `rtk_gpon_rdi_get(&on)` | get | 12531 | 4 | the int itself |
| `rtk_gpon_dsFecSts_get(&on)`, `rtk_gpon_usFecSts_get(&on)` | get | 12536, 12557 | 4 | the int itself: bit 2 of `0x701008`, `0x705008` |
| `rtk_gpon_berInterval_get(&ms)` | get | 12556 | 4 | the BER timer's period in ms (1000 by default) |
| `rtk_gpon_rogueSdCnt_get(&c)` | get | 12559 | 8 | too long @0, mismatch @4 |
| `rtk_ponmac_flow2Queue_get(flow, &q)` | get | 11320 | 100 | flow @0x1c, scheduler @0, queue @4 |
| `rtk_ponmac_queue_get(&q, &cfg)` | get | 11319 | 100 | scheduler @0, queue @4; CIR @8, PIR @0xc (8 kbit/s), type @0x10 (0 WFQ, 1 strict), weight @0x14 |
| `rtk_ponmac_mode_get(&mode)` | get | 11322 | 100 | mode @0x40 |
| `rtk_ponmac_linkState_get(mode, &sd, &sync)` | get | 11323 | 100 | mode @0x40 (from `rtk_ponmac_mode_get`, as `pondetect` does), sd @0x44, sync @0x48. In GPON mode from `GPON_GTC_DS_INTR_STS` (`0x701008`): sd = no LOS, sync = neither LOS nor LOM |
| `rtk_ponmac_serdesCdr_reset()` | set | 11325 | 100 | none |
| `rtk_ponmac_transceiver_get(type, &data)` | get | 11321 | 100 | type @0x24, 24 raw bytes @0x28 |
| `rtk_stat_port_get(port, idx, &u64)` | get | 11822 | 376 | port @0, counter index @0x20, value @0x10 (big-endian u64) |
| `rtk_stat_port_reset(port)` | set | 11821 | 376 | port @0 |
| `rtk_switch_deviceInfo_get(&info)` | get | 12119 | 656 | shared meter count @0xb4 (stock uses the last meter, count − 1) |
| `rtk_rate_shareMeter_get/set(idx, rate, ifg)` | get, set | 12729 | 64 | rate @4, ifg @8, idx @0x1c |
| `rtk_rate_shareMeterMode_get/set(idx, mode)` | get, set | 12732 | 64 | idx @0x1c, mode @0x34 (0 = bit, 1 = packet) |
| `rtk_rate_shareMeterBucket_get(idx, &bucket)` | get | 12730 | 64 | idx @0x1c, bucket @0x2c; `odi probe`'s meter blocks and `rg-meter` lines |
| `rtk_rate_stormControlEnable_get/set(&en)` | get, set | 12727 | 64 | one byte per storm type @0x20..0x26, the global enable; stock read-modify-writes bytes 0, 1 and 3. A no-op on the RTL9602C (the SDK's dal sets nothing, RG never calls it): `odi` doesn't call it |
| `rtk_rate_stormControlPortEnable_get/set(port, type, en)` | get, set | 12726 | 64 | port @0, enable @0xc, type @0x18 |
| `rtk_rate_stormControlMeterIdx_get/set(port, type, idx)` | get, set | 12725 | 64 | port @0, type @0x18, idx @0x1c |
| `rtk_rate_portIgrBandwidthCtrlRate_set(port, rate)` | set | 12718 | 64 | port @0, rate @4 |
| `rtk_rate_portEgrBandwidthCtrlRate_set(port, rate)` | set | 12720 | 64 | port @0, rate @4 |
| `rtk_vlan_portPvid_get(port, &pvid)` | get | 12434 | 132 | port @0x34, pvid @0x44 |
| `rtk_vlan_portPvid_set(port, pvid)` | set | 12438 | 132 | port @0x34, pvid @0x44 |
| `rtk_l2_portLookupMissAction_set(port, type, action)` | set | 10832 | 516 | port @0x34, type @0x3c, action @0x40 |
| `rtk_l2_aging_get(&time)` | get | 10830 | 516 | time @0x38, in 0.1 s on both sticks (the 2C3's `pf_rtk.ko` passes OMCI's seconds times 10); `odi probe` only, see below |
| `rtk_l2_portLimitLearningCnt_get(port, &count)` | get | 10828 | 516 | port @0x34, count @0x2c; the chip maximum means no limit; `odi probe` only |
| `rtk_l2_portLimitLearningCntAction_get(port, &action)` | get | 10829 | 516 | port @0x34, action @0x30 (0 forward, 1 drop, 2 trap, 3 copy); `odi probe` only |
| `rtk_l2_flushLinkDownPortAddrEnable_get(&en)` | get | 10819 | 516 | enable @0; `odi probe` only |
| `rtk_rg_softwareSourceAddrLearningLimit_get/set(info, port)` | get 13275, set 13239 | — | 12 | limit (int, -1 none) @0, action @4 (2 drop, the only one RG takes), port @8 (2IY3 `librtk` cf494, c9f9c) |
| `rtk_acl_igrRuleEntry_get(&entry)` | get | 10221 | 500 | the entry @0x30: index (u16) @0, template (u16) @0x48, port mask @0x84, forward enable @0x98, action @0xd0 (0 copy, 3 trap), its port mask @0xd4, valid @0xfc |
| `rtk_acl_igrRuleEntry_add(&entry)` | set 10222 per field, then 10223 | — | 500 | the entry as the get; the field @0x130: type @0 (1 DMAC: the MAC @4, mask @10; 9 ethertype: value @4, mask @8). `odi` makes no raw ACL adds: RG owns the table. The entry's template must hold the field's type, or the add answers RT_ERR_FAILED, which shows as EPERM. After RG's init template 0 holds types 1–8, 10 and 11, template 1 holds 9, 12 and 14–19, template 2 holds 20: an ethertype rule in template 0 is refused, a DMAC rule taken |
| `rtk_acl_igrRuleEntry_del(idx)` | set | 10224 | 500 | index @0x158; no caller |
| `rtk_acl_template_get/set(&tmpl)` | get 10219, set 10220 | — | 500 | index @0, its 8 field types @4; 0..6 can be set; 2C3 only |
| `rtk_acl_fieldSelect_get/set(&sel)` | get 10220, set 10221 | — | 500 | index (0..15) @0x24, mode @0x28 (0 the chip's default, 1 the frame from its DMAC on), offset @0x2c; 2C3 only |
| `rtk_l2_lookupMissFloodPortMask_get(type, &ports)` | get | 10834 | 516 | type @0x3c (1 unicast, 2 broadcast), ports @0x44; 2C3's `odi probe` only |
| `rtk_acl_igrState_get(port, &state)` | get | 10223 | 500 | port @0x15c, state @0x164 |
| `rtk_vlan_portAcceptFrameType_get(port, &type)` | get | 12428 | 132 | port @0x34, type @0x38 (0 all, 1 tagged only, 2 untagged only, 3 priority-tagged and tagged) |
| `rtk_vlan_portIgrFilterEnable_get(port, &en)` | get | 12430 | 132 | port @0x34, enable @0x2c |
| `rtk_vlan_port_set(vid, &member, &untag)` | set | 12425 | 132 | vid @0, member @0x18, untag @0x1c (the get reads them @0x10, @0x14); the debug image's ladder only |
| `rtk_vlan_vlanFunctionEnable_set(en)` | set | 12433 | 132 | enable @0x2c; the debug image's ladder only |
| `rtk_switch_maxPktLenByPort_get/set(port, len)` | get, set | 12127 | 656 | port @0x240, len @0x24c |
| `rtk_switch_maxPktLenLinkSpeed_set(speed, len)` | set | 12124 | 656 | @0x248, @0x24c; `diag` says "Not support" on this chip, so `odi` uses `ByPort` |
| `rtk_pon_led_SpecType_set(type)` | set | 13719 | 12 | type @0 |
| `rtk_rg_initParam_get/set` | get | 13218 / 13219 | 156 | [RG init](../models/dfp-34x-2iy3/management.md#rg-init-and-the-lan-interface) |
| `rtk_rg_lanInterface_add(&conf, &idx)` | get | 13220 | 76 | the 72-byte `conf`, then the index in and out @0x48 ([RG init](../models/dfp-34x-2iy3/management.md#rg-init-and-the-lan-interface)) |
| `rtk_rg_intfInfo_find(&info, &idx)` | get | 13235 | 396 | index in and out @0x188; a LAN interface's `conf` @0x24 |
| `rtk_rg_interface_del(idx)` | set | 13219 | 4 | the index @0 ([RG init](../models/dfp-34x-2iy3/management.md#rg-init-and-the-lan-interface)) |
| `rtk_rg_cvlan_get(&info)`, `rtk_rg_cvlan_add(&info)` | get 13239, get 13238 | — | 28 | vid @0, IVL @4, member @8, untag @12, priority enable and priority @16, @20 (2IY3 `librtk` d1dfc, d1f3c); the add only [puts the PON port back](../models/dfp-34x-2iy3/management.md#rg-init-and-the-lan-interface) |
| `rtk_rg_cvlan_del(vid)` | set | 13222 | 4 | the VID @0 (2IY3 `librtk` cab08); VLAN 4009 only ([RG init](../models/dfp-34x-2iy3/management.md#rg-init-and-the-lan-interface)) |
| `rtk_rg_aclFilterAndQos_del(idx)` | set | 13227 | 4 | the index @0 (2IY3 `librtk` ca8f8); the debug image's [management ladder](../models/dfp-34x-2iy3/first-flash.md#the-management-ladder) undoes its own rule with it |
| `rtk_rg_gatewayServicePortRegister_add(&svc, &idx)` | get | 13308 | 16 | valid @0, port (u16) @4, type @8, index out @0xc |
| `rtk_port_adminEnable_get(port, &en)` | get | 11442 | 260 | port @0, enable @0x18 |
| `rtk_port_adminEnable_set(port, en)` | set | 11439 | 260 | port @0, enable @0x18; the [host link drop](daemon.md#host-link-drop), the host search's port flap |
| `rtk_port_link_get(port, &up)` | get | 11419 | 260 | port @0, link @4 |
| `rtk_port_macForceAbility_get/set(port, &ab)` | get 11450, set 11445 | — | 260 | port @0, the ability words @0xcc; `host.speed`, `duplex`, `flow_control`. Reads switch register 0x180 + 4 × port ([2IY3](../models/dfp-34x-2iy3/serdes.md#the-host-port-force-registers)) |
| `rtk_port_macForceAbilityState_get/set(port, en)` | get 11451, set 11446 | — | 260 | port @0, enable @0x18. Reads register 0x1b4 + 4 × port: enabled when the word isn't 0 |
| `rtk_gpio_databit_set(pin, value)` | set | 12920 | 20 | pin @0, value @12; the two laser pins ([decision 17](decisions.md)) |
| `rtk_rg_aclFilterAndQos_add(&rule, &idx)` | get | 13250 | 424 | the 416-byte rule, the index @0x1a0 (`fw/odi/src/dp_rg_calls.h`) |
| `rtk_rg_aclFilterAndQos_find(&rule, &idx)` | get | 13251 | 424 | the index in and out @0x1a0; the rule at it or the next one |
| `rtk_rg_shareMeter_set(idx, rate, ifg)` | set | 13253 | 12 | the three in order; the DHCPv6 control-packet meter |
| `rtusr_reg_address_get(addr, &v)` | get | 12822 | 8 | address @0 (with the `0xbb000000` base), value @4 |
| `rtusr_reg_address_set(addr, v)` | set | 12819 | 8 | address @0, value @4 |

Ports on the switch: 0 = LAN (the SFP host side), 2 = PON, 3 = CPU. The CPU
sees port 0 as `eth0` (the 2C3), or as `eth0.2` once it's mapped through
`dev_port_mapping` (the 2IY3).

Enumerations read from `diag`'s parser:

- Storm-control type: 0 unknown unicast, 1 unknown multicast, 2 multicast,
  3 broadcast, 4 DHCP, 5 ARP, 6 IGMP/MLD.
- Transceiver data type: 0 vendor name, 1 part number, 2 temperature,
  3 voltage, 4 bias current, 5 TX power, 6 RX power. Vendor and part are
  the optics' own (`DFP-34X-2C2` on a 2IY3), not what the host reads:
  `odi show optics` has them as `optics-vendor` and `optics-part`. The 24 bytes are raw
  SFF-8472 words (`_get_data_by_type`, 2IY3 `librtk` 3c780, turns the first
  two bytes into °C, V, mA, dBm). It prints a **made-up temperature**: it
  decodes the module's word, then (3ca54..3cafc) replaces anything below
  20 °C or from 50 °C up by a band's base plus `rand()`/`RAND_MAX`
  (64–65 °C shows as 52.x, 3d394 and the constant at d53c0); 20–49 °C
  print as read. `odi` prints the module's reading, so above 50 °C it reads
  higher than `diag`. Bias is the word × 2 µA in both.
- Port counter index 0–68: `ifInOctets`, `ifInUcastPkts`, `ifInMulticastPkts`,
  `ifInBroadcastPkts`, `ifInDiscards`, `ifOutOctets`, `ifOutDiscards`,
  `ifOutUcastPkts`, `ifOutMulticastPkts`, `ifOutBroadcastPkts`,
  `dot1dPortDelayExceedDiscards`, `dot1dTpPortInDiscards`, … in the order of
  `diag`'s `diagStr_mibName` table. The chip keeps 46 of them: librtk's
  `dal_rtl9602c_stat_port_get` answers 1, `RT_ERR_INPUT`, for indices 4, 10,
  12, 15–17, 23, 27–31, 36–42, 54–56 and 58 (no `ifInDiscards`, FCS,
  too-long, undersize or oversize counters). `odi show counters` lists only
  the rest; its short list shows `dot1dTpPortInDiscards`,
  `etherStatsCRCAlignErrors` and `etherStatsRx{Undersize,Oversize}Pkts` for
  those.

The offsets come from tracing which stack slots each wrapper fills before the
call and reads after it. A call is proven for a model when one of these settles
it (the 2IY3's proofs):

- its own kernel's code shows the layout and what the value means
  ([kernel.md](../models/dfp-34x-2iy3/kernel.md#what-the-kernel-proves-2iy3));
- `odi probe` on the stick returned what `diag` shows for the same thing
  ([Testing on a stick](stick-tests.md#testing-on-a-stick)):
  `rtk_gpon_ponStatus_get`, `alarmStatus_get`, `serialNumber_get`,
  `rtk_ponmac_transceiver_get`, `rtk_stat_port_get`, `rtk_vlan_portPvid_get`,
  `rtk_switch_maxPktLenByPort_get`,
  `rtk_rg_softwareSourceAddrLearningLimit_get` (port 0),
  `rtk_rate_stormControlPortEnable_get`, `stormControlMeterIdx_get`,
  `shareMeter_get`, `shareMeterMode_get`, `shareMeterBucket_get`,
  `rtk_rg_initParam_get` and `rtk_rg_intfInfo_find`;
- both sticks' `librtk.so` agree and both sticks' stock binaries make it: the
  four `rtk_l2_*` gets, `rtk_port_link_get`,
  `rtk_l2_portLookupMissAction_set`, `rtk_pon_led_SpecType_set`.

Every call in `rtdrv.c`'s table, and every `rtk_rg_*` one in
`dp_rg_calls.c`'s, is proven for the 2IY3 by one of these; every `rtk_*` one in
`dp_rtk_calls.c`'s for the 2C3, from its library and kernel.

`odi` tags the values of the GPON counter, flow, queue, FEC, RDI and BER gets
`[unverified]`: no stick's reading of them has been held against another source. Of the
counters, `us-omci` has been read on a 2IY3 in service: as many OMCI messages processed
as sent. The options, lengths and layouts are the same on the 2C3 (`librtk.so` and
kernel).

## GPON counters

Reading one clears it. All three counter gets end in registers that the MAC
clears on read (2IY3 kernel):

- device init zeroes every flow, T-CONT, downstream and GEM counter by reading
  it and dropping the value (8018a530..8018a670);
- the driver's BER timer compares each reading with limit × period, never with
  the reading before (80186ad0);
- two upstream counters share a register, and the driver keeps the half it was
  not asked for and adds the next reading to it (8018715c..8018729c).

`rtk_gpon_globalCounter_get` also writes 0 to the driver's own words of the
group: PLOAMs processed and unknown, OMCI processed. The OMCI byte and frame
counts are switch registers (`0x0329b8`..`0x0329cc`) that init does not touch;
whether they clear is not proven, so `odi` treats them as clearing.

The driver `kmalloc`s those words (801836c4) and zeroes them at its init and
at activation, all but the three of `us-omci`: they start from what was in
that memory, and stock's `diag` prints that too. The 2C3's kernel does the
same (8017ecec..8017ed10). `odi init` clears them with one get of the group
right after the OMCI module is loaded, before `omci_app` starts.

Who else counts from them:

| Counters | Reader |
|---|---|
| `ds-phy`: BIP blocks and bits, uncorrected codewords | the driver's BER timer: the REI PLOAM to the OLT, SF and SD, RDI |
| `ds-phy`, whole | `pf_rg.ko` `pf_rtl96xx_GetDsFecStat`, the OLT's FEC history |
| per-flow GEM blocks and bytes | `pf_rg.ko` `GetDsFlowStat`, `GetUsFlowStat`, the OLT's GEM port history |

`odi` reads these only with `--clear`; nothing else holds the same counts. The
other groups, the per-flow Ethernet frames and the T-CONT idle bytes have no
other reader on yMod.

The other GPON gets change nothing: they return the driver's own words, status
registers `0x701008` and `0x705008` (the latched bits are in other registers),
or configuration registers.

**EqD**: no `rtk_*` call returns it. The driver writes it with
`rtk_gpon_eqd_set` (8013d318) to `0x705044`: whole 155,520-bit upstream frames
in bits 24–26, the rest in bits 0–17, with the fixed delay of `0x705040`
(bits 7–15) and the manual offset added. `odi show pon` reads both registers
and takes the fixed delay off. `rtk_gpon_eqdOffset_get` (12553) is only the
manual offset.

**TX too long and TX mismatch** (alarm types 6 and 7): for a burst that does not match
the grant the upstream interrupt adds to `rtk_gpon_rogueSdCnt_get`'s count, raises the
alarm and switches the laser off until the next activation (80184818), but
only while that interrupt's bit in the mask at `0x705004` is on: bit 8 too long, bit 9
mismatch. Nothing in the driver sets these two bits (activation sets three others,
80189a4c..80189a70), nor do its "all off" calls clear them: they write the downstream
mask (8013d8d4). So they are as the MAC's reset leaves them.

`rtk_gpon_deActivate` on an active PON raises both alarms as well, burst or none
(8017d63c..8017d688), and nothing lowers them but the driver's init
(8018a344..8018a360), when the OMCI module loads. The counts it leaves alone. So `odi`
takes a count above 0 as the alarm, and a 0 as none only with the bit on. It writes
neither. The 2C3's kernel has the same code.

**SF and SD thresholds**: the driver has a set (`rtk_gponapp_signal_parameter_set`),
no get.

Cheap `/proc` interfaces already exposing state (one `open`/`read` each):

| Path | Use |
|---|---|
| `/proc/lan_sds/lan_sds_cfg` | host SerDes mode (read and write) |
| `/proc/lan_sds/dump_eeprom`, `dump_mirror` | 2IY3: the SFP EEPROM/DDM the stick presents to the host, printed to the reader (not the kernel log): an `EEPROM:` line (`EEPROM Mirror(SRAM):` for the mirror), a column header, a blank line, then 32 rows `NNNN  xx … xx` with A0h at 0x000–0x0ff and A2h at 0x100–0x1ff (format from a stick; no stock program reads them). `odi show optics` reads `vendor` and `part` (A0 bytes 20–35, 40–55) from `dump_eeprom`, each row placed by its offset. `/proc/lan_sds/eeprom` returns nothing |
| `/proc/rg/*` (132 entries) | 2IY3: RG knobs, including broadcast, unknown-DA, unlearned-SA, ARP-request and IPv4-multicast rate limits with port masks |
| `/proc/omci/*` | OMCI driver state (`wanInfo`, `devMode`, `l2`, `veip` …); several print to the kernel log instead of `read()` |
| `/proc/watchdog/{watchdog_flag,kick_wdg_time,wdg_timeout}` | watchdog |
| `/proc/rtl8686gmac/dev_port_mapping` | port → netdev mapping |
| `/proc/fiber_mode`, `/proc/internet_flag` | misc flags written at boot |
| `/proc/power_flag` | LEDs only (2IY3 kernel 80007efc): 2 and 3 are the firmware upgrade's; 0 at boot |

## Why `diag` is so expensive

On the 2IY3 each `diag` call maps 1.7 MB of its own code plus 0.9 MB of
`librtk.so`, and dirties up to 380 KB of writable segments (mostly
`librtk.so`'s relocated GOT and data). Code pages come from a squashfs whose
blocks are 256 KiB of LZMA: each first touch decompresses a whole block. On a
stick with about 1 MB free, 2.6 MB of code pushes out the page cache that
`omci_app` and the C library live in, and everything stalls while it's read
back. A burst of `diag` calls is enough to delay OMCI past the OLT's timeouts.

`odi` makes the same calls directly: a static MIPS-I binary of 520 to
532 KB (stripped), no shared libraries, one syscall per value.
