# odi daemon

One process, one thread, a `poll()` loop with a 1-second pass:

| Every | Does |
|---|---|
| always | log lines in from `/dev/log`, `/proc/kmsg` and `omci_app`'s FIFO, out to `log.targets`; DNS and NTP replies |
| 1 s | an NTP query that is due, DNS timeouts |
| 1 s | eth0.2 not a port of br0 (OMCI's `brctl delif`) → added back, with br0's MAC ([br0's port](ymod-management.md#br0s-port)) |
| 1 s | the host's commands to user app 5 (stock `sfpapp`'s, [boot step 6](ymod-boot.md#new-boot-sequence)) read and dropped, counted for `show status`; if app 5 cannot be taken, retried every 60 s |
| 2 s | PON link: signal without sync → reset the SerDes CDR (`pon.cdr_reset`; stock `pondetect`), logged once per episode; a PON state change is logged with `[gpon@1187710599 state=... prev=...]` |
| 2 s | `host.sds_mode = "auto"`: stock `boa`'s host search, below |
| 5 s | a pending `config apply --confirm`: the deadline and the MAC trial check (the timer child of `config apply` is not forked while the daemon runs) |
| 5 s | `omci_app` gone at two checks in a row → started again, at most once a minute; not during a MAC trial (there its exit means `mac_check` failed and the confirm rolls back), not while `identity.gpon_sn` is empty |
| 5 s | the ONU stuck in O2..O4 with `omci_app` running → [PON stall recovery](#pon-stall-recovery) |
| 5 s | once, from 120 s after start: SSH listening → the boot is healthy and `odi.boots` is cleared, except in safe mode ([safe mode](odi-cli.md#system-safe-mode)) |
| 10 s | the [management trap](ymod-management.md#rg-init-and-the-lan-interface) missing from RG's ACL table → added again; after 3 checks in a row without it, no longer checked |
| O5 +15, +45, +120 s, then 600 s | the OLT's upstream VLAN rules for the LAN port read and kept for `show status` and `probe`; a change is logged, looked at again after 60 s, and then an event ([The LAN port's VLAN](ymod-vlan.md)) |
| 10 s | storm control differs from the config → re-asserted (`switch.enforce_storm_control`). It compares each port/type enable, the meter index of each enabled one, and each meter's rate (in kbps to the 8 kbps the switch holds) and mode. The OLT's `Dot1RateLimiter` can change any of these (a Calix line binds the LAN port to its own 16 kbps meters); off by default |
| 10 s | RG's learning limit on the LAN port differs from `switch.learning_limit` → re-asserted (`switch.enforce_mac_table`; `pf_rg.ko` sends the OLT's MAC learning depth to RG) |
| 60 s | the fake-hwclock: the clock saved if a day has passed ([No RTC](monitoring.md#no-rtc-what-the-clock-says)) |
| 1 s | the status snapshot (ONU state, alarms, PON link; optics every 5 s), [events](monitoring.md) to the log and SNMP traps, the [host link drop](#host-link-drop); outside the lock, so events keep coming while a command runs |
| always | the SNMP agent and [`/metrics`](monitoring.md#prometheus-metrics): their sockets are in the same `poll`, requests are answered from the snapshot |

**The host SerDes search** (`host.sds_mode = "auto"`) is stock 2IY3
`boa`'s main loop (40bff4..40c334), on the daemon's clock from its start
(`boa` counts from its own start). `odi init` writes 0, as stock
`runlansds.sh` does on the 2IY3. A host link is two things, as `boa` checks
it: `rtk_port_link_get` on port 0 says up (libmib's
`rtk_port_get_lan_phyStatus` maps LAN port 0 through `PORT_REMAPPING`, whose
first byte is 0), and the host SerDes status register `0x021a78` holds
`0x111` (`boa`'s `sfp_port_linkstatus_get` runs `diag register get
0x00021a78` twice and compares the second read).

- Every 21 s while there is no host link, or while linked in a forced mode
  (4 or 7): check. Linked: logged when it is new. Not: the next of 1, 3, 4,
  7 (wrapping) into `/proc/lan_sds/lan_sds_cfg`; with 1 also register
  `0x021808 = 0x70e0`, as `boa` does.
- Linked, each pass: port 0 down is a lost link, and the search starts over
  at 1. Every 61 s, a port that says up while the SerDes register says not
  linked is turned off and on (`rtk_port_adminEnable_set` 0, 1 s, 1).
- A failed `rtk_port_link_get` counts as no link at a check (`boa`'s "Link
  Down return err"); a failed register read counts as not linked (`boa`
  compares `diag`'s output, which then has no `0x00000111`). Failures are
  logged, the first and then every 30th in a row.
- Nothing while the [host link drop](#host-link-drop) holds the port down.
- Unlike `boa`, `odi` does not reset port 0's MIB counters when the link
  drops (they are `odi`'s counters too).

Every step, new link state, failure and flap goes to the log, and in the
debug image to `boot-<n>.log` ([first-flash.md](first-flash.md#debug-image)).
The register calls are `diag`'s: `register get/set <address>` goes through
`ioal_mem32_read/write`, which add the switch core base `0xbb000000`, to
`rtusr_reg_address_get` (get 12822) and `rtusr_reg_address_set` (set
12819), 8 bytes: the address @0, the value @4.

The applied config is re-read only when `applied.toml` changes; its reboot
keys come from `booted.toml`, so restarts of `omci_app` use what the boot
started with. All state is
static; nothing is allocated after start. Resident size: the MIPS binary is
431 KB; of its `.bss` the daemon touches only the config, log, DNS, SNMP
and file buffers (the 64 KB firmware buffers and the 32 KB U-Boot
environment copies stay untouched). A host build (`-Os`, glibc), run as
`odi daemon --foreground`, measured 196 KB anonymous memory with logging,
NTP and DNS, next to its text; the log ring adds its
`log.ring_kb` (16 KB) of RAM-file pages, counted once for the daemon and any
`odi log`. Expect about 130 KB of private memory on the stick plus the ring
and the text pages in use, which are shared with the page cache. `VmRSS` on
a stick is the real figure ([Verify](ymod-stick-tests.md#verify-on-a-stick)).

## Host link drop

Off by default. With `pon.link_drop.enable = true`, once the ONU has been
out of O5 for `grace` seconds (10) the daemon takes the SFP host link down,
so a router with a backup WAN fails over at once instead of waiting for a
timeout; it comes back when the ONU is in O5 again. `hold_down` (30 s) is
the least time between two changes, so a flapping ONU doesn't flap the
host link.

- The mechanism is `rtk_port_adminEnable_set(0, 0)`: one sockopt, the
  switch SDK's own port disable, undone with `(0, 1)`. Rewriting
  `/proc/lan_sds/lan_sds_cfg` was not used: the mode is applied at boot
  and a wrong mode is a lockout trap. **Unverified**: that the host sees
  the link go down (and not only traffic stop) on a SerDes port; see
  [Testing on a stick](ymod-stick-tests.md#snmp-traps-and-the-host-link-drop).
- The management address is reached over the same link, so management is
  gone while the link is down, by design. The drop only happens once O5
  was reached since the daemon started: a stick that never gets to O5 (a
  wrong serial, a new install) stays reachable, and so does one that is
  power-cycled during an outage.
- `ymodHostLinkDown` is sent before the link goes down; recoveries during
  the outage can't leave, so `ymodHostLinkRestored` follows 5 s after the
  link is back, with the current ONU state.
- A daemon that stops brings the link up; a daemon that starts finds it
  down (it died while down) and brings it up.

## PON stall recovery

An ONU that ranges but never gets to O5 (stuck in O2, O3 or O4 with
`omci_app` running) is the failure the [`omci_app` restart](#odi-daemon)
doesn't catch: nothing has died, and short of a power cycle nothing
else gets the ONU going again. With `pon.recovery.enable` (off by default until a stick has tried it), once the ONU has
been in O2..O4 for `stall` seconds without a break the daemon escalates:

1. restart `omci_app` (the same restart as when it dies; its exit and
   start are not reported as `ymodOmciAppDown`/`ymodOmciAppUp`, the
   recovery trap says it);
2. if the ONU is still stuck after the wait, reset the PON the way the
   stock `boa` does when the serial or password changes (2IY3 `boa`
   0x41a33c): `rtk_gpon_deActivate`, then an OMCI MIB reset, then
   `rtk_gpon_activate(O1)`. `boa` runs `omcicli mib reset` for the MIB
   reset; `odi` sends the same message itself: `omcicli` hands
   `OMCI_SendMsg` (`libomci_api.so`) command 32, type 4, priority 2, which
   `msgsnd`s it to `omci_app`'s SysV queue (key 0x800), and `omci_app`
   answers with `OMCI_MibReset_Cmd` (`omci_wrapper_resetMib`, then
   `OMCI_ResetMib`). Restarting `omci_app` would not do: its start runs
   neither;
3. then alternately `omci_app` and the PON again.

The wait before the first action is `stall` and doubles after each action
up to `max_backoff` (3600 s), so a fibre that is cut for a day costs one
action an hour, not a storm. Only O5 ends an episode: it logs the recovery
(after actions) and resets the attempt count and the backoff. O1, O6 and
O7 are the fibre's or the OLT's problem (and the
[link drop's](#host-link-drop)): no action is taken there, the stall timer
starts again on the next O2..O4, and the backoff of an episode with
actions carries on. Each action is a `ymodPonRecovery` trap and an event in the log
(`ponRecovery`, severity err, `[ponRecovery@1187710599 action attempt state next]`).

Nothing is done while a recovery could hurt: not while `identity.gpon_sn`
is empty, not during a MAC trial (`config apply --confirm`), not while the
[trial guard](ymod-upgrade.md#the-trial-guard) is armed (a trial boot proves itself with
an untouched PON), and not when `omci_app` isn't running (the plain restart
handles that). `odi show pon` shows the state on its `recovery` line:
`idle`, `stalled` (counting towards `stall`), `recovering` (actions taken,
the attempt, the last action and the time to the next), `blocked` or
`disabled`, and the action count since the daemon started; SNMP has the
same as `ymodGponRecoveryState` and `ymodGponRecoveryActions`.

The default `stall` of 300 s is from the stock image: a stick goes from
power-up to O5 in about 3 minutes (the 180 s grace of `ymodGponDown`), and
an OLT that is ranging many ONUs at once can take longer, so 5 minutes in
O2..O4 is well past a normal start. **Unverified**: that the PON reset
gets a stuck ONU going again (the sequence is the vendor's, from `boa`;
no stuck ONU was available to try it), hence off by default; see
[Testing on a stick](ymod-stick-tests.md#pon-stall-recovery-and-metrics).
