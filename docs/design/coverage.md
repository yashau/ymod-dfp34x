# odi.toml coverage

Every function the DFP-34X-2IY3 and DFP-34X-2C3 have, and how the custom
firmware ([docs](../README.md)) covers it: an `odi.toml`
key, a key still to add, read-only state for `odi show`, or out of scope with
the reason. The contract is that every function a bridging GPON ONU can use
gets a key; router functions (PPPoE/DHCP client, NAT, DHCP server, DNS relay,
IPv6 RA, firewall, ALG, UPnP, TR-069, VoIP, web UI) stay out.

The list itself is [fw/odi/coverage.tsv](../../fw/odi/coverage.tsv), one row per
function and device. `make -C fw/odi test` runs
[fw/odi/tests/coverage.sh](../../fw/odi/tests/coverage.sh), which fails when:

- a class-a row names a key the registry (`odi config keys`) doesn't have;
- a registry key has no class-a row (a new key needs its coverage row);
- a class-b row proposes a key the registry already has (implemented: flip
  the row to a);
- a row is malformed or duplicated, a c/d row has no reason, or the generated
  tables in [fw/odi/coverage.md](../../fw/odi/coverage.md) are stale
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

One row each: the `/proc/rg` entries no user-space binary names (the 2IY3's
kernel creates 132, tables at 806b6080 and 806b9590), and the rest of the
U-Boot environment, which is not in the dumps, to audit from a stick.

How the two differ: [What differs between models](models.md).

## Implementation batches

Sizes: S = under a day, M = a few days, L = a week or more (new daemon
logic or stick verification first). Each batch is independent.

1. **OMCI behaviour options**: done (`omci.wan_qos_queues`,
   `omci.port_remapping`, `omci.fake_ok`, `identity.manufacturer`,
   `omci.feature_options`, `omci.mib_cfg`).
2. **SerDes**: done (modes 1 to 7 by the 2IY3 kernel's names, `auto` as the
   default, `boa`'s register write `0x021808 = 0x70e0` with 1).
3. **Port settings**: done (`host.speed`, `host.duplex`,
   `host.flow_control`).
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
   On the 2C3 the switch itself learns, ages and flushes, and `odi` sets its
   per-port limit (`rtk_l2_portLimitLearningCnt_set`, drop beyond it).
6. **Multicast / IGMP**: dropped (see Decisions). `odi init` makes stock's
   unknown multicast flood writes (no key).
7. **Loop detection**: dropped (see Decisions).
8. **PON / optics / SFP**: dropped (see Decisions); the 2IY3's stock DDM write
   (`/proc/lan_sds/sfp_app`) is made by `odi init`, no key.
9. **System** (M): `system.timezone`. `management.extra_addresses` is done
   (untagged aliases `br0:0`..`3`, under `--confirm`). NTP
   and remote syslog are done: `odi daemon` has its own SNTP client and
   syslog forwarding (`[ntp]`, `[log]`; no BusyBox applets), see
   [monitoring.md](../monitoring.md#syslog).
10. **VLAN**: no new values (see Decisions).

## Unknowns that need a stick

| What | Read on a stick |
|---|---|
| `LAN_SDS_MODE` 2, 4, 5, 6, and the SerDes status register at 2.5G | the SerDes trial in [stick-tests.md](../models/dfp-34x-2iy3/stick-tests.md#host-serdes-modes-serdes-trial), per value: link, speed and AN state on the host, and any kernel message after the write |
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
| SNMP | a read-only SNMPv2c agent with traps in `odi daemon` (`[snmp]`, [monitoring.md](../monitoring.md)) | class c state for monitoring systems, as `odi show` reads it |
| Prometheus | `/metrics` in `odi daemon`, plain HTTP, off by default (`[metrics]`, [monitoring.md](../monitoring.md#prometheus-metrics)) | the same state for Prometheus, without an exporter on another machine |
| PON stall recovery | in `odi daemon`, off by default until stick-tested (`pon.recovery.*`, [daemon.md](daemon.md#pon-stall-recovery)) | a stuck O2..O4 otherwise needs a power cycle |
| `/proc/rg` rate limits (2IY3) | not offered (class d) | they overlap storm control |
| SerDes `auto` | the **default** (owner; replaces "default fixed"); any change to `host.sds_mode` needs `--confirm <time>` | it keeps searching instead of locking out, and starts with the mode that last held a link |
| MAC learning limit re-assert | `switch.enforce_mac_table`, **off** by default, re-asserted by `odi daemon` | the OMCI platform module (`pf_rg.ko`, `pf_rtk.ko`) sets the OLT's MAC learning depth; the binaries show it, so no stick test first |
| Evidence | static evidence from each stick's own binaries settles a fact; the kernel image counts; a stick test is for what none shows (real timings, what the live OLT sends) | the firmware is all here; stick tests are for what it can't show |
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
| `host.sds_mode`, `sds_try_2g5` | `LAN_SDS_MODE`; `auto` replaces stock `boa`'s host search | `/proc/lan_sds/lan_sds_cfg`; `auto`: `odi daemon`'s [search](daemon.md) | reboot + confirm (`sds_try_2g5`: reboot) | yes |
| `host.speed`, `duplex`, `flow_control` | (`SW_PORT_TBL`) | `rtk_port_macForceAbility_set`, `macForceAbilityState_set` on port 0 | live + confirm | yes |
| `management.address` | `LAN_IP_ADDR`, `LAN_SUBNET` | `br0`; 2IY3: the RG LAN interface, 2C3: an ARP rule | live + confirm | yes |
| `management.vlan` | `LAN_VLAN_ID1` | `br0.<vid>`; the VLAN of the RG LAN interface or the ARP rule | reboot + confirm | yes |
| `management.extra_addresses` | `LAN_IP_ADDR2`, `LAN_SUBNET2` (`LAN_ENABLE_IP2`) | untagged aliases `br0:0`..`br0:3`; an RG LAN interface or an ARP rule each | live + confirm | yes |
| `management.gateway` | — | `br0`'s default route; the DNS fallback | live | yes |
| `management.dns` | — | odi's DNS client, `/etc/resolv.conf` | live | yes |
| `log.ring_kb`, `targets`, `format`, `level`, `hostname` | (`syslogd -C64`) | `odi daemon` | live | yes |
| `ntp.servers`, `interval`, `step_ms` | `NTP_*` (stock never ran it on this image) | `odi daemon` | live | yes |
| `switch.storm_control` | (`Init_rg_api` defaults) | shared meters 13..10, per-port calls | live | yes |
| `switch.enforce_storm_control` | — | `odi daemon` | live | yes |
| `switch.max_frame` | `MTU` | `rtk_switch_maxPktLenByPort_set` on port 0 (the length every non-PON port shares) and port 2 (the PON's) | live | yes |
| — (fixed) | (`startup`: ip-mcast lookup-miss flood-in-vlan) | `odi init`, `rtk_l2_portLookupMissAction_set`: 2IY3 ports 2 and 0, 2C3 port 2, IPv6 too | boot | fixed |
| `switch.learning_limit` | — (`pf_rg.ko`'s `SetMacLimit` from OMCI) | 2IY3 `rtk_rg_softwareSourceAddrLearningLimit_set`, 2C3 `rtk_l2_portLimitLearningCnt_set`, on port 0, drop beyond it | live + confirm | yes |
| `switch.enforce_mac_table` | — (the OMCI platform module sets the OLT's learning depth) | `odi daemon` | live | yes |
| — (RG's) | (`BR_AGEING_TIME` is `br0`'s) | MAC ageing and the flush on link down: 2IY3: RG does both in software, with the chip's own off; 2C3: the switch; no key | — | no |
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
| `system.safe_mode.boots` | — | [safe mode](../odi-cli.md#system-safe-mode) | reboot | yes |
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
[fw/odi/coverage.md](../../fw/odi/coverage.md).
