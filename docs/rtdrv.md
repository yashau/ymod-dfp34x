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
wrappers were extracted (601 get, 581 set); the ones the design needs:

| Call | Dir | Opt | Len | Layout (byte offsets) |
|---|---|---|---|---|
| `rtk_gpon_ponStatus_get(&state)` | get | 12519 | 4 | the int itself; O1..O7 |
| `rtk_gpon_alarmStatus_get(type, &st)` | get | 12520 | 8 | type @0, status @4 |
| `rtk_gpon_serialNumber_get(&sn)` | get | 12517 | 8 | 4 vendor characters @0, 4 serial bytes @4 |
| `rtk_gpon_activate(state)`, `rtk_gpon_deActivate()` | set | 12519, 12520 | 4 | the initial state @0 (activate); the [PON stall recovery](ymod-daemon.md#pon-stall-recovery)'s reset |
| `rtk_gpon_flowCounter_get(flow, type, &c)` | get | 12549 | 24 | flow @0 |
| `rtk_ponmac_mode_get(&mode)` | get | 11322 | 100 | mode @0x40 |
| `rtk_ponmac_linkState_get(mode, &sd, &sync)` | get | 11323 | 100 | mode @0x40 (from `rtk_ponmac_mode_get`, as `pondetect` does), sd @0x44, sync @0x48 |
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
| `rtk_rg_softwareSourceAddrLearningLimit_get/set(info, port)` | get 13275, set 13239 | — | 12 | limit (int, -1 none) @0, action @4 (2 drop, the only one RG takes), port @8 (2IY3 `librtk` cf494, c9f9c; the stock `diag` imports both); the get matched `diag` on a 2IY3 (port 0), the set is unverified |
| `rtk_acl_igrRuleEntry_get(&entry)` | get | 10221 | 500 | the entry @0x30: index (u16) @0, template (u16) @0x48, port mask @0x84, forward enable @0x98, action @0xd0 (0 copy, 3 trap), its port mask @0xd4, valid @0xfc; unverified |
| `rtk_acl_igrRuleEntry_add(&entry)` | set 10222 per field, then 10223 | — | 500 | the entry as the get; the field @0x130: type @0 (1 DMAC: the MAC @4, mask @10; 9 ethertype: value @4, mask @8). `odi` makes no raw ACL adds: on the 2IY3 the add answers RT_ERR_FAILED, which shows as EPERM, while RG runs (a stick, 2026-12-18). No stock 2IY3 program but `diag` adds one; `pf_rg.ko`, `libmib` and `omci_app` use RG ACLs, and the one module that adds raw rules (`bdp_00000010.ko`) first puts its field in template 1 (`rtk_acl_template_set`). The kernel, which holds the check, is not in the dumps |
| `rtk_acl_igrRuleEntry_del(idx)` | set | 10224 | 500 | index @0x158; no caller, unverified |
| `rtk_acl_igrState_get(port, &state)` | get | 10223 | 500 | port @0x15c, state @0x164; unverified |
| `rtk_vlan_portAcceptFrameType_get(port, &type)` | get | 12428 | 132 | port @0x34, type @0x38 (0 all); unverified |
| `rtk_vlan_portIgrFilterEnable_get(port, &en)` | get | 12430 | 132 | port @0x34, enable @0x2c; unverified |
| `rtk_vlan_port_set(vid, &member, &untag)` | set | 12425 | 132 | vid @0, member @0x18, untag @0x1c (the get reads them @0x10, @0x14); the debug image's ladder only, unverified |
| `rtk_vlan_vlanFunctionEnable_set(en)` | set | 12433 | 132 | enable @0x2c; the debug image's ladder only, unverified |
| `rtk_switch_maxPktLenByPort_get/set(port, len)` | get, set | 12127 | 656 | port @0x240, len @0x24c |
| `rtk_switch_maxPktLenLinkSpeed_set(speed, len)` | set | 12124 | 656 | @0x248, @0x24c; `diag` says "Not support" on this chip, so `odi` uses `ByPort` |
| `rtk_pon_led_SpecType_set(type)` | set | 13719 | 12 | type @0 |
| `rtk_rg_initParam_get/set` | get | 13218 / 13219 | 156 | [RG init](ymod-management.md#rg-init-and-the-lan-interface) |
| `rtk_rg_lanInterface_add(&conf, &idx)` | get | 13220 | 76 | the 72-byte `conf`, then the index in and out @0x48 ([RG init](ymod-management.md#rg-init-and-the-lan-interface)) |
| `rtk_rg_intfInfo_find(&info, &idx)` | get | 13235 | 396 | index in and out @0x188; a LAN interface's `conf` @0x24 |
| `rtk_rg_interface_del(idx)` | set | 13219 | 4 | the index @0 ([RG init](ymod-management.md#rg-init-and-the-lan-interface)) |
| `rtk_rg_cvlan_get(&info)`, `rtk_rg_cvlan_add(&info)` | get 13239, get 13238 | — | 28 | vid @0, IVL @4, member @8, untag @12, priority enable and priority @16, @20 (2IY3 `librtk` d1dfc, d1f3c); the add only [puts the PON port back](ymod-management.md#rg-init-and-the-lan-interface), unverified |
| `rtk_rg_cvlan_del(vid)` | set | 13222 | 4 | the VID @0 (2IY3 `librtk` cab08); VLAN 4009 only ([RG init](ymod-management.md#rg-init-and-the-lan-interface)); unverified |
| `rtk_rg_aclFilterAndQos_del(idx)` | set | 13227 | 4 | the index @0 (2IY3 `librtk` ca8f8); the debug image's [management ladder](first-flash.md#the-management-ladder) undoes its own rule with it; unverified |
| `rtk_rg_gatewayServicePortRegister_add(&svc, &idx)` | get | 13308 | 16 | valid @0, port (u16) @4, type @8, index out @0xc |
| `rtk_port_adminEnable_get(port, &en)` | get | 11442 | 260 | port @0, enable @0x18 |
| `rtk_port_adminEnable_set(port, en)` | set | 11439 | 260 | port @0, enable @0x18; the [host link drop](ymod-daemon.md#host-link-drop), the host search's port flap |
| `rtk_port_link_get(port, &up)` | get | 11419 | 260 | port @0, link @4 |
| `rtk_port_macForceAbility_get/set(port, &ab)` | get 11450, set 11445 | — | 260 | port @0, the ability words @0xcc; `host.speed`, `duplex`, `flow_control`; unverified (no 2IY3 binary calls them). Reads switch register 0x180 + 4 × port ([below](#the-host-port-force-registers)) |
| `rtk_port_macForceAbilityState_get/set(port, en)` | get 11451, set 11446 | — | 260 | port @0, enable @0x18; unverified. Reads register 0x1b4 + 4 × port: enabled when the word isn't 0 |
| `rtk_gpio_databit_set(pin, value)` | set | 12920 | 20 | pin @0, value @12; the two laser pins ([decision 17](ymod-decisions.md)) |
| `rtk_rg_aclFilterAndQos_add(&rule, &idx)` | get | 13250 | 424 | the 416-byte rule, the index @0x1a0 (`fw/odi/src/rtdrv.h`) |
| `rtk_rg_aclFilterAndQos_find(&rule, &idx)` | get | 13251 | 424 | the index in and out @0x1a0; the rule at it or the next one |
| `rtk_rg_shareMeter_set(idx, rate, ifg)` | set | 13253 | 12 | the three in order; the DHCPv6 control-packet meter |
| `rtusr_reg_address_get(addr, &v)` | get | 12822 | 8 | address @0 (with the `0xbb000000` base), value @4 |
| `rtusr_reg_address_set(addr, v)` | set | 12819 | 8 | address @0, value @4 |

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
call and reads after it. They're the same for every caller, but a call is
only proven when it returns the value `diag` shows for the same thing
([Testing on a stick](ymod-stick-tests.md#testing-on-a-stick)), or when both sticks'
`librtk.so` agree and both sticks' stock binaries make it. `rtdrv.c`'s call
table marks the proven ones; `odi show` prints `[unverified]` after each value
it read through any other call. From the binaries: the four `rtk_l2_*` gets,
`rtk_port_link_get`, `rtk_l2_portLookupMissAction_set`,
`rtk_pon_led_SpecType_set`. Matched against `diag` on a 2IY3 running yMod:
`rtk_gpon_ponStatus_get`, `alarmStatus_get`, `serialNumber_get`,
`rtk_ponmac_transceiver_get`, `rtk_stat_port_get`, `rtk_vlan_portPvid_get`,
`rtk_switch_maxPktLenByPort_get`, `rtk_rg_softwareSourceAddrLearningLimit_get`,
`rtk_rate_stormControlPortEnable_get`, `stormControlMeterIdx_get`,
`shareMeter_get`, `shareMeterMode_get`, `shareMeterBucket_get`,
`rtk_rg_initParam_get` and `rtk_rg_intfInfo_find` (the gets only; the l2
gets matched too). The RG limit
was read on port 0 only, whose port word is 0: its port offset rests on the
wrapper disassembly. Not proven: `rtk_ponmac_mode_get` and `linkState_get`
(only the working-fibre side was read), `rtk_switch_deviceInfo_get` (`diag
debug get version` shows only the chip ID @0x0, not the meter count and
learning maximum `odi` reads), the `macForceAbility` gets (`diag port get
status port 0` agrees, but through another call; `diag register get` on
their registers is the direct check).

### The host port force registers

The 2IY3's `librtk.so` carries its own copy of the RTL9602C DAL and register
table (`rtk_rtl9602c_reg_list`, e7ea0, 24 bytes a register; the field lists
are named symbols). `dal_rtl9602c_port_macForceAbility_get` (473bc) reads
register 186 of it, at offset 0x180 with ports 0–3 a word apart and fields
`FORCE_P_ABLTY_RTL9602C_FIELDS`; `macForceAbilityState_get` (483b8) reads
register 193, at 0x1b4, fields `ABLTY_FORCE_MODE_RTL9602C_FIELDS`, and
reports enabled when the word isn't 0 (the set writes 0xfff or 0). The 2C3's
library has the same two entries. `diag register get <offset>` reads the same
word (`ioal_mem32_read`) and prints `Register 0x180 : 0x00000016`.

| Bits of 0x180 + 4 × port | Field (`rtk_port_macAbility_t` word) |
|---|---|
| 1:0 | speed (0 = 10, 1 = 100, 2 = 1000) |
| 2 | duplex |
| 3 | fiber 1G |
| 4 | link |
| 5 | RX pause |
| 6 | TX pause |
| 7 | N-way |
| 8 | master |
| 9 | N-way fault |
| 10, 11 | LPI 100, LPI 1000 |

On port 0, a speed of 2 reads as 5 (2.5G) when bit 19 of register 0x2d8b8
(`LINE_RATE_2500M`) is set.

The state get reads the whole word, so any force bit makes it 1, also the one
`rtk_port_adminEnable_set` uses: disabling a port clears bit 4 (link) of 0x180
and sets bit 4 of 0x1b4, enabling clears that bit again
(`dal_rtl9602c_port_adminEnable_set`, librtk 46df4: fields 505 and 533). A
port odi daemon has taken down reads as forced.

With every `host.*` `auto`, a 2IY3 running yMod reads port 0 forced, 1000
full, link up: the stock bring-up forces it, and `odi init` never writes it
then. Who does is not traced. The rootfs has no user-space writer: no binary
but `librtk.so` names the mac-force calls, stock `diag` has no command for
them, and `pf_rg.ko` calls only `rtk_rg_phyPortForceAbility_set`, from
OMCI's port auto-negotiation. The DAL's own port init (`dal_rtl9602c_port_init`,
49750) forces only the CPU port (0xfff) and clears the link force on the
others. That leaves the kernel, which the dump doesn't hold: the host SerDes
driver that `/etc/runlansds.sh` sets up through `/proc/lan_sds/lan_sds_cfg`,
or RG's init. So `host.*` `auto` means the state `odi init` found
(`/var/run/odi/host-force`), not "not forced".

Cheap `/proc` interfaces already exposing state (one `open`/`read` each):

| Path | Use |
|---|---|
| `/proc/lan_sds/lan_sds_cfg` | host SerDes mode (read and write) |
| `/proc/lan_sds/dump_eeprom`, `dump_mirror` | the SFP EEPROM/DDM the stick presents to the host, printed to the reader (not the kernel log): an `EEPROM:` line (`EEPROM Mirror(SRAM):` for the mirror), a column header, a blank line, then 32 rows `NNNN  xx … xx` with A0h at 0x000–0x0ff and A2h at 0x100–0x1ff (format from a stick; no stock program reads them). `odi show optics` reads `vendor` and `part` (A0 bytes 20–35, 40–55) from `dump_eeprom`, each row placed by its offset. `/proc/lan_sds/eeprom` returns nothing |
| `/proc/rg/*` (~150 entries) | RG knobs, including broadcast, unknown-DA, unlearned-SA, ARP-request and IPv4-multicast rate limits with port masks |
| `/proc/omci/*` | OMCI driver state (`wanInfo`, `devMode`, `l2`, `veip` …); several print to the kernel log instead of `read()` |
| `/proc/watchdog/{watchdog_flag,kick_wdg_time,wdg_timeout}` | watchdog |
| `/proc/rtl8686gmac/dev_port_mapping` | port → netdev mapping |
| `/proc/fiber_mode`, `/proc/power_flag`, `/proc/internet_flag` | misc flags written at boot |

## Why `diag` is so expensive

Each `diag` call maps 1.7 MB of its own code plus 0.9 MB of `librtk.so`, and
dirties up to 380 KB of writable segments (mostly `librtk.so`'s relocated GOT
and data). Code pages come from a squashfs whose blocks are 256 KiB of LZMA:
each first touch decompresses a whole block. On a stick with about 1 MB free,
2.6 MB of code pushes out the page cache that `omci_app` and the C library live
in, and everything stalls while it's read back. A burst of `diag` calls is
enough to delay OMCI past the OLT's timeouts.

`odi` makes the same calls directly: a static MIPS-I binary of 431,164 bytes
(stripped), no shared libraries, one syscall per value.
