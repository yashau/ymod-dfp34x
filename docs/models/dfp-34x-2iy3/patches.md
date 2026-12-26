# Patched stock binaries (2IY3)

Seven stock files get a patched copy
([how they are applied and checked](../../design/image.md#patched-stock-binaries)):

| Patch | File | What | When |
|---|---|---|---|
| `ext-vlan-off` | `lib/omci/mib_ExtVlanTagOperCfgData.so` | ME 171 never attached ([The ME 171 attach](#the-vlan-patches)) | pvid mode |
| `rate-limiter-pir` | `lib/omci/mib_Dot1RateLimiter.so` | the OLT's rate limits as max(CIR,PIR), bursts as max(CBS,PBS), or 0x3fff when both are 0; stock reads CIR and CBS alone, so an OLT that sets only PIR gets a 0-kbps meter ([calix-axos.md](../../olts/calix-axos.md#storm-control)) | every mode, not safe mode |
| `libomci-mib` | `lib/libomci_mib.so` | the same for the meters' second writer ([The second rate writer](#patched-stock-binaries-2iy3)), and the pvid downstream untag ([pvid downstream](#the-vlan-patches)) | every mode, not safe mode |
| `pf-rg-untag` | `lib/modules/pf_rg.ko` | the VLAN untag sets written ([The untag sets](#the-vlan-patches)), and the GPON driver's SD and SF changes sent to odi ([SD and SF changes](#sd-and-sf-changes)); each function's section moves to the end of the file and grows for the code | every mode, not safe mode |
| `omci-no-settime` | `bin/omci_app` | the OLT's Synchronize time never sets the clock ([The OLT's time](#patched-stock-binaries-2iy3)) | every mode, not safe mode |
| `olt-no-remote-cmd` | `lib/omci/mib_OnuRemoteDbg.so` | the OLT cannot run a shell command through the ONU Remote Debug ME ([OLT shell hardening](#olt-shell-hardening)) | every mode, not safe mode |
| `olt-no-hsq-flashset` | `lib/omci/mib_hsq_default.so` | the OLT cannot write flash through the HSQ Default ME ([OLT shell hardening](#olt-shell-hardening)) | every mode, not safe mode |

**The second rate writer.** `mib_Dot1RateLimiter.so`'s handler sets nothing
while the bridge has no UNI (port mask 0). When the UNI joins,
`mib_MacBriPortCfgData.so` calls `libomci_mib.so`'s
`omci_update_dot1_rate_limiter_port_mask` (0x28b64), which rewrites every ME
298 row of the bridge with the new mask, and the rates from CIR and CBS
alone, so with only `rate-limiter-pir` a Calix line's meters are 0 kbps
again once the UNI joins. Both patches pass max(CIR,PIR) and max(CBS,PBS). When neither CBS nor PBS is set (Calix),
the burst is 0x3fff instead of 0: `pf_rg` gives the burst to
`rtk_rate_shareMeterBucket_set`, and 0x3fff is the bucket RG gives every
share meter at init (the 2IY3's kernel, 8020b554). The rates stay in
the TrafficDescriptor's bytes/s: `pf_rg`'s `pf_rtl96xx_SetDot1RateLimiter`
sets the meter to bit mode and passes `rtk_rg_shareMeter_set` the rate × 8
>> 10 in kbps (`sll 3`, `srl 10` at +0xe8/+0xf4). The switch holds a
bit-mode rate as rate >> 3 and reads it back × 8, so PIR 3000 gives 23 kbps
and reads back as 16 kbps. `odi probe` prints each OLT meter's rate with
its unit (its mode: kbps or pps) and its bucket on its `rg-meter` line
(`rg-meter 0 rate=16 kbps ifg=0 bucket=16383`). `odi show status`:
`libomci     patched (...)`; `odi probe`: `libomci_mib: ...`.

**The OLT's time.** G.988's Synchronize time (message type 24, to the
ONU-G) carries year, month, day, hour, minute and second, with no time
zone. Stock `omci_app` handles it in `OMCI_OnSync` (0x410ca0; dispatch
0x40a6e8, jump table 0x41ce60): when the contents are not all zero it
fills a `struct tm` from them, calls `mktime` and then
`clock_settime(CLOCK_REALTIME)` (0x410db8; debug line "System clock has been
regulated by OMCI"). The image has no `TZ` and no `/etc/TZ`, so `mktime`
takes the fields as UTC. A Calix AXOS OLT configured for UTC+5 sent its
local time and the clock jumped +5 h during OMCI provisioning; NTP's first
sync stepped it back by -17,999.8 s. The step happens on every
Synchronize time with non-zero contents; nothing in `omci_app` gates it, so
a boot gets the step or not depending only on whether the OLT sends one. No other kept file sets the clock. The patch
branches past the call: the PM interval sync and the response (flag 1 at
content byte 2) stay what stock sends after a successful set, and the clock
stays odi's (`odi.clock` at boot, then NTP). `odi show status`:
`omci-time   ignored (patched: ...)`; `odi probe`: `omci time: ...`.

## OLT shell hardening

Two stock OMCI plugins ran commands as root from attribute values the OLT
sends, so the line terminal on the far end of the fibre could execute code on
the stick. Both patches remove that: the plugins stay loadable and their MEs
stay in the MIB (an OLT MIB audit still finds them), the plugins' read paths
keep working, and the attribute writes that used to reach a shell no longer
run anything. Each patch neutralises the exec call sites in a copy of the
plugin; the repository holds only the changed bytes and the reviewed
disassembly (`<name>.proof`), never the stock plugin, and the emulation test
([patch-emu](../../design/image.md#patched-stock-binaries)) proves the patched
code spawns no process where the stock code does.

**ONU Remote Debug (`olt-no-remote-cmd`).** The ONU Remote Debug ME (class
158) exists for the OLT to run a diagnostic command on the ONU and read its
output. Stock `mib_OnuRemoteDbg.so` passed the command the OLT set straight to
`popen`, i.e. to `/bin/sh -c`, as root. The patch turns that Set into a no-op:
the plugin loads, class 158 stays present and answers the OLT with success,
but the command the OLT supplies runs nothing. `odi show status`:
`remote-dbg  no shell (patched: ...)`; `odi probe`: `omci remote-dbg: ...`.

**HSQ Default (`olt-no-hsq-flashset`).** Stock `mib_hsq_default.so`, on an
OLT-driven HSQ Default ME write, built `flash set <key> <value>` strings from
OLT-supplied identity fields (vendor id, GPON serial, ONU model and serial)
and ran each with `system` as root, letting the OLT write arbitrary values
into the stick's flash and inject through the unquoted value. The patch drops
those flash-set shell-outs. It keeps the plugin's `flash get` reads, which odi
relies on for identity import (`GPON_SN`, `HW_SERIAL_NO`), and leaves the
plugin's fixed, OLT-triggered maintenance commands (which carry no OLT text in
the command) working. `odi show status`:
`hsq-default no flash write (patched: ...)`; `odi probe`:
`omci hsq-default: ...`.

## The VLAN patches

**The ME 171 attach.** The 2IY3's `mib_ExtVlanTagOperCfgData.so`
(`ExtVlanTagOperCfgDataConnCheck`, 0x2bb0) attaches the OLT's Extended VLAN
tagging ME to the bridge connection. `libomci_mib.so`'s `OMCI_GenTrafficRule`
then builds the rules from ME 171's table. Only when that table is empty does
it fall back to the no-VLAN-filter rule, which calls
`omci_UpdateTrafficRuleByManual`; with the OLT's table attached, `omci_app`'s
manual PVID (`-iot_vt 1 -iot_vm 1 -iot_vid`) has no effect. The 2C3's
function is a stub that returns 0. `ext-vlan-off.patch` makes a copy of the
2IY3's do the same (`jr ra; move v0,zero` at 0x2bb0).
The stub detaches ME 171 from every connection it is checked for, not only
the LAN port's: the ANI side, a VEIP and the IP host too, for every VLAN, so
pvid mode suits a single-VLAN service only. In pvid mode `odi init` bind-mounts
`/lib/odi/mib_ExtVlanTagOperCfgData.so` over the stock one before `omci_app`
starts; `vlan.*` takes effect at the next boot (`odi config apply` mounts and
restarts nothing). This turns off the OLT's VLAN translation for the port.
`odi show status`: `ext-vlan    attach: off (2C3 behaviour, pvid mode)`;
`odi probe`: `omci ext-vlan attach: ...`.

**The untag sets.** In bridge mode `pf_rg`'s `omci_MaintainVlanTable` builds
two port masks per VID from the OLT's rules, members and untagged, then
writes each VID with `rtk_rg_cvlan_add`. The stock module writes the members
only: every VLAN keeps the untagged mask `rtk_rg_cvlan_get` returned (the CPU
port), so a VLAN the OLT adds to untagged LAN frames reaches the LAN port
tagged. Only a rule that takes untagged frames and adds a tag sets an untag
bit (extended VLAN filter mode, an untagged C or S filter, an add action),
in the VID it adds. `/lib/odi/pf_rg.ko` writes the LAN port's bit as the
current rules give it; the members and every other port's untag bit stay as
stock leaves them. When one VID has both a rule that tags untagged frames and
one that passes tagged frames, the rule loop leaves the last one's verdict
(the first sets the UNI's bit, the second clears it), so the result depends
on the rules' order, as it does on the 2C3.

A run never rebuilds the VLANs: `pf_rg` starts it by deleting those marked
`addedAsCustomerVLAN`, but RG's `rtk_rg_cvlan_get` never returns that mark. So
the LAN port stays a member, until the stick reboots, of every VID a rule once
gave it (stock does the same), while its untag bit goes with the rule: a VID
the OLT drops or passes tagged is tagged on the LAN port from the next run on.
A run with no rule at all writes no VLAN; the bit then waits for the next
rule. VID 4009 is left out: it is RG's own LAN interface, untagged on the LAN
port whatever the OLT's rules say. RG refuses its reserved VIDs (4001, 4005,
4012..4017): eight `create ani vlan for mbcast fail` lines in each run,
harmless.

In pvid mode's learning cycle ([The VID from the
OLT](../../design/vlan.md#the-vid-from-the-olt)) the service VID's bit is
cleared while the OLT's own rule stands in for the manual one, when an untagged
router has no service anyway, and set again with the manual rule.

`odi init` mounts the module over `/lib/modules/pf_rg.ko` before the `insmod`,
in every mode; in safe mode the stock module loads. `odi show status`:
`pf_rg       untag-write patch loaded`.

**pvid downstream.** In pvid mode `libomci_mib.so`'s
`omci_UpdateTrafficRuleByManual` (0x27d38) rewrites the bidirectional rule
whose filter C-VID is `vlan.vid` into "untagged in, add C {`vlan.priority`,
`vlan.vid`}". `pf_rg` makes no use of a downstream rule from libomci: it
inverts the upstream one (`omci_SetUsRuleInvert2Ds`), and ends with an
equality test. When the inverted downstream filter tags equal the upstream
rule's filter tags (S and C, `{pri, vid, tpid}` each), it takes the rule for
"no change" and sets both tag actions to TRANSPARENT. The downstream filter
is the add action's tag, `{vlan.priority, vlan.vid}`; the rewrite leaves the
upstream filter C tag as the base rule had it, `{p-bit index, vlan.vid}`.
Whenever the index equals `vlan.priority` (0 and 0 on the Calix line), the
two are equal and the stock classify entry keeps the tag (RG's TRANSPARENT;
a CF action overrides the VLAN's untag set), so the router sees VID 66
(stock library on a stick: `/proc/omci/l2` `Ctag action: Transparent`;
also under Unicorn).

The `libomci-mib` patch stores 8 (ignore the p-bit) into that filter C pri.
The upstream filter is untagged (filter mode 4), so `pf_rg` reads no filter
tag value for it: its classify entry is byte for byte the stock rule's.
`vlan.priority` is 0..7, never 8, so the inversion keeps REMOVE on both tags
and the entry untags. The downstream rule still filters TCI
`{vlan.priority, vlan.vid}` (TagPri = `vlan.priority`): pri 8 changes the
upstream filter only. A downstream frame with another p-bit misses that
rule, is permitted as unmatched, and leaves by the VLAN table, where the
`pf-rg-untag` untag set strips it (the kernel puts the set into the
switch's VLAN entry, 8017a310; such a frame leaving untagged has not been
seen on a stick). With
the patch the stick's downstream rule deletes both tags (`Ctag action:
Delete`), and PPPoE runs over an untagged router (Calix line, `vlan.vid`
66). Only pvid mode reaches the rewrite (`PrivateVlanCfg` Manual and
Tagging); in
`auto` the rule is left as it was.

## SD and SF changes

The GPON driver compares the bit errors of one BER interval, whose length the
OLT sets, with its two thresholds, and holds the SD and SF states for that
interval. `rtk_gpon_alarmStatus_get`, which odi reads once a second, misses a
state shorter than that. At each change of either the driver also calls the
handlers registered for alarm types 5 (SD) and 4 (SF) with (type, state). Stock
registers none: `rtk_gponapp_evtHdlAlarm_reg` has no caller in the kernel, and
no module imports it.

`/lib/odi/pf_rg.ko` registers one for both types when it loads, in the function
that registers the PLOAM handler. It sends the two words to user app 16, `odi
daemon`, by the way `pf_rg` hands PLOAM messages to `omci_app`. Nothing goes to
`omci_app` or the OLT, and nothing is sent while no daemon is registered. The
module's stock imports don't name the two kernel functions it needs, so the
patch has their 2IY3 addresses and checks the kernel at them first: on another
kernel it registers nothing and odi keeps to its reads. What odi reports:
[Alarms that come and go](../../monitoring.md#alarms-that-come-and-go).
