# Patched stock binaries

Five stock files get a patched copy in `/lib/odi`, which `odi init` bind-mounts
over the original. The repository holds only the patch, never the file:
`fw/image/patches/<name>.patch` names the input, its md5, each hunk's
offset with the old and new bytes, and the output's md5 when the file
grows. When the image is assembled (`fw/scripts/assemble-rootfs.sh`), each
patch passes four checks or the build fails:

1. `fw/scripts/patch-bin.py` applies it: the input's md5, every hunk's old
   bytes, the output's md5.
2. `fw/scripts/patch-elf.py`: the output's section and program header tables
   parse, no sections overlap, every hunk is in a header table or executable
   code, no hunk touches a relocated word, and the relocations and symbols
   equal the stock file's (for a file without section headers, as
   `libomci_mib.so` and `omci_app` are, those of its dynamic table).
3. `fw/scripts/patch-proof.sh`: the disassembly diff of the patched code
   against stock equals the reviewed `<name>.proof`.
4. `fw/scripts/patch-emu.py`: the patched code runs under Unicorn with the
   loader's relocations and stubbed calls, and does what the patch says; the
   same test fails on the stock file.

| Patch | File | What | When |
|---|---|---|---|
| `ext-vlan-off` | `lib/omci/mib_ExtVlanTagOperCfgData.so` | ME 171 never attached ([The ME 171 attach](ymod-vlan.md)) | pvid mode |
| `rate-limiter-pir` | `lib/omci/mib_Dot1RateLimiter.so` | the OLT's rate limits as max(CIR,PIR), bursts as max(CBS,PBS), or 0x3fff when both are 0; stock reads CIR and CBS alone, so an OLT that sets only PIR gets a 0-kbps meter ([calix-axos.md](calix-axos.md#storm-control)) | every mode, not safe mode |
| `libomci-mib` | `lib/libomci_mib.so` | the same for the meters' second writer ([The second rate writer](#patched-stock-binaries)), and the pvid downstream untag ([pvid downstream](ymod-vlan.md)) | every mode, not safe mode |
| `pf-rg-untag` | `lib/modules/pf_rg.ko` | the VLAN untag sets written ([The untag sets](ymod-vlan.md)); the function's section moves to the end of the file and grows by 32 bytes for the code | every mode, not safe mode |
| `omci-no-settime` | `bin/omci_app` | the OLT's Synchronize time never sets the clock ([The OLT's time](#patched-stock-binaries)) | every mode, not safe mode |

**The second rate writer.** `mib_Dot1RateLimiter.so`'s handler sets nothing
while the bridge has no UNI (port mask 0). When the UNI joins,
`mib_MacBriPortCfgData.so` calls `libomci_mib.so`'s
`omci_update_dot1_rate_limiter_port_mask` (0x28b64), which rewrites every ME
298 row of the bridge with the new mask, and the rates from CIR and CBS
alone, so with only `rate-limiter-pir` a Calix line's meters are 0 kbps
again once the UNI joins. Both patches pass max(CIR,PIR) and max(CBS,PBS). When neither CBS nor PBS is set (Calix),
the burst is 0x3fff instead of 0: `pf_rg` gives the burst to
`rtk_rate_shareMeterBucket_set`, and 0x3fff is the bucket RG gives every
share meter at init (SDK `_rtk_rg_initParam_set`, "make sharemeter burst
size larger"; the 2IY3's RG core is not in the dumps). The rates stay in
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
