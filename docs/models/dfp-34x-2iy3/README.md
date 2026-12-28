# DFP-34X-2IY3

ODI/HSGQ GPON SFP ONU stick, supported; `dfp-34x-2iy3` in `fw/models/` and in an
image's manifest. In use on live [Calix AXOS](../../olts/calix-axos.md) and
[Huawei](../../olts/huawei.md) OLTs.

| | |
|---|---|
| Stock base | `V1.1.4-250620`, the only stock version yMod is built on and tested with |
| Kernel | Linux 2.6.30.9, `#221 Fri Jun 20 16:57:13 CST 2025 [V1.7.1]` in `/proc/version` |
| Chip | a type of the RTL9602C: chip ID `0x96030002`. Stock's `diag` names seven types under that ID; which one this is, nothing read so far shows |
| CPU | MIPS-I big-endian ([the CPU](../../../fw/README.md#the-cpu)) |
| RAM | 23296 kB (`MemTotal`), no swap |
| Partitions | `config` 245,760 bytes; two banks of kernel (`k0`, `k1`) 1,359,872 and rootfs (`r0`, `r1`) 2,572,288 ([MTD numbers](first-flash.md#1-look)) |

## How to tell

Go by the stick, not the listing: a stick sold as a 2C3 can be a 2IY3. The name in
its SFP EEPROM, which a router shows as the part number, doesn't help either: a
2IY3 calls itself `DFP-34X-2C2` there. On the stick:

- `/proc/version` has the kernel build above; `tools/flash-inactive-bank.sh`
  refuses any other;
- `/proc/rg` exists, and `MemTotal` is 23296 kB;
- `/etc/version` starts with `V1.1.4-250620`.

The commands, over stock's telnet: [first-flash.md, Look](first-flash.md#1-look).

## Against stock

| | Stock | yMod |
|---|---|---|
| Rootfs image (LZMA squashfs) | 2,538,400 bytes, 33 KB free | 2,080,768 bytes, 492 KB free ([sizes](image.md#image-size)) |
| Resident processes | configd, omci_app, pondetect, sfpapp, systemd, spppd, boa, udhcpd, dnsmasq, inetd, login | omci_app, dropbear, `odi` daemon, init, console shell |
| Settings | `lastgood.xml` + `lastgood_hs.xml`, read through configd | `/var/config/odi.toml` |
| Hardware access from tools | `diag` (1.9 MB) + `librtk.so` (1 MB) per call | direct `getsockopt`/`setsockopt` and `/proc` from a static `odi` |

## What is this model's own

| Doc | Content |
|---|---|
| [first-flash.md](first-flash.md) | runbook: first flash, trial boot, commit, going back, debug image |
| [management.md](management.md) | RG, the forwarding engine: its init, ACLs, LAN interfaces, the management trap |
| [patches.md](patches.md) | the seven patched stock binaries: VLAN, rate limits, the OLT's time, OLT shell hardening |
| [serdes.md](serdes.md) | `LAN_SDS_MODE` values, the port's force registers, SFP emulation |
| [image.md](image.md) | files kept and dropped, sizes, RAM |
| [stock-boot.md](stock-boot.md) | how stock boots, and what each stock process is for |
| [kernel.md](kernel.md) | the RTDRV calls as this kernel takes them |
| [stick-tests.md](stick-tests.md) | what only this stick can settle: RG, the SerDes trial |

Everything else is shared: [docs](../../README.md). What varies between models:
[models.md](../../design/models.md). Facts about stock were read from its rootfs
and kernel (strings, ELF headers, MIPS disassembly) and from read-only output of a
running stick.
