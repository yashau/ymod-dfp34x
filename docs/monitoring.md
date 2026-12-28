# Monitoring

Everything here runs inside `odi daemon`: one process, one thread, one
`poll()` loop with a 1-second pass. No extra programs. The daemon reads the
stick into a snapshot every pass (PON state, alarms, signal and sync every
pass; optics every 5th pass) and every interface below answers from that
snapshot. The two PON octet counters are the only values read from the
hardware when asked.

| Interface | Transport | Default | Keys |
|---|---|---|---|
| [SNMP agent and traps](#snmp) | SNMPv2c, UDP 161; traps to UDP 162 | off | [`[snmp]`](odi-toml.md#snmp) |
| [Prometheus `/metrics`](#prometheus-metrics) | HTTP/1.x, TCP 9100 | off | [`[metrics]`](odi-toml.md#metrics) |
| [Syslog](#syslog) | RFC 5424 or RFC 3164 over UDP 514 | log ring only | [`[log]`](odi-toml.md#log) |
| [Events](#events) | log lines, and SNMP traps when `[snmp]` is on | on | `snmp.trap_repeat`, `snmp.rx_power_low` |
| [Time](#time) | SNTP, UDP 123 | off | [`[ntp]`](odi-toml.md#ntp) |
| On the stick | `odi show`, `odi log` | | [odi-cli.md](odi-cli.md#show) |

All keys are `live`: `odi config apply` takes effect on the daemon's next
pass. Host names (trap receivers, syslog targets, NTP servers) go through
the daemon's own non-blocking DNS client, A records only, resolvers
`management.dns`, else `management.gateway` ([DNS](#dns)); `odi show dns
<name>` tests one.

In [safe mode](odi-cli.md#system-safe-mode) only `[log]` and `[snmp]` are
taken from `odi.toml`, so syslog and traps still report it; `/metrics` and
NTP are off.

A value the daemon could not read is left out: SNMP has no instance for it
(GetNext skips it), `/metrics` omits the sample, and a failed read never
counts as a recovery.

## SNMP

Read-only SNMPv2c agent. Off until `snmp.enable = true` and
`snmp.community` is set (`apply` refuses `enable` without a community).

| Request | Answer |
|---|---|
| GetRequest, GetNextRequest, GetBulkRequest | answered |
| SetRequest | `noAccess`, varbinds echoed |
| SNMPv1, SNMPv3, wrong community, source not in `snmp.allowed_sources` | none (dropped silently) |

| Setting | Behaviour |
|---|---|
| `snmp.listen`, `snmp.port` | bind address (empty = all) and UDP port (161). A change reopens the socket; a failed bind is logged and retried when either changes |
| `snmp.allowed_sources` | up to 8 `a.b.c.d` or `a.b.c.d/n`; empty = any |
| `snmp.community` | secret; checked on requests, sent in traps |
| `snmp.sys_name`, `sys_location`, `sys_contact` | `sysName`, `sysLocation`, `sysContact`. An empty `sysName` is `system.hostname` (default `ymod`), never the GPON serial |
| `snmp.trap_receivers` | up to 4 `host[:port]` (162), see [Traps](#traps) |

Limits: datagrams up to 1472 bytes each way; at most 16 varbinds per
request; OIDs of at most 32 arcs; GetBulk `max-repetitions` capped at 64,
the response cut at the last varbind that fits. A Get or GetNext whose
answer does not fit gets `tooBig`. At most 16 requests are served per
wake-up. The parser is strict: definite lengths of at most 2 bytes,
integers that fit their type, nothing after the message.

Requests are answered from the snapshot, so a walk costs no hardware access
except the two octet counters, read when asked. `ymodGponSerial` hands the
GPON serial to anyone with the community; `sysName` and the metrics labels
never carry it. The committed bank comes from the U-Boot environment, mapped
for the read at start and every 5 minutes and unmapped again. Cost: 29 KB of
MIPS code (text +27 KB, `.data` +0.9 KB when it went in) and 7 KB of
`.bss`: 1.5 KB of datagram buffers, 2.8 KB of parsed request, 3 KB of state.
A host build answering walks has 20 KB more anonymous memory than one
without the agent.

```sh
snmpwalk -v2c -c <community> -m +YMOD-MIB -M +fw/odi/mib 10.0.2.1 .1.3.6.1.4.1.1187710599
```

### MIB

[`fw/odi/mib/YMOD-MIB.txt`](../fw/odi/mib/YMOD-MIB.txt) (module `YMOD-MIB`).
The enterprise arc `1.3.6.1.4.1.1187710599` is an unregistered private
number, not an IANA Private Enterprise Number: a random value far above the
assigned range, chosen so that a collision is practically impossible. It is
below 2^31 because net-snmp's MIB parser (5.9.4) sign-extends larger
sub-identifiers, so `snmpwalk`, `snmptrapd` and tools built on net-snmp
could not resolve YMOD-MIB names. One constant, `YMOD_PEN` in
`fw/odi/src/snmp_mib.h`, the MIB, and the [LibreNMS](#librenms) files, which
`tools/check-librenms.py` holds to the MIB. Below, `YMOD` = `1.3.6.1.4.1.1187710599`.
Every object is a scalar (`.0`).

SNMPv2-MIB system group:

| OID | Object | Value |
|---|---|---|
| `1.3.6.1.2.1.1.1.0` | `sysDescr` | `<model> GPON ONU stick, yMod <version>, stock base <base>` |
| `1.3.6.1.2.1.1.2.0` | `sysObjectID` | `YMOD` |
| `1.3.6.1.2.1.1.3.0` | `sysUpTime` | the daemon's uptime, not the kernel's |
| `1.3.6.1.2.1.1.4.0` | `sysContact` | `snmp.sys_contact` |
| `1.3.6.1.2.1.1.5.0` | `sysName` | `snmp.sys_name`, else `system.hostname` |
| `1.3.6.1.2.1.1.6.0` | `sysLocation` | `snmp.sys_location` |

`ymodGpon` (`YMOD.1.1`):

| OID | Object | Syntax | Value |
|---|---|---|---|
| `YMOD.1.1.1.0` | `ymodGponState` | INTEGER | ONU state: 1..7 = O1 initial, O2 standby, O3 serial number, O4 ranging, O5 operation, O6 popup, O7 emergency stop |
| `YMOD.1.1.2.0` | `ymodGponStateDuration` | Gauge32, s | seconds in the current state |
| `YMOD.1.1.3.0` | `ymodGponLastChange` | TimeTicks | `sysUpTime` at the last state change |
| `YMOD.1.1.4.0` .. `YMOD.1.1.10.0` | `ymodGponAlarmLos`, `Lof`, `Lom`, `Sf`, `Sd`, `TxTooLong`, `TxMismatch` | TruthValue | the 7 PON alarms. The last two have no instance while they are [not known](#the-transmitter-alarms) |
| `YMOD.1.1.11.0` | `ymodGponOltMode` | INTEGER | `omci.olt_mode`: generic(0), huawei(1), zte(2), custom(3) |
| `YMOD.1.1.12.0` | `ymodGponSerial` | DisplayString | `identity.gpon_sn` (anyone with the community reads it) |
| `YMOD.1.1.13.0` | `ymodGponSignalDetect` | TruthValue | PON receiver sees light |
| `YMOD.1.1.14.0` | `ymodGponSync` | TruthValue | PON receiver synchronised |
| `YMOD.1.1.15.0` | `ymodGponInOctets` | Counter64 | octets received on the PON port (downstream), read when asked |
| `YMOD.1.1.16.0` | `ymodGponOutOctets` | Counter64 | octets sent on the PON port (upstream), read when asked |
| `YMOD.1.1.17.0` | `ymodGponRecoveryState` | INTEGER | [PON stall recovery](design/daemon.md#pon-stall-recovery): idle(1), stalled(2), recovering(3), blocked(4), disabled(5) |
| `YMOD.1.1.18.0` | `ymodGponRecoveryActions` | Counter32 | recovery actions since the daemon started |
| `YMOD.1.1.19.0` | `ymodGponPvid` | Integer32 | `vlan.mode = "pvid"`: the VID of `omci_app`'s manual PVID; 0 off (auto, safe mode, none known yet) |
| `YMOD.1.1.20.0` | `ymodGponOltVid` | Integer32 | `vlan.mode = "pvid"`: the VID the OLT's rule gives, as last seen this boot; 0 not seen |
| `YMOD.1.1.21.0` | `ymodGponVlanFault` | INTEGER | `vlan.mode = "pvid"`, once the OLT's rules were read: none(0), mismatch(2), unresolved(3), notApplied(4), waiting(6) |
| `YMOD.1.1.22.0` | `ymodGponVlanOltVid` | Integer32 | either mode: the one PON VID of the OLT's rules for the LAN port, as last read; no instance when not read, none or several |
| `YMOD.1.1.23.0` | `ymodGponVlanChanges` | Counter32 | changes of the OLT's VID (`pvid`) or rules (`auto`) since the daemon started |

`ymodOptics` (`YMOD.1.2`), the SFF-8472 words of `rtk_ponmac_transceiver_get`,
read every 5 s:

| OID | Object | Syntax | Unit |
|---|---|---|---|
| `YMOD.1.2.1.0` | `ymodOpticsTemperature` | Integer32 | 0.1 °C (the module's word; stock `diag` invents its own) |
| `YMOD.1.2.2.0` | `ymodOpticsVoltage` | Integer32 | mV |
| `YMOD.1.2.3.0` | `ymodOpticsBias` | Integer32 | µA |
| `YMOD.1.2.4.0` | `ymodOpticsTxPower` | Integer32 | 0.01 dBm; -4000 when the word is 0 |
| `YMOD.1.2.5.0` | `ymodOpticsRxPower` | Integer32 | 0.01 dBm; -4000 when the word is 0 |

`ymodSystem` (`YMOD.1.3`):

| OID | Object | Syntax | Value |
|---|---|---|---|
| `YMOD.1.3.1.0` | `ymodVersion` | DisplayString | yMod version |
| `YMOD.1.3.2.0` | `ymodStockBase` | DisplayString | first word of the stock `/etc/version` |
| `YMOD.1.3.3.0` | `ymodRunningBank` | Integer32 | running bank, from `/proc/cmdline`; -1 unknown |
| `YMOD.1.3.4.0` | `ymodCommittedBank` | Integer32 | U-Boot `sw_commit`, read at start and every 5 min; -1 unknown |
| `YMOD.1.3.5.0` | `ymodFirmwareTrial` | TruthValue | running bank is not the committed one |
| `YMOD.1.3.6.0` | `ymodDaemonUptime` | TimeTicks | same as `sysUpTime` |
| `YMOD.1.3.7.0` | `ymodOmciAppRunning` | TruthValue | `omci_app` at the last check (every 5 s, while `identity.gpon_sn` is set) |
| `YMOD.1.3.8.0` | `ymodOmciAppRestarts` | Counter32 | `omci_app` restarts by the daemon |
| `YMOD.1.3.9.0` | `ymodConfigState` | INTEGER | `config apply --confirm`: idle(0), armed(1), trial(2) |
| `YMOD.1.3.10.0` | `ymodConfigLastEvent` | INTEGER | none(0), applied(1), confirmed(2), rolledBack(3) |
| `YMOD.1.3.11.0` | `ymodConfigLastEventTime` | TimeTicks | `sysUpTime` of that event; 0 if none |
| `YMOD.1.3.12.0` | `ymodHostLinkDropped` | TruthValue | [host link drop](design/daemon.md#host-link-drop) has the link down |
| `YMOD.1.3.13.0` | `ymodSafeModeActive` | TruthValue | this boot runs in safe mode |
| `YMOD.1.3.14.0` | `ymodRebootState` | INTEGER | no(0), yes(1): something waits for a reboot, or one would clean up; required(2): a function is down or wrong until one |
| `YMOD.1.3.15.0` | `ymodRebootReasons` | DisplayString | why: `<reason>: <text>; ...` ([What is not fine](#what-is-not-fine)); empty when none |
| `YMOD.1.3.16.0` | `ymodProblems` | DisplayString | everything else that is not fine, the same way |

`ymodResources` (`YMOD.1.5`), [resource use](#resource-use):

| OID | Object | Syntax | Value |
|---|---|---|---|
| `YMOD.1.5.1.0` | `ymodMemTotal` | Gauge32, kB | `MemTotal` of `/proc/meminfo` |
| `YMOD.1.5.2.0` | `ymodMemFree` | Gauge32, kB | `MemFree` |
| `YMOD.1.5.3.0` | `ymodMemBuffers` | Gauge32, kB | `Buffers` |
| `YMOD.1.5.4.0` | `ymodMemCached` | Gauge32, kB | `Cached`, the files in `/var` (a ramfs, never freed) included |
| `YMOD.1.5.5.0` | `ymodMemSlabReclaimable` | Gauge32, kB | `SReclaimable` |
| `YMOD.1.5.6.0` | `ymodMemSlabUnreclaimable` | Gauge32, kB | `SUnreclaim` |
| `YMOD.1.5.7.0` .. `YMOD.1.5.9.0` | `ymodLoad1`, `ymodLoad5`, `ymodLoad15` | Gauge32, 0.01 | load average, 1, 5 and 15 min; idle is about 2, as the kernel threads `watchdog` and `led_swBlink` sleep uninterruptibly |
| `YMOD.1.5.10.0` .. `YMOD.1.5.16.0` | `ymodCpuUser`, `Nice`, `System`, `Idle`, `IoWait`, `Irq`, `SoftIrq` | Counter64, 0.01 s | CPU time by mode since the kernel started |
| `YMOD.1.5.17.0` | `ymodKernelUptime` | TimeTicks | since the kernel started |
| `YMOD.1.5.18.0`, `YMOD.1.5.19.0` | `ymodConfigFsSize`, `ymodConfigFsFree` | Gauge32, kB | the config partition; no instance while it is not mounted |
| `YMOD.1.5.20.0` | `ymodProcesses` | Gauge32 | processes, kernel threads included |
| `YMOD.1.5.21.0` | `ymodDaemonRss` | Gauge32, kB | the yMod daemon's resident memory (`VmRSS`) |
| `YMOD.1.5.22.0` | `ymodDaemonCpu` | Counter64, 0.01 s | its CPU time |
| `YMOD.1.5.23.0` | `ymodDaemonOpenFiles` | Gauge32 | its open file descriptors |
| `YMOD.1.5.24.0`, `YMOD.1.5.25.0` | `ymodOmciAppRss`, `ymodOmciAppCpu` | as above | `omci_app`'s; no instance while it does not run |
| `YMOD.1.5.26.0`, `YMOD.1.5.27.0` | `ymodSshRss`, `ymodSshCpu` | as above | the listening dropbear's; a session is a process of its own |

`ymodEvent` (`YMOD.1.4`), accessible-for-notify (in traps only):

| OID | Object | Value |
|---|---|---|
| `YMOD.1.4.1.0` | `ymodEventAlarm` | los(1), lof(2), lom(3), sf(4), sd(5), txTooLong(6), txMismatch(7) |
| `YMOD.1.4.2.0` | `ymodEventRepeat` | Unsigned32: 0 first report, n the n-th repeat; always 0 in `ymodPonRecovery` and in a `ymodVlanVid` learned or inEffect |
| `YMOD.1.4.3.0` | `ymodEventAction` | omciRestart(1), ponReset(2) |
| `YMOD.1.4.4.0` | `ymodEventAttempt` | Unsigned32: the action's number in this stall, from 1 |
| `YMOD.1.4.5.0` | `ymodEventVlan` | learned(1), mismatch(2), unresolved(3), notApplied(4), inEffect(5), waiting(6) |
| `YMOD.1.4.6.0` | `ymodEventVidFrom` | Integer32: the VID before, for learned and inEffect; else 0 |
| `YMOD.1.4.7.0`, `YMOD.1.4.8.0` | `ymodEventRulesOld`, `ymodEventRulesNew` | DisplayString: `C-VID 81 -> PON 91, untagged -> PON 85` (what changed first, `, ...` when cut), `no rule`, or `PON 91 (in an earlier boot)` |
| `YMOD.1.4.9.0` | `ymodEventReason` | INTEGER: the reason, numbered as in [What is not fine](#what-is-not-fine) |
| `YMOD.1.4.10.0` | `ymodEventText` | DisplayString: the log line's text |
| `YMOD.1.4.11.0` | `ymodEventAfter` | Gauge32, s: how long what is over lasted |

### Traps

SNMPv2-Trap PDUs from the agent's socket (so they leave from
`snmp.port`) to every `snmp.trap_receivers` entry, with the community.
Varbinds: `sysUpTime.0`, `snmpTrapOID.0`, then the objects listed in
[Events](#events), then `ymodEventRepeat` (and `ymodEventVidFrom` in
`ymodVlanVid`). An object that can't be read at
that moment is sent as NULL.

- `coldStart` (`1.3.6.1.6.3.1.1.5.1`) is sent when the daemon starts: the
  reboot (or daemon restart) signal. It waits for a receiver name still
  being resolved and is dropped if the name does not resolve.
- Any other trap to a receiver whose name has not resolved is dropped;
  the log gets a `trapReceiver` warning once per reason, and a notice when
  it resolves again. A failed send makes the name be looked up again.
- No traps without `snmp.enable` and a community; the events are still
  logged.

### LibreNMS

An OS definition, `ymod`, checked with LibreNMS 26.12.2. Three files,
under LibreNMS' own directory (`/opt/librenms`):

| From | To |
|---|---|
| [`fw/odi/mib/YMOD-MIB.txt`](../fw/odi/mib/YMOD-MIB.txt) | `mibs/ymod/YMOD-MIB` |
| [`fw/odi/mib/librenms/os_detection/ymod.yaml`](../fw/odi/mib/librenms/os_detection/ymod.yaml) | `resources/definitions/os_detection/ymod.yaml` |
| [`fw/odi/mib/librenms/os_discovery/ymod.yaml`](../fw/odi/mib/librenms/os_discovery/ymod.yaml) | `resources/definitions/os_discovery/ymod.yaml` |

Then `lnms device:add -2 -c <community> <stick>`, one stick at a time: two
first discoveries at once can leave state sensors without labels
(`lnms device:discover <id> -m sensors` again mends it). The stick is found by
`sysObjectID`; if it shows as `generic`, LibreNMS had its OS list cached:
`lnms device:discover <id> -m os`. Shown: hardware, version, stock base; optics; the ONU state,
alarms, recovery, VLAN fault, `omci_app`, trial, safe mode and reboot as
states; counts, load and run times; memory, and that of the yMod daemon,
`omci_app` and the SSH server, as memory pools; the config partition as
storage. The GPON serial is left out: it is an identity.

- PON octets and CPU time are sensors (bit/s, percent), as there is no
  IF-MIB for a port and LibreNMS' processors need a ready percentage. Their
  graphs are the rate, from the second poll on; a reboot of the stick
  leaves one negative spike. The number beside the graph is LibreNMS'
  estimate from the last two different readings: wrong until the counter
  has moved between two polls.
- No limits are set. LibreNMS makes its own for temperature and voltage from
  the first value it reads (`sensors.guess_limits`), and warns for memory at
  90 % and storage at 80 %.
- Memory "used" is without buffers and cache, so it leaves out the files in
  `/var`, which can't be freed.
- LibreNMS records a sensor whose object has no instance as 0, and a memory
  pool then keeps its last value. The VLAN fault exists in `vlan.mode =
  "pvid"` only; run `lnms device:discover` after changing the mode.
- LibreNMS' device uptime is `sysUpTime`, the daemon's.
- A TruthValue is 1 for true and 2 for false: "alarm raised" is `= 1`, not
  `> 0`, in an alert rule or a dashboard.
- A poll takes 2 to 3 s. If it takes much longer, look at LibreNMS' datastore
  first (InfluxDB without `influxdb.batch_size` writes each point by itself).

Traps need the MIB in `snmptrapd`, and the stick's `snmp.trap_receivers` to
name LibreNMS:

```sh
snmptrapd -f -m IF-MIB:YMOD-MIB -M /opt/librenms/mibs:/opt/librenms/mibs/ymod
```

There are no trap handlers: a trap is a line of type `trap` in the device's
event log, `YMOD-MIB::ymodGponDown`, with its objects when
`snmptraps.eventlog_detailed` is on.

## Prometheus metrics

`GET /metrics` on plain HTTP, Prometheus text format 0.0.4
(`Content-Type: text/plain; version=0.0.4; charset=utf-8`). Off until
`metrics.enable = true`. `metrics.listen` (empty = all) and `metrics.port`
(9100); `metrics.allowed_sources` (up to 8 `a.b.c.d[/n]`, empty = any): any
other source's connection is closed at once. No TLS, no authentication.

| Request | Status |
|---|---|
| `GET /metrics`, HTTP/1.0 or 1.1, no body | 200 |
| other path (no query strings) | 404 |
| other method | 405, `Allow: GET` |
| other HTTP version | 505 |
| head larger than 1024 bytes | 431 |
| bare LF, NUL, more than 32 headers, `Transfer-Encoding`, `Content-Length` other than 0, bytes after the head | 400 |

One connection at a time, 3 s for request and answer, then closed
(`Connection: close`); others wait in the listen backlog (4). The parser is
a pure function, fuzzed (`fw/odi/fuzz/fuzz_metrics.c`), and checked against
`promtool` and a Prometheus server in `fw/odi/tests/metrics-interop.sh`.

```yaml
scrape_configs:
  - job_name: ymod
    static_configs:
      - targets: ["10.0.2.1:9100"]
```

Every metric, in output order:

| Metric | Type | Labels | Meaning | Present |
|---|---|---|---|---|
| `ymod_info` | gauge, always 1 | `version`, `stock_base`, `model` | yMod version, stock base, the [model the image was built for](odi-cli.md#odi-show-system) | always |
| `ymod_daemon_uptime_seconds` | gauge | | seconds since `odi daemon` started | always |
| `ymod_gpon_state` | gauge | | ONU state 1..7 (O1..O7; 5 = operation) | state read |
| `ymod_gpon_state_seconds` | gauge | | seconds in the current state | state read |
| `ymod_gpon_alarm` | gauge | `alarm`: `los`, `lof`, `lom`, `sf`, `sd`, `tx_too_long`, `tx_mismatch` | 1 raised, 0 not | alarms read; the last two also only while [known](#the-transmitter-alarms) |
| `ymod_gpon_signal_detect` | gauge | | 1 light detected | link read |
| `ymod_gpon_sync` | gauge | | 1 downstream sync | link read |
| `ymod_gpon_receive_bytes_total` | counter | | octets received on the PON port | counter read |
| `ymod_gpon_transmit_bytes_total` | counter | | octets sent on the PON port | counter read |
| `ymod_gpon_recovery_state` | gauge (state set) | `state`: `idle`, `stalled`, `recovering`, `blocked`, `disabled` | 1 for the current state, 0 for the others | recovery state known |
| `ymod_gpon_recovery_actions_total` | counter | | PON stall recovery actions | always |
| `ymod_vlan_vid` | gauge | | the VID of `omci_app`'s manual PVID | `vlan.mode = "pvid"`, while it is on |
| `ymod_vlan_olt_vid` | gauge | | the one PON VID of the OLT's rules for the LAN port, as last read | rules read, and they give one VID |
| `ymod_vlan_fault` | gauge | `reason`: `mismatch`, `unresolved`, `not_applied`, `waiting` | 1 while that fault holds | `vlan.mode = "pvid"`, rules read |
| `ymod_vlan_changes_total` | counter | | changes of the OLT's VID (`pvid`) or rules (`auto`) | always |
| `ymod_optics_temperature_celsius` | gauge | | transceiver temperature, °C | optics read |
| `ymod_optics_voltage_volts` | gauge | | supply voltage, V | optics read |
| `ymod_optics_bias_amperes` | gauge | | laser bias, A | optics read |
| `ymod_optics_tx_power_dbm` | gauge | | TX power, dBm (-40 when the word is 0) | optics read |
| `ymod_optics_rx_power_dbm` | gauge | | RX power, dBm (-40 when the word is 0) | optics read |
| `ymod_omci_app_up` | gauge | | 1 `omci_app` running at the last check | after the first check |
| `ymod_omci_app_restarts_total` | counter | | `omci_app` restarts by the daemon | always |
| `ymod_config_rollbacks_total` | counter | | `config apply --confirm` rollbacks the daemon saw | always |
| `ymod_host_link_dropped` | gauge | | 1 while odi holds the host link down | always |
| `ymod_firmware_bank` | gauge | `bank`: `running`, `committed` | bank number, 0 or 1 | per label, when known |
| `ymod_reboot` | gauge | `reason`, `need`: `required`, `advised`, `pending` | 1 while a reboot is needed for that [reason](#what-is-not-fine) | per reason, when known |
| `ymod_problem` | gauge | `reason` | 1 while that [state](#what-is-not-fine) holds | per reason, when known |
| `ymod_reasserts_total` | counter | `what`: `storm_control`, `mac_table`, `br0_port`, `mgmt_trap` | what something else on the stick changed and odi put back | always |
| `ymod_memory_total_bytes` | gauge | | `MemTotal` of `/proc/meminfo` | value read |
| `ymod_memory_free_bytes` | gauge | | `MemFree` | value read |
| `ymod_memory_buffers_bytes` | gauge | | `Buffers` | value read |
| `ymod_memory_cached_bytes` | gauge | | `Cached`, the files in `/var` included | value read |
| `ymod_memory_slab_reclaimable_bytes` | gauge | | `SReclaimable` | value read |
| `ymod_memory_slab_unreclaimable_bytes` | gauge | | `SUnreclaim` | value read |
| `ymod_load1`, `ymod_load5`, `ymod_load15` | gauge | | load average | value read |
| `ymod_cpu_seconds_total` | counter | `mode`: `user`, `nice`, `system`, `idle`, `iowait`, `irq`, `softirq` | CPU time since the kernel started | value read |
| `ymod_uptime_seconds` | gauge | | seconds since the kernel started | value read |
| `ymod_filesystem_size_bytes`, `ymod_filesystem_free_bytes` | gauge | `mount`: `/var/config` | the config partition | mounted |
| `ymod_processes` | gauge | | processes, kernel threads included | value read |
| `ymod_process_resident_memory_bytes` | gauge | `process`: `odi` (the daemon), `omci_app`, `dropbear` (the listener) | `VmRSS` | per process, while it runs |
| `ymod_process_cpu_seconds_total` | counter | `process` | CPU time; from 0 again when the process restarts | per process, while it runs |
| `ymod_process_open_fds` | gauge | `process`: `odi` | open file descriptors | value read |

The daemon's own counters restart at 0 with it; the PON byte counters are
the switch's and do not. Label values are printable ASCII
with `\` and `"` escaped. Useful expressions:

```
ymod_gpon_state != 5                                  # not in operation
max by (instance) (ymod_gpon_alarm) == 1              # any PON alarm
ymod_optics_rx_power_dbm < -27                        # weak signal
increase(ymod_vlan_changes_total[1h]) > 0             # the OLT changed the VLAN
max by (instance) (ymod_vlan_fault) == 1              # VLAN fault: no or doubtful service
max by (instance) (ymod_reboot{need="required"}) == 1 # down or wrong until a reboot
ymod_memory_free_bytes + ymod_memory_buffers_bytes + ymod_memory_cached_bytes < 8e6   # memory runs out
deriv(ymod_process_resident_memory_bytes{process="odi"}[6h]) > 1   # odi grows: over 3.6 kB an hour
1 - rate(ymod_cpu_seconds_total{mode="idle"}[5m])     # CPU in use, 0 to 1
ymod_problem == 1                                     # everything else that is not fine
ymod_firmware_bank{bank="running"} != ignoring(bank) ymod_firmware_bank{bank="committed"}   # trial boot
```

### Resource use

`ymodResources` and the metrics from `ymod_memory_total_bytes` on come from
one reader (`fw/odi/src/res.c`), so they agree. It reads when a poll asks for
one of them, at most once a second: 8 files in `/proc` and `/var/run`, two
directory listings and one `statfs`. None of them touches the flash.

- The kernel counts CPU time by its 10 ms tick: work that is over between
  two ticks is not seen, so a process that wakes briefly and often may show
  less than it uses.
- `omci_app` is the one `odi daemon` last saw (every 5 s), so there is none
  without `identity.gpon_sn`.
- `/var` has no size: it is a ramfs. What it holds is in `Cached`. This
  kernel has no `MemAvailable`; its steal and guest times are always 0.

## Syslog

`odi daemon` collects every log line on the stick into one ring in RAM and
forwards it over UDP. Nothing is written to flash.

| Source | Facility | Severity | APP-NAME | PROCID |
|---|---|---|---|---|
| `/proc/kmsg`: the kernel | `kern` | the printk level (0 emerg .. 7 debug; a line without one: 4, the kernel's default) | `kernel` | `-` |
| `/proc/kmsg`: lines odi wrote to `/dev/kmsg` (`odi init`, the trial guard, the `nv` shim; they start with `odi`) | `daemon` | the level odi gave (`odi init`: info, failures err) | `odi` | `-` |
| `omci_app`'s stdout and stderr | `daemon` | info (it prints no levels) | `omci_app` | its pid |
| `/dev/log`: `syslog(3)` (dropbear, busybox tools) and odi's commands | as sent | as sent | the tag | the pid |
| `odi daemon`'s own lines and [events](#events) | `daemon` | per event | `odi` | the daemon's pid |

`/proc/kmsg` hands out each line once, to the daemon; `dmesg` still shows
the kernel's buffer. Not stored: the rule dump the daemon's own
[VLAN scan](design/vlan.md) makes the kernel print. That buffer is 4 KiB and
a boot can print more, so `odi init`, which runs first, moves what it holds to
`/var/run/odi/boot-kmsg` (RAM, at most 16 KiB) as it goes; the daemon logs that
file and removes it. Of what the kernel prints before `odi init`, the last
4 KiB are kept. Lines from before the daemon started carry their printk
timestamp turned into uptime, or without one the daemon's start.
`omci_app` writes into a FIFO,
`/var/run/odi/omci-out`, opened non-blocking: while the daemon is gone the
pipe (64 KiB) fills and `omci_app`'s writes fail instead of stalling it.

`omci_app`'s `Send alarm notify fail: Anig, 0x8001` is logged in other words.
Every second in O5 it compares Rx power, Tx power and laser bias with the
ANI-G thresholds, without hysteresis, and prints that line each time one
crosses its threshold, either way: a reading close to one does so again and
again. It says nothing about bit errors, and nothing failed: the default
`omci.custom.me` (bit 0x1000, `me_00001000.so`) keeps alarms from the OLT. The
first line is logged with the readings odi has, the rest are counted, one line
an hour; after an hour without one the next is a first one again:

```
Rx power, Tx power or laser bias crossed an ANI-G threshold; not sent to the OLT (omci.custom.me). omci_app doesn't say which or when, and its output comes late; odi last read Rx -25.40 dBm, Tx 2.63 dBm, bias 12.05 mA
ANI-G threshold crossings: 110 more read from omci_app in the last 1h 0m; they may be older
```

`omci_app` writes when its 4 KiB buffer is full, so up to 111 of them arrive
at once, with the time they arrived. The same line for another ME or class, or
without that bit, is logged as it is.

The ring is `/var/run/odi/log`, `log.ring_kb` KiB (default 16; 4, 8, 16, 32
or 64), on the RAM file system: nothing is ever written to flash. The daemon
maps the file shared and writes records into it; `odi log` maps the same file
read-only. A file instead of a socket the daemon serves:

- no server code in a single-threaded daemon, and a slow or stuck `odi log
  -f` can't stall it or make it buffer;
- the ring outlives a daemon restart (init respawns it; the lines before the
  crash are still there, which is when they matter);
- the pages are counted once: the file is the ring.

The cost is that `odi log -f` polls (every 250 ms). The writer drops whole
records from the oldest end before it overwrites them and publishes the new
end last; a reader that copied a record checks the oldest end has not passed
it, so it never shows a torn line (the stick has one CPU). A new `log.ring_kb`
re-makes the file, keeping the newest lines that fit. Read it with
[`odi log [-f] [-n N]`](odi-cli.md#log).

Forwarding:

| Setting | Behaviour |
|---|---|
| `log.targets` | up to 4 `host[:port]` (514), UDP only (no TCP, no TLS) |
| `log.format` | `rfc5424` (default) or `rfc3164` |
| `log.level` | least severe level sent (default `info`); the ring keeps every level |
| `log.hostname` | HOSTNAME field; empty = `system.hostname` (default `ymod`). Never the GPON serial |

- Each target has its own position in the ring and gets at most 64 lines
  per pass. At boot a target gets the ring from the start (the end of the
  kernel's boot and `odi init` included); one added later by `config apply`, or after a
  daemon restart, gets new lines only. A target that is unreachable or not
  yet resolved loses only what the ring overwrites meanwhile.
- A datagram is at most 1023 bytes (message 480, structured data 256).
- RFC 5424: before the first NTP sync TIMESTAMP is `-` and the SD carries
  `[timeQuality tzKnown="1" isSynced="0"][meta sysUpTime="<1/100 s>"]`,
  also when the clock was only restored from flash. After sync, UTC with
  microseconds.
- RFC 3164: always a BSD timestamp; before sync the message starts with
  `[<uptime s>.<ms>]`. Structured data, if any, is appended to the message.

```
<26>1 2026-12-16T10:00:00.004211Z ymod odi 412 gponDown [gponDown@1187710599 state="1" since="0" alarms="LOS"] GPON down for 0s: the ONU is in O1 initial, not O5, for 0s, O5 operation before that; alarms: LOS; no service until O5
<3>1 - ymod kernel - - [timeQuality tzKnown="1" isSynced="0"][meta sysUpTime="150"] eth0: link down
<29>Dec 16 10:00:00 ymod odi[412]: PON state O5 operation -> O2 standby [gpon@1187710599 state="O2" prev="O5"]
```

odi's structured data uses SD-IDs `<name>@1187710599` (the same private
number as the MIB). The MSGID equals the SD-ID's name.
`odi_log(severity, msgid, sd, fmt, ...)` is the call; outside the daemon it
sends the line to `/dev/log`. Besides the [events](#events):

| MSGID | Severity | SD params | When |
|---|---|---|---|
| `gpon` | notice when O5 is entered or left, else info | `state`, `prev` (`O1`..`O7`) | every ONU state change (checked every 2 s) |
| `ntp` | notice for the first sync and a step, info for a slew | `server`, `addr`, `offset`, `delay`, `stratum`, `action` (`step`, `slew`), `rate`, `delayIs` | each sync. `rate` is the [rate correction](#the-clocks-rate) in force, ppm. `delayIs="upperBound"`: the round trip was shorter than the clock's step (10 ms, the kernel's tick), so `delay` is that step, not a measurement |
| `ntp` | warning | `error` | a round in which no server answered |
| `reassert` | warning | `what` (`stormControl`, `macTable`, `br0Port`), `count` | odi put back what something else changed; said the 1st, 2nd, 4th, 8th... time, for the OLT may undo it at every provisioning (`ymod_reasserts_total` counts all) |
| `vlanScan` | warning | | once: more than 32 different VLAN rules for the LAN port, so a change of the others is not seen |
| `trapReceiver` | warning, notice | | a trap receiver name stops or starts resolving |
| `log`, `clock`, `boot`, `sfpapp` | notice, info, info, warning | | ring resized; clock saved; boot healthy (safe-mode count cleared); stock SFP app redirect |

## Events

`odi daemon` turns failures and recoveries into events. Each event is one
log line (facility `daemon`, MSGID and SD-ID = the event's name) and, with
`[snmp]` on, one trap. A condition still active is repeated every
`snmp.trap_repeat` s (default 300; 0 = never) with `ymodEventRepeat`
counting up and ` (still active, report N)` in the log message, so a lost
datagram doesn't hide an outage. Each line says what happened, the value or
cause as read, what it means and what odi does about it; one that ends
something says after how long (SD `after`, in seconds).

| Trap (`YMOD.2.0.n`) | Log MSGID, severity | Raised when | Trap objects | Repeats |
|---|---|---|---|---|
| `ymodGponDown` (1) | `gponDown`, crit | ONU leaves O5, or has not reached O5 180 s after the daemon started; SD `state`, `since` (s in that state), `alarms` | `ymodGponState`, `ymodGponLastChange` | yes |
| `ymodGponUp` (2) | `gponUp`, notice | back in O5 | `ymodGponState`, `ymodGponLastChange` | |
| `ymodAlarmRaised` (3) | `alarmRaised`, err | a PON alarm is raised; SD `alarm` = `LOS`, `LOF`, `LOM`, `SF`, `SD`, `TxTooLong`, `TxMismatch` | `ymodEventAlarm` | yes |
| `ymodAlarmCleared` (4) | `alarmCleared`, notice | that alarm cleared | `ymodEventAlarm` | |
| `ymodOmciAppDown` (5) | `omciAppDown`, crit | `omci_app` gone at a check (every 5 s, while `identity.gpon_sn` is set and not in a MAC trial) | `ymodOmciAppRestarts` | yes |
| `ymodOmciAppUp` (6) | `omciAppUp`, notice | running again, or a new pid between two checks (not after a recovery restart, which has its own trap) | `ymodOmciAppRestarts` | |
| `ymodConfigRollback` (7) | `configRollback`, warning | a `config apply --confirm` was rolled back; SD `why`: not confirmed in time, a reboot before the confirm, `omci_app` stopped after a MAC change, or `odi config rollback`. One that reboots the stick is reported after the reboot | `ymodConfigState` | |
| `ymodRxPowerLow` (8) | `rxPowerLow`, err | RX power below `snmp.rx_power_low` (empty = off) | `ymodOpticsRxPower` | yes |
| `ymodRxPowerNormal` (9) | `rxPowerNormal`, notice | RX power 1 dB or more above the threshold | `ymodOpticsRxPower` | |
| `ymodHostLinkDown` (10) | `hostLinkDropped`, crit | [`pon.link_drop`](odi-toml.md#pon) takes the host link down; sent just before | `ymodGponState` | no |
| `ymodHostLinkRestored` (11) | `hostLinkRestored`, notice | 5 s after the link is back, so the host can receive it | `ymodGponState` | |
| `ymodPonRecovery` (12) | `ponRecovery`, err | a [`pon.recovery`](odi-toml.md#pon) action, just after it; SD `action`, `attempt`, `state`, `next` | `ymodEventAction`, `ymodEventAttempt` | no |
| `ymodSafeMode` (13) | `safeMode`, alert | the stick booted in safe mode; SD `boots` | `ymodSafeModeActive` | yes; never cleared (ends with a reboot) |
| `ymodVlanVid` (14) | `vlanVid`; learned: notice (first VID) or warning (a change), in effect: warning, faults: err | [`vlan.mode = "pvid"`](design/vlan.md#the-vid-from-the-olt). Learned: the OLT's VID, new to odi and set. In effect: a VID learned in place of another has its rule. Faults: a pinned `vlan.vid` the OLT disagrees with, no single usable VID (the last one stays), a VID set that did not take effect, or a learning cycle that has to wait (`waiting`: the 600 s between two, a firmware or MAC trial). SD `reason`, `vid`, `olt`, `from`, `rule` | `ymodEventVlan`, `ymodGponPvid`, `ymodGponOltVid`; `ymodEventVidFrom` after `ymodEventRepeat` | faults; another fault, or a mismatch with another VID, is a new first report |
| `ymodVlanVidNormal` (15) | `vlanVidNormal`, notice | that fault is over: the LAN port has the rule for the OLT's VID; SD `vid`, `olt` | `ymodGponPvid`, `ymodGponOltVid` | |
| `ymodVlanRulesChanged` (16) | `vlanRules`, warning | `vlan.mode = "auto"`: the OLT [changed its upstream rules](design/vlan.md#what-the-olt-changes) for the LAN port, or took them away; SD `old`, `new` | `ymodEventRulesOld`, `ymodEventRulesNew` | no |
| `ymodRebootNeeded` (17) | `rebootNeeded`; required: err, else notice | a [reason](#what-is-not-fine) for a reboot, one event each, and again when its text changes; SD `reason`, `need` | `ymodEventReason`, `ymodRebootState`, `ymodEventText` | required: yes; else once a day |
| `ymodRebootCleared` (18) | `rebootCleared`, notice | that reason is over without a reboot; SD `reason`, `after` | `ymodEventReason`, `ymodRebootState`, `ymodEventAfter` | |
| `ymodProblem` (19) | `problem`, err, warning or notice | another [state that is not fine](#what-is-not-fine) and has no event above; SD `reason` | `ymodEventReason`, `ymodEventText` | yes; `trial` and `trialFailed` once a day |
| `ymodProblemCleared` (20) | `problemCleared`, notice | that state is over; SD `reason`, `after` | `ymodEventReason`, `ymodEventAfter` | |
| `coldStart` | `coldStart`, info | the daemon started; SD `version`, `bank` | | no |

### What is not fine

`odi daemon` keeps one list of it. The events above, `ymodRebootState`,
`ymodRebootReasons` and `ymodProblems`, `ymod_reboot` and `ymod_problem`, `odi
show status` and the [login message](design/ssh.md#login-message) all read
that list; the last two take `image`, `trial` and `trialFailed` from the
U-Boot environment after an install or a `--commit`, which `odi daemon` sees
at its next pass. The list names config keys, never their values. odi never
reboots by itself for anything on it. The metrics' label is the reason with
underscores (`old_vlan`).

| Reason (`ymodEventReason`) | Reboot | Holds while |
|---|---|---|
| `config` (1) | pending | reboot-class keys in `odi.toml` differ from what this boot runs; the text names them |
| `image` (2) | pending | a bank is armed (`sw_tryactive`): its version and what the next two boots do |
| `oldVlan` (3) | advised | the OLT moved the LAN port to another VLAN; the 2IY3's `pf_rg` leaves the port in the old one too ([The untag sets](models/dfp-34x-2iy3/patches.md#the-vlan-patches)). Never on the 2C3, whose switch asks for [no VLAN membership](models/dfp-34x-2c3/management.md) |
| `vlan` (4) | required | `vlan.mode = "pvid"`: a VID was set, its rule did not appear, and odi changes nothing more this boot |
| `init` (5) | required | a step of `odi init` failed; the text names it |
| `mgmtTrap` (6) | required | the management trap ([2IY3](models/dfp-34x-2iy3/management.md#rg-init-and-the-lan-interface), [2C3](models/dfp-34x-2c3/management.md#rules-to-the-cpu)) was gone at 3 checks in a row |
| `safeMode` (7) | required, after `odi system safe-mode off` | [safe mode](odi-cli.md#system-safe-mode) (also `ymodSafeMode`) |
| `trial` (16) | | the running bank is not committed: a reboot goes back to the other |
| `trialFailed` (17) | | the last trial went back: its version, and the trial guard's reason if it gave one ([Reporting a failed trial](design/upgrade.md#reporting-a-failed-trial)); until the next install or `--commit` |
| `unconfirmed` (18) | | a `config apply --confirm` waits for `odi config confirm` |
| `configPartition` (19) | | it did not mount at boot: defaults, no identity, nothing is saved |
| `configFile` (20) | | `odi.toml` could not be used at boot: defaults, no identity |
| `nextConfig` (21) | | `odi.toml` as it is now could not be used at the next boot |
| `clock` (22) | | `ntp.servers` set, and no sync 300 s after the daemon's start, or none for two `ntp.interval` and 15 min |
| `logTarget` (23) | | a `log.targets` entry has not resolved, or could not be sent to, for 60 s |
| `br0Port` (24) | | the LAN port is not in `br0` and could not be added back |
| `rulesUnread` (25) | | 3 reads in a row of the OLT's VLAN rules were not whole |
| `snmpPort` (26), `metricsPort` (27) | | the port could not be opened |
| `noIdentity` (35) | | `identity.gpon_sn` was not set at boot: `omci_app` was not started |
| `mgmtRule` (36) | | 2C3 only: the switch refuses a [rule for management](models/dfp-34x-2c3/management.md#rules-to-the-cpu); odi tries again every 10 s, and until it is in the OLT's MAC filters can cut the stick's address off |

`ymod_problem`, `ymodProblems`, `show status` and the login message also have
the states with an event of their own: `trapReceiver`, `gponDown`, `alarm`,
`omciApp`, `rxPowerLow`, `vlanFault`, `hostLink`.

Notes:

- A syslog datagram that is sent and lost, or a trap nobody receives, leaves
  no trace on the stick: UDP. Only a name that does not resolve and a send
  the kernel refuses are seen.
- The 180 s grace on `ymodGponDown` covers a normal power-up to O5 (about
  3 minutes); once O5 was seen, leaving it is reported at once.
- Dying gasp, rogue ONU and PLOAM disable have no RTDRV status call among
  the ones decoded; [TX too long](#the-transmitter-alarms) is the rogue symptom.
- `omci_app` deactivates and re-activates the PON as it starts
  (`OMCI_Init`: `omci_wrapper_activateGpon(0)`, serial number and password,
  `activateGpon(1)`), so a `config apply` that restarts it re-ranges the ONU
  (O5, O3, O5 again within a few seconds); its `SIGTERM` handler does not
  deactivate, so the ONU stays in O5 without an OMCI stack until the new
  one starts.

### The transmitter alarms

TX too long and TX mismatch are the GPON MAC's checks of the transmitter's signal
detect against the bursts the OLT granted (`diag gpon get rogue-sd-cnt` counts them as
`SD too long` and `SD mismatch`). `odi` takes both from the driver's counts, not from its
alarm state, which an `omci_app` restart or a [PON
reset](design/daemon.md#pon-stall-recovery) raises with no bad burst
([rtdrv.md](design/rtdrv.md#gpon-counters)):

- a burst was counted: raised, until the next boot, because the count stays too;
- none was counted and the MAC watches for them: not raised;
- none was counted and the MAC doesn't watch: not known. No SNMP instance, no metric, no
  event, and `not watched` in `odi show pon`'s `rogue sd`. The driver never switches the
  watching on: a stick has it as its MAC came out of reset.

An `alarms` line names what is known to be raised: `none` with `not watched` doesn't
prove clean bursts.

Both stay on the ONU, and so do the driver's SF and SD: `omci_app`'s
`gpon_alarm_handler` would turn those two into ANI-G alarms, but nothing sends it the
driver's alarms. The ANI-G alarms `omci_app` does raise are its own, from the
[optics](#syslog). The OLT still sees bit errors, from the REI PLOAM the driver sends.

## DOM to the host

The host reads the stick's diagnostics (SFF-8472 A2h: temperature, voltage,
bias, TX and RX power) over the SFP I²C bus. The daemon writes nothing for the
host. On the 2IY3 the kernel keeps them fresh; the evidence, and what `odi init`
writes, is in [its page](models/dfp-34x-2iy3/serdes.md#sfp-emulation). The 2C3's
kernel has no such copy, and what a host reads there under yMod is untested.

## Time

The stick has no RTC. `odi init` restores the clock saved in
`/var/config/odi.clock` (written at orderly reboots and at most once a
day); log lines carry `~` (`odi log`) or the nil timestamp (RFC 5424) until
the first NTP sync.

SNTP client (RFC 4330) in the daemon: `ntp.servers` up to 4 `host[:port]`
(123), tried in turn; empty = off. `ntp.interval` minutes between syncs
(30); `ntp.step_ms` (1000): the first sync of a boot always steps, later an
offset above it steps and a smaller one is slewed with `adjtime()`, 0.5 ms
per second (0.3 s in 10 minutes). A slewed clock never goes back, so log
times stay in order; a step back repeats them. The default is above what the
stick's clock drifts in an interval (0.1 to 0.3 s in 30 min). One query in
flight, 2 s timeout; a failed server moves on to the next at the next pass; a round
in which none answered backs off 16 s, 32 s, ... up to the interval (5
minutes at most before the first sync).

- A reply must come from the server's address and port to our random source
  port (a connected socket), echo the transmit timestamp we sent (whose low
  bits are random), be a server reply of version 1-4 from a synchronised
  server with stratum 1-15, non-zero timestamps, and root delay / 2 + root
  dispersion under 16 s. A kiss-o'-death moves on to the next server.
  Anything else is ignored or counts as that server failing.
- NTP timestamps are read with the era by their top bit: right from 1968 to
  2104, through the 2036 rollover.
- The state is in `/var/run/odi/time`; [`odi show time`](odi-cli.md#odi-show-time)
  prints it.

### The clock's rate

The stick's clock runs fast or slow by some 100 ppm (0.2 s in 30 min). The
daemon learns by how much and has the kernel correct it (`adjtimex`), so
that a sync only has the rest to set:

- The drift between syncs is measured over at least 15 min (shorter
  intervals are added up) and added to the correction in force. The first
  measurement counts in full, later ones by their share of the last 4 h: 1/8
  at an interval of 30 min, in full from 4 h on.
- Not measured: the first sync of a boot, what the last slew has still to
  apply, and the time between syncs with two different `ntp.servers`
  entries. A failed sync only makes the span longer.
- A drift that would make the clock's own error more than 1000 ppm is the
  server's error and is dropped; an info line says so. The correction is at most 500 ppm, the
  kernel's limit.
- The kernel keeps the correction until the reboot: through a daemon restart
  and with `ntp.servers` changed or emptied. It is saved in `odi.clock` with
  the time, and `odi init` sets it at the next boot, in safe mode too.

`odi show time` and each sync's log line show it: `-121.6` ppm slows down a
clock that runs 121.6 ppm fast. A correction only makes the clock's ticks
shorter or longer: it never sets the time.

### No RTC: what the clock says

The stick has no battery-backed clock: at power-on it is 1970. `odi init`
restores the fake-hwclock right after mounting the config partition (boot
step 4), before it loads the config and starts `omci_app`, and marks the
clock restored but not synced. RFC 5424 lines keep the nil timestamp until
the first real sync, and `odi log` marks them `~`.

`/var/config/odi.clock` holds the time in decimal seconds and, once learned,
the [rate correction](#the-clocks-rate) on a second line, `rate <ppb>
<seconds measured>`. It is written:

- at every orderly reboot: the reboots odi makes (the trial guard, a confirm
  rollback) save before they reboot, and busybox `reboot` and `poweroff` run
  `odi clock save` from inittab's `::shutdown` (after `odi system firmware
  install` the owner reboots that way);
- while running, at most once a day: when the clock is synced or restored,
  and the file's time is a day or more behind it (or ahead of a synced
  clock, which is corrected once);
- never from a 1970 clock, and never with the same value (the write is
  skipped). Each write is atomic (temporary file, `fsync`, `rename`).

That is one small JFFS2 write a day plus one per reboot. A time outside
2020-2100 in the file is ignored, and the restore never steps the clock back.

## DNS

NTP servers, syslog targets and SNMP trap receivers may be host names, and
`getaddrinfo()` would block the daemon's loop, so the daemon has its own
A-record client (IPv4 only).

- Resolvers: `management.dns` (up to three `IPv4[:port]`), else
  `management.gateway`.
- Each query goes out on its own UDP socket, bound to a random source port
  and connected to the resolver (the kernel drops datagrams from anyone
  else), with a random 16-bit ID. An answer must echo the ID and the
  question, be a reply to a standard query, and stay within the packet
  (compression pointers bounded, at most 16 jumps); anything else is
  ignored and the query keeps waiting.
- 2 s per attempt, each resolver up to twice; NXDOMAIN or no address ends it
  at once. Answers are cached for their TTL, clamped to 60 s .. 1 hour; when
  a refresh fails the last good address is kept; failures back off from 10 s
  to 5 minutes. While a query (a retry too) is out and there is no address,
  a lookup says "resolving": NTP, syslog and traps wait for its answer
  instead of taking the last failure.
- `/etc/resolv.conf` links to `/var/run/odi/resolv.conf`, which the daemon
  writes with the resolvers on port 53, for busybox `nslookup` and `ping`.
- `odi show dns` lists the resolvers; `odi show dns <name>` resolves once
  (3 s at most), for a command or a check.
