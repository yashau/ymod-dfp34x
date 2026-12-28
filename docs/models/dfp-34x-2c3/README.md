# DFP-34X-2C3 and 2C2

ODI/HSGQ GPON SFP ONU sticks: the 2C3 has an APC connector, the 2C2 is the same
stick with a UPC one. Software can't tell them apart, so there is one image,
`dfp-34x-2c3` in `fw/models/` and in the manifest, and `odi` shows either as
`DFP-34X-2C2`.

## Status

**Not yet for a live line.** The image builds, boots, answers ping and SSH, puts its
rules into the switch, and the stick goes back to stock. That was seen on one 2C3, with
the debug image, the fibre out, for 11 minutes.

Untested on a stick:

- everything with light: O5, OMCI, VLAN, PPPoE, throughput, optics;
- the release image, a 2.5G host, safe mode, and the trial guard going back;
- any 2C2;
- that the switch rules match real frames: ping and SSH may have come by the flood and
  the switch's own entry for the stick's MAC
  ([Not proven](management.md#not-proven)).

[stick-tests.md](stick-tests.md) has the commands that settle these.

## The stick

| | |
|---|---|
| Stock base | `V1.0-220923`, the only stock version the image is built from |
| Kernel | Linux 2.6.30.9, `#141 Fri Sep 23 19:33:30 CST 2022 [V1.0-]` in `/proc/version` |
| Chip | a type of the RTL9602C: chip ID `0x96030002`, the only one the stock kernel has a switch driver for. Stock's `diag` names seven types under that ID; what the one stick seen shows (no port 1, and a [switch init that ended early](management.md#what-the-kernel-leaves)) fits two of them, `RTL9601D-VA3` and `RTL9601D-VA4` |
| CPU | MIPS-I big-endian ([the CPU](../../../fw/README.md#the-cpu)) |
| RAM | 27528 kB (`MemTotal`), no swap |
| Partitions | as [the 2IY3's](../dfp-34x-2iy3/README.md), same numbers and sizes |
| Forwarding engine | `pf_rtk.ko`; `br0` holds `eth0` ([management.md](management.md)) |
| Laser chip | GN25L95 on the one stick seen; the image also has stock's tools for the RTL8290B and UX3320 |

## How to tell

Go by the stick, not the listing or the part number a router shows: a 2IY3 calls itself
`DFP-34X-2C2` there. On the stick:

- `/proc/version` has the kernel build above; the image's flash script refuses any
  other;
- there is no `/proc/rg`, and `MemTotal` is 27528 kB;
- `/etc/version` starts with `V1.0-220923`.

The commands, over stock's telnet: [Look](../dfp-34x-2iy3/first-flash.md#1-look).

## Against the 2IY3

The same `odi.toml`, commands, monitoring and upgrades. The differences an owner sees:

| | 2C3 |
|---|---|
| VLAN | no patch needed: `pf_rtk` writes the untagged ports itself, and removes the tag in `pvid` mode ([patches.md](patches.md#what-the-2c3-does-not-need)) |
| `odi show status` | no `ext-vlan`, `hsq-default` or `pf_rg` line |
| `odi show optics` | no `vendor` and `part` lines, the EEPROM the host reads; `optics-vendor` and `optics-part`, the laser chip's, are there |
| `switch.learning_limit` | the switch counts, 1088 at most; a larger limit is set as 1088 |
| Unknown IPv6 multicast from the PON | flooded, as IPv4; the 2IY3 drops it |
| Faults | `mgmtRule`, a management rule the switch refuses; retried every 10 s |

[models.md](../../design/models.md) has the differences underneath.

## The laser step

`odi init` runs stock's `rtkbosa -c /var/config/rtl-3320-backup.bin` after `omci_app`
has started, as stock does (`laser driver` in the init log). It recognises the chip and
does what that one needs; safe mode leaves it out. The result is never a failure, and
the exit status means nothing: for a GN25L95 it is 22, next to `Semtech GN25L95 is
Found, should use external EEPROM, do NOT do initialization!!!`. A run longer than 60 s
is killed. `odi` itself never writes or deletes the calibration files in `/var/config`
(`europa.data`, `rtl8290b.data`).

## Image and RAM

| | Stock | yMod |
|---|---|---|
| Rootfs image, of 2,572,288 bytes | 2,099,275 bytes | 2,007,040 bytes, 565 KB free |
| Free RAM | 1.5 to 2.7 MB | 11.6 MB, debug image without light |

## Docs

| Doc | Content |
|---|---|
| [first-flash.md](first-flash.md) | from stock to yMod and back: what differs from the 2IY3's runbook |
| [management.md](management.md) | the switch rules that bring management to the CPU, `br0`'s port, what the OLT can undo |
| [patches.md](patches.md) | the four patched stock binaries |
| [stick-tests.md](stick-tests.md) | what only this stick can settle |
