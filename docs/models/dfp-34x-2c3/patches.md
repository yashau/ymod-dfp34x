# Patched stock binaries (2C3)

The 2C3 is not supported: its image is untested on hardware
([What differs between models](../../design/models.md)). These are the
patches for its stock files (`V1.0-220923`), proven against them by the same
checks as [the 2IY3's](../dfp-34x-2iy3/patches.md)
([how they are applied and checked](../../design/image.md#patched-stock-binaries)).
None has run on a stick.

| Patch | File | What | When |
|---|---|---|---|
| `rate-limiter-pir` | `lib/omci/mib_Dot1RateLimiter.so` | the OLT's rate limits as max(CIR,PIR), bursts as max(CBS,PBS), or 0x3fff when both are 0 ([The rate writers](#the-rate-writers)) | every mode, not safe mode |
| `libomci-mib` | `lib/libomci_mib.so` | the same for the meters' second writer ([The rate writers](#the-rate-writers)) | every mode, not safe mode |
| `omci-no-settime` | `bin/omci_app` | the OLT's Synchronize time never sets the clock ([The OLT's time](#the-olts-time)) | every mode, not safe mode |
| `olt-no-remote-cmd` | `lib/omci/mib_OnuRemoteDbg.so` | the OLT cannot run a shell command through the ONU Remote Debug ME ([OLT shell hardening](#olt-shell-hardening)) | every mode, not safe mode |

## The rate writers

Two functions write the OLT's Dot1RateLimiter (ME 298) meters:
`mib_Dot1RateLimiter.so`'s handler, and `libomci_mib.so`'s
`omci_update_dot1_rate_limiter_port_mask` (0x28bd0), which rewrites them when
a UNI joins the bridge. Both take the rate from CIR and the burst from CBS
alone, so an OLT that sets only PIR gets 0-kbps meters
([calix-axos.md](../../olts/calix-axos.md#storm-control)). Both patches pass
max(CIR,PIR) and max(CBS,PBS).

`pf_rtk`'s `pf_rtl96xx_SetDot1RateLimiter` does with them what `pf_rg`'s does:
bit mode, the rate × 8 >> 10 in kbps, the burst as the meter's bucket. When
the OLT sets neither CBS nor PBS the burst is 0x3fff, yMod's value on every
model. The 2C3 has no RG that gives its meters a default; its kernel takes a
bucket up to 0xffff.

## The OLT's time

`OMCI_OnSync` (0x4107f0) sets the system clock from G.988's Synchronize time,
whose fields carry no time zone, so an OLT that sends its local time moves the
clock by its UTC offset ([2IY3](../dfp-34x-2iy3/patches.md)). The patch
branches past `clock_settime` (0x410908): the PM interval sync and the
response stay what stock sends after a successful set, and the clock stays
odi's.

## OLT shell hardening

The ONU Remote Debug ME (class 158) runs what the OLT sets in a shell as root,
as on the 2IY3. The patch turns that Set into a no-op: the plugin loads, the
class stays in the MIB and answers with success, and nothing runs.

## What the 2C3 does not need

| 2IY3 patch | Why not |
|---|---|
| `ext-vlan-off` | `ExtVlanTagOperCfgDataConnCheck` (0x282c) is a stub that returns 0: ME 171 is never attached |
| `pf-rg-untag` | `pf_rtk`'s `omci_MaintainVlanTable` writes the member and the untagged ports of each VID together (`rtk_vlan_port_set`, +0x7ac) |
| `olt-no-hsq-flashset` | `mib_hsq_default.so` has no `flash set` and no `popen`; its commands are fixed text |
| `libomci-mib`, pvid downstream | `pf_rtk` removes the tag without it, below |

**pvid downstream.** `omci_UpdateTrafficRuleByManual` (0x27d78) makes the same
rule as the 2IY3's, and `pf_rtk`'s `omci_SetUsRuleInvert2Ds` ends with the
same test for "no change" (equal filter tags: TRANSPARENT). But `pf_rtk` skips
the test when the inverted rule already removes the C tag (+0x84c..0x854),
which it does for every upstream rule that takes untagged frames, as the pvid
rule is. So the downstream entry deletes the tag whatever the p-bit index and
`vlan.priority`. `fw/scripts/patch-emu.py` checks this on the 2C3's files with
the `libomci-mib` patch.
