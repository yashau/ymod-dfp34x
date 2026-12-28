# odi.toml

yMod keeps its whole configuration in one TOML file,
`/var/config/odi.toml`. You change it with [`odi set` and `odi config
apply`](odi-cli.md#config). Every key's type, range, default and apply class
is in [odi-reference.md](odi-reference.md), generated from the source and
checked by CI; this page explains the tables.

## Files

| Copy | Path | Storage | What |
|---|---|---|---|
| startup | `/var/config/odi.toml` | flash (JFFS2 config partition, shared by both banks) | read by `odi init` at boot |
| applied | `/var/run/odi/applied.toml` | RAM | what was applied; written from startup at every boot. Its live keys run now; its reboot keys wait for the next boot |
| pending | `/var/run/odi/pending.toml` | RAM | `odi set` / `unset` edits; deleted by `apply` and at boot |

Working files, for reference:

| Path | What |
|---|---|
| `/var/run/odi/rollback.toml` | applied config to go back to while an `apply --confirm` waits |
| `/var/config/odi.toml.prev` | `odi.toml` to go back to when that apply changed reboot keys |
| `/var/run/odi/confirm`, `/var/config/odi.confirm` | the confirm state; the flash copy only when it must survive a reboot |
| `/var/run/odi/booted.toml` | the reboot keys this boot started with, written by `odi init`: what runs until the next boot (`omci_app` and its restarts, the `flash` shim, `odi sshd`, `show`). A reboot key whose `odi.toml` value differs is listed as waiting for a reboot |
| `/var/config/odi.toml.rst2dfl` | `odi.toml` moved aside by a boot with `rst2dfl=1` (factory reset) |
| `/var/config/odi.boots` | boots in a row that were not healthy ([safe mode](odi-cli.md#system-safe-mode)) |
| `/var/config/odi.sds` | the host SerDes mode that last held a link ([the search](design/daemon.md)) |
| `/var/config/odi.clock` | the saved clock (no RTC) and its rate correction |
| `/var/config/dropbear_ed25519_host_key` | SSH host key, made on the first boot |
| `/var/config/omci_mib.cfg`, `omci_custom_opt.conf` | `omci_app`'s files, rendered from `[omci]` by `odi init` (and on a restart by `odi daemon`, from this boot's values); `apply` only checks that they build |
| `/var/config/lastgood_hs.xml`, `lastgood.xml` | the stock base's settings: read by `odi import`, never written |

## How the commands map onto it

| Command | From | To |
|---|---|---|
| `odi set`, `odi unset` | pending (else applied) | pending |
| `odi config apply` | pending | applied; the changed reboot-class keys also into startup (those keys only) |
| `odi config save` | applied | startup |
| `odi config rollback` | rollback point | applied (and startup, if the apply wrote it) |
| boot (`odi init`) | startup | applied, and its reboot keys to `booted.toml` |
| `odi import` | stock XML | pending (first boot: startup) |
| `odi system restore` | backup | pending, then apply and save |

So a live change is lost at the next reboot unless saved, and a reboot-class
change is in `odi.toml` as soon as it is applied (without the unsaved live
changes) and runs from the next boot. A failed apply is undone
([odi-cli.md, config apply](odi-cli.md#config-apply)). Details and the confirm
cycle: [odi-cli.md, Config](odi-cli.md#config).

`odi` writes the file atomically (temporary file, `fsync`, `rename`) and only
when the content changes. It writes only keys that differ from the default
or were set, grouped by table, after a header comment. Comments and layout of
a hand-edited file are not kept.

## Format

A strict subset of TOML:

| Supported | Rejected (with file and line) |
|---|---|
| comments, `[table]` and `[a.b]` headers, bare, quoted and dotted keys | floats (`1.5`) |
| basic (`"..."`) and literal (`'...'`) strings | dates and times |
| integers: decimal, `0x`, `0o`, `0b`, `_` separators | multi-line strings |
| booleans | arrays of tables, arrays of anything but strings |
| arrays of strings (may span lines), inline tables (flattened) | |

So `[pon]` + `link_drop = { enable = true }`, `[pon.link_drop]` + `enable =
true` and `pon.link_drop.enable = true` at the root are the same key.

- **Unknown keys** are kept and written back, and `odi config show` lists them
  as comments: a bank with an older yMod never drops a newer bank's settings.
- **A bad value** for a known key fails the whole file:
  `odi.toml:12: ...`. At boot, a file that doesn't parse or validate is
  ignored and the stick runs on the built-in defaults (no identity, so no
  `omci_app`; management on `192.168.1.1/24`), and the failure is in
  `/var/log/odi-init.log`.
- **Cross-key rules**: see [odi-cli.md, config apply](odi-cli.md#config-apply).

Editing `odi.toml` by hand is possible (`vi` on the stick, or `odi system
restore`), but the CLI validates and is the safe path: a hand edit takes effect
only at the next boot, unchecked until then.

## Apply classes

| Class | Takes effect |
|---|---|
| `live` | at `odi config apply`; keys `odi daemon` reads, on its next pass (1 s) |
| `reboot` | at the next boot; `apply` writes it to `odi.toml` at once |
| `+ confirm` | as its class, but only with `odi config apply --confirm <time>`: the change can cut off management |

All of `[identity]`, `[omci]` (including `omci.debug`) and `[vlan]` are
`reboot`: `odi config apply` never restarts `omci_app`, as stock never does.

## [identity]

What the stick tells the OLT: the GPON serial and PLOAM password (or LOID),
and the strings OMCI reports. Take them from the ONT you replace. `reboot`.

| Key | Note |
|---|---|
| `gpon_sn` | 4 capital letters + 8 hex digits; empty = no `omci_app` |
| `ploam_password` | secret. 20 hex digits (the 10 bytes, as stock stores `GPON_PLOAM_PASSWD`), or up to 10 characters, which `odi` sends hex-encoded and padded with zero bytes, as stock's ASCII format does. `omci_app` reads `-p` as hex, so a short password of hex digits is still sent as characters: write the 20-digit form for those |
| `loid`, `loid_password` | as the OLT expects, up to 24 and 12 characters (the ONT-G field widths); `loid_password` is secret |
| `vendor_id` | empty = the first 4 characters of `gpon_sn` |
| `hw_serial`, `onu_model`, `hw_version`, `vendor_product_code`, `manufacturer` | cosmetic on most OLTs |
| `mac`, `mac_key` | `reboot + confirm`; change together. `auto` = the stock XML's pair (else the SDK's default MAC, which needs no key). A MAC without its matching key makes `omci_app` exit (`mac_check fail`): a trial boot rolls that back by itself |

```toml
[identity]
gpon_sn = "ABCD00000000"          # FSAN from the ONT label
ploam_password = ""               # if the OLT uses one: 20 hex digits or up to 10 characters
vendor_id = ""                    # "" = "ABCD"
# mac = "auto"                    # leave both on auto
# mac_key = "auto"
```

## [omci]

How `omci_app` presents itself and behaves. `reboot`. Defaults are the stock
base's.

| Key | Note |
|---|---|
| `olt_mode` | `generic`, `huawei`, `zte`, `custom`: picks the software versions and OMCC version reported ([table](design/omci.md#the-vendor-mib-store-bypassed)) |
| `sw_version`, `omcc_version` | override what `olt_mode` gives; `["", ""]` and `0` = from `olt_mode` |
| `tm_option`, `veip_slot`, `mac_filter_mc`, `wan_qos_queues`, `port_remapping` | stock `omci_app` settings |
| `fake_ok` | stock `OMCI_FAKE_OK`. Not 0: `omci_app` answers success to a request it failed (not in the alarm and MIB uploads, notifications and software download); `2` also skips `libomci_mib`'s `rtk_gponapp_extMsg_get` |
| `feature_options` | `omci_custom_opt.conf` lines, `<bdp\|rdp\|mc\|me>:<8 hex digits>=<hex option>` |
| `mib_cfg` | lines appended to the image's `omci_mib.cfg`: `[!^] <class id> <entity id> <values...>` |
| `custom.bdp`, `.rdp`, `.mcast`, `.me` | `omci_app -cb -cr -cmc -cme` |
| `log`, `log_mask`, `debug` | `omci_app`'s own logging (`-f`, `-d`); its output goes to the [log ring](#log). `log_mask` is decimal; `"0"` is `omci_app`'s default mask |

```toml
[omci]
olt_mode = "huawei"               # a Huawei OLT that checks the version
debug = "warn"                    # omci_app -d; next boot

[omci.custom]
me = 36928
```

## [vlan]

How the LAN (host) port's traffic maps to the OLT's service VLAN. `reboot`.

| `mode` | Router | Use |
|---|---|---|
| `auto` (default) | tags the LAN-side VID the OLT's rules expect (10 on the Calix line) | any ISP, any number of VLANs; as stock |
| `pvid` | untagged | single-VLAN service only. `vid` = the **PON-side** VID (66 on the Calix line), never the LAN-side one; 0 (the default): the VID of the OLT's own rule. It turns off the OLT's VLAN translation for the port: on the 2IY3 with the [ME 171 attach patch](models/dfp-34x-2iy3/patches.md#the-vlan-patches), on the 2C3 stock never attaches it |

In `pvid` mode `omci_app` only builds the LAN port's rule when `vid` is the
VID of the OLT's own rule (its ME 84 VLAN filter); any other VID leaves the
port with no rule and no service. With `vid = 0` odi follows the OLT:

- at boot `omci_app` starts with the VID last seen (`odi.pvid` on the
  config partition), or with its manual PVID off when none is known;
- in O5 `odi daemon` reads the rules (at 15, 45 and 120 s, then every
  600 s; again 60 s after a scan without the rule). If the manual rule is
  missing in two scans in a row, it turns
  the manual PVID off, reads the OLT's own rule and sets that VID, live
  and without a reboot. At most one such cycle per 600 s; none while a
  firmware trial's guard or a MAC trial runs, and none in safe mode;
- only a single VID counts. Several, none, or one that is
  `management.vlan` or [reserved](#management) keeps the last known VID; a VID that does not
  take effect is not tried again until the next boot. Each is an
  `ymodVlanVid` fault, repeated until it is over
  ([monitoring.md](monitoring.md#events)).

A non-zero `vid` pins it: odi never changes it, and reports an OLT rule with
another VID (`pinned; OLT now says 67`). `odi show status`'s `pvid` line
says which VID is in use and where it came from. In `auto` mode the `vlan`
line shows what the OLT expects, and the PON VID of a single translation is
kept in `odi.pvid` so a switch to `pvid` starts with it.

`priority` is the 802.1p priority in `pvid` mode. Downstream, the rule built for the
port matches `vid` with the p-bit `priority` (its `TagPri`) and
removes the tag; on the 2IY3 frames with another p-bit miss it and leave untagged
through the VLAN's untag set. `vid`
must be 0 in `auto` mode.

```toml
[vlan]
mode = "pvid"                     # untagged router; vid 0: the OLT's VID
```

## [host]

The SFP edge towards the host (router).

| Key | Class | Note |
|---|---|---|
| `sds_mode` | `reboot + confirm` | `auto` (default): [the search](design/daemon.md), a short 2.5G try, the mode that last held a link for 3 minutes, then 6, 1, 3, 4 and 7 for 21 s each. Or fixed: `1000base-x` (1), `sgmii-phy` (2), `sgmii-mac` (3), `hisgmii-phy` (4), `hisgmii-mac` (5), `2500base-x` (6), `sgmii-force` (7). A mode the host can't link with cuts off management: the `--confirm` trial puts the old mode back |
| `sds_try_2g5` | `reboot` | 0..60, default 5: seconds of `2500base-x` at each boot of `auto` before the mode that last held a link; 0 = no try, for a host that stays 1G |
| `speed`, `duplex`, `flow_control` | `live + confirm` | `auto` = the MAC as the host SerDes mode sets it: 4 to 7 force it (1000 or 2500 full, link up), 1 to 3 don't. Back to `auto` puts that back. Setting any one forces the MAC (link up, no auto-negotiation); the others' `auto` then means 1000, full duplex, pause as the MAC has it. In a 2.5G mode the speed stays 2500 |

2.5G (4, 5, 6) is untested on real hardware. GPON's upstream is about
1.24 Gbit/s, so a 2.5G host should shape its upstream to that.

What each mode is: [serdes.md](models/dfp-34x-2iy3/serdes.md#serdes-modes-lan_sds_mode),
the same on both models.

```toml
[host]
sds_try_2g5 = 0                   # a 1G host: no 2.5G try at boot
```

## [management]

The stick's own IP on `br0`. All `live` but `vlan`, which is `reboot` on every model
([the 2IY3's RG needs
it](models/dfp-34x-2iy3/management.md#rg-init-and-the-lan-interface)); address, VLAN and
extra addresses need `--confirm`. To change both the address and the VLAN, do the
address first (apply, confirm, `odi config save`: an unsaved one is lost at the reboot),
then the VLAN, confirmed after the reboot.

| Key | Note |
|---|---|
| `address` | `a.b.c.d/n` (default `192.168.1.1/24`) |
| `vlan` | 0 = untagged on `br0`, else `br0.<vid>`. Not 4000-4002, 4005, 4009 or 4012-4017, reserved on every model: the 2IY3's forwarding engine (RG) keeps them |
| `extra_addresses` | up to 4 more untagged addresses (`br0:0`..`br0:3`), e.g. one in the router's LAN |
| `gateway` | optional; must be on `address`'s subnet |
| `dns` | up to 3 resolvers `IPv4[:port]` for odi's own host names (NTP, syslog, traps); empty = `gateway` |

```toml
[management]
address = "10.0.2.1/24"
extra_addresses = ["192.168.88.250/24"]
gateway = "10.0.2.254"
dns = ["10.0.2.254"]
```

The router needs no static ARP entry for the stick, safe mode included (no
`omci_app`, so no OLT meters). One matters only on a Calix line after a boot
whose `odi init` reports that the `omci rate limiter` or `libomci_mib` patch
failed to mount ([calix-axos.md](olts/calix-axos.md#management)).

## [ssh]

dropbear, key-only (no passwords anywhere), ssh-ed25519 keys only. Login is
`root`. At most 2 interactive sessions at a time: the kernel has only legacy
PTYs. Sessions without a PTY (`ssh root@stick 'cmd'`) are not limited.

| Key | Class | Note |
|---|---|---|
| `port` | `reboot + confirm` | default 22 |
| `authorized_keys` | `live + confirm` | up to 16 keys, added to the keys built into the image (`fw/build-image.sh`'s key file), which always work ([how to](#adding-ssh-keys)) |

```toml
[ssh]
authorized_keys = ["ssh-ed25519 AAAAC3NzaC1lZDI1NTE5AAAA... admin@laptop"]
```

### Adding SSH keys

Only ssh-ed25519 keys work; the build and `odi set` refuse any other type.
Without one, `ssh-keygen -t ed25519` makes it: the public key is the one line in
`~/.ssh/id_ed25519.pub`.

**In the image.** `fw/build-image.sh`'s second argument is a file of public
keys, one per line, as many as you like. They always work, whatever `odi.toml`
holds, and only a new image changes them.

**On a running stick.** `odi set` replaces the whole list; there is no add or
remove form. So see what is there, then set every key to keep plus the new one,
each quoted as one word:

```sh
odi config show applied           # [ssh] authorized_keys; not listed: none set
cat /etc/odi/authorized_keys      # the keys in the image
odi set ssh.authorized_keys 'ssh-ed25519 AAAA...1 admin@laptop' 'ssh-ed25519 AAAA...2 admin@phone'
odi config apply --confirm 5m     # "3 authorized keys written (1 baked, 2 from ssh.authorized_keys)"
```

Keep that session open and log in with the new key from a second one
(`ssh -i <key> root@<stick>`). Then, within the 5 minutes:

```sh
odi config confirm                # else the old list comes back
odi config save                   # else it is gone after a reboot
```

To remove a key, set the list without it; to remove them all,
`odi unset ssh.authorized_keys`. Apply, confirm and save as above.

## [switch]

The switch between the host port and the PON. All `live`;
the learning limit needs `--confirm`.

| Key | Note |
|---|---|
| `storm_control.broadcast`, `.unknown_unicast`, `.unknown_multicast`, `.multicast` | limit per type; 0 = off. Defaults are stock's (1000, 1000, 1000, 0) |
| `storm_control.unit` | `pps` or `kbps`; kbps limits act in steps of 8 kbps (rounded down). Limits go up to 524287 |
| `storm_control.ports` | ingress ports: `lan`, `pon` |
| `enforce_storm_control` | `odi daemon` re-asserts storm control every 10 s when OMCI changes it. The Calix 0-kbps meter no longer needs it: the patched rate limiter uses the OLT's PIR ([calix-axos.md](olts/calix-axos.md#storm-control)) |
| `max_frame` | max frame length (1518..16383). The chip has two lengths: the PON port's, and one every other port shares, so this also sets port 1's and the CPU port's |
| `learning_limit` | MACs learnt on the LAN port (0 = no limit); frames from new MACs beyond it are dropped. The 2C3 takes 1088 at most and sets that for a larger one. On the 2IY3 setting it clears the MACs learnt on the port |
| `enforce_mac_table` | `odi daemon` re-asserts `learning_limit` every 10 s when the OLT's MAC learning depth changes it |

Storm control uses one shared meter per distinct rate (at most four), from
meter 13 down to 10: for each the mode, then the rate (the switch scales the
rate by the mode it has at that moment, rate >> 3 in bit mode, so kbps limits
act in steps of 8 kbps), then each port's meter index and enable. Not the
global `stormControlEnable`: a no-op on the RTL9602C. Meter 15 is the OMCI
platform module's (`pf_rg`, `pf_rtk`), OMCI's other meters count up from 0, and on the
2IY3 14 is the DHCPv6 control-packet ACLs' (`rtk_rg_shareMeter_set(14, 80, 1)`, as
stock). On the 2C3 a MIB reset from the OLT zeroes meters 0 to 14, and `odi daemon` puts
storm control's back within 10 s, whatever `enforce_storm_control` says.

On the 2IY3 RG learns the LAN port's MACs in software, and ages and flushes
them itself; on the 2C3 the switch does. odi sets the limit alone, and
MAC ageing is the OLT's (OMCI's MAC bridge profile).

```toml
[switch]
enforce_storm_control = true      # keep these limits over the OLT's
max_frame = 2000

[switch.storm_control]
broadcast = 500
```

## [pon]

PON-side watchdogs in `odi daemon`. All `live`.

| Key | Note |
|---|---|
| `cdr_reset` | reset the PON SerDes CDR while there is signal without sync (stock `pondetect`); default on |
| `link_drop.enable`, `.grace`, `.hold_down` | take the host link down after `grace` s out of O5, so the router fails over; at most one change per `hold_down` s. Management is gone while it is down. Default off |
| `recovery.enable`, `.stall`, `.max_backoff` | an ONU stuck in O2..O4 for `stall` s: restart `omci_app`, then reset the PON, backing off up to `max_backoff`. Default off |

Design: [host link drop](design/daemon.md#host-link-drop), [PON stall
recovery](design/daemon.md#pon-stall-recovery).

```toml
[pon.link_drop]
enable = true                     # router has a backup WAN
grace = 10
```

## [snmp]

A read-only SNMPv2c agent and traps in `odi daemon`. All `live` (the socket
is reopened when `listen` or `port` change). Off until `enable = true` and a
`community` are set. MIB: [`fw/odi/mib/YMOD-MIB.txt`](../fw/odi/mib/YMOD-MIB.txt);
OIDs, traps and events: [monitoring.md, SNMP](monitoring.md#snmp).

| Key | Note |
|---|---|
| `community` | secret; for requests and traps |
| `listen`, `port` | default all addresses, 161 |
| `allowed_sources` | up to 8 addresses or `a.b.c.d/n`; empty = any |
| `sys_name`, `sys_location`, `sys_contact` | system group |
| `trap_receivers` | up to 4 `host[:port]` (162) |
| `trap_repeat` | s between repeats of a still-active trap; 0 = never |
| `rx_power_low` | dBm string (`"-28.5"`, -50 to 10) below which `rxPowerLow` is raised; it clears 1 dB above. Near -27 dBm the reading moves in steps of about 0.2 dB; empty = off |

```toml
[snmp]
enable = true
community = "<community>"
allowed_sources = ["10.0.2.0/24"]
trap_receivers = ["nms.example"]
rx_power_low = "-27"
```

## [log]

`odi daemon` keeps every line (kernel, `odi`, `omci_app`, dropbear) in a ring
in RAM (`odi log`) and can forward them over UDP syslog. Nothing is written to
flash. All `live`, `level` included. Sources, format and the structured
data odi sends: [monitoring.md, Syslog](monitoring.md#syslog).

| Key | Note |
|---|---|
| `ring_kb` | 4, 8, 16, 32 or 64 KiB; resizing keeps the newest lines |
| `targets` | up to 4 `host[:port]` (514); at boot a target gets the ring from the start |
| `format` | `rfc5424` (default) or `rfc3164` |
| `level` | least severe level sent to `targets`; the ring keeps all |
| `hostname` | HOSTNAME field; empty = `system.hostname` (never the GPON serial) |

```toml
[log]
targets = ["syslog.example:514"]
level = "notice"
```

## [ntp]

SNTP client in `odi daemon`; the stick has no RTC. It also corrects [the
clock's rate](monitoring.md#the-clocks-rate). All `live`.

| Key | Note |
|---|---|
| `servers` | up to 4 `host[:port]` (123), tried in turn; empty = no NTP |
| `interval` | minutes between syncs |
| `step_ms` | offsets above this step the clock, smaller ones are slewed: time never goes back |

```toml
[ntp]
servers = ["pool.ntp.org", "192.0.2.123"]
```

## [metrics]

Prometheus `/metrics` (text format 0.0.4) over plain HTTP in `odi daemon`,
read-only. All `live`. Metric list: [monitoring.md, Prometheus
metrics](monitoring.md#prometheus-metrics).

| Key | Note |
|---|---|
| `enable` | default off |
| `listen`, `port` | default all addresses, 9100 |
| `allowed_sources` | up to 8 addresses or `a.b.c.d/n`; empty = any |

```toml
[metrics]
enable = true
allowed_sources = ["10.0.2.10"]
```

## [system]

The host name, live; the rest is boot-time safety, all `reboot`.

| Key | Note |
|---|---|
| `hostname` | the stick's host name, `ymod` by default: one DNS label (RFC 1123: 1..63 letters, digits and hyphens, not first or last). `odi init` sets it before the shells, syslog and SNMP start, `config apply` at once. Shell prompts show it; it is syslog's HOSTNAME and SNMP's `sysName` unless `log.hostname` or `snmp.sys_name` says otherwise. Safe mode, which ignores `odi.toml`, runs as `ymod` |
| `watchdog` | hardware watchdog, fed by a kernel thread; `false` turns it off as `odi init`'s last step |
| `trial_timeout` | a trial boot of a new bank must be healthy within this many seconds (60..3600), else it reboots to the committed bank ([trial guard](design/upgrade.md#the-trial-guard)) |
| `trial_omci` | `omci_app` running is part of "healthy" |
| `safe_mode.boots` | unhealthy boots in a row before [safe mode](odi-cli.md#system-safe-mode); 0 = never |

```toml
[system]
hostname = "ont-flat-3"
trial_timeout = 300               # slow host link

[system.safe_mode]
boots = 3
```

## Full example

Every value here is a placeholder. Only keys that differ from the default
need to be in the file.

```toml
# odi configuration: change it with `odi set`, see docs/odi-toml.md

[identity]                        # reboot
gpon_sn = "ABCD00000000"          # 4 letters + 8 hex digits, from the ONT label
ploam_password = ""               # secret
loid = ""
loid_password = ""                # secret
vendor_id = ""                    # "" = first 4 characters of gpon_sn
hw_serial = ""
onu_model = "IGD"
hw_version = "RTL960x"
vendor_product_code = 15
manufacturer = "Realtek"
mac = "auto"                      # reboot + confirm; change with mac_key
mac_key = "auto"                  # secret

[omci]                            # reboot; omci_app reads it at boot
olt_mode = "generic"              # generic | huawei | zte | custom
sw_version = ["", ""]             # "" = from olt_mode
omcc_version = 0                  # 0 = from olt_mode
tm_option = 2
veip_slot = 255
mac_filter_mc = false
log = "off"                       # off | raw | parsed | both | time | console
log_mask = "0"
debug = "err"                     # off | err | warn | info | dbg
wan_qos_queues = 1
port_remapping = "00,01,00,00"
fake_ok = 1
feature_options = ["bdp:00000080=3", "me:00100000=c"]
mib_cfg = []
custom = { bdp = 136, rdp = 0, mcast = 0, me = 36928 }

[vlan]                            # reboot
mode = "auto"                     # auto: router tags the LAN-side VID; pvid: untagged router
vid = 0                           # pvid: the PON-side VID; 0: the OLT's
priority = 0

[host]
sds_mode = "auto"                 # reboot + confirm
sds_try_2g5 = 5                   # reboot
speed = "auto"                    # live + confirm; auto | 1000 | 100 | 10
duplex = "auto"                   # live + confirm; auto | full | half
flow_control = "auto"             # live + confirm; auto | on | off

[management]                      # live
address = "10.0.2.1/24"           # + confirm
vlan = 0                          # + confirm; 0 = untagged
extra_addresses = []              # + confirm; up to 4, untagged
gateway = ""
dns = []                          # "" = gateway

[ssh]
port = 22                         # reboot + confirm
authorized_keys = []              # live + confirm; ssh-ed25519, besides the baked keys

[switch]                          # live
enforce_storm_control = false
max_frame = 1536
learning_limit = 0                # + confirm; 0 = no limit, else drop beyond it
enforce_mac_table = false

[switch.storm_control]            # live; 0 = off
broadcast = 1000
unknown_unicast = 1000
unknown_multicast = 1000
multicast = 0
unit = "pps"                      # pps | kbps
ports = ["lan", "pon"]

[pon]                             # live
cdr_reset = true
link_drop = { enable = false, grace = 10, hold_down = 30 }
recovery = { enable = false, stall = 300, max_backoff = 3600 }

[snmp]                            # live
enable = false                    # needs community
community = ""                    # secret
listen = ""
port = 161
allowed_sources = []
sys_name = ""                     # "" = system.hostname
sys_location = ""
sys_contact = ""
trap_receivers = []               # host[:port], 162
trap_repeat = 300
rx_power_low = ""                 # dBm, e.g. "-28"

[log]                             # live
ring_kb = 16                      # 4 | 8 | 16 | 32 | 64
targets = []                      # host[:port], 514
format = "rfc5424"                # rfc5424 | rfc3164
level = "info"
hostname = ""                     # "" = system.hostname

[ntp]                             # live
servers = []                      # host[:port], 123
interval = 30                     # minutes
step_ms = 1000

[metrics]                         # live
enable = false
listen = ""
port = 9100
allowed_sources = []

[system]                          # reboot (hostname: live)
hostname = "ymod"
watchdog = true
trial_timeout = 180
trial_omci = true
safe_mode = { boots = 3 }
```
