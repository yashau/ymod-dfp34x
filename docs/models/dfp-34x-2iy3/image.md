# The image on the 2IY3

What every model's image has in common: [The yMod
image](../../design/image.md).

## What is kept

| Kept | Size | Why |
|---|---|---|
| `bin/omci_app` | 134,808 | the OMCI stack; no replacement |
| `lib/librtk.so` | 994,548 | `omci_app` links it |
| `lib/libomci_{gos,fal,mib,api}.so`, `libpr.so` | 278,531 | `omci_app`, `omcicli` |
| `lib/omci/*.so` (83 ME plugins) | 1,896,327 | `libomci_mib` loads every `.so` in `/lib/omci/`; the OLT expects the full MIB |
| `lib/features/internal/*.so`, `lib/modules/features/*.ko` | 314,167 | `libomci_fal` loads them from `omci_custom_opt.conf` (`bdp_00000080`, `me_00100000` …) |
| `lib/modules/omcidrv.ko`, `pf_rg.ko` | 269,130 | OMCI kernel side and its RG platform |
| uClibc 0.9.30.3 (`ld`, `libc`, `libpthread`, `libdl`, `libm`, `librt`), `libgcc_s` | 413,943 | for the kept vendor binaries |
| `bin/omcicli` | 20,936 | debugging only, never used by `odi` for routine work |
| `bin/nv` | 15,572 | U-Boot environment (banks); wrapped, see [OMCI hazards](../../design/omci.md#omci-hazards) |
| `bin/rtkbosa`, `bin/europacli`, `lib/modules/europa_drv.ko`, `etc/scripts/rtkbosa.sh`, `insert_europa.sh` | 563,288 | the laser chip's setup at boot ([The laser chip](stock-boot.md#the-laser-chip)) |
| `etc/omci_mib.cfg`, `etc/omci_custom_opt.conf`, `etc/version`, `etc/buildtime` | ~8 KB | `omci_app` reads them |
| new: `lib/odi/mib_ExtVlanTagOperCfgData.so` | 26,221 | the stock ME 171 plugin with 8 bytes patched, for `vlan.mode = "pvid"` ([Patched stock binaries](patches.md)) |
| new: `lib/odi/mib_Dot1RateLimiter.so` | 21,443 | the stock ME 298 plugin, the OLT's rate limits as max(CIR,PIR) ([Patched stock binaries](patches.md)) |
| new: `lib/odi/libomci_mib.so` | 239,468 | the stock library, the same for the meters' second writer and the pvid downstream untag ([Patched stock binaries](patches.md)) |
| new: `lib/odi/pf_rg.ko` | 163,208 | the stock `pf_rg.ko` with its VLAN untag sets written ([Patched stock binaries](patches.md)) |
| new: `lib/odi/omci_app` | 134,808 | the stock `omci_app` with 8 bytes patched: the OLT's Synchronize time never sets the clock ([Patched stock binaries](patches.md)) |
| new: `lib/odi/mib_OnuRemoteDbg.so`, `lib/odi/mib_hsq_default.so` | 21,535 + 21,532 | the stock plugins without the shell the OLT could use ([OLT shell hardening](patches.md#olt-shell-hardening)) |
| new: `bin/odi` | 532,244 | CLI, init helper, daemon, `flash`, `nv` and `mib` shims |
| new: `lib/libmib.so.0` | 1,144 | an empty library: `rtkbosa` is linked against the vendor's `libmib` and uses nothing in it; `fw/scripts/check-image.sh` refuses one with code or symbols |
| new: `bin/dropbearmulti` | 386,624 | key-only SSH, ed25519 only ([`[ssh]`](../../odi-toml.md#ssh)); `scp` for legacy `scp -O` |
| new: `usr/libexec/sftp-server` | 163,308 | OpenSSH's `sftp-server`, dropbear's `sftp` subsystem ([SSH file transfer](../../design/ssh.md#ssh-file-transfer)) |
| new: `bin/busybox` + applet links | 826,988 | static, from source (`fw/busybox/config`): shell, `mount`, `mdev`, `insmod`, `ifconfig`, `brctl`, `flash_eraseall` …; replaces the stock `busybox`, `brctl` and `flash_eraseall` |
| new: `bin/yash`, `usr/share/yash` | 583,088 + 57,608 | root's SSH login shell, static with ncurses' `libtinfo`, and its completion scripts ([Login shell](../../design/ssh.md)) |

## What is dropped

Everything else, about 8 MB uncompressed. The largest items:

| Dropped | Size | Note |
|---|---|---|
| `bin/diag` | 1,933,684 | replaced by direct calls; not shipped, not even for debugging ([Decisions](../../design/decisions.md)) |
| `bin/boa`, `home/httpd` | 1,050,834 | web UI |
| `bin/eponoamd`, `oamcli`, `lib/modules/epon*` | ~420 KB | EPON |
| `bin/dhcpd`, `dhclient`, `udhcpd`, `udhcpc`, `dnsmasq`, `radvd`, `routed`, `spppd`, `ip`, `iptables`, `ip6tables`, `ebtables`, `igmpproxy` … | ~1.9 MB | router functions |
| `lib/libmib.so`, `bin/configd`, `xmlconfig`, `mib`, `startup`, `systemd`, `checkomci`, `initRGapi`, `loadconfig`, `saveconfig` … | ~1 MB | the vendor settings stack |
| `lib/libcommon`, `libomapi`, `libres`, `libdst`, `libmultilang_*`, `libcrypt`, `libmd5` … | ~950 KB | only used by dropped binaries |
| `bin/pondetect`, `sfpapp`, `led`, `ledtest`, `inetd`, `telnetd`, `login`, `ShowStatus`, `show` … | ~140 KB | replaced or not needed |
| `lib/modules/rtk_tr142.ko`, `lib/features/libtr142.so` | ~60 KB | TR-069 over OMCI (`DUAL_MGMT_MODE`) |

## Image size

Measured by repacking trial trees (mksquashfs 4.7.5, LZMA, `-all-root`); the
stock image repacks to 2,539,520 bytes against the original 2,538,400, so the
method is within 0.1 %. The trial tree is the keep set plus 520 KB of MIPS code
standing in for `dropbearmulti` and `odi`.

| Tree | Block 256 KiB | 128 KiB | 64 KiB |
|---|---|---|---|
| Stock | 2,539,520 | 2,646,016 | 2,805,760 |
| Keep set | **1,052,672** | 1,101,824 | 1,191,936 |
| Keep set + `diag` (not shipped) | 1,257,472 | | |

Partition: 2,572,288 bytes. The trial tree left about 1.5 MB free at 256 KiB
blocks.

The image `fw/build-image.sh` builds from a stock `r1` dump (128 KiB
blocks, one ed25519 key) measures **2,080,768 bytes, 491,520 free** (19 %
of the partition), and the debug image 2,101,248 bytes, 471,040 free. Each
part packed on its own (LZMA, 128 KiB blocks; the build log prints these):

| Part | Bytes |
|---|---|
| Vendor keep set (libraries, OMCI, modules, `/etc` files, the `/lib/odi` copies) | 1,056,768 |
| Vendor laser tools (`rtkbosa`, `europacli`, their scripts, `europa_drv.ko`) | 110,592 |
| `busybox` (826,988 uncompressed) | 331,776 |
| `dropbearmulti` (386,624) | 155,648 |
| `sftp-server` (163,308) | 65,536 |
| `odi` (532,244) | 204,800 |
| `yash` with `libtinfo` (583,088; [Login shell](../../design/ssh.md)) | 204,800 |
| yash's completion scripts, `/usr/share/yash` (9 files, 57,608) | 12,288 |
| `fw/image/root` + keys | 4,096 |

The free space is smaller than the trial tree's because the static BusyBox
is larger than the stock one it replaces. The build is reproducible: the same
dump, keys and commit give the same image and padded MD5.

## RAM

Writable mappings (binary + its libraries), the most each process can dirty
before heap and stack:

| Stock process | Writable | New |
|---|---|---|
| `omci_app` | 1,300 KB (mostly untouched `.bss`) | same |
| `boa` | 340 KB | — |
| `spppd` | 247 KB | — |
| `configd` | 218 KB + its SysV shm | — |
| `udhcpd`, `dnsmasq` | 179 KB each | — |
| `systemd` | 173 KB | — |
| `sfpapp`, `pondetect` | 164 KB each | — |
| `inetd` | 21 KB | — |
| `odi daemon` (static musl) | | about 600 KB resident on a stick, most of it text shared with the page cache |
| `dropbear` (static musl) | | about 260 KB resident on a stick, the same |

Every process linked to `librtk.so` carries its 115 KB writable segment,
because the loader fills its 2,700-entry GOT and applies 2,500 data
relocations across it. The dropped daemons account for about 1.7 MB of writable mappings plus their heaps, stacks
and configd's shared memory.

In service `MemFree` is 1.0 to 1.8 MB on stock and 7.4 to 7.9 MB on yMod, steady over a
day. The kernel takes part in that: stock's unreclaimable slab is 4 MB larger.
