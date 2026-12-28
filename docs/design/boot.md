# Boot

How a stock stick boots: [the 2IY3](../models/dfp-34x-2iy3/stock-boot.md). What is marked
2IY3 or 2C3 below is that model's own part (`fw/odi/src/board.h`, `datapath.h`);
addresses are the 2IY3's.

## New boot sequence

`inittab` runs `/etc/init.d/rcS`, a short shell script that does the base
system and then runs `odi init` once; nothing of the stock `rc*` survives.
In order:

1. **Base system** (rcS). Export `PATH=/bin:/sbin:/usr/bin:/usr/sbin:/etc/scripts`,
   mount `proc`, `sysfs`, `ramfs` on `/var`, `tmpfs` on `/dev`, `mdev` as
   the hotplug helper, `mdev -s` (which makes the kernel's two BSD PTYs),
   `devpts` only if the kernel has it (it doesn't), create
   `/var/{tmp,log,run,lock,mnt}`, `lo` up. No sysctls and no `nas0`: the
   kernel's defaults stand, and `odi` makes no WAN interface.
   No `syslogd` or `klogd`: `odi daemon` reads `/dev/log` and `/proc/kmsg`
   itself ([Logging and time](../monitoring.md#syslog)). From here on `odi init`
   writes each line to the kernel log too, so the daemon finds the boot.
2. **Trial guard** (`odi init` from here). If the running bank is not
   `sw_commit` (a `sw_tryactive` trial of a new bank), fork the trial guard
   before anything else can hang or fail ([the trial
   guard](upgrade.md#the-trial-guard)).
3. **Config partition.** Mount `/dev/mtdblock<N>`
   (`config`, found by name in `/proc/mtd`) as JFFS2 on `/var/config`. If it
   fails, **don't format it** (it holds the stick's identity and `MAC_KEY`):
   boot on the built-in defaults with SSH up, say so on the console, and
   leave `/var/run/odi/config-unmounted`, which makes `config save` refuse
   ([decision 5](decisions.md)). Mounted, the boot is counted in
   `/var/config/odi.boots`; a boot that follows `system.safe_mode.boots`
   (default 3) unhealthy ones in a row runs in
   [safe mode](../odi-cli.md#system-safe-mode).
4. **Clock.** There is no RTC: the clock starts at 1970. If
   `/var/config/odi.clock` holds a plausible time ahead of the clock, step
   to it and mark the clock "restored, not synced"; before the config is
   loaded and `omci_app` starts, so every later line carries it ([No RTC:
   what the clock says](../monitoring.md#no-rtc-what-the-clock-says)). The rate
   correction saved with it is set too. A failed step or rate counts as a
   failure.
5. **Config.** If the kernel command line has `rst2dfl=1`, move `odi.toml` to
   `odi.toml.rst2dfl` (stock `reset_default.sh` deletes `lastgood.xml`; `odi`
   loses nothing for good). With no `odi.toml` (nor `odi.toml.rst2dfl`) and
   stock XML present, import it into `odi.toml` (once). `odi config boot` settles a reboot-class
   `apply --confirm` from the previous boot: the first boot after it becomes
   the trial, and a boot that finds the trial still unconfirmed restores the
   saved previous config first ([CLI](../odi-cli.md)). Load and validate `odi.toml`,
   or fall back to the built-in defaults. Keys this odi does not have are
   named once on the console and ignored; a `management.vlan` it refuses
   (one RG keeps) runs untagged that boot instead of dropping the whole
   file; `odi.toml` keeps it until the next `odi config save`. Clear the
   last boot's pending config and `flash set` values; write the applied
   config, and its reboot keys to `booted.toml`. The `flash` shim needs
   nothing rendered: it reads the running config (applied, with the reboot
   keys from `booted.toml`) when called. The passwd file is the image's own
   (`root` with no password, for the console). Then set the host name
   (`system.hostname`), before the shells, the syslog and SNMP use it.
6. **Host SerDes.** Write `host.sds_mode` to `/proc/lan_sds/lan_sds_cfg`. For
   `auto` that is the search's first mode: 6 for the short 2.5G try, or the
   2.5G mode an earlier boot kept ([the search](daemon.md)); its time goes to
   `/var/run/odi/host-sds`, where `odi daemon` goes on from. A fixed
   `1000base-x` (1) is followed by register `0x021808 = 0x70e0`, as `boa`'s
   "change to fiber mode" makes it.
7. **Banks.** `odi` writes no U-Boot variable at boot. Stock `chk_swver.sh`
   sets `sw_version0/1` to `/etc/version` when both are `0`; `odi`'s `flash`
   shim answers the model's stock version (`MODEL_STOCK_VERSION`), a constant
   in `odi`, for a `0` instead (generic OLT mode, decision 30).
8. **Forwarding engine, laser chip, OMCI driver, host EEPROM.**

   *2C3:* storm control, `insmod omcidrv.ko`, `insmod pf_rtk.ko`, the same in safe mode.
   The laser chip's setup comes after `omci_app` (step 11), and there is no host EEPROM to
   set up.

   *2IY3:* RG, in `Init_rg_api`'s order: `/proc/rg/layer2LookupMissFlood2CPU=1`,
   `rtk_rg_initParam_set`, `port_range_used_by_ps=10000 12000`,
   `proc_to_pipe=1`, storm control, the control-packet ACLs. Then stock's
   `rtkbosa.sh`, which sets up the laser chip ([The laser
   chip](../models/dfp-34x-2iy3/stock-boot.md#the-laser-chip)), its output in
   the boot log. A failure is logged and not counted, as stock ignores it. It is
   killed after 60 s: stock would wait for good, and the longest run takes 23 s.
   A trial boot's hardware watchdog is shorter, so with the trial guard up the
   kernel feeds it from here on. Safe mode skips this step. Then `insmod
   omcidrv.ko`, the patched `pf_rg.ko` bind-mounted over the stock one (not in
   safe mode), `insmod pf_rg.ko` ([RG
   init](../models/dfp-34x-2iy3/management.md#rg-init-and-the-lan-interface),
   [Patched stock binaries](../models/dfp-34x-2iy3/patches.md)). Loading it
   logs `_rtl9602c_ponMacGponModeV2_set Error Code: 0x8848`, on stock too: not
   an error, the kernel prints a register it read back, whatever it holds
   (80138404). Last, 1 goes to `/proc/lan_sds/sfp_app`, as stock's
   `runlansds.sh` does: the kernel copies the laser chip's EEPROM for the host
   and goes on reading the chip, so not before the laser step; don't start
   `sfpapp` ([SFP emulation](../models/dfp-34x-2iy3/serdes.md#sfp-emulation)).
9. **Management.** `br0` with the LAN port (`eth0.2`; the 2C3: `eth0`), MAC from
   `identity.mac` (`auto`: the stock XML's `ELAN_MAC_ADDR`, else the kernel's), set on
   the port too before it joins `br0` (down and up around the change), forward delay 0.
   The port's MAC is what matters: the 2.6.30 kernel's bridge (2IY3 addresses) passes a
   unicast frame up to `br0` only when its forwarding table has a local entry for the
   destination (80340e60..80340e80), and it makes local entries from its ports' MACs
   alone (803401ac, 8033ea40), not from a MAC set on `br0` (8033d548). The driver gives
   `eth0`, `eth0.2` and the other ports a placeholder MAC (`00:00:00:01:00:0x`), so with
   the MAC on `br0` alone unicast to it (ping, SSH) is flooded back out of the bridge,
   never received, while broadcasts are. A refused port MAC counts as an `odi init`
   failure; the bridge is still made. How stock avoids this is not known (its `startup`
   sets the MAC on `br0` only, before `addif`, and nothing in the kernel copies it to
   the port): `ifconfig eth0.2` on the stock bank would show which MAC the port has.
   Then, on the 2IY3, `0 eth0.2` into `/proc/rtl8686gmac/dev_port_mapping`, an RG LAN
   interface for each management address, the gateway service ports and the management
   trap ([RG init](../models/dfp-34x-2iy3/management.md#rg-init-and-the-lan-interface));
   on the 2C3, the [switch rules](../models/dfp-34x-2c3/management.md#rules-to-the-cpu)
   for `br0`'s MAC and for ARP. On both, `management.address` on `br0`, or on
   `br0.<vid>` if `management.vlan` is set, and each of `management.extra_addresses` on
   the untagged alias `br0:<n>`; `0` into `/proc/power_flag`.
10. **Switch.** The frame size, the learning limit on the LAN port
    (`switch.learning_limit`; RG's on the 2IY3, the switch's on the 2C3). The host MAC's
    force state and ability as the stock bring-up left them go to
    `/var/run/odi/host-force`, for `host.*` `auto`; then the forced speed, duplex and
    pause only when a `host.*` key forces them.
11. **OMCI.** Write `/var/config/omci_custom_opt.conf` from
    `omci.feature_options` and `/var/config/omci_mib.cfg` as the image's file
    plus the `omci.mib_cfg` lines, only if they differ (the stock copy rewrites
    JFFS2 on every boot), and keep a copy whose `DEBUG_MODE` is non-zero, as
    `runomci.sh` does (`config apply` of an omci key rewrites them the same way,
    for the next boot); bind-mount the model's patched OMCI files
    ([2IY3](../models/dfp-34x-2iy3/patches.md), one of them in pvid mode only;
    [2C3](../models/dfp-34x-2c3/patches.md)); then start `omci_app` with
    arguments rendered from the config (`-t bridge` and `-m disable` always).
    Safe mode skips the mounts and `omci_app`. Then, on the 2C3, [the laser
    step](../models/dfp-34x-2c3/README.md#the-laser-step) (not in safe mode; the 60 s
    and the watchdog as in step 8). Then stock `startup`'s fixed
    writes, in its order: the PON LED spec ([decision 29](decisions.md)), the
    two laser pins ([decision 17](decisions.md)), and the flooding of unknown
    multicast ([decision 28](decisions.md)). On the 2IY3 that is IPv4 from ports 2 and 0,
    and IPv6 stays dropped, as RG's init sets it and stock leaves it. On the 2C3 it is
    IPv4 and IPv6 from the PON, with the IGMP and MLD traps off and the CPU port out of
    the flood.
12. **SSH.** The keys baked into the image (`/etc/odi/authorized_keys`)
    followed by `ssh.authorized_keys` go to `/var/run/odi/authorized_keys`,
    which the image links as root's `authorized_keys`. The ed25519 host key
    in `/var/config` is generated on first boot (`dropbearkey`).
13. **Watchdog.** `1` into `/proc/watchdog/watchdog_flag`, as stock, or `0`
    when `system.watchdog` is off. It is the last step, after the trial
    guard is armed: the kernel neither kicks nor stops the hardware
    watchdog before the first write (on a trial boot, the laser step's), so
    whatever hangs earlier is ended by the one U-Boot arms for a trial boot. `1` starts the kernel thread that
    kicks it (every 5 s; 8000a5b0). `0` stops the thread and clears the
    watchdog's enable bit (8000a2a8); without that write, a healthy trial
    with `system.watchdog` off would be reset.
14. **Daemons** (`inittab`). `odi daemon` and `odi sshd` are respawned by
    init: the log ring and remote syslog, NTP, the PON link watch with the
    CDR reset, br0's port and the management trap put back after OMCI
    removes them, storm control and the learning limit re-asserted when
    `switch.enforce_*` asks, the `apply --confirm` deadline, restarting
    `omci_app` if it dies ([odi daemon](daemon.md)); dropbear in the
    foreground, key-only.
15. **Console.** `inittab` respawns a root shell (BusyBox ash) on `ttyS0`
    with no password (physical access to the serial pins is already full
    control: [decision 4](decisions.md)). SSH logins get yash instead
    ([Login shell](ssh.md)).

## odi init and odi daemon

The interface the image follows (`fw/image` builds it):

```
# /etc/inittab
::sysinit:/etc/init.d/rcS
::respawn:/bin/odi daemon
::respawn:/bin/odi sshd
ttyS0::respawn:-/bin/sh
::restart:/bin/init
::shutdown:/bin/odi clock save
::shutdown:/bin/sync
::shutdown:/bin/umount -a -r

# /etc/init.d/rcS: base system (step 1), then
/bin/odi init > /var/log/odi-init.log 2>&1
cat /var/log/odi-init.log
```

| Path in the image | What |
|---|---|
| `/bin/odi` | the binary |
| `/bin/flash`, `/etc/scripts/flash` | links to `odi` (`omci_app` and its plugin `popen("flash ...")`; rcS exports `PATH=/bin:/sbin:/usr/bin:/usr/sbin:/etc/scripts`, `odi init` sets the same when it has none, and the daemons init respawns have `/bin` in theirs) |
| `/bin/nv` | link to `odi` (refuses bank variables, passes the rest on) |
| `/bin/nv.real` | the stock `nv` |
| `/bin/dropbear`, `/bin/dropbearkey` | what `odi sshd` and `odi init` run |
| `/usr/libexec/sftp-server`, `/bin/scp` | OpenSSH's `sftp-server`, dropbear's `sftp` subsystem; dropbear's `scp`, for legacy `scp -O` ([SSH file transfer](ssh.md#ssh-file-transfer)) |
| `/lib/modules/omcidrv.ko`, `pf_rg.ko` (2C3: `pf_rtk.ko`) | loaded by `odi init` |
| `/lib/odi/` | the patched copies `odi init` bind-mounts over the stock files ([Patched stock binaries](image.md#patched-stock-binaries)) |
| `/etc/omci_mib.cfg`, `/etc/omci_custom_opt.conf` | stock's; `odi init` writes `/var/config/omci_mib.cfg` as the first plus `omci.mib_cfg`, and `omci_custom_opt.conf` from `omci.feature_options` (stock's two lines by default) |
| `/etc/scripts/fwu_starter.sh` | refuses an OLT software download ([OMCI hazards](omci.md#omci-hazards)) |
| `/etc/version` | the stock release odi is built on; its first word is the "stock base" in sysDescr, `ymodStockBase` and the `stock_base` metrics label |
| `/etc/odi/authorized_keys` | baked-in keys |
| `/.ssh/authorized_keys` | link to `/var/run/odi/authorized_keys` (root's home is `/`) |
| `/etc/resolv.conf` | link to `/var/run/odi/resolv.conf`, which `odi daemon` writes ([DNS](../monitoring.md#dns)) |
| `/etc/passwd` | `root:*:0:0::/:/bin/yash`: no password login anywhere; the console shell (ash) is spawned without `login`, dropbear is key-only ([Login shell](ssh.md)) |
| `/etc/shells` | `/bin/sh`, `/bin/ash`, `/bin/yash`: dropbear refuses a login whose shell is not listed |
| `/etc/odi/passwd.safe` | root with `/bin/sh`, mounted over `/etc/passwd` in [safe mode](../odi-cli.md#system-safe-mode) |
| `/bin/yash`, `/usr/share/yash`, `/.yash_profile`, `/.yashrc` | root's SSH login shell and its completion scripts ([Login shell](ssh.md)) |
| `/var/run` | must exist (rcS); `odi init` creates `/var/config` (the mount point) and `/var/run/odi` |

- **`odi init`** prints one `odi init: <step>` line per step and each failure
  under it, and ends with `odi init: done, N failures`; rcS keeps the output
  in `/var/log/odi-init.log` and then copies it to the console (each line also
  goes to the kernel log, so `odi log` has it too). Exit status 0 when
  nothing failed, 1 otherwise; rcS carries on either way (SSH must come up).
  It writes its failure count to `/var/run/odi/init-done` as it exits; on a
  trial boot the guard reboots within one check (5 s) when the count is not 0, or
  when `odi init` is gone without writing it (it crashed).
  A reboot-class trial still unconfirmed at boot is undone before anything
  is applied (the old `odi.toml` comes back); the trial deadline itself is
  `odi daemon`'s.
- **`odi daemon`** runs until `SIGTERM`; its lines go to the log ring
  ([Logging and time](../monitoring.md#syslog); `odi daemon --foreground` also
  prints them on stderr, `--passes N` runs N passes without sleeping, for
  tests). It refuses to start if another one runs
  (`/var/run/odi/daemon.pid`). The hardware passes run under the same lock
  as the CLI, so they are skipped while a command holds it; the `sfpapp`
  handler, the SNMP agent, the health check, DNS and NTP run every pass
  regardless.
- **`odi sshd`** execs `dropbear -F -E -s -p <ssh.port> -r
  /var/config/dropbear_ed25519_host_key` (`-s`: no passwords). At most 2
  interactive SSH sessions (with a PTY: a shell, `ssh -t`) at once: the
  kernel has only 2 BSD PTYs and no UNIX98 ones. Sessions without a PTY
  (`ssh host cmd`) are not limited.

Why C and not shell: the steps that depend on the config (paths, MAC, SerDes
mode, `omci_app`'s arguments, storm meters) sit in one process that already
parses `odi.toml`, instead of about 30 busybox forks re-reading it on a stick
with about 1 MB free; the failure handling (never format, defaults with SSH
up) is tested on the host with the rest of `odi`. What doesn't depend on the
config (mounts of `proc`/`sysfs`/`/var`/`/dev`, `mdev`, `lo`) stays in rcS,
where the image owns it.
