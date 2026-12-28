# The `odi` command

`odi` is yMod's management command: one static binary on the stick, run as
root over SSH or on the serial console. It reads the hardware directly
(RTDRV sockopts, `/proc`) and never execs `diag`.

| Topic | Where |
|---|---|
| Every config key: type, range, default, apply class | [odi-reference.md](odi-reference.md) (generated) |
| `odi.toml`: format, files, one section per table | [odi-toml.md](odi-toml.md) |
| Why it works the way it does | [the design docs](README.md#how-ymod-works) |

## Conventions

| Exit status | Meaning |
|---|---|
| 0 | done (also "nothing to apply", "no changes", "already up to date") |
| 1 | failed; the reason is on stderr, prefixed `odi: ` |
| 2 | bad usage; the usage text is printed on stderr (an [ambiguous or refused abbreviation](#shorthand-and-completion): one line saying why) |

Exceptions are noted per command. Commands that change state take
`/var/run/odi/lock` (`flock`): they run one at a time, and `odi daemon` skips
its pass while one holds it. Read-only commands (`show`, `probe`, `log`,
`version`, `config show|diff|keys`) take no lock.

`show` and `probe` never exec anything and never write (`show counters
--clear` is the one exception; `show counters gpon` clears what it reads). What proves the RTDRV calls they
read through: [rtdrv.md](design/rtdrv.md).

## Summary

| Group | Command | Changes the stick |
|---|---|---|
| [show](#show) | `odi show [status\|system\|identity\|pon\|optics\|omci\|time]` | no |
| | `odi show counters [lan\|pon] [--all] [--clear]` | `--clear` resets counters |
| | `odi show counters gpon [<group>] [--all] [--clear]` | reading clears the counters |
| | `odi show dns [<name>]` | no |
| [log](#log) | `odi log [-f] [-n <lines>]` | no |
| [set](#set-and-unset) | `odi set <key> <value>...`, `odi unset <key>` | pending config only |
| [config](#config) | `odi config diff [applied\|startup]` | no |
| | `odi config apply [--confirm <time>]` | yes |
| | `odi config confirm`, `odi config rollback` | yes |
| | `odi config save` | `odi.toml` |
| | `odi config show [pending\|applied\|startup] [--all] [--reveal]` | no |
| | `odi config keys [--markdown]` | no |
| | `odi config boot`, `odi config tick` | internal |
| [import](#import) | `odi import` | pending config only |
| [system firmware](#system-firmware) | `odi system firmware install --manifest <file> [<image>]` | inactive bank, `sw_tryactive`, `sw_commit` if not the running bank |
| | `odi system firmware install --commit` | `sw_commit` |
| | `odi system firmware status` | no |
| [system safe-mode](#system-safe-mode) | `odi system safe-mode [off]` | `off` clears the boot count |
| [system backup](#system-backup-and-restore) | `odi system backup [<file>]` | no |
| | `odi system restore [<file>] [--force] [--confirm <time>]` | yes |
| [probe](#probe) | `odi probe [-v]` | no |
| [version](#version) | `odi version`, `odi --version` | no |
| [daemon and init](#init-daemon-sshd-clock) | `odi init`, `odi daemon`, `odi sshd`, `odi clock save` | run by the image's init |
| [shims](#shims-nv-and-flash) | `nv ...`, `flash ...`, `odi flash ...` | called by `omci_app` |
| [debug image](#debug-image-only) | `odi debug-log ...`, `odi debug-probe ...` | debug image only |

## Shorthand and completion

Every word odi knows may be cut short, as on NVIDIA's NVUE: commands,
subcommands, options, config keys and enum or bool values.
`odi sh co --a` is `odi show counters --all`; `odi se vl.mo pv` is
`odi set vlan.mode pvid`.

- A prefix that fits one word is that word. A word typed in full wins over
  longer ones it begins: `100` is `100`, not `1000`.
- A prefix that fits several fails with exit status 2 and the candidates,
  sorted; nothing runs: `odi: ambiguous "s": set, show, system`.
- Keys: each dotted segment may be cut short (`vl.mo`), and the last may
  stop short of the key's end when only one key fits (`system.safe` is
  `system.safe_mode.boots`). A segment typed in full wins over longer ones
  (`o.log` is `omci.log`, not `omci.log_mask`). An ambiguous key fails the
  same way: `odi: ambiguous key "s.p": snmp.port, ssh.port`.
- Free-form words are never expanded: values other than enums and bools,
  file names, times, numbers, `show dns` names, `debug-log` text and the
  words after `odi flash`. A word odi does not know is left as typed, for
  the command to reject as before.
- These must be typed in full, as they change things that are hard to take
  back: `config rollback`, `system firmware install` and its `--commit`,
  `system restore` and its `--force`, `system safe-mode off`,
  `show counters --clear`, and the debug image's `debug-log --fresh`. A
  prefix of one fails with exit status 2:
  `odi: no abbreviation for rollback: type it in full, not "r"`. They do
  not count toward ambiguity. `config apply` stays abbreviable
  (`odi c a`): it is the normal workflow, and keys that can cut off
  management need `--confirm` anyway.
- The commands only the image runs are hidden: `init`, `daemon`, `sshd`,
  `clock`, `flash` (omci_app's flash shim), `config boot` and
  `config tick`. They work typed in full, but completion never offers
  them and no prefix names them: `s` fits `set`, `show` and `system`;
  `odi ss` is an unknown command.

Tab completes the next word at every level in BusyBox ash (`/bin/sh`;
`fw/busybox/odi-completion.patch`) after `odi` or `/bin/odi`: one
fit completes, with a space unless it is a key table (`vlan.`); several
complete their common prefix, and a second Tab lists them with a short
description. Where odi offers nothing (a file name, a free-form value),
Tab completes file names as usual. Other commands complete as before.
root's SSH login shell, yash, completes the same words through
`/usr/share/yash/completion/odi`: a first Tab completes or lists the
candidates with their descriptions, a second steps through them
([Login shell](design/ssh.md)).

Shells get the candidates from `odi __complete <word>... <partial>`: the
words typed so far (abbreviated ones too), then the word being completed
(empty after a space). It prints one candidate per line, the whole word,
optionally followed by a tab and a description; a candidate ending in `.`
is a key table, to be completed further without a space. A description is
a plain phrase with no parentheses, so a shell may wrap it in its own (yash
shows `auto (the default)`, ash `auto  the default`); a key's is the first
clause of its help in the [reference](odi-reference.md), without the
asides in parentheses. It prints nothing
when nothing fits, always exits 0, and reads no config and no hardware.

```
$ odi __complete sh co ''
lan	the LAN port only
pon	the PON port only
--all	every counter, zeros too
--clear	zero them after showing
$ odi __complete set vlan
vlan.	3 keys
```

The words, completion and the usage text come from one table
(`fw/odi/src/cli.c`) and the key registry, so completion never offers a
word the parser rejects, nor misses one it takes.

## show

All `show` commands are read-only, except `counters --clear`.

### odi show [status]

`odi show` with no area is `odi show status`. One line per item, label in a
12-column field:

| Line | Content |
|---|---|
| `SAFE MODE` | first line, only in [safe mode](#system-safe-mode) |
| `pon`, `alarms`, `pon link`, `serial` | ONU state, active PON alarms, signal and sync, the serial the PON MAC sends |
| `rx power`, `tx power` | optics, dBm |
| `host serdes` | the `LAN_SDS_MODE` that runs (`/proc/lan_sds/lan_sds_cfg`) and the configured `host.sds_mode`; for `auto` also whether the [search](design/daemon.md) has a link, and the mode kept for the next boot |
| `host port` | whether the host port's MAC is forced, and to what |
| `management` | `management.address` on `br0` or `br0.<vlan>` |
| `mac table` | the learning limit on the LAN port: `RG learning limit ...` on the 2IY3, `learning limit ...` on the 2C3 |
| `br0 port` | whether the LAN port (`eth0.2`; the 2C3: `eth0`) is in `br0`, and how often `odi daemon` put it back ([br0's port](design/management.md#br0s-port)) |
| `vlan` | `vlan.mode`, and the upstream VLAN rule the OLT set for the LAN port |
| `pvid` | only in `vlan.mode = "pvid"`: the VID in use and where it came from, see below |
| `ext-vlan` | this and the lines down to `pf_rg`: the model's patched binaries ([2IY3](models/dfp-34x-2iy3/patches.md), [2C3](models/dfp-34x-2c3/patches.md)). `ext-vlan` (2IY3): the OLT's ME 171 attach, `on (stock)`, or `off` with the pvid-mode patch mounted; flags a `vlan.mode` that wants the other from `omci_app`'s next start |
| `rate-limit` | how `omci_app` turns the OLT's rate limits into meters: `max(CIR,PIR) (patched)`, or `CIR (stock ...)` |
| `libomci` | whether the patched `libomci_mib` is mounted (rate limits on UNI join; 2IY3: pvid downstream untag too) |
| `omci-time` | whether the OLT's Synchronize time is kept from the clock |
| `remote-dbg` | whether the OLT's ONU Remote Debug command is kept from a shell |
| `hsq-default` | 2IY3: whether the OLT is kept from writing flash through the HSQ Default ME |
| `pf_rg` | 2IY3: whether the `pf_rg` untag-write patch is loaded |
| `sfp app` | odi daemon's hold on the kernel's SFP user app |
| `omci_app` | `running (pid N)` or `not running` |
| `banks` | the firmware on each bank, and which one runs, is committed or is on trial at the next boot ([status](#system-firmware)) |
| `olt version` | the software version the OLT is told for the running bank |
| `confirm` | only while an `apply --confirm` waits: `armed` or `trial boot`, seconds left |
| `reboot` | only when a reboot changes something: `needed for: <keys>`, the reboot keys whose `odi.toml` value differs from what this boot runs (none in safe mode) |
| `safe mode`, `fault`, `reboot`, `trial` | last, one line for each other thing on `odi daemon`'s [list of what is not fine](monitoring.md#what-is-not-fine), a fault with how long it has lasted; none when all is well |

Abridged example, from a 2IY3:

```
pon         O5 operation
alarms      none
rx power    -21.90 dBm  (raw ....)
host serdes sgmii-force (7), configured auto, linked; kept for the next boot: sgmii-force
host port   forced 1000 Mb/s full duplex, pause tx off rx off, link up
management  10.0.2.1/24 on br0
mac table   RG learning limit on lan none
br0 port    eth0.2 ok
vlan        auto: OLT expects C-VID 81 on LAN (rule 128 -> PON 91); untagged router possible: vlan.mode pvid (vid 91 from the OLT)
ext-vlan    attach: on (stock)
rate-limit  max(CIR,PIR) (patched)
libomci     patched (rate limits max(CIR,PIR) on UNI join, pvid downstream untag)
omci-time   ignored (patched: the OLT's Synchronize time never sets the clock)
remote-dbg  no shell (patched: the OLT's ONU Remote Debug command runs nothing)
hsq-default no flash write (patched: the OLT cannot write flash through the HSQ Default ME)
pf_rg       untag-write patch loaded
omci_app    running (pid 412)
confirm     armed, 271 s left: odi config confirm, or it rolls back
reboot      needed for: vlan.mode vlan.vid
fault       no NTP server has set the clock since boot (last: no answer): log lines carry the uptime, not the time (for 12m)
```

The `vlan` line suggests `pvid` only when the OLT set a single translation.

In `pvid` mode the `pvid` line follows `vlan.vid`
([odi-toml.md](odi-toml.md#vlan)); `odi probe` prints it as `pvid:`:

| `pvid` line | Meaning |
|---|---|
| `vid 91 (from the OLT, rule 128)` | `vlan.vid = 0`: the OLT's rule 128 gives 91, and `omci_app`'s manual rule for it is there (`from the OLT` alone: from `odi.pvid`, its rule not read this boot) |
| `vid 91 (pinned; OLT agrees)` | `vlan.vid = 91`, and the manual rule is there |
| `vid 91 (pinned; OLT now says 92, rule 128)` | the OLT moved; no service until `vlan.vid` follows (`ymodVlanVid` mismatch) |
| `vid 91 (kept: the OLT's rules give 2 VIDs)` | no single usable VID; the last one stays (also: no OLT rule, untagged as is, `management.vlan` or reserved) |
| `vid 91: its rule is missing; ...` | between learning cycles (at most one per 600 s), or held by a trial's guard or a MAC trial (`ymodVlanVid` waiting) |
| `vid 91: its rule is missing; reading the OLT's (manual PVID off for now)` | a learning cycle, about 10 s |
| `vid 92 (from the OLT, rule 128): set, not checked yet` | set live; the next scan, 10 s later, checks it |
| `vid 93 (...): did not take effect; used from the next boot` | no further change this boot |
| `no vid yet: manual PVID off until the OLT's rule is read` | nothing learned yet (first boot) |

### odi show system

yMod version, the stick model, the stock base it is built on, normal or safe
mode, the count of boots in a row that were not healthy, then the same lines as
[`odi system firmware status`](#system-firmware).

```
odi         0.1.0+g411080a1b2c3
model       DFP-34X-2IY3
stock base  V1.1.4-250620
mode        normal
boots       0 in a row not healthy yet (safe mode after 3)
running     bank 0 (mtd4 kernel, mtd5 rootfs)
...
```

`model` is the model the image was built for, set at build time (`MODEL_NAME`
in `fw/models/<model>/model.conf`); odi does not detect the stick. The
[login message](design/ssh.md#login-message), SNMP's `sysDescr` and the
`model` label of `ymod_info` give the same name.

### odi show identity

The `[identity]` keys as this boot runs them (secrets masked; an applied change
waits for the reboot), then the serial the PON MAC actually sends:

```
gpon_sn                       "ABCDxxxxxxxx"
vendor_id                     ""
ploam_password                (set, hidden)
...
mac_key                       "auto"
serial in the PON MAC         ABCDxxxxxxxx
```

### odi show pon

The `pon`, `alarms`, `pon link`, `serial` lines of `status`, then:

| Line | Meaning |
|---|---|
| `ds fec`, `us fec` | FEC downstream and upstream, as the OLT set it |
| `rdi` | whether the ONU reports a remote defect to the OLT |
| `eqd` | the equalisation delay the OLT gave at ranging; `none` before it |
| `ber check` | the period of the driver's bit error check, which raises SF and SD. The driver has no call that reads the two thresholds |
| `rogue sd` | bursts whose transmitter signal detect was too long or did not match the grant, since the GPON driver started. `not watched`: none counted, but the MAC isn't looking ([why](monitoring.md#the-transmitter-alarms)) |
| `us flow N` | an upstream GEM flow: GEM port, T-CONT, and its PON queue as scheduler/queue |
| `ds flow N` | a downstream GEM flow: GEM port, `multicast`, `aes` (encrypted) |
| `recovery` | the [PON stall recovery](design/daemon.md#pon-stall-recovery) state, or `(odi daemon not running)` |

```
ds fec      on  [unverified]
us fec      off  [unverified]
rdi         not sent  [unverified]
eqd         156264 bits, 125.6 us  [unverified]
ber check   every 1000 ms  [unverified]
rogue sd    0 too long, 0 mismatch
us flow 1   gem port 1001 ETH, t-cont 8, queue 8/0 strict, cir 0 pir 1048568 kbit/s  [unverified]
ds flow 1   gem port 1001 ETH, aes  [unverified]
```

### odi show optics

`vendor` and `part` as the host reads them (`/proc/lan_sds/dump_eeprom`, the A0h page;
the 2C3 has neither line), `optics-vendor` and `optics-part` from the optics' own
EEPROM, then temperature, voltage, bias, TX and RX power (SFF-8472 words, scaled; raw
bytes in brackets). The temperature is the module's reading; stock `diag` prints a
made-up one below 20 °C and from 50 °C up ([rtdrv.md](design/rtdrv.md)).

`optics-part` is not the stick's model: on a 2IY3 it reads `DFP-34X-2C2`. The
model is in [`odi show system`](#odi-show-system).

### odi show omci

`omci_app`'s state and the command line odi builds for it from the config this
boot runs (as a restart by `odi daemon` would start it), secrets as `***`; the `omci_custom_opt.conf` features; the number of
`omci.mib_cfg` lines; the `flash` answers for queues, port remapping and fake
ok.

```
omci_app    running (pid 412)
command     /bin/omci_app ... -p *** ...
features    bdp:00000080=3 me:00100000=c
mib cfg     0 lines added to omci_mib.cfg
flash       queues 1, port remapping 00,01,00,00, fake ok 1
```

### odi show time

The clock, NTP state and last sync ([monitoring.md,
Time](monitoring.md#time)):

```
clock       2026-12-16 10:04:11 UTC
state       synced
server      ntp.example:123 (192.0.2.1)
offset      +0.003125 s, stepped
last sync   2026-12-16 10:00:00 UTC, 4 min ago
rate        -121.6 ppm
next        in 25 min
```

Other states: `restored, not synced (saved time ...)`, `not synced: no RTC and
no saved time, it started at 1970`; `ntp         off (ntp.servers is empty)`;
`last sync   never`; after failed rounds an `error` line (`<reason> (N failed
rounds)`); `offset ... slewed` for a slew. `rate` is the [correction of the
clock's rate](monitoring.md#the-clocks-rate) in force.

### odi show counters [lan|pon] [--all] [--clear]

Port MIB counters of the LAN (host) and PON ports, one column per port (both
by default). Without `--all`: octets, unicast/multicast/broadcast packets,
discards, drop events, FCS, oversize and undersize. `--all`: every counter the chip keeps.
`--clear` then resets the named ports' counters (`lan counters cleared`).
Switch port counters are not clear-on-read; the GPON ones are.

```
counter                                            lan                 pon
ifInOctets                                     1234567             7654321
...
```

### odi show counters gpon [<group>] [--all] [--clear]

The GPON MAC's counters since they were last read: reading one clears it
([rtdrv.md](design/rtdrv.md#gpon-counters)). `<group>`: `active`, `ds-phy`,
`ds-plm`, `ds-bw`, `ds-gem`, `ds-eth`, `ds-omci`, `us-phy`, `us-dbr`,
`us-plm`, `us-gem`, `us-eth` (the driver keeps none) or `us-omci`; all of them
by default. `--all` adds the Ethernet frames of each GEM flow and the idle
bytes of each T-CONT in use.

Something else on the stick counts from two sets, so a plain read leaves them
alone and only `--clear` reads them:

- `ds-phy` (BIP, FEC): the driver's bit error check (SF, SD, RDI, and the REI
  it sends to the OLT) and the OLT's FEC history. The check clears the BIP and
  uncorrected-codeword counts itself every period (`ber check` in
  `odi show pon`), so those show at most one period's worth.
- GEM blocks and bytes per flow, with `--all`: the OLT's GEM port history.

What `--clear` takes is missing from the next check or history interval.
`odi show counters gpon ds-phy` without it fails with exit status 1.

```
GPON counters since the last read, which cleared them  [unverified]
ds-plm      PLOAMs received                              1234
ds-plm      PLOAM CRC errors                                0
...
```

### odi show dns [<name>]

The resolvers odi uses (`management.dns`, else `management.gateway`). With a
name, resolves it once (A record, at most 3 s); exit 1 if it does not resolve.

```
resolvers   192.0.2.53:53
time.test   192.0.2.123
```

## log

```
odi log [-f] [-n <lines>]
```

Prints the log ring (`/var/run/odi/log`, kept by `odi daemon` in RAM,
`log.ring_kb` KiB), oldest first, as it is when the command starts. `-n N`:
the last N lines of that. `-f`: then keep following (polls every 250 ms;
follows a resized ring). Exit 1 if the ring
does not exist (no daemon since boot).

The time column says how far to trust the clock:

```
[    1.500] kern.err kernel: eth0: link down
~2026-12-15 09:58:02 [   21.034] daemon.info odi[412]: odi daemon: started
2026-12-16 10:00:00 daemon.notice odi[412]: [gpon@1187710599 state="O5" prev="O2"] ...
```

`[uptime]` only: clock not set. `~`: restored from the saved clock, an
estimate. A plain date: NTP-synced, UTC. Lines lost to the ring wrapping
while being read are reported on stderr. Remote syslog and its format:
[monitoring.md, Syslog](monitoring.md#syslog).

## Config

The config has three copies ([odi-toml.md, Files](odi-toml.md#files)):
**pending** (your edits), **applied** (what was applied) and **startup**
(`/var/config/odi.toml`, read at boot). What runs is the applied config, except
that reboot keys keep the values this boot started with until the next boot.

### Workflow

```sh
odi set vlan.mode pvid                 # edit pending
odi set vlan.vid 91
odi config diff                        # applied -> pending
odi config apply                       # pending -> applied (+ startup for reboot keys)
odi config apply --confirm 5m          # the same, rolled back unless confirmed
odi config confirm                     # keep it
odi config rollback                    # or undo it now
odi config save                        # applied -> startup
```

Each key has an apply class ([odi-reference.md](odi-reference.md) lists
it per key):

| Class | `config apply` does | Keys |
|---|---|---|
| `live` | applies it to the running stick at once; daemon keys on the daemon's next pass (1 s) | `[management]` (but `management.vlan`), `[switch]`, `[pon]`, `[snmp]`, `[log]`, `[ntp]`, `[metrics]`, `host.speed`, `host.duplex`, `host.flow_control`, `ssh.authorized_keys` |
| `reboot` | writes that key into the startup config at once (no other key); used from the next boot. Until then everything runs on the boot's value: `omci_app` (also when `odi daemon` restarts it), the `flash` shim, `odi sshd`, `show` | `[identity]`, `[omci]` (including `omci.debug`), `[vlan]`, `management.vlan`, `host.sds_mode`, `ssh.port`, `[system]` |
| `+ confirm` | refused without `--confirm <time>`: the change can cut off management | `identity.mac`, `identity.mac_key`, `host.*`, `management.address`, `management.vlan`, `management.extra_addresses`, `ssh.*`, `switch.learning_limit` |

`odi config apply` never restarts `omci_app`: as on the stock base,
`omci_app` reads its settings at boot. Keys waiting for a reboot show in
`odi show status` (`reboot` line) and at the end of `odi config diff`: the
reboot keys whose `odi.toml` value differs from what this boot runs, so a key
set back to its running value drops off the list.

Values are shown as TOML values, as in `odi.toml`.

### set and unset

```
odi set <key> <value>...
odi unset <key>
```

`set` writes `pending.toml` (created from the applied config on the first
edit) after checking the value against the key's type, range and syntax.
`unset` puts the key back to its default. There are no options: every word
after the key is a value, including a leading `-`. A `--` before or after
the key is dropped.

| Type | Example |
|---|---|
| string, enum | `odi set management.address 10.0.2.1/24` |
| integer | `odi set vlan.vid 91` (also `0x5b`) |
| bool | `odi set snmp.enable true` (`true` or `false` only) |
| negative value | `odi set -- snmp.rx_power_low -15` (the `--` is optional) |
| list, one word per item | `odi set ntp.servers 192.0.2.1 pool.example:123` |
| list, as TOML | `odi set ntp.servers '["192.0.2.1"]'`; empty: `odi set ntp.servers '[]'` |
| a value with spaces | quote it: `odi set ssh.authorized_keys 'ssh-ed25519 AAAA... me@host'` |

```
$ odi set vlan.mode pvid
vlan.mode = "pvid"  (pending; reboot)
$ odi unset vlan.mode
vlan.mode = "auto" (default)  (pending; reboot)
$ odi set no.such.key 1
odi: unknown key no.such.key (odi config keys lists them)
```

Exit 1 on an unknown key or a bad value. Cross-key rules (below) are
checked at `apply`.

### config diff

```
odi config diff [applied|startup]
```

Pending (or applied, when there are no edits) against the applied config, or
against `odi.toml` with `startup`. One line per key with its class; then the
`reboot` line if keys wait for a reboot.

```
applied -> pending:
  vlan.mode                              "auto" -> "pvid"  [reboot]
  vlan.vid                               0 -> 91  [reboot]
  management.address                     "192.168.1.1/24" -> "10.0.2.1/24"  [live, confirm]
```

`(unknown keys differ)` when only keys odi doesn't know differ; `no
differences` when nothing does.

### config apply

```
odi config apply [--confirm <time>]
```

Takes the pending config to applied: validates it, runs each changed key's
backend, writes `applied.toml`, and writes the changed reboot keys into
`odi.toml` (only those: live changes stay unsaved until `config save`). Then
deletes `pending.toml`.

```
$ odi config apply
applying 2 changes:
  vlan.mode                              "auto" -> "pvid"  [reboot]
  vlan.vid                               0 -> 91  [reboot]
  omci_app: takes effect at the next boot
startup config written; reboot to use it
```

Refused (exit 1, nothing applied) when:

| Condition | Message |
|---|---|
| a confirm key changes without `--confirm` | `these changes can cut off management; apply them with --confirm <time>:` and the keys |
| a cross-key rule fails | e.g. `vlan.vid is only used with vlan.mode = "pvid"` |
| only one of `identity.mac`, `identity.mac_key` changes | `identity.mac and identity.mac_key change together` |
| a confirm is already waiting | `an apply is waiting for confirmation: odi config confirm, or odi config rollback` |
| reboot keys change and the config partition is not mounted | `the config partition is not mounted: ...` |
| safe mode | `SAFE MODE (...)`: use `set` and `config save` instead |

Cross-key rules: `vlan.vid` must be 0 unless `vlan.mode = "pvid"` (where 0
means the OLT's VID); `identity.mac` and `identity.mac_key` are both `auto` or
both set; `snmp.enable` needs `snmp.community`; `management.gateway` must be on
`management.address`'s subnet; `log.ring_kb` is 4, 8, 16, 32 or 64.

If a backend fails, the apply is undone: the steps that worked go back
through the same backends (`rolling back N keys`), `applied.toml` and
`odi.toml` stay as they were, and exit 1. Without `--confirm` the pending
config is kept (fix it and apply again); with `--confirm` this is the
confirm's rollback. A step that fails again on the way back is reported
(`rolling back: N steps failed too`).

`odi config apply` with no pending file prints `nothing to apply (no pending
changes)`; with a pending file equal to applied, `no changes`.

### config apply --confirm, confirm, rollback

`<time>` is 30 s to 24 h: `90`, `90s`, `5m`, `1h`.

```
$ odi config apply --confirm 5m
applying 1 change:
  management.address                     "192.168.1.1/24" -> "10.0.2.1/24"  [live, confirm]
  ...
  management 10.0.2.1/24 on br0
run `odi config confirm` within 300 s, or this is rolled back
$ odi config confirm
confirmed
```

| Step | Live keys | Reboot keys |
|---|---|---|
| `apply --confirm` | saves applied as the rollback point, applies, starts the timer | also saves `odi.toml` (as `odi.toml.prev`; none if there was no `odi.toml`), writes the new `odi.toml`, and `/var/config/odi.confirm` |
| `confirm` in time | rollback point dropped | the same |
| `rollback`, or the time runs out | the old applied config goes back through the same backends | also the old `odi.toml` (or none, as before) |
| reboot before confirming | nothing to undo (the reboot did) | the next boot is the **trial**: the timer restarts from boot; `odi config confirm` keeps it, otherwise the old `odi.toml` comes back and the stick reboots. A second boot without a confirm also restores it |

The confirm is a small state machine (`fw/odi/src/confirm.h`): idle, armed,
and trial (an armed reboot-class change across a reboot). The rollback point
is the applied config, plus `odi.toml.prev` when the apply wrote `odi.toml`.
Only a reboot-class confirm writes to flash (`/var/config/odi.confirm`).

`odi` requires `--confirm` whenever a change could cut off management, which
covers the lockout traps in [AGENTS.md](../AGENTS.md#lockout-traps):

| Trap | Guard |
|---|---|
| VLAN filtering enabled while port 0's PVID is 0 | `odi` never enables VLAN filtering on its own; in pvid mode with no VID known `omci_app` runs with its manual PVID off, as in auto, and `management.vlan` or a reserved VLAN is never taken as the OLT's VID |
| A `LAN_SDS_MODE` the host can't link with | the default is `auto`, which keeps searching; any change to `host.sds_mode` needs `--confirm <time>` and is reboot-class: the old mode comes back on the following boot if nobody confirms |
| `ELAN_MAC_ADDR` without a matching `MAC_KEY` | `identity.mac` and `mac_key` are editable but must change together (both `auto` or both set), only with `--confirm`; in the trial boot, if `omci_app` is gone at three checks in a row (it exits on `mac_check fail`), `odi` restores the old startup config and reboots |
| Management address, SSH keys | live + confirm |
| Management VLAN, SSH port | reboot + confirm |

During a trial after an `identity.mac` change, `omci_app` missing at three
checks in a row (5 s apart; it exits on `mac_check fail`) rolls back at once.
The timer is `odi daemon` (every 5 s), or a detached `odi config tick` child
when no daemon runs. `odi config save` and a second `apply` are refused
while a confirm waits. `confirm` and `rollback` with nothing waiting exit 1
(`nothing is waiting for confirmation`).

```
$ odi config rollback
rolling back 1 key
  ...
  management 192.168.1.1/24 on br0
```

### config save

Writes the applied config to `/var/config/odi.toml` (atomically; skipped when
unchanged: `startup config already up to date`). Pending edits are not saved
(a note says so). Refused while a confirm waits or when the config partition
is not mounted. In safe mode it writes the pending edits to `odi.toml` instead
([safe mode](#system-safe-mode)).

An apply writes only its reboot keys to `odi.toml`; live changes stick across
a reboot only once saved.

### config show

```
odi config show [pending|applied|startup] [--all] [--reveal]
```

The keys set in a config (default: pending, else applied), as TOML. `--all`
adds every default, marked `# default`. Secrets show as `(set, hidden)`
unless `--reveal`. Unknown keys are listed as comments.

```
$ odi config show --all
[identity]
gpon_sn = "ABCDxxxxxxxx"
ploam_password = (set, hidden)
...
[vlan]
mode = "auto"  # default
```

### config keys

`odi config keys`: every key with its class, `confirm` flag, default, help and
allowed values. `odi config keys --markdown` prints
[odi-reference.md](odi-reference.md).

```
vlan.vid                                 reboot        default 0
    vlan.mode = pvid: the PON-side VID, never the LAN-side one the OLT translates; 0: the VID of the OLT's own rule, read in O5 and followed when it changes
    0..4094
management.address                       live          confirm default "192.168.1.1/24"
    management address on br0, a.b.c.d/n
```

### config boot, config tick

Internal. `odi init` runs the boot step (a pending confirm across the reboot:
start the trial, or restore the old `odi.toml` and boot on with it); `tick`
checks a pending confirm's deadline once (the timer, `odi daemon`). Exit 0 when
done, 1 when a step failed (a restore, or the reboot a rollback asks for).

## import

```
odi import
```

Reads the stock base's `/var/config/lastgood_hs.xml` and `lastgood.xml` into
the pending config, for review with `odi config diff`. `odi init` does the
same into `odi.toml` on the first boot (no `odi.toml` yet).

It carries over the essentials: the management address, the GPON identity
(serial, PLOAM password, LOID, vendor ID, hardware serial and versions), the
MAC with its `MAC_KEY` (only as a pair), the OMCI options the stock XML holds,
and the VLAN when stock had manual PVID. Everything else starts at the
default. Values it can't map are named (`import: ...`) and left at the
default.

```
$ odi import
import: vlan.mode: VLAN_MANU_MODE 0 has no odi equivalent; kept auto
12 stock settings imported into the pending config; review with odi config diff
```

Exit 1 when neither file exists or the result doesn't validate.

## system firmware

```
odi system firmware install --manifest <rootfs.bin.manifest> [<image>]
odi system firmware install --commit
odi system firmware status
```

**install** writes an image built by `fw/build-image.sh` to the inactive bank
and arms a one-time trial boot. The image comes from the file, or stdin
(refused from a terminal). The sidecar manifest must name this device and
partition size; the image is streamed one erase block at a time (no copy in
RAM), the partition's padded MD5 and the image size must match the manifest,
and the running kernel is copied to the inactive kernel partition and
checked. Only then is `sw_tryactive` set. Refused when a trial is already
armed. Any failure leaves the boot settings alone (`bank N is not usable now;
boot settings untouched`).

On a trial boot not committed yet, the inactive bank is the committed one, so
install first commits the running bank (`sw_commit was not the running bank:
set to N`). If that fails, or the trial guard has not passed the running bank
yet, nothing is written.

```sh
scp rootfs.bin.manifest root@10.0.2.1:/var/tmp/rootfs.manifest
ssh root@10.0.2.1 'odi system firmware install --manifest /var/tmp/rootfs.manifest' < rootfs.bin
```

```
image 0.1.0+g411080a1b2c3 (commit 411080a1b2c3), built ..., for dfp-34x-2iy3
running bank 1; writing bank 0 (mtd4 kernel, mtd5 rootfs)
rootfs: 2080768 bytes written, md5 <padded md5> (want <padded md5>)
kernel: copied from mtd6, md5 <md5>
armed: the next boot tries bank 0 once; a power cycle after it returns to bank 1.
Once it works: odi system firmware install --commit
```

Then `reboot`. The [trial guard](design/upgrade.md#the-trial-guard) reboots
back to the committed bank unless the trial is healthy within
`system.trial_timeout`.

**--commit**: `sw_commit` = the running bank, and stops an armed guard.

```
committed: bank 0 boots from now on
trial guard stopped
```

`bank N is already committed` when it is.

**status**: running bank, what each bank holds, the software version the OLT
is told, trial and guard state.

```
running     bank 0 (mtd4 kernel, mtd5 rootfs)
banks       0: yMod 0.1.0+g411080a1b2c3 (running); 1: stock V1.1.4-250620 (committed)
olt version V1.1.4-250620
trial       yes: bank 0 runs once; a reboot returns to bank 1
guard       armed: reboots in 141 s unless healthy (timeout 180 s)
  health    init ok, ssh ok, daemon ok, omci_app ok, host link ok, host unicast none yet
  keep it:  odi system firmware install --commit
```

`banks`: the running bank's version comes from its own manifest, the other
bank's from the image on it, whoever wrote that. Instead of a version it can
say `no valid image` (empty, half written or damaged), `unknown firmware` (an
image that is neither yMod nor stock) or `unknown (<reason>)`. An image has no
overall checksum, so a version does not prove the rest of the bank intact.
`trial at the next boot` marks an armed bank.

`olt version` is what `flash get OMCI_SW_VER1` (bank 0) or `OMCI_SW_VER2`
(bank 1) answers `omci_app` ([versions](design/omci.md)); it says nothing about
the firmware on the bank.

Guard states: `armed`, `stood down: the boot was healthy`, `stopped:
committed`, `rebooting: <reason>`, `not armed (no <file>)`; `trial       no
(bank N is committed)` on a committed boot. Only odi changes bank variables: `nv` refuses them
([shims](#shims-nv-and-flash)), so the OLT can't activate or commit an image.

## system safe-mode

```
odi system safe-mode [off]
```

Without `off`: the same as `odi show system`. `off`: sets the count of
unhealthy boots to 0, so the next boot uses `odi.toml` again (reboot to leave
safe mode); outside safe mode it prints `boot-loop count cleared`.

A config that breaks the boot every time (a key that hangs a driver, a
management address nobody can reach, `omci_app` taking the stick down) must
not need the serial console to undo.

- `/var/config/odi.boots` counts the boots in a row that were not
  healthy. `odi init` adds one as soon as the config partition is mounted,
  before anything that could hang; `odi daemon` sets it back to 0 once it
  has run 120 s with something listening on `ssh.port`. A boot that ends
  sooner, or never gets SSH up, stays counted, whatever ended it (the
  watchdog, a panic, a power cycle by someone giving up).
- After `system.safe_mode.boots` such boots (**3** by default; 0 = never,
  the boots are still counted and shown; when `odi.toml` does not parse,
  3), `odi init` runs in safe mode: `odi.toml` is not used; the stick runs on the built-in defaults, so management is on
  `192.168.1.1/24` untagged with only the SSH keys baked into the image,
  and **`omci_app` is not started** (the identity is in `odi.toml`, and
  `omci_app` with a wrong serial is no use; started on defaults it would
  also be one more thing that can crash). Nor is the laser chip's setup run.
  Only `[log]` and `[snmp]` are
  taken from `odi.toml`, when they are valid, so the alarm reaches the
  syslog server and the trap receivers.
- Loud: `odi init` prints `SAFE MODE: 3 boots in a row were not healthy
  ...` at kernel level crit; the daemon logs it at alert and sends
  `ymodSafeMode` (repeated every `snmp.trap_repeat` s); `odi show status`
  starts with a `SAFE MODE` line, and `odi show system` says why, the count
  and the banks.
- The config commands still work, on `odi.toml`: `odi set` edits a pending
  copy of it, `odi config show pending|startup` and `config diff` show it,
  `odi config save` writes it. `config apply` is refused (the running
  config is the defaults on purpose).
- SSH logins get BusyBox ash, not yash: `odi init` mounts
  `/etc/odi/passwd.safe` over `/etc/passwd` ([Login shell](design/ssh.md)).
- `odi system safe-mode off` sets the count to 0: the next boot uses
  `odi.toml` again. A healthy boot in safe mode does not clear the count,
  or a broken config would loop again.
- With the config partition not mounted there is nothing to count: the
  stick runs on defaults anyway.

```
boot-loop count cleared: the next boot uses odi.toml (reboot to leave safe mode)
```

## system backup and restore

```
odi system backup [<file>]
odi system restore [<file>] [--force] [--confirm <time>]
```

**backup** writes one archive with what makes this stick this ONU:
`odi.toml` (with the GPON serial, PLOAM password, LOID, `identity.mac` and
`mac_key`), the SSH host key, and the stock `lastgood_hs.xml` and
`lastgood.xml` (factory MAC and hardware identity), to the file (mode 600)
or stdout (refused to a terminal). It holds the identity and secrets: keep
it like a password. The archive is text framing around the files:
`odi-backup 1`, a `created` line with the time and odi version, a `file
<name> <bytes> <md5>` line before each file, and `end <md5>` over
everything before it.

```sh
ssh root@10.0.2.1 odi system backup > stick.odibk
```

**restore** checks the whole archive (format, version, the fixed list of
names, sizes, every MD5, and that its `odi.toml` validates) in
`/var/run/odi/restore` before writing anything, lists each file
(`replaced`, `the same`, `not in the backup: left as it is`) and the
settings that change, and asks. `--force` skips the question; a backup on
stdin needs it. It then writes the host key and XML and applies the config
through `config apply`: confirm keys need `--confirm <time>`. With nothing
left to confirm the result is saved to `odi.toml`; otherwise `odi config
confirm`, then `odi config save`.

```sh
ssh root@10.0.2.1 odi system restore --force --confirm 5m < stick.odibk
```

In safe mode restore writes `odi.toml` for the next normal boot and refuses
a MAC change.

## probe

```
odi probe [-v]
```

Read-only RTDRV layout check: each `get` call with its sockopt number, raw
reply and decoded value, plus the `diag` command that shows the same value for
comparison. `-v` adds more raw output. Used to check the
layouts ([stick-tests.md, Testing on a
stick](design/stick-tests.md#testing-on-a-stick)).

```
odi probe: read-only RTDRV gets; compare each decoded value with the diag command shown.

rtk_gpon_ponStatus_get()  get opt ... len ...: ok
    raw   ...
    diag  diag gpon get onu-state
    value state=5 (O5 operation)
```

## version

`odi version`: yMod's version and the running image's manifest
(`/etc/odi/manifest`). `odi --version`: the version only.

```
odi         0.1.0+g411080a1b2c3
image       0.1.0+g411080a1b2c3
commit      411080a1b2c3...
built       ...
device      dfp-34x-2iy3
payload     sha256 ...
```

## init, daemon, sshd, clock

Run by the image's `rcS` and `inittab`, not by hand.

| Command | Does |
|---|---|
| `odi init` | the boot sequence, one `odi init: <step>` line per step: trial guard, config partition, clock, config (first-boot import, a pending confirm), host name, host SerDes, forwarding engine (`RG` on the 2IY3), laser driver (2IY3), OMCI driver, host EEPROM (2IY3), management, switch, OMCI (files, `omci_app`), laser driver (2C3), PON LED, laser pins, SSH, watchdog. Ends `odi init: done, N failures`; kept in `/var/log/odi-init.log`. Exit 0 when nothing failed, else 1 |
| `odi daemon [--foreground] [--passes <n>]` | the resident daemon: log ring and remote syslog, NTP, DNS, SNMP, `/metrics`, `br0`'s port, the PON CDR reset, the host SerDes search, `omci_app` supervision (a restart runs it with this boot's reboot keys), PON stall recovery, host link drop, confirm deadlines, re-asserting the management trap and enforced switch settings. Refuses to start while another runs. `--foreground` also prints its lines on stderr; `--passes <n>` runs n passes and exits (tests) |
| `odi sshd` | execs dropbear: key-only, port `ssh.port`, the host key in `/var/config` |
| `odi clock save` | saves the time to `/var/config/odi.clock` (the stick has no RTC); `inittab`'s shutdown action |

## Shims: nv and flash

`/bin/nv` and `/bin/flash` (also `/etc/scripts/flash`) are links to `odi`.

| Call | Behaviour |
|---|---|
| `nv setenv sw_active\|sw_commit\|sw_tryactive\|sw_commit_later ...` | refused (`nv: <var> is managed by odi; not changed`, exit 1), logged to the kernel log |
| any other `nv ...` | passed to the stock `/bin/nv.real` |
| `flash get <KEY>` | `KEY=value` from the config this boot runs (an applied reboot key waits for the reboot), for the keys `omci_app` reads; the vendor's failure line for any other key, exit 0 |
| `flash set <KEY> <value>` | kept in RAM until reboot and logged; never written to flash |
| `flash all` | every key the shim answers |
| `flash default ...` | refused, exit 1 |
| anything else, or `set` without a valid key and value | usage on stderr, exit 2 |

`odi flash ...` is the same as `flash ...`.

## Debug image only

A debug image (`ODI_DEBUG=1 fw/build-image.sh ...`) is for trial boots on a
stick that may become unreachable: it keeps a boot log on the config partition,
which the stock base can still read after a fallback. These commands exist only
there ([first-flash.md, Debug image](models/dfp-34x-2iy3/first-flash.md#debug-image)):

| Command | Does | Exit |
|---|---|---|
| `odi debug-log [--fresh] boot\|snap\|fast\|link\|pon [text...]` | appends the text, or stdin (16 KiB at most), to this boot's log; `--fresh` turns a ring over first | 0; 1 when there is no log this boot; 2 usage |
| `odi debug-probe state\|switch\|pon\|counters` | read-only RTDRV snapshots for `/etc/odi/debug.sh` | 0; 2 usage |
