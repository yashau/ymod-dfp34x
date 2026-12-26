# yMod docs

## Using yMod

| Doc | Content |
|---|---|
| [odi-cli.md](odi-cli.md) | every `odi` command: synopsis, behaviour, output, exit codes |
| [odi-toml.md](odi-toml.md) | `odi.toml`: files, format, apply classes, every table, full example |
| [odi-reference.md](odi-reference.md) | every command and key, generated from the source |
| [monitoring.md](monitoring.md) | SNMP agent, YMOD-MIB OIDs and traps, Prometheus metrics, syslog, events, time, DNS |

## Stick models

| Model | Start with |
|---|---|
| [DFP-34X-2IY3](models/dfp-34x-2iy3/README.md) | [how to tell it](models/dfp-34x-2iy3/README.md#how-to-tell), [first flash](models/dfp-34x-2iy3/first-flash.md) |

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
| [models/dfp-34x-2c3/patches.md](models/dfp-34x-2c3/patches.md) | the byte patches for the DFP-34X-2C3, which is not supported |
| [models/dfp-34x-2c3/management.md](models/dfp-34x-2c3/management.md) | the same stick: what brings management to its CPU, and what the OLT can undo |
| [design/decisions.md](design/decisions.md) | the owner's decisions |
| [design/stick-tests.md](design/stick-tests.md) | what only a stick can settle, and how to test on one |
| [fw/README.md](../fw/README.md) | building, versioning, checks, image assembly, adding a model |
