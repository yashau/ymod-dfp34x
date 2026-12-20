# The yMod image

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
| `bin/nv` | 15,572 | U-Boot environment (banks); wrapped, see [OMCI hazards](ymod-omci.md#omci-hazards) |
| `etc/omci_mib.cfg`, `etc/omci_custom_opt.conf`, `etc/version`, `etc/buildtime` | ~8 KB | `omci_app` reads them |
| new: `lib/odi/mib_ExtVlanTagOperCfgData.so` | 26,221 | the stock ME 171 plugin with 8 bytes patched, for `vlan.mode = "pvid"` ([Patched stock binaries](ymod-patches.md)) |
| new: `lib/odi/mib_Dot1RateLimiter.so` | 21,443 | the stock ME 298 plugin, the OLT's rate limits as max(CIR,PIR) ([Patched stock binaries](ymod-patches.md)) |
| new: `lib/odi/libomci_mib.so` | 239,468 | the stock library, the same for the meters' second writer and the pvid downstream untag ([Patched stock binaries](ymod-patches.md)) |
| new: `lib/odi/pf_rg.ko` | 163,208 | the stock `pf_rg.ko` with its VLAN untag sets written ([Patched stock binaries](ymod-patches.md)) |
| new: `lib/odi/omci_app` | 134,808 | the stock `omci_app` with 8 bytes patched: the OLT's Synchronize time never sets the clock ([Patched stock binaries](ymod-patches.md)) |
| new: `bin/odi` | 431,164 | CLI, init helper, daemon, `flash` and `nv` shims |
| new: `bin/dropbearmulti` | 386,624 | key-only SSH, ed25519 only ([ssh-firmware.md](ssh-firmware.md)); `scp` for legacy `scp -O` |
| new: `usr/libexec/sftp-server` | 163,308 | OpenSSH's `sftp-server`, dropbear's `sftp` subsystem ([SSH file transfer](ymod-ssh.md#ssh-file-transfer)) |
| new: `bin/busybox` + applet links | 826,972 | static, from source (`fw/busybox/config`): shell, `mount`, `mdev`, `insmod`, `ifconfig`, `brctl`, `flash_eraseall` …; replaces the stock `busybox`, `brctl` and `flash_eraseall` |
| new: `bin/yash`, `usr/share/yash` | 583,088 + 57,608 | root's SSH login shell, static with ncurses' `libtinfo`, and its completion scripts ([Login shell](ymod-ssh.md)) |

## What is dropped

Everything else, about 8 MB uncompressed. The largest items:

| Dropped | Size | Note |
|---|---|---|
| `bin/diag` | 1,933,684 | replaced by direct calls; not shipped, not even for debugging ([Decisions](ymod-decisions.md)) |
| `bin/boa`, `home/httpd` | 1,050,834 | web UI |
| `bin/eponoamd`, `oamcli`, `lib/modules/epon*` | ~420 KB | EPON |
| `bin/dhcpd`, `dhclient`, `udhcpd`, `udhcpc`, `dnsmasq`, `radvd`, `routed`, `spppd`, `ip`, `iptables`, `ip6tables`, `ebtables`, `igmpproxy` … | ~1.9 MB | router functions |
| `lib/libmib.so`, `bin/configd`, `xmlconfig`, `mib`, `startup`, `systemd`, `checkomci`, `initRGapi`, `loadconfig`, `saveconfig` … | ~1 MB | the vendor settings stack |
| `bin/europacli`, `rtkbosa`, `lib/modules/europa_drv.ko` | 561,051 | BOSA tools for a laser driver this stick doesn't load |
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
blocks, one ed25519 key) measures **1,929,216 bytes, 643,072 free** (25 %
of the partition; main 24d049b), and the debug image 1,949,696 bytes,
622,592 free. Each
part packed on its own (LZMA, 128 KiB blocks; the build log prints these):

| Part | Bytes |
|---|---|
| Vendor keep set (libraries, OMCI, modules, `/etc` files, the `/lib/odi` copies) | 999,424 |
| `busybox` (826,972 uncompressed) | 331,776 |
| `dropbearmulti` (386,624) | 155,648 |
| `sftp-server` (163,308) | 65,536 |
| `odi` (431,164) | 167,936 |
| `yash` with `libtinfo` (583,088; [Login shell](ymod-ssh.md)) | 204,800 |
| yash's completion scripts, `/usr/share/yash` (9 files, 57,608) | 12,288 |
| `fw/image/root` + keys | 4,096 |

The free space is smaller than the trial tree's because the static BusyBox
is larger than the stock one it replaces. The build is reproducible: the same
dump, keys and commit give the same image and padded MD5.

**128 KiB blocks ([decision 2](ymod-decisions.md)).** Squashfs 4.0 as in mainline 2.6.30 allocates one data
block and three fragment blocks of cache at mount time and keeps them for the
life of the mount, so its fixed cost is four blocks: 1 MiB at the stock
256 KiB, 512 KiB at 128 KiB, and 4 MiB with the 1 MiB blocks that
[tools/build-rootfs.sh](../tools/build-rootfs.sh) and the SSH firmware
currently use. Smaller blocks also mean less to decompress per page fault. The
128 KiB image leaves 643 KB free. Realtek's LZMA squashfs may differ
from mainline here; the live SSH-image stick shows 8 MB of unreclaimable slab,
and comparing it with the stock bank settles it
([Verify](ymod-stick-tests.md#verify-on-a-stick)).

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
| `odi daemon` (static musl, measured on the host build: see [odi daemon](ymod-daemon.md)) | | about 130 KB anonymous with the SNMP agent, plus the 16 KB log ring; the 431 KB binary shared with page cache |
| `dropbear` (static musl) | | tens of KB |

Every process linked to `librtk.so` carries its 115 KB writable segment,
because the loader fills its 2,700-entry GOT and applies 2,500 data
relocations across it. The dropped daemons account for about 1.7 MB of writable mappings plus their heaps, stacks
and configd's shared memory, against 1 MB free today. The real figure is
`VmRSS`/`VmData` per process on a live stick ([Verify](ymod-stick-tests.md#verify-on-a-stick)).

## Building

[fw/README.md](../fw/README.md) describes the build: `fw/build.sh` builds
BusyBox, dropbear, OpenSSH's `sftp-server`, yash and `odi` with the RLX
toolchain, and `fw/build-image.sh` assembles the keep set from the owner's
dumped stock rootfs (no vendor files
are committed) and packs it with `-comp lzma -b 131072 -all-root -no-xattrs`,
reproducibly. [first-flash.md](first-flash.md) takes an image from a backup
to a committed bank on a stick. Built images stay with whoever
built them: they are never published or committed ([Decisions](ymod-decisions.md)).
The version is `fw/VERSION` (semver, bumped by hand) plus the commit, as in
`0.1.0+g411080a1b2c3` ([fw/README.md, Versioning](../fw/README.md#versioning)).
`make -C fw/odi test` builds `odi` against a fake backend and runs the unit
and shell suites under ASan and UBSan on the host, then again on the debug
build; `tests/cli.sh` checks the CLI against its goldens, `tests/guard.sh`
the trial guard, `tests/boot.sh` runs `odi
init`, `odi daemon`, the `flash` shim, `odi import` and `odi system firmware`
on a fake root with fake MTD files; `tests/lognet.sh` runs the daemon against
fake NTP, DNS and syslog servers (`tests/fakenet.py`) and checks the lines
that reach the collector.
