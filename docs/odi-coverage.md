# odi.toml coverage

Every function the DFP-34X-2IY3 and DFP-34X-2C3 have, and how the custom
firmware ([custom-firmware.md](custom-firmware.md)) covers it: an `odi.toml`
key, a key still to add, read-only state for `odi show`, or out of scope with
the reason. The contract is that every function a bridging GPON ONU can use
gets a key; router functions (PPPoE/DHCP client, NAT, DHCP server, DNS relay,
IPv6 RA, firewall, ALG, UPnP, TR-069, VoIP, web UI) stay out.

The list itself is [fw/odi/coverage.tsv](../fw/odi/coverage.tsv), one row per
function and device. `make -C fw/odi test` runs
[fw/odi/tests/coverage.sh](../fw/odi/tests/coverage.sh), which fails when:

- a class-a row names a key the registry (`odi config keys`) doesn't have;
- a registry key has no class-a row (a new key needs its coverage row);
- a class-b row proposes a key the registry already has (implemented: flip
  the row to a);
- a row is malformed or duplicated, a c/d row has no reason, or the generated
  tables in [fw/odi/coverage.md](../fw/odi/coverage.md) are stale
  (`sh fw/odi/tests/coverage.sh fw/odi/odi-host --write-doc` rewrites them).

## Columns and classes

| Column | Meaning |
|---|---|
| `device` | `2iy3`, `2c3` or `both` |
| `source` | where the function was found (below) |
| `id` | the function: option, key, path, call or plugin |
| `class` | **a** an `odi.toml` key covers it; **b** needs a key; **c** read-only state, for `odi show`, SNMP or metrics; **d** out of scope |
| `key` | the key (a, b); `base:value` is a new value of an existing key |
| `type` … `batch` | class b only: the proposed key's type, range, default (= stock behaviour), backend, apply class and implementation batch |
| `note` | what the function does; for class d the reason |

Class d reasons are specific: router-only, hardware the stick lacks (Wi-Fi,
DSL, VoIP, external PHYs, LEDs on the SFP body), EPON-only, TR-069, web UI,
factory test, debug-only, owned by `omci_app`/`pf_rg` (programmed from the
OLT's provisioning, where a static key would be overwritten or break the OMCI
flows), dangerous with no use, or fixed by design.

## Sources

Read from the stock 2IY3 rootfs (`V1.1.4-250620`) and the 2C3 rootfs
(`V1.0-220923`), with the extraction tools of the design work (strings, ELF
symbols, MIPS disassembly of `librtk.so`, `configd`, `boa`, `startup`):

| Source | What was enumerated |
|---|---|
| `omci_app-argv` | every option `omci_app` parses (identical on both sticks), and `runomci.sh` |
| `omci_app-flash`, `-env`, `-proc`, `-script` | every `flash get/set`, `nv`, `/proc` and script `omci_app` and its plugins use |
| `omci_custom_opt.conf`, `omci_mib.cfg` | their entries |
| `feature-plugin` | every `lib/features/internal/*.so` and `lib/modules/features/*.ko`, with the function it registers |
| `module-param` | `modinfo` parameters of every module (only `europa_drv.ko` and two feature modules have any) |
| `igmp_gpon.conf`, `igmpd-argv` | the 2C3's `igmpd` configuration |
| `mib-cs`, `mib-hs`, `mib-rs`, `mib-chain` | `configd`'s key table, walked entry by entry (2IY3: 269 keys, 2C3: 160), and its chain tables |
| `proc` | every `/proc` path in either rootfs, the `/proc/omci` entries `omcidrv.ko` creates, and the live listings |
| `uboot-env` | every U-Boot variable either rootfs reads or writes |
| `boot`, `daemon` | what the stock boot scripts, `startup`, `boa` and the daemons do to the hardware |
| `serdes` | the `LAN_SDS_MODE` values |
| `rtdrv` | every RTDRV sockopt wrapper in `librtk.so` (2IY3: 1,182; 2C3: 1,005) |
| `odi` | what the new firmware adds |

Not enumerable offline: the kernel image is not in the dumps, so the full
`/proc/rg` listing (about 150 entries, about 20 named in user space) and the
rest of the U-Boot environment are one row each, to re-audit from a stick.

## The two sticks

The 2C3's `librtk.so` is the 2IY3's minus the 177 `rtk_rg_*` calls (no RG
engine on the 2C3, `pf_rtk.ko` instead of `pf_rg.ko`); the 1,005 common calls
have the same option numbers and buffer lengths, so `odi`'s RTDRV layer works
on both. `omci_app`'s options and both `omci_*.conf` files are identical. The
2C3's `configd` lacks most router keys and the loop-detection keys, and adds
`SNOOPING_ENABLED` and `RTK_IGMP_*` for its `igmpd`.

What a 2C3 build needs beyond the 2IY3 one:

1. The laser driver: `rtkbosa -c` runs `insert_europa.sh`, which creates
   `/var/config/europa.data` and `rtl8290b.data` with `europacli init flash`
   if missing and loads `europa_drv.ko PON_MODE=1 I2C_PORT=1 INTR_PIN=29
   TXDIS_PIN=13 TXPWR_PIN=0`. The image must keep `europa_drv.ko` (and
   `europacli` for the first-boot generation, or refuse to boot the PON without
   the calibration files) and load it exactly so. The calibration files are
   per stick and must never be rewritten.
2. `pf_rtk.ko` instead of `pf_rg.ko`, no `/proc/rg` writes, no RG init,
   LAN interface or gateway service ports, and storm control without the
   `Init_rg_api` defaults.
3. No `igmpd` (IGMP snooping is dropped with IPTV, see Decisions).
4. Its feature plugin set differs (`bdp_00000100.so`, `rdp_00000004.so` added,
   `me_00001000.so` absent); two OMCI ME plugins (`mib_FHOnu.so`,
   `mib_OMCI_ME_ONU_PRI_KEY_INFO.so`) exist only on the 2IY3.
5. `/proc/lan_sds` has only `lan_sds_cfg` and `lan_sds_debug`: no EEPROM or
   `sfp_app` entries, so `odi show optics`' `vendor` and `part` lines and the
   `sfp_app` write are 2IY3-only until the 2C3's EEPROM path is known.
6. `startup` clears a board GPIO (`diag debug gpio set pin <n> databit 0`) at
   boot; which pin and why must be read before shipping a 2C3 image.
7. About 4 MB more RAM (27.5 MB against 23.3 MB).

## SerDes modes (`LAN_SDS_MODE`)

The two sticks differ in hardware and firmware, so each table below comes from
that stick's own firmware only. Both sticks' `boa` write 1, 3, 4 and 7 to
`/proc/lan_sds/lan_sds_cfg`. The 2IY3's table is its kernel's: the name table
at `0x806b50f0` and the setter at `0x8018d7b8`. No 2C3 kernel has been read.
Neither `librtk.so` has an enum for these values.

**2IY3** (`V1.1.4-250620`):

| Value | odi name | Kernel name | SerDes mode field | MAC | `boa` |
|---|---|---|---|---|---|
| 0 | none | GE/FE PHY | 31: off, by Realtek's convention, so no SFP host links | not touched | stock's boot value |
| 1 | `1000base-x` | Fiber 1G | 4 | not touched | "change to fiber mode", then register `0x021808 = 0x70e0`, which the kernel doesn't write |
| 2 | `sgmii-phy` | SGMII PHY | 2, as the PHY side | not touched | never used |
| 3 | `sgmii-mac` | SGMII MAC | 2 | not touched | "change to sgmii mode"; the stock default |
| 4 | `hisgmii-phy` | HiSGMII PHY | 18, as the PHY side | forced 2500 full | status page **2500 Mbps**; web strings "2.5G(SFP interface force 2500Full)" |
| 5 | `hisgmii-mac` | HiSGMII MAC | 18 | forced 2500 full | never used |
| 6 | `2500base-x` | 2500BaseX | 22 | forced 2500 full | never used |
| 7 | `sgmii-force` | SGMII Force | 2 | forced 1000 full | "change to sgmii force mode"; status page "1000Mbps(10G->1G)", for SFP+ host ports |

4 to 7 also write `0x021808 = 0x71e0`. No mode undoes the MAC force, the 2.5G
line rate or `0x021808` of the one before it; only 7 (forced 1000) clears the
line rate. In a forced mode the port reads up without a host, so only the
SerDes status register `0x021a78` and received frames tell. 2.5G is untested
on real hardware: whether that register reads `0x111` there too, and whether
4 or 6 suits a given host, is unknown.

**2C3** (`V1.0-220923`):

| Value | odi name | Evidence in the 2C3 rootfs |
|---|---|---|
| 0 | none | `configd` default (the hs override normally replaces it); effect unconfirmed |
| 1 | `1000base-x` | `boa`: "change to fiber mode", with the same register write |
| 2 | `sgmii-phy` | none: the 2IY3's name |
| 3 | `sgmii-mac` | `boa`: "change to sgmii mode" |
| 4 | `hisgmii-phy` | `boa` cycles to it, printing "change to sgmii force mode" first, and shows no 2500 speed |
| 5 | `hisgmii-mac` | none: the 2IY3's name |
| 6 | `2500base-x` | none: the 2IY3's name |
| 7 | `sgmii-force` | `boa`: "change to sgmii force mode"; a 2C3 set to 1 was seen running 7 |

The 2C3 `boa` prints no speed, so nothing in its rootfs says which value, if
any, runs the host link at 2.5G; its `diag` does list a 2.5G MAC force
ability. Confidence for 2.5G on the 2C3: low until tested, and that its
values mean what the 2IY3's do is an assumption for 2, 4, 5 and 6.

Stock `boa` also **auto-detects** the host interface on both sticks: every
21 s without a host link it steps through 1, 3, 4 and 7 (writing register
`0x021808 = 0x70e0` with 1), and flaps port 0 when the port says up but the
SerDes does not. That is why a 2C3 set to 1 was seen running 7, and why a
stock stick set to another value drifts away from it when the host doesn't
link. On the 2IY3, stock settles on 1 with a host that auto-negotiates and on
7 with one that doesn't. The new firmware drops `boa`; `host.sds_mode =
"auto"`, the default, is `odi`'s own search ([ymod-daemon.md](ymod-daemon.md)),
which adds 2500BASE-X, remembers the mode and asks for frames in the forced
modes.

A 2.5G host can send more than the ~1.24 Gbit/s GPON upstream, so shape its
upstream on the host. Neither rootfs changes port bandwidth or flow control
when it changes mode, and both keep `OMCI_TM_OPT` (already `omci.tm_option`),
so no mode-specific key is proposed for them. The test procedure is in
[ymod-stick-tests.md](ymod-stick-tests.md#host-serdes-modes-serdes-trial).

## Implementation batches

Sizes: S = under a day, M = a few days, L = a week or more (new daemon
logic or stick verification first). Each batch is independent.

1. **OMCI behaviour options**: done (`omci.wan_qos_queues`,
   `omci.port_remapping`, `omci.fake_ok`, `identity.manufacturer`,
   `omci.feature_options`, `omci.mib_cfg`).
2. **SerDes**: done (modes 1 to 7 by the 2IY3 kernel's names, `auto` as the
   default, `boa`'s register write `0x021808 = 0x70e0` with 1). Left: the
   per-device value table of the 2C3 build.
3. **Port settings**: done (`host.speed`, `host.duplex`,
   `host.flow_control`; the force calls are unverified on a stick).
4. **QoS / rate limits**: dropped (see Decisions).
5. **MAC table / learning**: done (`switch.learning_limit`). On the 2IY3
   RG learns MACs in software: it sets the chip's per-port limit to 0 with
   a copy to the CPU, turns the chip's per-port ageing off, ages its own
   table and flushes it on link down. Writing the chip's limit, ageing or
   flush would desync RG's table, so `odi` uses RG's own call
   (`rtk_rg_softwareSourceAddrLearningLimit_set`, drop beyond the limit;
   RG takes no other action) and offers no ageing or flush key. The OLT's
   MAC bridge profile reaches the same RG calls through `pf_rg.ko`
   (`rtk_rg_softwareIdleTime_set`, `SetMacLimit`, -1 for no limit);
   `switch.enforce_mac_table` (default off) has `odi daemon` re-assert the
   limit, as `switch.enforce_storm_control` does for storm control. RG's
   idle time has no userland call in the stock `librtk`; MAC ageing stays
   RG's and the OLT's.
6. **Multicast / IGMP**: dropped (see Decisions). `odi init` makes stock's
   unknown IPv4 multicast flood writes (no key).
7. **Loop detection**: dropped (see Decisions).
8. **PON / optics / SFP**: dropped (see Decisions); stock's DDM write
   (`/proc/lan_sds/sfp_app`) is made by `odi init`, no key.
9. **System** (M): `system.timezone`. `management.extra_addresses` is done
   (untagged aliases `br0:0`..`3`, under `--confirm`). NTP
   and remote syslog are done: `odi daemon` has its own SNTP client and
   syslog forwarding (`[ntp]`, `[log]`; no BusyBox applets), see
   [monitoring.md](monitoring.md#syslog).
10. **VLAN**: no new values (see Decisions).

## Unknowns that need a stick

| What | Read on a stick |
|---|---|
| `LAN_SDS_MODE` 2, 4, 5, 6 on each stick, and the SerDes status register at 2.5G | the SerDes trial in [ymod-stick-tests.md](ymod-stick-tests.md#host-serdes-modes-serdes-trial), per value: link, speed and AN state on the host, and any kernel message after the write |
| What register `0x021808 = 0x70e0` does with 1000BASE-X | `diag register get 0x021808` in modes 1 and 3 on the stock bank |
| What the 2C3 does with `LAN_SDS_MODE` 0 | `cat /proc/lan_sds/lan_sds_cfg` on a 2C3 whose hs XML lacks the key |
| `OMCI_FAKE_OK` semantics | OMCI log with 0 and 1 |
| The `/proc/rg` names (the rest) | `ls /proc/rg` |
| IPv6 multicast lookup-miss action (type 4; neither stock nor odi writes it) | `diag l2-table get lookup-miss port 0,2` |
| `/proc/lan_sds/sfp_app`, `/proc/power_flag`, `/proc/fastbridge` | the effect of 0 and 1 on DDM, management traffic |
| The 2C3 `startup` GPIO | disassemble `startup` on the 2C3 (offline), then check the pin |
| The rest of the U-Boot environment | `nv getenv` with no argument |

## Decisions

The owner's choices where the stock behaviour and a bridging stick's needs
part ways:

| Topic | Decided | Why |
|---|---|---|
| Loop detection | **dropped** (class d; stock ships `LBD_ENABLE=1`) | the stick has one point-to-point host link, so a loop can only form on the host side, where the host's own STP or loop protection handles it; on a one-port stick it could also shut the only LAN port |
| Multicast / IGMP / MLD snooping | **dropped** (class d) | IPTV is not supported (owner), and on one host port snooping prunes nothing |
| Port rate limits | **dropped** (class d) | shaping belongs at the ISP or the router (owner) |
| VLAN mode transparent (`-iot_vm 0`) | **not offered** (class d) | asymmetric on the 2IY3; auto + router tagging covers it |
| VLAN modes `remote_access`, `special_case` (`-iot_vm 2`, `3`) | **not offered** (class d) | effect unknown and no ISP need shown; `vlan.mode` auto/pvid covers tagging the ISP VLAN |
| `pon.led_spec` | **not offered** (class d); `odi init` makes stock's write with its default, 0 | the chip's PON LED outputs may drive SFP pins such as LOS, so stock's write is kept; no ISP or host needs another value |
| `sfp.eeprom` vendor fields | **not offered** (class d) | vendor fields only matter to a host that whitelists SFP vendors |
| Keys in general | a key only if an internet bridge user needs it: the OLT or ISP requires it, or it manages or recovers the stick (owner) | everything else is class d with a one-line reason |
| NTP, remote syslog, time zone | keys for all three; NTP and syslog live in `odi daemon` (`[ntp]`, `[log]`), no BusyBox applets; the time zone key is still to add (batch 9) | log timestamps and off-stick logs |
| Scheduled reboot (`REBOOT_TIME`) | not offered (class d) | not needed on a bridge |
| Raw `omci_mib.cfg` lines | `omci.mib_cfg`, a list appended to the image's file | power users edit this file on stock |
| IPv6 management | off (class d) | the management plane is IPv4 only |
| SNMP | a read-only SNMPv2c agent with traps in `odi daemon` (`[snmp]`, [monitoring.md](monitoring.md)) | class c state for monitoring systems, as `odi show` reads it |
| Prometheus | `/metrics` in `odi daemon`, plain HTTP, off by default (`[metrics]`, [monitoring.md](monitoring.md#prometheus-metrics)) | the same state for Prometheus, without an exporter on another machine |
| PON stall recovery | in `odi daemon`, off by default until stick-tested (`pon.recovery.*`, [ymod-daemon.md](ymod-daemon.md#pon-stall-recovery)) | a stuck O2..O4 otherwise needs a power cycle |
| `/proc/rg` rate limits (2IY3) | not offered (class d) | they overlap storm control |
| SerDes `auto` | the **default** (owner; replaces "default fixed"); any change to `host.sds_mode` needs `--confirm <time>` | it keeps searching instead of locking out, and starts with the mode that last held a link |
| MAC learning limit re-assert | `switch.enforce_mac_table`, **off** by default, re-asserted by `odi daemon` | `pf_rg.ko` sends the OLT's MAC learning depth to RG; the binaries show it, so no stick test first |
| Evidence | static evidence from each stick's own binaries settles a fact; `[unverified]` stays only where no binary of that stick shows it (real timings, what the live OLT sends, a call no stock binary of that stick issues) | the firmware is all here; stick tests are for what it can't show |
| SerDes names | the 2IY3 kernel's own names for 1 to 7; 0 (SerDes off) is not offered; no aliases for the old neutral names | the kernel says what each mode is; a fixed mode the host doesn't take is what `--confirm` is for |

## Knob catalogue

Mined from `config_default.xml`, `configd`'s key table, `runomci.sh` and the
calls above. v1 = exposed in the first release.

| Knob | Stock key / path | Maps to | Apply | v1 |
|---|---|---|---|---|
| `identity.gpon_sn` | `GPON_SN` | `omci_app -s`, `flash get` | reboot | yes |
| `identity.ploam_password` | `GPON_PLOAM_PASSWD` | `-p`, always 20 hex digits (`omci_app` hex-decodes it) | reboot | yes |
| `identity.loid`, `loid_password` | `LOID`, `LOID_PASSWD` | `-l`, `-w` | reboot | yes |
| `identity.vendor_id` | `PON_VENDOR_ID` | `flash get` | reboot | yes |
| `identity.hw_serial` | `HW_SERIAL_NO` | `flash get` (hsq plugin) | reboot | yes |
| `identity.onu_model` | `GPON_ONU_MODEL` | `flash get` | reboot | yes |
| `identity.hw_version` | `HW_HWVER` | `flash get` | reboot | yes |
| `identity.vendor_product_code` | `OMCI_VENDOR_PRODUCT_CODE` | `flash get` | reboot | yes |
| `identity.mac`, `mac_key` | `ELAN_MAC_ADDR`, `MAC_KEY` | `flash get`; `br0` MAC | reboot + confirm | yes, guarded |
| `omci.olt_mode` | `OMCI_OLT_MODE` | sw version + OMCC tables | reboot | yes |
| `omci.sw_version` | `OMCI_SW_VER1/2` | `flash get` | reboot | yes |
| `omci.omcc_version` | `OMCC_VER` | `flash get` | reboot | yes |
| `omci.tm_option` | `OMCI_TM_OPT` | `flash get` | reboot | yes |
| `omci.custom.*` | `OMCI_CUSTOM_BDP/RDP/MCAST/ME` | `-cb -cr -cmc -cme` | reboot | yes |
| `omci.veip_slot` | `OMCI_VEIP_SLOT_ID` | `-slot_veip` | reboot | yes |
| `omci.mac_filter_mc` | `igmp_gpon.conf` `gponMacFilterMc` | `-pon_mac_filter_mc` | reboot | yes |
| `identity.manufacturer` | `HW_CWMP_MANUFACTURER` | `flash get` (hsq plugin) | reboot | yes |
| `omci.wan_qos_queues` | `OMCI_WAN_QOS_QUEUE_NUM` | `flash get` | reboot | yes |
| `omci.port_remapping` | `PORT_REMAPPING` | `flash get` | reboot | yes |
| `omci.fake_ok` | `OMCI_FAKE_OK` | `flash get` | reboot | yes |
| `omci.feature_options` | `omci_custom_opt.conf` | rendered to `/var/config` | reboot | yes |
| `omci.mib_cfg` | `omci_mib.cfg` | appended to the image's file in `/var/config` | reboot | yes |
| `omci.tr069` | `DUAL_MGMT_MODE` | `-m`, `rtk_tr142.ko` | reboot | no |
| `omci.log`, `log_mask`, `debug` | `OMCI_LOGFILE(_MASK)`, `OMCI_DBGLVL` | `-f`, `-d` | reboot | yes |
| `vlan.mode`, `vid`, `priority` | `VLAN_CFG_TYPE`, `VLAN_MANU_MODE`, `VLAN_MANU_TAG_VID/PRI` | `-iot_*` | reboot | yes |
| `host.sds_mode`, `sds_try_2g5` | `LAN_SDS_MODE`; `auto` replaces stock `boa`'s host search | `/proc/lan_sds/lan_sds_cfg`; `auto`: `odi daemon`'s [search](ymod-daemon.md) | reboot + confirm (`sds_try_2g5`: reboot) | yes |
| `host.speed`, `duplex`, `flow_control` | (`SW_PORT_TBL`) | `rtk_port_macForceAbility_set`, `macForceAbilityState_set` on port 0 | live + confirm | yes |
| `management.address` | `LAN_IP_ADDR`, `LAN_SUBNET` | `br0`; the RG LAN interface | live + confirm | yes |
| `management.vlan` | `LAN_VLAN_ID1` | `br0.<vid>`; the RG LAN interface's VLAN | reboot + confirm | yes |
| `management.extra_addresses` | `LAN_IP_ADDR2`, `LAN_SUBNET2` (`LAN_ENABLE_IP2`) | untagged aliases `br0:0`..`br0:3`; an RG LAN interface each | live + confirm | yes |
| `management.gateway` | — | `br0`'s default route; the DNS fallback | live | yes |
| `management.dns` | — | odi's DNS client, `/etc/resolv.conf` | live | yes |
| `log.ring_kb`, `targets`, `format`, `level`, `hostname` | (`syslogd -C64`) | `odi daemon` | live | yes |
| `ntp.servers`, `interval`, `step_ms` | `NTP_*` (stock never ran it on this image) | `odi daemon` | live | yes |
| `switch.storm_control` | (`Init_rg_api` defaults) | shared meters 13..10, per-port calls | live | yes |
| `switch.enforce_storm_control` | (`rc.local` loop today) | `odi daemon` | live | yes |
| `switch.max_frame` | `MTU` | `rtk_switch_maxPktLenByPort_set` on port 0 (the length every non-PON port shares) and port 2 (the PON's) | live | yes |
| — (fixed) | (`startup`: ip-mcast lookup-miss flood-in-vlan) | `odi init`, `rtk_l2_portLookupMissAction_set` on ports 2 and 0 | boot | fixed |
| `switch.learning_limit` | — (`pf_rg.ko`'s `SetMacLimit` from OMCI) | `rtk_rg_softwareSourceAddrLearningLimit_set` on port 0, drop beyond it | live + confirm | yes |
| `switch.enforce_mac_table` | — (`pf_rg.ko` sends the OLT's learning depth to RG) | `odi daemon` | live | yes |
| — (RG's) | (`BR_AGEING_TIME` is `br0`'s) | MAC ageing and the flush on link down: RG does both in software, with the chip's own off; no key | — | no |
| — (dropped) | — | port rate limits not offered: shaping belongs at the ISP or the router | — | no |
| `rg.*` rate limits | — | `/proc/rg/*` | live | no |
| — (dropped) | `/proc/rg/igmpSnooping`, `mcast_protocol`, 2C3 `igmpd` | not offered: IPTV is not supported, and the stick has one host port | — | no |
| `pon.cdr_reset` | (`pondetect`) | `odi daemon` | live | yes |
| `pon.link_drop.*` | — | `odi daemon`, `rtk_port_adminEnable_set` | live | yes |
| `pon.recovery.*` | — | `odi daemon`, `rtk_gpon_deActivate`, OMCI MIB reset, `rtk_gpon_activate` | live | yes |
| `snmp.*` | — | `odi daemon` | live | yes |
| `metrics.*` | — | `odi daemon` | live | yes |
| — (fixed) | `PON_LED_SPEC` (`startup`: `rtk_pon_led_SpecType_set`) | no key; `odi init` makes stock's write with its default, 0 | boot | fixed |
| — (dropped) | `LBD_*` | not offered: a loop can only form on the host side of the one host link, where the host's STP handles it | — | no |
| `system.hostname` | — | `/proc/sys/kernel/hostname`; syslog's HOSTNAME and `sysName` by default | live | yes |
| `system.watchdog` | (`rc34`) | `/proc/watchdog/watchdog_flag` | reboot | yes |
| `system.trial_timeout`, `trial_omci` | — | the trial guard | reboot | yes |
| `system.safe_mode.boots` | — | [safe mode](odi-cli.md#system-safe-mode) | reboot | yes |
| `ssh.port` | — | dropbear | reboot + confirm | yes |
| `ssh.authorized_keys` | — | dropbear | live + confirm | yes |
| `PON_MODE`, `PON_DETECT_ENABLE`, `FIBER_MODE` | | always GPON, detection off | — | fixed |
| `DEVICE_TYPE` | | always bridge | — | fixed |

Not exposed at all: everything WAN, DHCP, a DNS service (odi only resolves
its own host names), PPP, NAT, firewall, Wi-Fi, VoIP, TR-069 ACS, web users,
EPON.

## Coverage

The generated tables (totals per device and source, every class-b key by
batch, class a by key, classes c and d grouped by reason) are in
[fw/odi/coverage.md](../fw/odi/coverage.md).
