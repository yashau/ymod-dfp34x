# Custom firmware for the 2IY3 (design)

A replacement userland for the DFP-34X-2IY3: the stock kernel and the Realtek
pieces the PON needs, and nothing else. One TOML file holds the whole
configuration, a small CLI (`odi`) edits and applies it, SSH is key-only, and
there is no web UI, telnet, DHCP server, PPP or router code. The stick is
always a bridge.

This page is the overview; the design is split by topic below. Everything
in it was read from the stock `V1.1.4-250620` rootfs (strings, ELF headers,
MIPS disassembly) and from read-only output of a running stick.

## Summary

| | Stock | New |
|---|---|---|
| Rootfs image (LZMA squashfs) | 2,538,400 bytes, 33 KB free | 1,929,216 bytes, 643 KB free ([sizes](ymod-image.md#image-size)) |
| Resident processes | configd, omci_app, pondetect, sfpapp, systemd, spppd, boa, udhcpd, dnsmasq, inetd, login | omci_app, dropbear, `odi` daemon, init, console shell |
| Settings | `lastgood.xml` + `lastgood_hs.xml`, read through configd | `/var/config/odi.toml` |
| Hardware access from tools | `diag` (1.9 MB) + `librtk.so` (1 MB) per call | direct `getsockopt`/`setsockopt` and `/proc` from a static `odi` |

The CLI is C, one static binary built with the repo's MIPS-I musl toolchain
([ssh-firmware.md](ssh-firmware.md#why-a-custom-toolchain)). With about 1 MB of
free RAM and a kernel that has no `rdhwr` emulation, a Go or Python runtime is
out of the question; nothing found argues against C.

## The design docs

| Topic | Doc |
|---|---|
| How the stock firmware boots, and what each stock process is for | [dfp-34x-2iy3.md](dfp-34x-2iy3.md#how-the-stock-firmware-boots) |
| RTDRV: the sockopt calls, `/proc` interfaces, why `diag` is so expensive | [rtdrv.md](rtdrv.md) |
| The image: what is kept and dropped, size, RAM, building | [ymod-image.md](ymod-image.md) |
| The `flash` shim in place of configd, `omci.olt_mode`, `odi import`, OMCI hazards | [ymod-omci.md](ymod-omci.md) |
| The boot sequence, `inittab`, paths in the image, `odi init` | [ymod-boot.md](ymod-boot.md) |
| RG init, the LAN interfaces, the management trap, `br0`'s port | [ymod-management.md](ymod-management.md) |
| The LAN port's VLAN: `auto`, `pvid`, the VID from the OLT | [ymod-vlan.md](ymod-vlan.md) |
| The patched stock binaries and how each patch is checked | [ymod-patches.md](ymod-patches.md) |
| `odi daemon`: its loop, the host SerDes search, host link drop, PON stall recovery | [ymod-daemon.md](ymod-daemon.md) |
| Root's login shell (yash), SSH file transfer | [ymod-ssh.md](ymod-ssh.md) |
| Logging, time, DNS, SNMP, events, `/metrics`, DOM to the host | [monitoring.md](monitoring.md) |
| The config model and files | [odi-toml.md](odi-toml.md) |
| Every stock knob and its `odi.toml` key | [odi-coverage.md](odi-coverage.md#knob-catalogue) |
| The CLI, the `--confirm` guards, safe mode, backup and restore | [odi-cli.md](odi-cli.md) |
| Firmware upgrade and the trial guard | [ymod-upgrade.md](ymod-upgrade.md) |
| What only a stick can settle, and how to test on one | [ymod-stick-tests.md](ymod-stick-tests.md) |
| The owner's decisions | [ymod-decisions.md](ymod-decisions.md) |
| Flashing a stick | [first-flash.md](first-flash.md) |
