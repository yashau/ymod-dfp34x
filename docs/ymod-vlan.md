# The LAN port's VLAN

- `vlan.mode = "auto"`: the OLT's VLAN rules as given. The router tags the
  VLAN they expect on the LAN side (VLAN 10 on the
  [Calix line](calix-axos.md#vlan-translation)). Any ISP, any number of VLANs.
- `vlan.mode = "pvid"`: untagged router, as on the 2C3; a single-VLAN
  service only. `vlan.vid` is the PON-side VID (66 there), never the
  LAN-side one; 0 (the default) takes it from the OLT's rule
  ([The VID from the OLT](#the-vid-from-the-olt)).

**The ME 171 attach.** The 2IY3's `mib_ExtVlanTagOperCfgData.so`
(`ExtVlanTagOperCfgDataConnCheck`, 0x2bb0) attaches the OLT's Extended VLAN
tagging ME to the bridge connection. `libomci_mib.so`'s `OMCI_GenTrafficRule`
then builds the rules from ME 171's table. Only when that table is empty does
it fall back to the no-VLAN-filter rule, which calls
`omci_UpdateTrafficRuleByManual`; with the OLT's table attached, `omci_app`'s
manual PVID (`-iot_vt 1 -iot_vm 1 -iot_vid`) has no effect. The 2C3's
function is a stub that returns 0. `ext-vlan-off.patch`
([Patched stock binaries](ymod-patches.md)) makes a copy of the 2IY3's do the
same (`jr ra; move v0,zero` at 0x2bb0).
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

In pvid mode's learning cycle (below) the service VID's bit is cleared while
the OLT's own rule stands in for the manual one, when an untagged router has
no service anyway, and set again with the manual rule.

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

**What the OLT expects.** In O5 `odi daemon` reads `/proc/omci/l2` (pf_rg
prints the rules into the kernel log) and keeps the upstream rules for the
LAN port. `odi show status` and `odi probe` show them; nothing changes:
`vlan        auto: OLT expects C-VID 10 on LAN (rule 128 -> PON 66);
untagged router possible: vlan.mode pvid (vid 66 from the OLT)`. The
suggestion is only shown for a single translation, and that translation's
PON VID, once two scans in a row found it, is kept in `odi.pvid` for a later
switch to pvid mode. The PON VID is the `Ctag VID` of an
`Assign`, `Copy from 1st tag`, `Copy from 2nd tag` or `Assign from internal
VID` action (pf_rg prints it after every upstream action); `Transparent`
shows as `as is`. The layout is as a stick printed it (a `=====` line before
and after each `Index:`).

The dump the daemon asks for is not logged; a change of the rules is, as one
line. For the full dump in the log (and on `log.targets`), read the file
yourself: `cat /proc/omci/l2; sleep 1; odi log`.

## What the OLT changes

`odi daemon` reads the rules 15, 45 and 120 s after O5, then every 600 s. A
scan without the rule it wants (`pvid`), or with other rules (`auto`), is
followed by another 60 s later, and only two such scans in a row count: one
may land in the middle of the OLT's provisioning. So in steady O5 a change is
found at most about 11 minutes after it was made (600 s, 60 s and the reads),
in either mode; in `pvid` mode the new VID is then learned about 13 s later
and confirmed in effect 13 s after that. A second change within 600 s of a
learning cycle waits for the next cycle, and is reported as `waiting`.

In `auto` mode a change is a `ymodVlanRulesChanged` event
([monitoring.md](monitoring.md#events)) with the rules before and after. What
counts is the set of C-VID to PON VID pairs, not the rules' indices, order or
number, so a re-ranging that ends with the same service says nothing. Rules
that are gone altogether are a change. The first rules of a boot are not,
except a single translation to another PON VID than the one in `odi.pvid`
from an earlier boot. With more than 32 different pairs, a change among the
rest is not seen; the log says so once (`vlanScan`).

A dump that could not be read whole says nothing about the rules: it is
neither a missing rule nor a change, and the last whole one stays. It is
read again after 60 s, three times, then at the usual pace, and three in a
row are reported (`rulesUnread`). If it happens in the middle of a learning
cycle, the manual PVID goes back on with the VID known before.

The VLAN the OLT moved away from is reported as `oldVlan`: the LAN port stays
in it until a reboot (The untag sets, above).

`pvid` mode reports through `ymodVlanVid` ([Events](#the-vid-from-the-olt)
below).

## The VID from the OLT

In pvid mode `vlan.vid = 0` (the default) means "the VID of the OLT's own
rule", read at every boot and followed live when the ISP changes it. The
data path is the pvid one above; only the VID `omci_app` is given changes.

**Why the VID must be the OLT's** (verified, `libomci_mib.so`):
`omci_UpdateTrafficRuleByManual` (0x27d38) runs at every rule build and
reads the `PrivateVlanCfg` row each time (`omci_GetPrivateVlanCfgObj` ->
`mib_FindEntry`, 0x27d58). It checks Type 1 (0x27db4) and Mode 1 (0x27dc0),
then compares `ManualTagVid` with the rule's filter C-VID
(0x27dcc..0x27dd4). On a mismatch it returns 1, and all five callers
(0x2eda4, 0x2f1c8, 0x2f4d4, 0x2f660, 0x2f988) free the rule (for example
0x2edbc -> 0x2ee70 -> `free` at 0x2ee7c). So a wrong `vlan.vid` leaves the
LAN port with no rule at all, and pvid mode's `/proc/omci/l2` shows the
manual rule (untagged -> VID, rule 255) only when the VID is right (seen on
a stick). The manual rule's presence is therefore proof that the OLT
agrees; it does not show the OLT's VID when it disagrees.

**Reading the OLT's VID.** With the manual PVID off (Type 0) the rules are
built as the OLT gives them. With ME 171 detached, the LAN port's rule is
the ANI side's VLAN filter (ME 84), whose filter C-VID is exactly what the
check above compares: the OLT's PON VID (seen on a stick, Calix line). The OLT's VID is taken only from a
single VID. Several VIDs, no rule, a rule that passes untagged frames as
is, or a VID that is `management.vlan` or one of RG's (4000..4002, 4005,
4009, 4012..4017) leave the last known VID in place.

**Changing it live** (verified, static): `omcicli set iotvlancfg` sends
command 20 (`omcicli` 0x403480) with type, mode, priority and VID at bytes
227, 228, 229 and 230 (u16) of the 240-byte message (0x4034ac..0x403540);
type 0 sends mode and priority 0xff and VID 0xffff. `omci_app` hands the
fields to `OMCI_IotVlanCfgSet_Cmd` (`omci_app` 0x40b0a8..0x40b0b8;
`libomci_mib` 0x3186c), which runs `MIB_Get`, `MIB_Set`, then
`OMCI_MeOperCfg` (0x319d0). `mib_PrivateVlanCfg.so`'s
`PrivateVlanCfgDrvCfg` (0x24b0) compares the old and new 8-byte rows
(`memcmp`, 0x2524). On a change it calls `MIB_TreeConnUpdate` for every
MAC bridge (0x25d8); an unchanged row does nothing. That is the rebuild
every OLT provisioning step runs (in the SDK source a 2.25 s debounce,
then the existing connections are deleted and set again). odi
sends the same message itself (`omci_iotvlan_msg`), as it does for the MIB
reset. On a 2IY3 the manual rule appears after a live set, without a
reboot (Calix line).

**When.** At boot `omci_app` starts with `vlan.vid`, else the VID last seen
(`odi.pvid` on the config partition, written only when it changes), else
with its manual PVID off. In O5, after each scan of `/proc/omci/l2` (15, 45
and 120 s, then every 600 s):

- the manual rule for the VID is there: nothing to do;
- it is missing in two scans in a row (the second 60 s after the first, or
  sooner): one learning cycle. The manual PVID
  goes off, a scan 10 s later reads the OLT's rule, the VID is set (the
  OLT's, or `vlan.vid` when pinned), and a scan 10 s later checks it;
- at most one cycle per 600 s (counted in `odi daemon` passes, the scans'
  own clock). After a VID that does not take effect,
  nothing more is changed that boot; the next boot starts with it.

A cycle only starts when the manual rule is already missing, so the LAN
port has no working rule then: it cuts no service that was running. No
cycle runs while a firmware trial's guard is armed or a MAC trial runs
(a change found then is reported at once, `waiting`), nor in safe mode, which runs the defaults
(`auto`). There is no reboot: if the live set does not take, the VID is
used from the next boot, by whoever reboots. In `auto` mode the PON VID of
a single translation is kept in `odi.pvid` too, so a later switch to pvid
starts with it rather than with a cycle.

**Pinned.** A non-zero `vlan.vid` is never changed. When its rule is missing,
the same cycle reads the OLT's VID, and a different one is reported
(`pinned; OLT now says 67`, `ymodVlanVid` mismatch).

**Events.** `ymodVlanVid` ([monitoring.md](monitoring.md)), reason
`learned`, `mismatch`, `unresolved`, `notApplied` or `waiting` (the rule is
missing and the learning cycle is held back; the text says by what), with
the VID in use, the OLT's, the one before and the rule. All but `learned` are
faults: they
repeat every `snmp.trap_repeat` s until the LAN port has the rule for the
OLT's VID (`ymodVlanVidNormal`). A VID learned in place of another is
reported again as `inEffect` once its rule is there: the first report may
have been lost with the service. `odi show status`'s `pvid` line
([odi-cli.md](odi-cli.md#odi-show-status)) gives the state.
