# Stick tests

## Verify on a stick

Each assumption, and the read-only command that settles it. Run them over SSH
on the current firmware (stock bank where noted). The RTDRV layouts have their
own step-by-step procedure in [Testing on a stick](#testing-on-a-stick).

| Assumption | Command |
|---|---|
| The watchdog runs from a kernel thread once `watchdog_flag=1`, with nothing to feed from userland; whether it is kicked while the flag is 0 ([Trial guard and watchdog](#trial-guard-and-watchdog)) | `cat /proc/watchdog/watchdog_flag /proc/watchdog/kick_wdg_time /proc/watchdog/wdg_timeout; ps \| grep -i wdg` |
| How much RAM the dropped daemons really use | `for p in $(pidof configd systemd boa udhcpd dnsmasq spppd sfpapp pondetect inetd omci_app); do grep -E 'Name\|VmRSS\|VmData' /proc/$p/status; done` |
| Squashfs block cache share of the slab (1 MiB SSH image vs 256 KiB stock) | `grep -E 'MemFree\|Slab\|SUnreclaim' /proc/meminfo; cat /proc/slabinfo` on each bank |
| RTDRV sockopt layouts ([rtdrv.md](rtdrv.md)) | `odi probe`, step by step in [Testing on a stick](#testing-on-a-stick) |
| `odi init`'s RG init and LAN interfaces match stock's ([RG init](ymod-management.md#rg-init-and-the-lan-interface)) | the `rtk_rg_initParam_get` and `rtk_rg_intfInfo_find` blocks of `odi probe` on yMod against the stock values in [Testing on a stick](#testing-on-a-stick) |
| Which trap action delivers the frames to Linux (4, trap to the protocol stack, or 2) ([RG init](ymod-management.md#rg-init-and-the-lan-interface)). The stick staying reachable in bridge mode on a Calix line is verified (action 4); which action is what delivers them has not been observed directly | a debug image with `odi-debug/trap-action` at `4`, then `2`, then `off`. Each time, start with the fibre out, ping the stick through the PON coming up, and `odi log \| grep 'management trap'` afterwards |
| eth0.2 back in br0 restores management after OMCI's `delif` ([br0's port](ymod-management.md#br0s-port)) | a fibre trial: `odi log \| grep br0` for the re-add line and its uptime, the ping gap around it, `odi probe`'s `pin br0 port` line |
| RG keeps br0's MAC as a static SVL entry in the FID every VLAN shares, and hands ARP for the stick to the stack ([What RG does for management](ymod-management.md#rg-init-and-the-lan-interface)) | `odi probe`'s `l2 br0 vid <v> fid <f>: port=3 flags=0x4` lines for 4009 and the LAN PVID after O5 (one FID, the entry on the CPU port, static). LAN management with no static ARP entry on the router, in auto and pvid mode: verified (Calix line). Still open: with `management.vlan`, and in an IPoE setup the router's ARP for its gateway answered over the PON |
| `odi daemon`'s resident size | `grep -E 'VmRSS\|RssAnon' /proc/$(cat /var/run/odi/daemon.pid)/status` |
| Optics: `/proc/lan_sds/dump_mirror` carries live DDM (A2h), so no RTDRV call is needed | `cat /proc/lan_sds/dump_mirror` twice, a minute apart, next to `diag pon get transceiver rx-power` |
| `odi daemon` holding user app 5 stops the kernel's `send to user app (5) fail (-1)` lines | `odi show status`'s `sfp app` line counting up; no such line in `odi log` |
| The boot log's `[RT_ERR] dal_rtl9602c_ponmac.c:1039 _rtl9602c_ponMacGponModeV2_set Error Code: 0x8848` is stock behaviour, not odi's (inferred): `pf_rg`'s platform init calls `rtk_rg_gpon_initial(1)` right after `omci platform attached!`, which sets the PON MAC mode (`dal_rtl9602c_ponmac_mode_set` → `_rtl9602c_ponMacGponModeV2_set` on a chip past rev A, in the SDK); odi sets no PON MAC mode, only reads it. What 0x8848 means is in no source tree in the dumps | a stock boot's kernel log from its start (`cat /proc/kmsg` from the boot hook, before `omci_app` starts): the same line, after `omci platform attached!` |
| BOSA calibration isn't in `/var/config` | `ls /var/config`; the boot log line `rtkbosa: Use general file` (read `/proc/kmsg` after boot) |
| `sfpapp` isn't needed for the host to read DDM (the kernel's `sfp_main` keeps A2h fresh: [DOM to the host](monitoring.md#dom-to-the-host)) | the host's optical readings with `sfpapp` stopped; on the new image, [Testing on a stick](#snmp-traps-and-the-host-link-drop) |
| `rtk_port_adminEnable_set(0, 0)` takes the SFP host link down as the host sees it | [Testing on a stick](#snmp-traps-and-the-host-link-drop) |
| `omci_app` reaches O5 without `rtk_tr142.ko` and with `-m disable` | on a test boot: `diag gpon get onu-state` |
| TX too long and TX mismatch, raised when `omci_app` restarts in O5, are real bursts out of their grant or only a state the driver keeps until the PON is deactivated ([Events](monitoring.md#events)) | `diag gpon get alarm-status` and `diag gpon get rogue-sd-cnt` (are the counts still climbing?) before and after such an apply; the same after a clean boot with that config |
| What `omci_app` runs through `flash` | `flash` replaced by a logging wrapper on a test image, then a full OMCI provisioning |
| `/proc/power_flag` and `port_range_used_by_ps` semantics | `cat /proc/power_flag /proc/rg/port_range_used_by_ps` |
| `/proc/rg` rate-limit knobs | `ls /proc/rg; cat /proc/rg/<name>` for the BC/unknown-DA/unlearned-SA entries |
| Which `/proc/omci/*` entries `read()` returns data from | `for f in /proc/omci/*; do echo "== $f"; cat $f; done` |
| Management works without `/proc/rtl8686gmac/dev_port_mapping` being re-written after `omci_app` (which also writes it) | `cat /proc/rtl8686gmac/dev_port_mapping` after O5 |
| The kernel emulates `lwl`/`lwr`/`swl`/`swr` (`librtk.so`, `busybox` and uClibc use them) | `cat /proc/cpuinfo`; an unaligned-load test binary built without `-fno-expensive-optimizations` |

## Testing on a stick

This is for someone with a stick and no other context. It checks that `odi`'s
RTDRV layouts read the same values as the vendor's `diag`. Nothing here
changes the stick: `odi probe` and `odi show` only call `getsockopt` and read
files. Don't run any other `odi` command, and don't use `show counters
--clear`.

**Before you start.** Read [AGENTS.md](../AGENTS.md) "Talking to the stick":
one SSH session at a time, wrap every call in `timeout`, give `diag` a full
command line. The stick runs the SSH firmware (stock plus dropbear), which
still has `diag` and `nv`. On yMod no stock boot is needed: copy the stock
`bin/diag` (1,933,684 bytes, from the stock rootfs dump) to `/var/tmp`; it
runs from there with the libraries yMod already ships, next to the `odi` in
the image. `diag gpon get serial-number` prints the serial as the vendor ID,
a space, then `0x` and 8 hex digits: mask that form too before sharing
output. Build `odi` for the stick:

```sh
make -C fw/odi CC=mips-linux-muslsf-gcc \
  CFLAGS='-Os -march=mips1 -msoft-float -fno-expensive-optimizations' LDFLAGS=-static
```

Copy it to RAM (nothing is written to flash) and check it runs:

```sh
timeout 30 tools/stick-ssh.sh 'cat > /var/tmp/odi; chmod 755 /var/tmp/odi' < fw/odi/odi
timeout 10 tools/stick-ssh.sh '/var/tmp/odi --version'
```

Expected: `odi dev` (or the version the build stamped). A `Segmentation fault` or `Illegal instruction` means
the binary isn't MIPS-I soft-float static; check the build flags.

**Run the probe** and keep its output:

```sh
timeout 30 tools/stick-ssh.sh '/var/tmp/odi probe' > probe.txt
```

Each block looks like this:

```
rtk_vlan_portPvid_get(port 0)  get opt 12434 len 132: ok
    raw   @0x44=00000001
    diag  diag vlan get pvid port 0
    value pvid=1 (@0x44)
```

The first line is the call, its option number and buffer length, and the
result: `ok`, an errno message (the kernel refused the call) or
`RT_ERR 0x<code>` (the SDK refused it). `raw` lists every nonzero 32-bit word of the returned buffer, by byte
offset. `diag` is the vendor command that reads the same thing. `value` is
what `odi` decodes.

**Check each block**: run its `diag` command, one SSH call each, and compare.

| Probe block | Run | Matches when |
|---|---|---|
| `ponStatus_get` | `diag gpon get onu-state` | `state=N` is the same O-state (5 = O5, operation) |
| `alarmStatus_get` (7 blocks) | `diag gpon get alarm-status` | each `status` is 1 exactly where `diag` shows that alarm raised |
| `serialNumber_get` | `diag gpon get serial-number` | the 12 characters are the stick's GPON serial (don't paste it anywhere public) |
| `ponmac_mode_get`, `linkState_get` | — (`diag` has no command for them) | on a working fibre, `sd=1 sync=1`; with the fibre out, `sd=0`. Both sides are needed: the fibre-out read cuts service, so ask first |
| `transceiver_get` types 3–6 | `diag pon get transceiver voltage` (and `bias-current`, `tx-power`, `rx-power`) | the decoded number agrees with `diag` to the last digit shown, give or take the few LSB the module's word moves between the two reads |
| `transceiver_get` type 2 | `diag pon get transceiver temperature` | **may differ**: below 20 °C and from 50 °C up `diag` prints a made-up value (a band's base plus `rand()`, see [rtdrv.md](rtdrv.md)); check only that `odi`'s value is a plausible 20–70 °C |
| `transceiver_get` types 0, 1 | `diag pon get transceiver vendor-name`, `part-number` | the raw words are the ASCII of the names `diag` prints (`56454e44` = `VEND`) |
| `stat_port_get` (port 0, 2) | `diag mib dump counter port 0` (and `2`) | `ifInOctets` and `ifInUcastPkts` equal `diag`'s, or are a little higher (traffic between the two calls) |
| `portPvid_get` | `diag vlan get pvid port 0` (and `2`) | same PVID |
| `maxPktLenByPort_get` | `diag switch get max-pkt-len port 0` (and `2`) | same length |
| `deviceInfo_get` | `diag debug get version` | `raw` @0x0 is the chip ID `diag` prints (`0x96030002`, RTL9602C). `diag` prints nothing for the rest: `shared meters` is a small nonzero count (tens); 0 or a huge number means the offset is wrong. `learning max` is the L2 table's learning maximum (hundreds to a few thousand) |
| `l2_aging_get` | `diag l2-table get aging-time` | same number (`odi` shows it in 0.1 s) |
| `rg_softwareSourceAddrLearningLimit_get` (port 0) | `diag rg get softwareSourceAddrLearningLimit port_idx 0` | same limit (-1 none) and action (2 drop) |
| `l2_portLimitLearningCnt_get`, `Action_get` | `diag l2-table get limit-learning port 0 count` (and `action`) | same count and action; with no limit the count equals `learning max` |
| `l2_flushLinkDownPortAddrEnable_get` | `diag l2-table get link-down-flush state` | same state |
| `macForceAbilityState_get`, `macForceAbility_get` (port 0) | `diag register get 0x1b4`; `diag register get 0x180`. 2C3 also: `diag port get mac-force port 0` | `state=1` exactly when 0x1b4's word isn't 0 (the set writes `0x00000fff`); with every `host.*` `auto` a 2IY3 running yMod read `state=1 speed=2 duplex=1 link=1` (trial 7), so the stock bring-up forces it ([what forces it](rtdrv.md#the-host-port-force-registers)). 0x180's word is the ability bits ([table](rtdrv.md#the-host-port-force-registers)): speed bits 1:0, duplex 2, fiber 3, link 4, rxfc 5, txfc 6, nway 7, so `speed=2 duplex=1 fiber=0 link=1 txfc=0 rxfc=0 nway=0` is `Register 0x180 : 0x00000016`. On a 2C3 the words also match `diag`'s Force, Speed, Duplex, Link, TX_FC, RX_FC, NWAY columns. `diag port get status port 0` reads another call: agreeing proves nothing about these |
| `shareMeter_get`, `shareMeterMode_get`, `shareMeterBucket_get` | `diag meter get entry <N>` | same rate, unit and burst size (`bucket`) for the meter shown |
| `stormControlPortEnable_get`, `MeterIdx_get` | `diag storm-control get <type> port 0` (and `port 2`; type `broadcast`, `multicast`, `unknown-unicast`, `unknown-multicast`) | same enable state and meter index |
| `rg_initParam_get` | `diag rg get init` | the four flags and the three callback pointers (`raw` @0x5c, @0x60, @0x64) are `diag`'s. Stock's values, which `odi init` sets: `igmp_snooping=1 mac_based_tag=1 wan_gpon_mode=1 ivl_multicast=0`, `fwd_vlan cpu=4001 cpu_svlan=4002 proto_block=4000 bind_internet=4005 bind_other=4012` (`diag` doesn't print these), and no nonzero word in `raw` but those and the pointers |
| `rg_intfInfo_find` | `diag rg get intf entry 0` (and `1`, …) | the fields match `diag`'s; past the last interface both give RG error `0x10012`. On stock, index 0 is `ip_version=2`, the `ELAN_MAC_ADDR`, `LAN_IP_ADDR`/`LAN_SUBNET`, `ports=0x19 untagged=0x9 vlan=4009 pri=-1 mtu=1500`; on `odi` with the same address the same, except the IPv6 words at @0x38..@0x48 of `raw` (0 on `odi`). With `management.vlan` or `extra_addresses`, one block per address as in [RG init](ymod-management.md#rg-init-and-the-lan-interface). A WAN interface (`is_wan` @0x20 set; stock with a WAN connection) shows as `is a WAN interface` with its type and MAC, not as a LAN one |
| U-Boot environment | `nv getenv sw_active`; `nv getenv sw_commit` | the same two values `odi` printed |

**What a mismatch means.** Write down the block, its `raw` line and `diag`'s
output, and report them; don't try to fix it on the stick.

- A `value` that is wrong while the number `diag` shows appears in `raw` at
  another offset: the layout offset is wrong. The `raw` line gives the right
  one.
- `Invalid argument`, `Bad address` or `Operation not supported` on the
  first line: the option number or the buffer length is wrong for this
  kernel.
- `RT_ERR 0x...`: the call reached the SDK but the arguments (port, type, index)
  were rejected; report it with the arguments in the first line.
- Every block `Operation not permitted`: `odi` isn't running as root, or this kernel has
  no RTDRV handler.
- U-Boot environment `not found` or `no CRC match`: the environment partition
  layout differs; `nv getenv` stays the reference.

Then run `odi probe -v`, which prints every word, and `odi show`, `odi show
pon`, `odi show optics` and `odi show counters lan`, and check that they agree
with the probe. When everything matches, the calls can be marked
`verified = 1` in `fw/odi/src/rtdrv.c` and the `[unverified]` tags go away.
Delete `/var/tmp/odi` when done (or reboot: `/var/tmp` is RAM).

### MAC table

RG learns, ages and flushes the LAN port's MACs in software, so `odi`
only sets RG's limit. What only a stick shows:

1. **The RG calls**: `odi probe`'s `rg_softwareSourceAddrLearningLimit_get`
   against `diag rg get softwareSourceAddrLearningLimit port_idx 0`, before
   and after `odi set switch.learning_limit 4; odi config apply --confirm 5m`.
   Then from a fifth host MAC no frames pass.
2. **What the live OLT sends**: after the OLT provisions the MAC bridge, read
   the `mac table` line of `odi show status`; with
   `switch.enforce_mac_table = true` and a limit set, check that `odi daemon`
   logs the re-assert within 10 s when the OLT's depth replaces it.
3. **Ageing**: whether `/proc/rg/l2_timeout` exists and sets RG's MAC idle
   time (no stock userland call does).

### OMCI options

On the custom firmware, with the PON in O5. Each step applies at a reboot,
which drops the PON session: ask the owner first.

1. `odi show omci` lists the feature options, the `omci_mib.cfg` line count
   and the flash answers; `flash all` prints the same `PORT_REMAPPING`,
   `OMCI_WAN_QOS_QUEUE_NUM`, `OMCI_FAKE_OK` and `HW_CWMP_MANUFACTURER`.
2. `cat /var/config/omci_custom_opt.conf`: the two stock lines
   (`0 00000080 3`, `3 00100000 c`). After `omci_app` starts, `lsmod`
   shows `me_00100000` loaded, as on stock.
3. `odi set omci.mib_cfg '! 277 65280 0x01 0x0ccc 0x0ccc 0x0000 0x0000
   0x8000000f 0x8000 0x01 0x0000 0x00000000 0x0000 0x0000 0x0 0x00ff 0x09
   0x00'` (the first line of the stock file), `odi config apply`: the
   line is at the end of `/var/config/omci_mib.cfg`; after a reboot the PON
   reaches O5
   and the kernel log has no `fail to parse mib cfg`. `odi unset
   omci.mib_cfg` and apply again.
4. **`omci.fake_ok` is unverified**: with the OMCI log on (`omci.log =
   "parsed"`), compare a provisioning with `fake_ok = 1` and `0` and report
   which requests are answered differently.

### Host port speed, duplex and flow control

These **change** the host link: `rtk_port_macForceAbility_set` and
`macForceAbilityState_set` are unverified (layout from both sticks'
`librtk.so`, field order from the 2C3's `diag`). Ask the owner first, and
always under `--confirm`, so a host that loses the link gets the old setting
back at the deadline.

1. Check the gets first (the `macForce` rows of the probe table above).
2. On a host port that can be set to 1000 full with auto-negotiation off:
   ```sh
   odi set host.speed 1000
   odi set host.flow_control off
   odi config apply --confirm 5m
   ```
   Expected: `odi show status` says `host port   forced 1000 Mb/s full
   duplex, pause tx off rx off, link up`; the host still links and SSH works;
   `odi show counters lan` shows no new `dot3InPauseFrames`. Then `odi config
   confirm`, or let it lapse.
3. `odi unset host.speed; odi unset host.flow_control; odi config apply
   --confirm 5m`: `host port auto: as the boot left it (forced)` (the state
   in `/var/run/odi/host-force`), and `odi show status` and the link as
   before step 2.

Report the `odi show status` lines, the host's view of the link (speed,
duplex, pause), and any step that lost the link.

### Host SerDes modes (SerDes trial)

This one **changes** the stick: it tries `LAN_SDS_MODE` values with an
automatic return to the working mode. The two sticks differ, so each has its
own table and confidence in
[odi-coverage.md](odi-coverage.md#serdes-modes-lan_sds_mode); report results
per stick. Ask the owner first: a mode the host can't link with cuts off
management until the revert.

2.5G has never been run on real hardware: do 4, 5 and 6 only with a 2.5G host
cage, and shape the host's upstream to GPON's ~1.24 Gbit/s for the throughput
part.

**You need** a 1G host SFP cage, the stick running the custom firmware, and
SSH working on the current mode (note it: `odi config show | grep sds_mode`,
`cat /proc/lan_sds/lan_sds_cfg`).

**Which values, in order:**

- `auto` (the default) from a cold boot. Report every `host SerDes` line
  (`odi log`; in the debug image `boot-<n>.log` too) and the `host serdes`
  line of `odi show status`. Times count from `odi init`'s write; the link
  itself takes a few seconds more:

  | Host | Nothing kept (`rm /var/config/odi.sds`) | Next boot |
  |---|---|---|
  | 1G, auto-negotiation off | 7, after 68 to 72 s | 7, after 5 to 7 s |
  | 1G, auto-negotiation on | 1, after 5 to 7 s | the same |
  | 2.5G | 6 at once, else 4 after 47 to 50 s | that mode at once |

  Leave each linked for 3 minutes: `linked for 180 s: kept for the next boot`.
- Swap the host's setting without a reboot, both ways: auto-negotiation off to
  on (kept 7), and on to off (kept 1). The search has to leave the kept mode
  by itself. After off to on, 7 may log SerDes status `0x00000111` with 0
  frames; note it.
- A host that sends nothing (port up, no address, no LLDP): the log says
  `staying in ... for 300 s`, and the first frame makes the link.
- A 2.5G host: also note the SerDes status and the frame count in the log. A
  status other than `0x00000111` with frames counted means the search needs
  another link check for 2.5G.
- After a search that passed 4 or 6 and linked in 1 or 3: `odi show status`
  says `host port   not forced`, and throughput is full 1G.
- `sgmii-phy` at the host's 1G settings, auto-negotiation on and off;
  `hisgmii-phy`, `hisgmii-mac` and `2500base-x` with a 2.5G host.

**Each try:**

1. Arm the trial with a deadline long enough to reboot and retry the host
   (here for 2):
   ```sh
   odi set host.sds_mode sgmii-phy
   odi config apply --confirm 15m
   reboot
   ```
   Reboot before the deadline: an armed reboot-class trial that expires
   before the reboot just restores the startup config.
2. Set the host port as listed above. The trial boot gets the full 15
   minutes again.
3. Within them, check from the host: link up, at what speed, SSH works; then
   on the stick `cat /proc/lan_sds/lan_sds_cfg`, `odi show status`, and any
   kernel message logged after the mode write (`odi log`). Write down the value, the host
   settings (auto-negotiation on or off) and the messages.
4. Then either `odi config confirm` to keep it, or let it lapse. With no link,
   do nothing: at the deadline `odi` restores the old `odi.toml` and reboots.
   A power cycle during the trial reverts at once. Set the host port back to
   its old settings to get management back.

What to report per stick and value: link yes/no and speed at each host
setting, any kernel message naming the mode, and whether traffic flows
(`odi show counters lan` moving).

On a stick still on stock or SSH firmware (the 2C3 today), the same trial is
`flash set LAN_SDS_MODE <value>`, `mib commit` and the `sds_confirm` one-shot
from `stick/rc.local`. Stock `boa` also steps through modes 1, 3, 4 and 7 on
its own every 21 s without a host link, so a value the host can't use
doesn't stay (it never returns to 2, 5 or 6 itself): judge each value within
those 21 s.

### Trial guard and watchdog

This part needs the new firmware on one bank and a working firmware on the
other, and it **reboots the stick** (each reboot returns to the committed
bank, which is the point). Do it with the stick somewhere a lost link doesn't
matter. Wrap every call in `timeout` as above.

**1. What the watchdog does while `watchdog_flag` is 0.** Not known: no
kernel image of this firmware has been read, and the only evidence is the
running `watchdog` kernel thread and stock `rc34` setting the flag to 1
late in boot. The trial guard sets the flag last, after it is armed, so that
a hang before then is the hardware watchdog's, which only holds if a flag of
0 means the thread does not kick. On the **committed** bank (where U-Boot
has not run `en_wdt`), record:

```sh
timeout 10 tools/stick-ssh.sh 'for f in /proc/watchdog/*; do echo "== $f"; cat $f; done'
```

Then arm a trial of the same firmware (`odi system firmware install` with
the current image, or `nv.real setenv sw_tryactive <other bank>`), reboot,
and on the trial boot record the same files, then:

```sh
timeout 10 tools/stick-ssh.sh 'echo 0 > /proc/watchdog/watchdog_flag'
```

and time how long the stick stays reachable (ping it). Report the files
from both boots and the result:

| Result | Means |
|---|---|
| it resets after about `wdg_timeout` and comes back on the committed bank | a flag of 0 stops the kick: hangs before `odi init`'s last step are covered by the hardware watchdog on a trial boot |
| it keeps running | the thread kicks regardless of the flag: only kernel hangs are the watchdog's, and the trial guard is the only cover for userland. The guard still works; [ymod-boot.md](ymod-boot.md#new-boot-sequence) step 13 gets corrected |

**2. The guard on a healthy trial.** Install a new image with
`odi system firmware install`, reboot into the trial, and within the
timeout:

```sh
timeout 10 tools/stick-ssh.sh 'odi system firmware status; cat /var/run/odi/trial-guard'
```

Expected: `trial       yes`, then `guard       armed` with every health
item `ok` except possibly `omci_app`, `host link` and `host unicast` in the
first seconds (the host link can take up to one pass of the SerDes search;
`host unicast` turns `ok` with the first frame to `br0`, and the SSH
command itself is one), and soon after
`guard       stood down: the boot was healthy`. Then
`odi system firmware install --commit` prints `committed` (and `trial guard
stopped` if it was still armed), and `status` shows `trial       no`.

**3. The guard on a broken trial.** This needs a test image whose userland
is broken on purpose: the same build with the `odi daemon` line left out of
`/etc/inittab` (ask whoever builds images; never use it outside this test).
Install it with `odi system firmware install`, reboot into the trial, and
as soon as SSH answers:

```sh
timeout 10 tools/stick-ssh.sh 'odi system firmware status'
```

Expected: `guard       armed: reboots in N s`, with `daemon missing` in the
health line and every other item `ok` (`host link ok`: with no `odi daemon`
there is no SerDes search, so this needs a host that links in the boot's
mode, 0 with `auto`; if it does not, the line also says `host link down`
and the reason below ends with `no host link (...)`). About 180 s after the trial's
`odi init` started, the stick reboots by itself and comes back on the
committed bank (`cat /proc/cmdline` shows the committed `root=31:<N>`, and
`odi system firmware status` shows `trial       no`). With the console
wired, the reboot is preceded by `odi: trial guard: not healthy after 180 s:
odi daemon not running; rebooting to the committed bank (trial bank N)`.
Report the time from power-on to that reboot.

**4. `odi init` failing on a trial.** Not something to provoke on purpose
(it means a broken config partition or image); the host tests cover it. If
it happens, the stick reboots within 5 s of `odi init`'s last line and the
console shows `odi: trial guard: odi init finished with 1 failure: <step>; rebooting to the
committed bank (trial bank N)`.

### Logging, NTP and DNS

Needs the new firmware booted and a host on the management network that can
receive syslog (Grafana Alloy, rsyslog, or `nc -ul 5514` for a quick look).
None of it reboots the stick except check 6. Wrap calls in `timeout` as
above. In the commands, `192.0.2.10` stands for that host and `ntp.example`
for an NTP server the stick can reach: put in your own.

Settled from the binaries (the 2IY3 V1.1.4 and 2C3 V1.0 rootfs dumps, and
the busybox source the image builds), so not tested here:

- **`omci_app` writes with stdio**: `fprintf`, `fputs` and `putchar` on
  stdout and stderr, in both builds. Neither it nor the libraries it loads
  (`libomci_*`, `libpr`, `librtk`) imports `syslog`, `setvbuf` or `fcntl`.
  So its fds 1 and 2 keep the `O_NONBLOCK` odi opens the FIFO with: when
  `odi daemon` is down, a full pipe makes its writes fail with `EAGAIN`
  instead of stalling it. uClibc 0.9.30.3, the stick's libc, line-buffers
  stdout only on a tty. On the FIFO, stdout lines therefore arrive in
  bursts, whenever `omci_app` flushes (it imports `fflush`) or its buffer
  fills; stderr lines arrive at once.
- **`omci_app` can log to a file instead**: its `dup2` sits with the
  log-to-file code in `libomci_mib` (`logFileName`, "Open logfile %s
  fail"), which `omcicli` turns on and which is off by default. With it on,
  the output goes to that file and not to the ring.
- **`reboot` and `poweroff` save the clock first.** BusyBox 1.38.0's applets
  signal init. Init then runs the `::shutdown:` lines in order, waiting for
  each, before it sends SIGTERM to anything
  (`run_shutdown_and_kill_processes`, init/init.c). So `odi clock save`
  runs while the config partition is mounted and `odi daemon` is still up,
  then `sync`, then `umount -a -r`.

Only a stick can show these, and why:

- **The `/proc/kmsg` line format** (check 1). The kernel images (k0/k1) are
  not in the dumps, so whether `CONFIG_PRINTK_TIME` adds `[   12.345678]`
  to each line is unknown. `log_parse_kmsg` takes lines with and without
  it (unit-tested), so check 1 only reports which.
- **How often `omci_app` flushes stdout** (check 2). That depends on where
  its code calls `fflush`, which takes a disassembly to find; on a stick
  the timing shows it at once.
- **Kernel time keeping and the network**: `adjtime` slewing and the
  `adjtimex` rate correction on this kernel, real NTP servers and syslog
  collectors (checks 3 to 5), and a JFFS2 write finishing during shutdown (check 6).

**1. The ring.** `odi log -n 30` replaces stock `logread`. Expected: the
kernel's boot lines (`kern.*`, uptime in brackets), `odi init`'s lines
(`daemon.info odi: odi init: ...`), `odi daemon: started`, dropbear's lines
for your login. `dmesg | tail` still shows the kernel's lines. Then

```
timeout 20 odi log -f &
logger -t probe hello
```

shows `user.notice probe: hello` within a second (busybox `logger` sends to
`/dev/log`). `ls -l /var/run/odi/log`:
16384 + 32 bytes. Report anything in `odi log` that looks garbled or cut.

**2. `omci_app` output.** `odi log | grep omci_app` shows what it printed
(registration, MIB, OLT messages) with its pid. Then `ls -l
/proc/$(pidof omci_app)/fd/1`: `pipe:[...]` (the FIFO). Report whether its
lines come one by one or in bursts (buffered stdout, see above) and whether
the PON still reaches O5 as before.

**3. Remote syslog.**

```
odi set log.targets 192.0.2.10:5514
odi config apply
logger -t probe to-the-collector
```

On the host the line arrives as `<13>1 2026-... <hostname> probe <pid> - -
to-the-collector`, or with `-` as the time and `[timeQuality ...]` before
NTP synced. A collector that parses RFC 5424 shows hostname, app and pid in
their own fields. `odi set log.format rfc3164` and apply: `<13>Dec 16
10:00:00 <hostname> probe[<pid>]: ...`. Report the collector's view of one
line of each. Pull the stick's fibre and plug it back: two `gpon` lines with
`[gpon@1187710599 state="O1" prev="O5"]` and back.

**4. NTP.**

```
odi set ntp.servers ntp.example
odi config apply
sleep 10; odi show time
```

Expected: `state synced`, the server with its address, `offset ... s,
stepped`, `last sync` a few seconds ago, and `date -u` right to the second.
`odi log | grep ntp` has `first sync: clock stepped by ...`. Leave it for an
hour and run `odi show time` again: `rate` no longer `0.0 ppm`. From the
sync after that on, the offset is small and `slewed`, the
next sync in under 30 min. Report both outputs. Then set
`ntp.servers 192.0.2.99` (no NTP server there) and apply: within a few
minutes `error no reply (N failed rounds)` and the retry interval growing;
the clock keeps its time.

**5. DNS.** `odi show dns` lists `management.dns`, or the gateway. `odi show
dns ntp.example`: an address within 3 s (`nx.invalid`: `nx.invalid: no such name`, exit 1).
`cat /etc/resolv.conf` lists the same resolvers, and `nslookup ntp.example`
works. With a host name in `log.targets` the line in check 3 still arrives.

**6. Fake-hwclock.** After check 4 the clock is synced. Run `reboot` (busybox
reboot runs `odi clock save` at shutdown) and after the boot:

```
cat /var/config/odi.clock; date -u; odi show time; odi log | head -20
```

Expected: `odi.clock` holds the time of the reboot in seconds (and the
learned `rate`), `date -u` is that time plus the boot (not 1970), `odi show time` says
`restored, not synced` until NTP answers, `odi init: clock restored to ...`
is among the first lines, and lines from before the sync are marked `~` in
`odi log` and carry `-` as the time at the collector. Then power-cycle the
stick (no orderly shutdown): the clock comes back to the last save (the
reboot, or the daily save), which is older; NTP corrects it.

### SNMP, traps and the host link drop

This needs the new firmware running, a machine on the management network
with net-snmp (`snmpwalk`, `snmptrapd`; the router itself, or a PC behind
it), and for step 4 a moment where losing the internet connection is fine
(ask the user first). `10.0.2.1` is the stick's management address and
`10.0.2.2` the machine with net-snmp below; use your own. Copy
[`fw/odi/mib/YMOD-MIB.txt`](../fw/odi/mib/YMOD-MIB.txt) to that machine.

**1. Enable the agent** (community and receiver are examples):

```sh
timeout 10 tools/stick-ssh.sh 'odi set snmp.enable true; odi set snmp.community s3cret;
  odi set snmp.trap_receivers 10.0.2.2; odi set snmp.rx_power_low -28; odi config apply'
```

On `10.0.2.2`, start a trap receiver (it prints every trap):

```sh
printf 'disableAuthorization yes\n' > trapd.conf
snmptrapd -f -Lo -C -c trapd.conf -M +. -m +YMOD-MIB udp:162
```

**2. Walk it:**

```sh
snmpwalk -v2c -c s3cret -M +. -m +YMOD-MIB 10.0.2.1 .1.3.6.1
```

Expected: about 41 lines, `SNMPv2-MIB::sysDescr.0 = STRING: DFP-34X-2IY3
GPON ONU stick, ...`, `YMOD-MIB::ymodGponState.0 = INTEGER: o5Operation(5)`,
every alarm `false(2)`, and the optics close to `odi show optics` (RX power
in 0.01 dBm: `-2000` is -20.00 dBm). Compare `ymodGponState`,
`ymodGponAlarm*` and `ymodOptics*` with `odi show pon` and `odi show optics`
(they come from the same calls, so a mismatch is a bug, not a layout
problem). `snmpbulkwalk` with the same arguments must print the same
objects. A wrong community (`-c x`) gets `Timeout`.

**3. DOM to the host.** On the host (a MikroTik: `/interface ethernet
monitor sfp1`; Linux: `ethtool -m <ifname>`), read the stick's optical
readings twice, a minute apart, with the fibre in. Expected: RX and TX power
present and close to `ymodOpticsRxPower`/`ymodOpticsTxPower`, and the values
move a little between reads (they are live). On the new image `sfpapp` is
not running (`/proc/lan_sds/sfp_app` is 1, as stock), so this shows the
kernel keeps A2h fresh by itself. If the host shows nothing or values that
never change, report `cat /proc/lan_sds/sfp_app; cat /proc/lan_sds/dump_mirror`
next to the host's output.

**4. Pull the fibre** for about 30 seconds, then put it back. Expected on
the trap receiver, within a second or two of pulling it: `ymodGponDown`
(`ymodGponState` not `o5Operation`), `ymodAlarmRaised` with `ymodEventAlarm =
los(1)` (perhaps `lof` too) and `ymodRxPowerLow`; after putting it back and
ranging: `ymodAlarmCleared`, `ymodRxPowerNormal`, `ymodGponUp`. On the stick,
`timeout 120 odi log -f` shows the same events as lines like
`GPON down: the ONU is in O1, not O5` with `[gponDown@1187710599 state="1"
since="0"]` (they go to the log ring, not the kernel log; don't read
`/proc/kmsg` on this firmware: `odi daemon` reads it, and a second reader
takes lines from it).
Report what arrived and how many seconds after the pull.

**5. The host link drop.** Only with someone at the router, and the user's
OK: this cuts the internet connection and management for as long as the
fibre is out.

```sh
timeout 10 tools/stick-ssh.sh 'odi set pon.link_drop.enable true; odi config apply'
```

Pull the fibre. Expected: `ymodHostLinkDown` on the trap receiver, and about
10 s after the pull the **host's** SFP port goes link-down (the router shows
the port down, not only without traffic). Put the fibre back: once the ONU
is in O5 (and at least 30 s after the drop) the link comes up again and
`ymodHostLinkRestored` arrives about 5 s later. Report whether the host saw
the link go down, and how long each step took. If the host's port stays up
with no traffic, `rtk_port_adminEnable_set` doesn't drop the SerDes on this
chip: turn the feature off again (`odi set pon.link_drop.enable false; odi
config apply`) and report it. A power cycle with the fibre out always gives
the link back (the drop needs O5 first).

**6. A receiver by name.** Use a name your resolver answers for the
machine running `snmptrapd` (`nms.lan` here), plus one that does not exist:

```sh
timeout 20 tools/stick-ssh.sh 'odi set snmp.trap_receivers nms.lan nx.invalid;
  odi config apply; sleep 5; odi log -n 20'
```

Expected: one `trapReceiver` warning, `trap receiver nx.invalid does not
resolve (no such name)`, and none for `nms.lan`. Briefly pull the fibre:
`ymodGponDown` reaches `snmptrapd` as in step 4. Report the log lines and
whether the trap arrived. Set the receiver back to its address afterwards.

### PON stall recovery and /metrics

**/metrics.** On the stick:

```sh
timeout 10 tools/stick-ssh.sh 'odi set metrics.enable true; odi config apply'
```

From the management machine: `curl -s http://10.0.2.1:9100/metrics`.
Expected: `ymod_gpon_state 5`, every `ymod_gpon_alarm` 0, and the optics
matching `odi show optics` in base units (RX power in dBm, bias in
amperes). `curl -s -o /dev/null -w '%{http_code}' -X POST
http://10.0.2.1:9100/metrics` prints 405. Report the scrape and
`grep VmRSS /proc/$(cat /var/run/odi/daemon.pid)/status` before and after
enabling it. Resource use: `ymod_memory_free_bytes`,
`ymod_memory_slab_unreclaimable_bytes` and
`ymod_process_resident_memory_bytes` must match `MemFree`, `SUnreclaim` and
`VmRSS` on the stick (`grep -E 'MemFree|SUnreclaim' /proc/meminfo; grep VmRSS
/proc/$(pidof omci_app)/status`) but for what moved between the two reads,
and `snmpwalk ... YMOD-MIB::ymodResources` must give the same.

**PON stall recovery.** A stuck O2..O4 can't be made on demand (it needs
an OLT that won't finish ranging), so this checks what can be checked.
It is off by default; turn it on with `odi set pon.recovery.enable true;
odi config apply`. `odi show pon` must then show `recovery    idle; 0
actions since odi daemon started` in O5. If a stick is ever seen stuck in O2..O4 for minutes,
don't power-cycle it: wait for `pon.recovery.stall` (300 s), then report
`odi show pon` and the `ponRecovery` lines of `odi log`; whether the
ONU reached O5 after the `omci_app` restart, after the PON reset, or not
at all is the evidence for the unverified PON reset.

### Extra management addresses

Needs the new firmware and SSH on the management address, from a host in
the router's LAN (with an address free there, e.g. `<router-lan>.250/24`).

**1. Set.** `odi set management.extra_addresses <router-lan>.250/24; odi
config apply --confirm 5m`. Expected: `ip addr show br0` lists the address
with the label `br0:0`. Then `odi config confirm`, `odi config save`
and reboot: RG learns the address at boot only ([RG
init](ymod-management.md#rg-init-and-the-lan-interface)). Expected after the reboot: `odi
probe` shows an `rtk_rg_intfInfo_find` block for it, and the router's LAN
reaches it (`ping`, SSH to it). Whether it already answers before the
reboot is worth noting.

**2. Roll back.** `odi unset management.extra_addresses; odi config apply
--confirm 2m`, then do not confirm. Expected: the address is gone at once,
then back on `br0:0` after the rollback, and no other address on `br0`
changed.

**3. Management VLAN.** With `management.vlan` set, repeat step 1. Expected:
the extra address stays on the untagged `br0:0` while the main address is
on `br0.<vid>`.

### Safe mode and backup

Needs the new firmware and the console or SSH on the default address; the
safe-mode part reboots the stick three times.

**1. Backup.** `odi system backup /var/tmp/b; head -3 /var/tmp/b; tail -1
/var/tmp/b; ls -l /var/tmp/b`: `odi-backup 1`, a `created` line, `file
odi.toml ...`, an `end` line, mode `-rw-------`. Copy it off the stick
(`ssh root@stick odi system backup > stick.odibk`) and keep it.

**2. Restore.** `odi set log.level err; odi config apply; odi system
restore --force /var/tmp/b`: `odi.toml replaced`, `log.level` back,
`saved to /var/config/odi.toml`. `rm /var/tmp/b`.

**3. Safe mode.** With the console attached, power-cycle the stick three
times, each within a minute of power-on (before the daemon has run 120 s).
`cat /var/config/odi.boots` before each: 1, 2, 3. The fourth boot prints
`SAFE MODE: 3 boots in a row were not healthy` on the console; then
`odi show system` says SAFE MODE, `pidof omci_app` prints nothing, SSH
works on 192.168.1.1 with the baked key, and a trap receiver or syslog
server set up in `odi.toml` gets `ymodSafeMode`. Then `odi system safe-mode
off; reboot`: a normal boot, the PON back in O5. Report each step.
