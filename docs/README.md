# yMod docs

## Using yMod

| Doc | Content |
|---|---|
| [odi-cli.md](odi-cli.md) | every `odi` command: synopsis, behaviour, output, exit codes |
| [odi-toml.md](odi-toml.md) | `odi.toml`: files, format, apply classes, every table, full example |
| [odi-reference.md](odi-reference.md) | every command and key, generated from the source |
| [monitoring.md](monitoring.md) | SNMP agent, YMOD-MIB OIDs and traps, Prometheus metrics, syslog, events, time, DNS |

## Stick models

| | [DFP-34X-2IY3](models/dfp-34x-2iy3/README.md) | [DFP-34X-2C3 and 2C2](models/dfp-34x-2c3/README.md) |
|---|---|---|
| Status | supported | [not yet for a live line](models/dfp-34x-2c3/README.md#status) |
| Which stick is it | [how to tell](models/dfp-34x-2iy3/README.md#how-to-tell) | [how to tell](models/dfp-34x-2c3/README.md#how-to-tell) |
| From stock to yMod and back, debug image | [first-flash.md](models/dfp-34x-2iy3/first-flash.md) | [first-flash.md](models/dfp-34x-2c3/first-flash.md), what differs |
| Forwarding engine, management | [management.md](models/dfp-34x-2iy3/management.md) | [management.md](models/dfp-34x-2c3/management.md) |
| Patched stock binaries | [patches.md](models/dfp-34x-2iy3/patches.md) | [patches.md](models/dfp-34x-2c3/patches.md) |
| Tests on the stick | [stick-tests.md](models/dfp-34x-2iy3/stick-tests.md) | [stick-tests.md](models/dfp-34x-2c3/stick-tests.md) |
| SerDes modes, SFP emulation | [serdes.md](models/dfp-34x-2iy3/serdes.md) | [the same modes](design/models.md#serdes-modes) |
| Files kept and dropped, sizes, RAM | [image.md](models/dfp-34x-2iy3/image.md) | [README.md](models/dfp-34x-2c3/README.md#image-and-ram) |
| How stock boots, the laser chip | [stock-boot.md](models/dfp-34x-2iy3/stock-boot.md) | [the laser step](models/dfp-34x-2c3/README.md#the-laser-step) |
| RTDRV calls as the kernel takes them | [kernel.md](models/dfp-34x-2iy3/kernel.md) | |

## The network side

| Doc | Content |
|---|---|
| [olts/calix-axos.md](olts/calix-axos.md) | Calix AXOS OLT: identity, storm control, VLAN translation, management |
| [olts/huawei.md](olts/huawei.md) | Huawei OLT: identity, OMCI mode, VLAN |
| [routers/mikrotik.md](routers/mikrotik.md) | RouterOS configuration |

## How yMod works

On every model; what one stick does differently is in its page.

| Doc | Content |
|---|---|
| [design/boot.md](design/boot.md) | the boot sequence, `inittab`, paths in the image, `odi init` |
| [design/daemon.md](design/daemon.md) | `odi daemon`: its loop, host SerDes search, host link drop, PON stall recovery |
| [design/image.md](design/image.md) | what an image is, squashfs blocks, patched stock binaries, building |
| [design/management.md](design/management.md) | `br0` and its port |
| [design/vlan.md](design/vlan.md) | the LAN port's VLAN: `auto`, `pvid`, the VID from the OLT |
| [design/omci.md](design/omci.md) | the `flash` shim in place of configd, `omci.olt_mode`, `odi import`, OMCI hazards |
| [design/ssh.md](design/ssh.md) | root's login shell (yash), login message, SSH file transfer |
| [design/upgrade.md](design/upgrade.md) | firmware upgrade, manifests, the trial guard |
| [design/rtdrv.md](design/rtdrv.md) | RTDRV sockopt calls and `/proc` interfaces in place of `diag` |
| [design/coverage.md](design/coverage.md) | which stock settings and functions `odi.toml` covers |
| [design/models.md](design/models.md) | what differs between stick models |
| [design/decisions.md](design/decisions.md) | the owner's decisions |
| [design/stick-tests.md](design/stick-tests.md) | what only a stick can settle, and how to test on one |
| [fw/README.md](../fw/README.md) | building, versioning, checks, image assembly, adding a model |
