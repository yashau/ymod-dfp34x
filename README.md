<div align="center">

# yMod

**Custom firmware for ODI DFP-34X GPON SFP ONU sticks**

[![CI](https://github.com/yashau/ymod-dfp34x/actions/workflows/ci.yml/badge.svg?branch=main)](https://github.com/yashau/ymod-dfp34x/actions/workflows/ci.yml) [![License: MIT](https://img.shields.io/badge/license-MIT-blue.svg)](LICENSE) [![Target: RTL9602C · MIPS](https://img.shields.io/badge/target-RTL9602C%20%C2%B7%20MIPS-informational.svg)](docs/custom-firmware.md)

[Quick start](#quick-start-2iy3) · [`odi` CLI](docs/odi-cli.md) · [`odi.toml`](docs/odi-toml.md) · [Monitoring](docs/monitoring.md) · [Docs](#docs)

</div>

Run the stick in place of an ISP's ONT, with a userland you can read. Per
stick, yMod keeps the stock kernel and the Realtek OMCI stack (the **stock
base**) and replaces the rest with one static C program,
[`odi`](docs/odi-cli.md), configured by one file,
[`/var/config/odi.toml`](docs/odi-toml.md). The stick is always a bridge: no
web server, router, DHCP or PPP.

> [!NOTE]
> ODI is the sticks' manufacturer; the command, config keys and paths keep
> the name `odi`.

## Supported hardware

| Stick | Status | Stock base | Notes |
|---|---|---|---|
| **DFP&#8209;34X&#8209;2IY3** | ✅&nbsp;supported | <code>V1.1.4&#8209;250620</code> | in use on live Calix AXOS and Huawei OLTs |
| **DFP&#8209;34X&#8209;2C3** | 🛠️&nbsp;planned | | |

On the 2IY3, PPPoE is confirmed both with the router tagging VLAN 10
(`vlan.mode = "auto"`) and with an untagged router (`vlan.mode = "pvid"`).

The sticks differ in hardware and firmware; each gets its own build, and
facts about one don't carry over to the other.

## Lighter than stock

The stick has 23 MB of RAM and no swap. Stock fills it with a router that a
bridge never uses, and with about 1 MB left, starting anything large can push
running programs out of RAM. They then have to be **read back from flash**, and
the stick can stall while that happens: a burst of `diag` calls is enough to
delay OMCI past the OLT's timeouts
([why](docs/rtdrv.md#why-diag-is-so-expensive)). yMod leaves the router out, so
its programs stay in RAM: after start-up, three sticks in service read nothing
more from the root filesystem.

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="docs/img/ram-dark.svg">
  <img alt="RAM in use: stock 22.2 MB, yMod 15.4 MB. Kernel memory that can't be freed: stock 7.9 MB, yMod 3.5 MB. Program data: stock 3.8 MB, yMod 2.2 MB. Less is better." src="docs/img/ram-light.svg" width="720">
</picture>

| 2IY3 | 🟠 Stock | 🔵 yMod |
|---|---|---|
| **Free RAM** in service | 🟠 1.0–1.2 MB (1) | 🔵 **7.9 MB** |
| **Kernel memory** that can't be freed | 🟠 7.6–8.0 MB (1) | 🔵 **3.5 MB** |
| **Program data** | 🟠 3.7–3.8 MB | 🔵 **2.2 MB** |
| **Read from the root filesystem** | 🟠 not measured | 🔵 **1.6 MB at start-up, then nothing** (2) |
| **Flash blocks**, decompressed whole | 🟠 256 KB | 🔵 **128 KB** |
| **Daemons** | 🟠 10: `omci_app`, `configd`, `boa`, `spppd`, `udhcpd`, `dnsmasq`, `systemd`, `sfpapp`, `pondetect`, `inetd` | 🔵 **3**: `omci_app`, `odi`, `dropbear` |
| **Root filesystem** | 🟠 2.5 MB, 755 entries | 🔵 **2.0 MB, 353 entries** |
| **Flash writes** at boot | 🟠 rewrites its OMCI files every time | 🔵 **only what changed** |
| **Reading the hardware** | 🟠 `diag` and `librtk.so`, loaded for each call | 🔵 **direct kernel calls** from `odi` (0.4 MB) |

`odi`, with its SNMP agent, metrics, NTP and logging, uses about 0.6 MB of RAM
and 0.05 % of the CPU. Total CPU use is the same as stock's, about 17 %, nearly
all of it in the kernel.

(1) Three sticks, on stock with an SSH server added. Those images use 1 MB
filesystem blocks, which cost an estimated 3 MB of RAM more than stock's own
256 KB blocks, so an untouched stock image should have more free than this.

(2) Measured one to two hours after boot.

## Features

<table>
<tr>
<td width="50%" valign="top">

**📡 GPON, OMCI and VLAN**

- GPON identity and `omci_app` options from `odi.toml`
- VLAN `auto` (router tags) or `pvid` (untagged router)
- OMCI can't replace the firmware
- PON watchdogs and stall recovery

</td>
<td width="50%" valign="top">

**🔌 Switch and host port**

- Host SerDes: auto search or a fixed mode
- Storm control, max frame length, MAC learning limit
- Port counters: `odi show counters`

</td>
</tr>
<tr>
<td valign="top">

**🔐 Management**

- Management address, VLAN, extra addresses, DNS
- SSH as root, key-only, ssh-ed25519
- SFTP and scp (WinSCP, FileZilla, Termius)
- yash login shell: Tab completes `odi` commands, keys and values
- Root shell on the `ttyS0` serial console

</td>
<td valign="top">

**📈 Monitoring**

- SNMPv2c with YMOD-MIB and traps
- Prometheus `/metrics` on TCP 9100
- Syslog (RFC 5424 / 3164) and a RAM log ring

</td>
</tr>
<tr>
<td valign="top">

**⚙️ Configuration**

- Pending → applied → startup, with `diff`
- `apply --confirm`: rolled back unless confirmed
- Imports the stock settings on first boot

</td>
<td valign="top">

**🛡️ Safety and upgrades**

- Install to the inactive bank, MD5-checked
- Trial boot with a guard, then an explicit commit
- Boot-loop safe mode, hardware watchdog

</td>
</tr>
</table>

<details>
<summary><b>Feature details</b></summary>

#### GPON, OMCI and VLAN

- GPON identity (serial, PLOAM password, LOID, vendor strings, MAC and
  `MAC_KEY`) and the stock `omci_app` options, from `odi.toml`
  ([`[identity]`](docs/odi-toml.md#identity), [`[omci]`](docs/odi-toml.md#omci)).
- VLAN modes: `auto` (the OLT's rules, router tags) or `pvid` (untagged
  router, single-VLAN service); `odi show status` names the values to use
  ([`[vlan]`](docs/odi-toml.md#vlan)).
- The OLT can't replace the firmware: OMCI software download always fails
  and its bank activate/commit are refused
  ([OMCI hazards](docs/ymod-omci.md#omci-hazards)).
- PON watchdogs: CDR reset, optional host link drop while the PON is down,
  optional stall recovery ([`[pon]`](docs/odi-toml.md#pon)).

#### Switch and host port

- Host SerDes: stock's auto search, or a fixed mode
  ([`[host]`](docs/odi-toml.md#host)); host port speed, duplex and pause.
- Storm control per type and port, in pps or kbps, optionally re-asserted
  against OMCI; max frame length; LAN MAC learning limit
  ([`[switch]`](docs/odi-toml.md#switch)).
- Port counters: `odi show counters`
  ([odi-cli.md](docs/odi-cli.md#odi-show-counters-lanpon---all---clear)).

#### Management

- Management address, VLAN, up to 4 extra addresses, gateway, DNS
  ([`[management]`](docs/odi-toml.md#management)).
- SSH (dropbear) as root, key-only, ssh-ed25519; keys baked into the image
  plus up to 16 in config ([adding keys](docs/odi-toml.md#adding-ssh-keys)). Root shell on
  the `ttyS0` serial console.
- Root's SSH login shell is [yash](https://magicant.github.io/yash/): line
  editing, history, and Tab completion of `odi`'s commands, options, config
  keys and values with their descriptions; `/bin/sh` and the console stay
  BusyBox ash, and safe mode logs in with ash
  ([Login shell](docs/ymod-ssh.md)).

#### Monitoring ([monitoring.md](docs/monitoring.md))

- SNMPv2c agent, read-only, with YMOD-MIB (GPON state and alarms, optics,
  firmware banks, `omci_app`, config state, memory, CPU) and traps
  ([SNMP](docs/monitoring.md#snmp)).
- Prometheus `/metrics` on TCP 9100
  ([metrics](docs/monitoring.md#prometheus-metrics)).
- Log ring in RAM (`odi log`), remote syslog over UDP, RFC 5424 or 3164,
  with structured data ([syslog](docs/monitoring.md#syslog)).
- Events for every failure and recovery: GPON down/up, PON alarms, RX power
  low, `omci_app` down, config rollback, host link drop, PON recovery, safe
  mode ([events](docs/monitoring.md#events)).
- SNTP client and a saved clock (no RTC); DNS resolver for odi's host names
  ([time](docs/monitoring.md#time)).
- `odi show`: status, PON, optics, OMCI, identity, time, DNS
  ([odi-cli.md](docs/odi-cli.md#show)).
- Shorthand (`odi sh co`, `odi se vl.mo pv`) and Tab completion of every
  word, key and value in ash and yash
  ([odi-cli.md](docs/odi-cli.md#shorthand-and-completion)).

#### Configuration ([odi-cli.md, Config](docs/odi-cli.md#config))

- Three copies: pending, applied, startup. `odi set` → `odi config diff` →
  `odi config apply` → `odi config save`.
- Apply classes: `live` (at once) or `reboot` (written to `odi.toml`, used
  from the next boot; `odi show status` lists what waits).
- `apply --confirm <time>` for anything that can cut off management: rolled
  back unless confirmed, across a reboot too. `odi config rollback`.
- First boot imports the stock XML settings; `odi import` again on demand
  ([import](docs/odi-cli.md#import)).
- Backup and restore of config, identity and host key
  ([backup](docs/odi-cli.md#system-backup-and-restore)).

#### Safety and upgrades

- Firmware install to the inactive bank, streamed and MD5-checked against
  the build's manifest, then a one-time trial boot and an explicit commit;
  the running bank is never written
  ([system firmware](docs/odi-cli.md#system-firmware)).
- Trial guard: a trial boot that isn't healthy within
  `system.trial_timeout` (180 s) reboots to the committed bank
  ([design](docs/ymod-upgrade.md#the-trial-guard)).
- Boot-loop safe mode: after 3 unhealthy boots in a row the stick runs on
  built-in defaults, still sending syslog and traps
  ([safe mode](docs/odi-cli.md#system-safe-mode)).
- Hardware watchdog ([`[system]`](docs/odi-toml.md#system)).
- Debug image (`ODI_DEBUG=1`): a boot log on the config partition that the
  stock bank can read after a fallback; for trial boots only, never
  committed ([first-flash.md](docs/first-flash.md#debug-image)).

</details>

## Quick start (2IY3)

Full runbook, with expected output and the way back:
[docs/first-flash.md](docs/first-flash.md).

1. **Back up** both banks and the config partition, MD5-checked
   over telnet (`tools/stick-nc.py dump`). The image is built from
   your own rootfs dump; no firmware is in this repository.

2. **Build** (Docker; the first build compiles a toolchain, 15 to 25
   minutes; [fw/README.md](fw/README.md)). Writes `rootfs.bin` and
   `rootfs.bin.manifest`; the key file's ssh-ed25519 keys are the only way
   in ([SSH keys](docs/odi-toml.md#adding-ssh-keys)).

   ```sh
   fw/build-image.sh rN.bin ~/.ssh/id_ed25519.pub rootfs.bin
   ```

3. **Write the inactive bank** and arm a trial boot. From stock, over
   the telnet bridge ([first-flash.md, stage
   5](docs/first-flash.md#5-write-the-inactive-bank)):

   ```sh
   cp rootfs.bin rootfs-mod.bin
   python3 tools/stick-nc.py push rootfs-mod.bin tools/flash-inactive-bank.sh
   python3 tools/stick-telnet-bridge.py run '(sh /var/tmp/flash-inactive-bank.sh <padded-md5> > /var/tmp/flash.log 2>&1; echo EXIT=$? >> /var/tmp/flash.log) &'
   python3 tools/stick-telnet-bridge.py run 'cat /var/tmp/flash.log'     # until EXIT= appears
   ```

   From yMod: `odi system firmware install --manifest`.

4. **Reboot.** The first boot imports the stock settings. Send the stick
   some unicast (`ping`): the trial guard wants it.

5. **Check** the new bank:

   ```sh
   odi system firmware status
   odi show status
   odi show pon
   ```

6. **Commit.** Until then a reboot returns to the committed bank.

   ```sh
   odi system firmware install --commit
   ```

Then configure, e.g. an untagged router on a single-VLAN service:

```sh
odi set vlan.mode pvid                 # vlan.vid 0: the OLT's VID, followed when it changes
odi config diff
odi config apply                       # reboot-class: used from the next boot
```

> [!CAUTION]
> Keep the stock bank committed as the fallback until yMod has run for a
> while. The stick talks to the ISP's live OLT: never reboot it in a loop.
> Never share an identity (serials, PLOAM passwords, MACs, `MAC_KEY`s);
> backups hold them.

## Docs

| Doc | Content |
|---|---|
| **Using yMod** | |
| [odi-cli.md](docs/odi-cli.md) | every `odi` command: synopsis, behaviour, output, exit codes |
| [odi-toml.md](docs/odi-toml.md) | `odi.toml`: files, format, apply classes, every table, full example |
| [odi-reference.md](docs/odi-reference.md) | every command and key, generated from the source |
| [monitoring.md](docs/monitoring.md) | SNMP agent, YMOD-MIB OIDs and traps, Prometheus metrics, syslog, events, time, DNS |
| [first-flash.md](docs/first-flash.md) | runbook: first flash, trial boot, commit, going back, debug image |
| [ymod-stick-tests.md](docs/ymod-stick-tests.md) | what only a stick can settle, and how to test on one |
| **Design and build** | |
| [custom-firmware.md](docs/custom-firmware.md) | overview of the design, and a map of the design docs below |
| [rtdrv.md](docs/rtdrv.md) | RTDRV sockopt calls and `/proc` interfaces in place of `diag` |
| [ymod-image.md](docs/ymod-image.md) | what the image keeps and drops, its size and RAM, building |
| [ymod-boot.md](docs/ymod-boot.md) | the boot sequence, `inittab`, paths in the image, what stock's boot does |
| [ymod-daemon.md](docs/ymod-daemon.md) | `odi daemon`: its loop, host SerDes search, host link drop, PON stall recovery |
| [ymod-management.md](docs/ymod-management.md) | RG init, LAN interfaces, the management trap, `br0`'s port |
| [ymod-vlan.md](docs/ymod-vlan.md) | the LAN port's VLAN: `auto`, `pvid`, the VID from the OLT |
| [ymod-omci.md](docs/ymod-omci.md) | the `flash` shim in place of configd, `omci.olt_mode`, OMCI hazards |
| [ymod-patches.md](docs/ymod-patches.md) | the patched stock binaries and their checks |
| [ymod-ssh.md](docs/ymod-ssh.md) | root's login shell (yash), SSH file transfer |
| [ymod-upgrade.md](docs/ymod-upgrade.md) | firmware upgrade, manifests, the trial guard |
| [ymod-decisions.md](docs/ymod-decisions.md) | the owner's decisions |
| [odi-coverage.md](docs/odi-coverage.md) | which stock settings and functions `odi.toml` covers, per stick |
| [fw/README.md](fw/README.md) | building, versioning, checks, image assembly |
| **Networks** | |
| [calix-axos.md](docs/calix-axos.md) | Calix AXOS OLT: identity, storm control, VLAN translation, management |
| [huawei.md](docs/huawei.md) | Huawei OLT: identity, OMCI mode, VLAN |
| [mikrotik.md](docs/mikrotik.md) | RouterOS configuration |
| **Agents** | |
| [AGENTS.md](AGENTS.md) | notes for AI agents working on the stick or this repo |

## Repository

```text
fw/                yMod: toolchain, BusyBox, dropbear, odi, image assembly (fw/README.md)
fw/odi/            the odi program, its tests, fuzzers and YMOD-MIB (fw/odi/mib)
fw/image/          files laid into the image (inittab, rcS, patches, keep list, debug overlay)
tools/             host and stick scripts (telnet helpers, flashing, MD5, checks)
docs/              the docs above
```

## Disclaimer

Only use an identity that belongs to your own service, keep the original
firmware bank until the new one is proven, and keep backups of every
partition you overwrite. No firmware images are included here.

## License

[MIT](LICENSE)
