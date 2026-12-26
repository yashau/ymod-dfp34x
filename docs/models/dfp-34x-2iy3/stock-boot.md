# How the stock firmware boots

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
     ([What the OLT mode changes](../../design/omci.md#what-omciolt_mode-changes)).
   - `initRGapi`: `Init_rg_api()`, the RG ("Rome Gateway", the forwarding
     engine in this kernel) init params, storm control and control-packet ACLs
     ([RG init](management.md#rg-init-and-the-lan-interface)).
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

| Process | Does | On yMod |
|---|---|---|
| `omci_app` | OMCI stack; builds the data path from the OLT's provisioning | kept |
| `configd` | settings store for everything linked to `libmib` | [bypassed](../../design/omci.md#the-vendor-mib-store-bypassed) |
| `pondetect` | resets the SerDes CDR while there is signal without sync; can rewrite `PON_MODE` and reboot on a GPON/EPON mismatch | the CDR reset only, in `odi daemon` |
| `sfpapp` | lets the host set the LOID, reset to defaults or read the LOID auth status in-band | dropped: a remote factory-reset hook ([step 6](../../design/boot.md#new-boot-sequence)) |
| `systemd` | Realtek netlink listener: WAN IP changes, PPPoE offload into RG | dropped: router mode |
| `boa`, `udhcpd`, `dnsmasq`, `spppd`, `inetd`/`telnetd` | web UI, DHCP, DNS, PPP, telnet | dropped |
| kernel threads `watchdog`, `sfp_main`, `led_swBlink`, `RG_CB_WQ` | watchdog kick, SFP DDM emulation, LEDs, RG callbacks | kept |
