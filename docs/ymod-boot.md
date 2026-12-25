# Boot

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
   itself ([Logging and time](monitoring.md#syslog)). From here on `odi init`
   writes each line to the kernel log too, so the daemon finds the boot.
2. **Trial guard** (`odi init` from here). If the running bank is not
   `sw_commit` (a `sw_tryactive` trial of a new bank), fork the trial guard
   before anything else can hang or fail ([the trial
   guard](ymod-upgrade.md#the-trial-guard)).
3. **Config partition.** Mount `/dev/mtdblock<N>`
   (`config`, found by name in `/proc/mtd`) as JFFS2 on `/var/config`. If it
   fails, **don't format it** (it holds the stick's identity and `MAC_KEY`):
   boot on the built-in defaults with SSH up, say so on the console, and
   leave `/var/run/odi/config-unmounted`, which makes `config save` refuse
   ([decision 5](ymod-decisions.md)). Mounted, the boot is counted in
   `/var/config/odi.boots`; a boot that follows `system.safe_mode.boots`
   (default 3) unhealthy ones in a row runs in
   [safe mode](odi-cli.md#system-safe-mode).
4. **Clock.** There is no RTC: the clock starts at 1970. If
   `/var/config/odi.clock` holds a plausible time ahead of the clock, step
   to it and mark the clock "restored, not synced"; before the config is
   loaded and `omci_app` starts, so every later line carries it ([No RTC:
   what the clock says](monitoring.md#no-rtc-what-the-clock-says)). The rate
   correction saved with it is set too. A failed step or rate counts as a
   failure.
5. **Config.** If the kernel command line has `rst2dfl=1`, move `odi.toml` to
   `odi.toml.rst2dfl` (stock `reset_default.sh` deletes `lastgood.xml`; `odi`
   loses nothing for good). With no `odi.toml` (nor `odi.toml.rst2dfl`) and
   stock XML present, import it into `odi.toml` (once). `odi config boot` settles a reboot-class
   `apply --confirm` from the previous boot: the first boot after it becomes
   the trial, and a boot that finds the trial still unconfirmed restores the
   saved previous config first ([CLI](odi-cli.md)). Load and validate `odi.toml`,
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
6. **Host SerDes.** Write `host.sds_mode` to `/proc/lan_sds/lan_sds_cfg`.
   For `auto` that is the search's first mode: 6 for the short 2.5G try, or
   the 2.5G mode an earlier boot kept
   ([the search](ymod-daemon.md)); its time goes to
   `/var/run/odi/host-sds`, where `odi daemon` goes on from. A fixed
   `1000base-x` (1) is followed by register `0x021808 = 0x70e0`, as `boa`'s
   "change to fiber mode" makes it. Then write 1 to
   `/proc/lan_sds/sfp_app`, as stock `runlansds.sh` does next; don't start
   `sfpapp`. The kernel then redirects host commands to user
   app 5, which is `sfpapp` (libpr `ptk_redirect_userApp_reg(sock, 5,
   1600)` on a NETLINK protocol 2 socket), and with no one registered says
   `send to user app (5) fail (-1)` every 1.2 s. The command is the
   payload's first byte (libpr's receive strips only the 16-byte netlink
   header): 1 sets the LOID and its password from the next 24 and 12
   bytes (`flash set LOID`, `flash set LOID_PASSWD`, `omcicli set loid`);
   2 runs `flash default cs`; 3 asks the LOID auth status, which `sfpapp`
   answers with one byte to user app 7 (`ptk_redirect_userApp_sendPkt(sock,
   7, 0, 1, &status)`): the first digit `omcicli get loidauth` prints, the
   ONT-G credentials status the OLT set. `odi daemon` registers as app 5
   the same way and drops all three: the LOID is `identity.loid`, a reset
   is `odi`'s own, and `odi` holds no LOID auth status, so a host that
   asks gets no answer. `odi show status`'s `sfp app` line counts them
   and shows the last command byte.
7. **Banks.** `odi` writes no U-Boot variable at boot. Stock `chk_swver.sh`
   sets `sw_version0/1` to `/etc/version` when both are `0`; `odi`'s `flash`
   shim answers stock 2IY3's version, `V1.1.4-250620`, a constant in `odi`,
   for a `0` instead (generic OLT mode, decision 30).
8. **RG and OMCI driver.** In `Init_rg_api`'s order:
   `/proc/rg/layer2LookupMissFlood2CPU=1`, `rtk_rg_initParam_set`,
   `port_range_used_by_ps=10000 12000`, `proc_to_pipe=1`, storm control,
   the control-packet ACLs; then `insmod omcidrv.ko`, the patched `pf_rg.ko`
   bind-mounted over the stock one (not in safe mode), `insmod pf_rg.ko`
   ([RG init](ymod-management.md#rg-init-and-the-lan-interface), [Patched stock
   binaries](ymod-patches.md)). Loading it logs `_rtl9602c_ponMacGponModeV2_set
   Error Code: 0x8848`, on stock too: not an error, the kernel prints a
   register it read back, whatever it holds (80138404).
9. **Management.** `br0` with `eth0.2`, MAC from `identity.mac` (`auto`: the
   stock XML's `ELAN_MAC_ADDR`, else the kernel's), set on `eth0.2` too
   before it joins `br0` (down and up around the change), forward delay 0.
   The port's MAC is what matters: the 2.6.30 kernel's bridge passes a
   unicast frame up to `br0` only when its forwarding table has a local
   entry for the destination (80340e60..80340e80), and it makes local
   entries from its ports' MACs alone (803401ac, 8033ea40), not from a MAC
   set on `br0` (8033d548). The driver gives `eth0`,
   `eth0.2` and the other ports a placeholder MAC (`00:00:00:01:00:0x`), so
   with the MAC on `br0` alone unicast to it (ping, SSH) is flooded back
   out of the bridge, never received, while broadcasts are. A refused
   port MAC counts as an `odi init` failure; the bridge is still made.
   How stock avoids this is not known (its `startup` sets the MAC on `br0`
   only, before `addif`, and nothing in the kernel copies it to the port):
   `ifconfig eth0.2` on the stock bank would show which MAC the port has.
   Then `0 eth0.2` into `/proc/rtl8686gmac/dev_port_mapping`; an RG LAN
   interface for each management address, the gateway service ports and
   the management trap ([RG init](ymod-management.md#rg-init-and-the-lan-interface)); `management.address`
   on `br0`, or on `br0.<vid>` if `management.vlan` is set, and each of
   `management.extra_addresses` on the untagged alias `br0:<n>`; `0` into
   `/proc/power_flag`.
10. **Switch.** The frame size, RG's learning limit on the LAN port
   (`switch.learning_limit`). The host MAC's force state and ability as the
   stock bring-up left them go to `/var/run/odi/host-force`, for `host.*`
   `auto`; then the forced speed, duplex and pause only when a `host.*` key
   forces them.
11. **OMCI.** Write `/var/config/omci_custom_opt.conf` from
   `omci.feature_options` and `/var/config/omci_mib.cfg` as the image's file
   plus the `omci.mib_cfg` lines, only if they differ (the stock copy
   rewrites JFFS2 on every boot), and keep a copy whose `DEBUG_MODE` is
   non-zero, as `runomci.sh` does (`config apply` of an omci key rewrites
   them the same way, for the next boot); bind-mount the patched OMCI
   libraries (`mib_ExtVlanTagOperCfgData.so` in pvid mode only,
   `mib_Dot1RateLimiter.so`, `libomci_mib.so` and `omci_app` always); then start
   `omci_app` with arguments rendered from the config (`-t bridge` and
   `-m disable` always). Safe mode skips the mounts and `omci_app`. Then stock
   `startup`'s fixed writes, in its order: the PON LED spec ([decision 29](ymod-decisions.md)),
   the two laser pins ([decision 17](ymod-decisions.md)), and unknown IPv4 multicast flooding
   on ports 2 and 0 ([decision 28](ymod-decisions.md)). Unknown IPv6 multicast stays dropped, as
   RG's init sets it and stock leaves it.
12. **SSH.** The keys baked into the image (`/etc/odi/authorized_keys`)
    followed by `ssh.authorized_keys` go to `/var/run/odi/authorized_keys`,
    which the image links as root's `authorized_keys`. The ed25519 host key
    in `/var/config` is generated on first boot (`dropbearkey`).
13. **Watchdog.** `1` into `/proc/watchdog/watchdog_flag`, as stock, or `0`
    when `system.watchdog` is off. It is the last step, after the trial
    guard is armed: the 2IY3's kernel neither kicks nor stops the hardware
    watchdog before the first write, so whatever hangs earlier is ended by
    the one U-Boot arms for a trial boot. `1` starts the kernel thread that
    kicks it (every 5 s; 8000a5b0). `0` stops the thread and clears the
    watchdog's enable bit (8000a2a8); without that write, a healthy trial
    with `system.watchdog` off would be reset.
14. **Daemons** (`inittab`). `odi daemon` and `odi sshd` are respawned by
    init: the log ring and remote syslog, NTP, the PON link watch with the
    CDR reset, br0's port and the management trap put back after OMCI
    removes them, storm control and the learning limit re-asserted when
    `switch.enforce_*` asks, the `apply --confirm` deadline, restarting
    `omci_app` if it dies ([odi daemon](ymod-daemon.md)); dropbear in the
    foreground, key-only.
15. **Console.** `inittab` respawns a root shell (BusyBox ash) on `ttyS0`
    with no password (physical access to the serial pins is already full
    control: [decision 4](ymod-decisions.md)). SSH logins get yash instead
    ([Login shell](ymod-ssh.md)).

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
| `/usr/libexec/sftp-server`, `/bin/scp` | OpenSSH's `sftp-server`, dropbear's `sftp` subsystem; dropbear's `scp`, for legacy `scp -O` ([SSH file transfer](ymod-ssh.md#ssh-file-transfer)) |
| `/lib/modules/omcidrv.ko`, `pf_rg.ko` | loaded by `odi init` |
| `/lib/odi/` | the five patched copies `odi init` bind-mounts over the stock files ([Patched stock binaries](ymod-patches.md)) |
| `/etc/omci_mib.cfg`, `/etc/omci_custom_opt.conf` | stock's; `odi init` writes `/var/config/omci_mib.cfg` as the first plus `omci.mib_cfg`, and `omci_custom_opt.conf` from `omci.feature_options` (stock's two lines by default) |
| `/etc/scripts/fwu_starter.sh` | refuses an OLT software download ([OMCI hazards](ymod-omci.md#omci-hazards)) |
| `/etc/version` | the stock release odi is built on; its first word is the "stock base" in sysDescr, `ymodStockBase` and the `stock_base` metrics label |
| `/etc/odi/authorized_keys` | baked-in keys |
| `/.ssh/authorized_keys` | link to `/var/run/odi/authorized_keys` (root's home is `/`) |
| `/etc/resolv.conf` | link to `/var/run/odi/resolv.conf`, which `odi daemon` writes ([DNS](monitoring.md#dns)) |
| `/etc/passwd` | `root:*:0:0::/:/bin/yash`: no password login anywhere; the console shell (ash) is spawned without `login`, dropbear is key-only ([Login shell](ymod-ssh.md)) |
| `/etc/shells` | `/bin/sh`, `/bin/ash`, `/bin/yash`: dropbear refuses a login whose shell is not listed |
| `/etc/odi/passwd.safe` | root with `/bin/sh`, mounted over `/etc/passwd` in [safe mode](odi-cli.md#system-safe-mode) |
| `/bin/yash`, `/usr/share/yash`, `/.yash_profile`, `/.yashrc` | root's SSH login shell and its completion scripts ([Login shell](ymod-ssh.md)) |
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
  ([Logging and time](monitoring.md#syslog); `odi daemon --foreground` also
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

## How the stock firmware boots

What `odi init` and `odi daemon` replace. BusyBox `init` runs
`/etc/init.d/rcS`, which runs `rc0`…`rc63` in order; `inittab` then respawns
`login` on `ttyS0`, `inetd` (telnet) and `/bin/systemd`. Programs find the
`flash` script through init's `PATH`,
`/sbin:/usr/sbin:/bin:/usr/bin:/etc/scripts`.

1. **rc2**: the base mounts, `lo` and `nas0` up; `mnt_cfgfs.sh` mounts the
   `config` MTD (JFFS2) on `/var/config` and **erases and reformats it if the
   mount fails**.
2. **rc3**:
   - `reset_default.sh`: with `rst2dfl=1` on the kernel command line, delete
     `lastgood.xml`.
   - `configd &` holds the settings in SysV shared memory behind a message
     queue; nothing in `libmib` works without it. `config_xmlconfig.sh -b`
     loads `lastgood_hs.xml` (hardware settings: identity, MAC, `MAC_KEY`,
     `LAN_SDS_MODE`) and `lastgood.xml` (everything else), falling back to the
     `_bak` copies and the factory defaults.
   - `chk_swver.sh`: U-Boot's `sw_version0/1` from `/etc/version` when both
     are `0`. `checkomci` rewrites `OMCI_SW_VER1/2` from `OMCI_OLT_MODE`
     ([What the OLT mode changes](ymod-omci.md#what-omciolt_mode-changes)).
   - `initRGapi`: `Init_rg_api()`, the RG ("Rome Gateway", the forwarding
     engine in this kernel) init params, storm control and control-packet ACLs
     ([RG init](ymod-management.md#rg-init-and-the-lan-interface)).
   - `rtkbosa.sh` does nothing on the 2IY3: its calibration files don't exist.
   - `insdrv.sh`: `omcidrv.ko`, then `pf_rg.ko`; `rtk_tr142.ko` only with
     `DUAL_MGMT_MODE=1`.
   - `runsdk.sh`: `runomci.sh` and `pondetect`. `runomci.sh` copies
     `omci_custom_opt.conf` and `omci_mib.cfg` to `/var/config` (unless the
     copy carries `DEBUG_MODE=1`) and starts `omci_app` with everything on its
     command line:

     ```
     omci_app -s <GPON_SN> -f <log format> <mask> -m <dual mgmt> -d <debug level>
              -t bridge|router|hybrid [-p <ploam>] [-l <loid>] [-w <loid pw>]
              -cb <OMCI_CUSTOM_BDP> -cr <RDP> -cmc <MCAST> -cme <ME>
              -iot_vt <0|1> -iot_vm <mode> -iot_vid <vid> -iot_pri <pri>
              [-slot_veip <n>] -voice_vendor 0 -pon_mac_filter_mc <0|1>
     ```

     `-t` is `DEVICE_TYPE`. Only `bridge` builds the hardware path between the
     SFP side and the PON; in `router`, as shipped, the stick reaches O5 and
     passes no traffic. yMod always passes `bridge`.
   - `runlansds.sh`: `LAN_SDS_MODE` into `/proc/lan_sds/lan_sds_cfg`, `1` into
     `/proc/lan_sds/sfp_app`, `sfpapp &`.
3. **rc10, rc14**: router sysctls.
4. **rc32**, `startup &`: `br0` with `eth0.2`, the port mapping, `Init_rg_api`
   again, the RG LAN interface, `br0`'s address, the PON LED spec, the laser
   pins, WAN and routes, unknown IPv4 multicast flooding, the daemons, `boa`.
5. **rc34**: `1` into `/proc/watchdog/watchdog_flag`; a kernel thread kicks the
   watchdog.

Ports on the switch: 0 = LAN (the SFP host side), 2 = PON, 3 = CPU. The CPU
sees port 0 as `eth0.2` once it's mapped through `dev_port_mapping`.

| Process | Does | On yMod |
|---|---|---|
| `omci_app` | OMCI stack; builds the data path from the OLT's provisioning | kept |
| `configd` | settings store for everything linked to `libmib` | [bypassed](ymod-omci.md#the-vendor-mib-store-bypassed) |
| `pondetect` | resets the SerDes CDR while there is signal without sync; can rewrite `PON_MODE` and reboot on a GPON/EPON mismatch | the CDR reset only, in `odi daemon` |
| `sfpapp` | lets the host set the LOID, reset to defaults or read the LOID auth status in-band | dropped: a remote factory-reset hook ([step 6](#new-boot-sequence)) |
| `systemd` | Realtek netlink listener: WAN IP changes, PPPoE offload into RG | dropped: router mode |
| `boa`, `udhcpd`, `dnsmasq`, `spppd`, `inetd`/`telnetd` | web UI, DHCP, DNS, PPP, telnet | dropped |
| kernel threads `watchdog`, `sfp_main`, `led_swBlink`, `RG_CB_WQ` | watchdog kick, SFP DDM emulation, LEDs, RG callbacks | kept |
