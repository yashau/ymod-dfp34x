# DFP-34X-2IY3

The 2IY3 is the DFP-34X variant currently sold, labelled `XPON ONU STICK`,
`1.25/2.5G`. It runs a newer home-gateway style firmware than the 2C3 the rest
of this guide was written on, ships in **router** mode and has **no SSH
server**. This page covers the 2IY3 on its stock firmware (the stock base
yMod is built on): what differs and how to set it up. Everything else in
[stock-firmware.md](stock-firmware.md) applies. To replace the firmware with
yMod, see the [README](../README.md).

| | |
|---|---|
| Label | `DFP-34X-2IY3`, serial `XPONxxxxxxxx` |
| SoC | Realtek RLX core, kernel reports `system type: RTL8672` |
| Firmware | bank 1 `V1.1.4-250620` (running, committed), bank 0 `V1.1.8-240408` |
| Kernel / userland | Linux 2.6.30.9, BusyBox 1.12.4, uClibc 0.9.30.3 |
| Flash | same layout as the 2C3 ([firmware-mod.md](firmware-mod.md)): 240K config, 2 × (1328K kernel + 2512K rootfs) |
| Host interface | `LAN_SDS_MODE=3` (SGMII) by default, and stock `boa` searches 1, 3, 4, 7 until the host links ([odi-coverage.md](odi-coverage.md#serdes-modes-lan_sds_mode)); links at 1G in a MikroTik CCR SFP cage with auto-negotiation left on |

## Defaults

- Management IP `192.168.1.1/24`, web UI on port 80, `admin` / `admin`.
- Telnet on port 23 (same login). **No SSH**: the `V1.1.4` image has no
  dropbear; the `V1.1.8` image in bank 0 has dropbear 0.48 with only
  `ssh-rsa`/DSS, SHA-1 and password login.
- `DEVICE_TYPE=1` (router). It must be changed to bridge, see below.
- **Fiber Reset is enabled**: unplugging and replugging the fibre 5–6 times in
  30 seconds restores factory settings (except the LOID, its password and the
  PLOAM password).
- A DHCP server runs on the LAN side; harmless on a link to a router.

Give the router an address in the stick's subnet on the port facing it, and
masquerade towards it so other hosts can reach the stick ([mikrotik.md](mikrotik.md)).

## Telnet: one session, and it sticks

telnetd allows a single session. A connection closed without logging in cleanly
(a port scan, a TCP probe, a script that gives up) holds the slot: every new
connection is accepted and immediately closed until the stick reboots.

Don't probe port 23, and drive the stick through one long-lived session:
[tools/stick-telnet-bridge.py](../tools/stick-telnet-bridge.py) logs in once and
runs commands through it; [tools/stick-nc.py](../tools/stick-nc.py) moves files
with netcat over it (partition dumps, uploads).

```sh
export STICK=10.0.2.1 STICK_ASKPASS=~/.ssh/stick-askpass.sh   # prints the password
python tools/stick-telnet-bridge.py serve &
python tools/stick-telnet-bridge.py run 'cat /proc/cmdline'
python tools/stick-telnet-bridge.py quit
```

After a Fiber Reset or a web-UI factory reset the bridge's session can be reset
on its first command, which then blocks telnet until a reboot. In that state use
[tools/stick-telnet-oneshot.py](../tools/stick-telnet-oneshot.py) instead: it
logs in, runs one command and logs out cleanly each time, and uploads files to
`/var/tmp` with netcat and an MD5 check. Don't log in while the stick is still
booting: wait for ping, then about a minute more.

```sh
python tools/stick-telnet-oneshot.py run 'flash get DEVICE_TYPE'
python tools/stick-telnet-oneshot.py push rootfs-mod.bin tools/flash-inactive-bank.sh
```

The shell is root. `flash` lives in `/etc/scripts` (`mib` is in `/bin`), which
is on the telnet shell's `PATH` (BusyBox's default) but not on an SSH login's
on the [SSH firmware](ssh-firmware.md): use `export PATH=$PATH:/etc/scripts`.

## Setup

All of it is `flash set` from the shell, then `mib commit`, a few seconds'
wait and a reboot. Values are placeholders; take them from the ONT label.

```sh
# identity (see stock-firmware.md)
flash set GPON_SN HWTCxxxxxxxx
flash set PON_VENDOR_ID HWTC
flash set HW_SERIAL_NO 48575443xxxxxxxx
flash set HW_CWMP_PRODUCTCLASS <ONT model>
flash set GPON_ONU_MODEL <ONT model>
flash set OUI <first 6 hex digits of the ONT's MAC>

flash set OMCI_OLT_MODE 1        # Huawei OLT, see huawei.md
flash set DEVICE_TYPE 0          # bridge: required

flash set VLAN_CFG_TYPE 1        # manual VLAN, PVID mode (Huawei; no effect on Calix)
flash set VLAN_MANU_MODE 1
flash set VLAN_MANU_TAG_VID <service vid>
flash set VLAN_MANU_TAG_PRI 0

flash set LAN_IP_ADDR <management ip>   # takes effect at the reboot
mib commit
```

Then web UI → GPON Settings → *Fiber Reset: Disable*, Apply. Applying that
form restarts OMCI, which drops a running WAN session without notice; do it
before bringing the WAN up, or the BNG may refuse new sessions until the stale
one times out.

The router runs its WAN client untagged on the SFP port. The stick answers on
its management IP untagged as well.

For a Calix AXOS OLT, see
[calix-axos.md](calix-axos.md#dfp-34x-2iy3).

### Why bridge mode

`DEVICE_TYPE` is passed to `omci_app` as `-t bridge|router|hybrid`. In router
mode the OLT's service is handed to the stick's own WAN interfaces (`nas0_0`,
a bridged WAN profile on VLAN 41 out of the box) and no hardware path from the
SFP side to the PON is built. The stick reaches O5, the OLT provisions its GEM
ports and VLAN filters, and nothing passes: `diag gpon show counter flow <n>`
stays at zero. In bridge mode OMCI programs the switch directly, as on the 2C3.

### Why PVID and not transparent

In manual transparent mode this firmware is asymmetric: frames the router tags
with the service VLAN go upstream tagged, but the switch strips the tag on the
way down (`diag vlan get vlan-table vid <vid>`: the LAN port is an untagged
member). A WAN client on a VLAN interface never sees the replies. PVID mode
tags upstream and untags downstream, so the router stays untagged both ways.

Neither the ONT's software nor hardware version strings were needed on a
Huawei OLT; identity, OUI and product class were enough.

## Adding key-only SSH

[ssh-firmware.md](ssh-firmware.md) builds a static dropbear for this CPU and
adds it to the stick's own rootfs together with the repo's boot hook, then
flashes it with the usual try-boot and commit.

## SNMP

The firmware has an SNMP settings page (`snmp.asp`) but no SNMP agent. A
MikroTik host reads the stick's optical diagnostics (temperature, TX/RX power)
over the SFP bus and exposes them through its own SNMP.

## How the stock firmware boots

BusyBox `init` runs `/etc/init.d/rcS`, which runs `rc0`…`rc63` in order. Its
default `PATH` is `/sbin:/usr/sbin:/bin:/usr/bin:/etc/scripts`, which is how
every program finds the `flash` script. Then `inittab` respawns `login` on
`ttyS0`, `inetd` (telnet) and `/bin/systemd`.

1. **rc2**: mount `proc`, `ramfs` on `/var`, `sysfs`, `tmpfs` on `/dev`;
   `mdev -s`; create `/var/{tmp,log,run,lock,ppp,config,udhcpd,udhcpc,mnt,ct}`;
   `mnt_cfgfs.sh` mounts the `config` MTD (JFFS2) on `/var/config` and
   **erases and reformats it if the mount fails**; `lo` up; `nas0` up.
2. **rc3**:
   - `reset_default.sh`: if `rst2dfl=1` is on the kernel command line, delete
     `lastgood.xml`.
   - `configd &`: owns the settings in SysV shared memory and a message queue.
     `libmib` (`mib_get`/`mib_set`) and `xmlconfig` talk to it; nothing in
     `libmib` works without it.
   - `config_xmlconfig.sh -b`: waits for configd, loads program defaults, then
     `lastgood_hs.xml` (hardware settings: identity, MAC, `MAC_KEY`,
     `LAN_SDS_MODE`) and `lastgood.xml` (everything else), falling back to the
     `_bak` copies, the factory `lastgood_mp_hs2.xml` and `config_default*.xml`.
   - `chk_swver.sh`: if U-Boot's `sw_version0` and `sw_version1` are both `0`,
     set them to `/etc/version`.
   - `checkomci` → `libmib` `checkOMCI_startup()` → `checkOMCImib(-1)`:
     rewrites `OMCI_SW_VER1/2` from `OMCI_OLT_MODE` (mode 0: the U-Boot
     `sw_version0/1`; modes 1–3: a table, mode 1 = `V1R007C00S001`) and
     commits. `OMCC_VER` and `OMCI_TM_OPT` keep their stored values here
     ([What the OLT mode changes](ymod-omci.md#what-omciolt_mode-changes)).
   - `initRGapi` → `libmib` `Init_rg_api()`: `rtk_rg_initParam_set` (RG = the
     Realtek "Rome Gateway" forwarding engine built into this kernel),
     `echo 1 > /proc/rg/layer2LookupMissFlood2CPU`, `"10000 12000"` into
     `/proc/rg/port_range_used_by_ps`, `echo 1 > /proc/rg/proc_to_pipe`, storm
     control ([ymod-omci.md](ymod-omci.md#the-vendor-mib-store-bypassed)), control-packet ACLs.
   - `rtkbosa.sh`: `rtkbosa -c /var/config/rtkbosa_*k.bin`. None of those files
     exist on the 2IY3, so this does nothing (the optics are calibrated
     elsewhere, see [Verify](ymod-stick-tests.md#verify-on-a-stick)).
   - `insdrv.sh`: `insmod omcidrv.ko`; `/proc/rg` exists, so `pf_rg.ko` and
     `gpon_pppoe_adv.ko` (not in the image: the insmod fails); with
     `DUAL_MGMT_MODE=1` also `rtk_tr142.ko` (TR-069 over OMCI).
   - `runsdk.sh`: `runomci.sh` (below), `pondetect 1 <sn> <0|1> &`, and
     `insmod rldp_drv.ko`, which is not in the image either.
   - `runlansds.sh`: `LAN_SDS_MODE` into `/proc/lan_sds/lan_sds_cfg`,
     `echo 1 > /proc/lan_sds/sfp_app`, `sfpapp &`.
3. **runomci.sh**: copies `/etc/omci_custom_opt.conf` and `/etc/omci_mib.cfg`
   to `/var/config` (every boot, unless the copy carries `DEBUG_MODE=1`), then
   starts `omci_app` with everything on its command line:

   ```
   omci_app -s <GPON_SN> -f <log format> <mask> -m <dual mgmt> -d <debug level>
            -t bridge|router|hybrid [-p <ploam>] [-l <loid>] [-w <loid pw>]
            -cb <OMCI_CUSTOM_BDP> -cr <RDP> -cmc <MCAST> -cme <ME>
            -iot_vt <0|1> -iot_vm <mode> -iot_vid <vid> -iot_pri <pri>
            [-slot_veip <n>] -voice_vendor 0 -pon_mac_filter_mc <0|1>
   ```

4. **rc10, rc14**: router sysctls (`ip_forward=1`, IPv6 forwarding, conntrack
   timeouts).
5. **rc32** `startup &` (a thin wrapper over `libmib`): IGMP/MLD snooping,
   DHCP server, then the LAN bridge: `brctl addbr br0`, MAC from
   `ELAN_MAC_ADDR`, `stp off`, `setfd`,
   `setageing`, `brctl addif br0 eth0.2`,
   `echo 0 eth0.2 > /proc/rtl8686gmac/dev_port_mapping`; `Init_rg_api` again;
   `Init_RG_ELan` (`rtk_rg_lanInterface_add` with the LAN IP, mask, MAC, MTU
   1500 and port mask); `ifconfig br0 <ip> netmask <mask> mtu <mtu>`; writes
   `/var/passwd` from `SUPER_NAME`/`USER_NAME`; `startDaemon`, `startPON`
   (PON LED spec: `rtk_pon_led_SpecType_set` with `PON_LED_SPEC`), the
   laser pins, `Init_RG_ELan(1, 1)` (the LAN interface again, CPU port
   untagged), routes, `startWan`, `startRest`; `diag port set
   phy-force-power-down port all state disable`; the WAN-entry RG ACLs
   ([RG init](ymod-management.md#rg-init-and-the-lan-interface)); `0` into `/proc/power_flag`;
   `diag l2-table set lookup-miss port 0|2 ip-mcast action flood-in-vlan`;
   `boa`.
6. **rc34**: `echo 1 > /proc/watchdog/watchdog_flag`. The watchdog is kicked by
   a kernel thread (`watchdog` in `ps`); no userland process feeds it.

Ports on the switch: 0 = LAN (the SFP host side), 2 = PON, 3 = CPU. The CPU
sees port 0 as `eth0.2` once it's mapped through `dev_port_mapping`.

What runs afterwards and what each one is for:

| Process | Does | Bridge needs it? |
|---|---|---|
| `omci_app` | OMCI stack; builds the data path from the OLT's provisioning | yes |
| `configd` | settings store for everything linked to `libmib` | no, see [mib store](ymod-omci.md#the-vendor-mib-store-bypassed) |
| `pondetect` | every 2 s reads the PON link state; resets the SerDes CDR while there is signal without sync; with detection on, rewrites `PON_MODE` and reboots on a GPON/EPON mismatch | the CDR reset only; `odi` takes it over |
| `sfpapp` | registers a packet-redirect hook so the host side can set the LOID, run `flash default cs` or read the LOID auth status in-band; for the last it spawns `omcicli get loidauth \| sed`, which was seen hung on a live stick | no, and it's a remote factory-reset hook |
| `systemd` | Realtek netlink listener: WAN IP changes, OMCI "configuration complete" events, PPPoE offload into RG | no (router mode) |
| `boa`, `udhcpd`, `dnsmasq`, `spppd`, `inetd`/`telnetd` | web UI, DHCP, DNS, PPP, telnet | no |
| kernel threads `watchdog`, `sfp_main`, `led_swBlink`, `RG_CB_WQ` | watchdog kick, SFP DDM emulation, LEDs, RG callbacks | kept, kernel |
