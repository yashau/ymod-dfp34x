# First flash of yMod (2C3)

[Not yet for a live line](README.md#status): run the trial with the fibre out, and keep
stock committed.

The way is the [2IY3's runbook](../dfp-34x-2iy3/first-flash.md): the partitions, the
bank variables, the scripts and the trial guard are the same. Follow it with these
differences.

| Stage | On the 2C3 |
|---|---|
| Every build | `export MODEL=dfp-34x-2c3` first; without it you build a 2IY3 image, which the flash script refuses to write here |
| [1. Look](../dfp-34x-2iy3/first-flash.md#1-look) | no `/proc/rg`, `MemTotal` 27528 kB, `/etc/version` `V1.0-220923`, kernel `#141` ([How to tell](README.md#how-to-tell)). Another version: stop |
| [2. Back up](../dfp-34x-2iy3/first-flash.md#2-back-up) | the same. The build needs a rootfs whose kept files are stock's: one modified by hand fails its check, so dump both banks |
| [3. Probe](../dfp-34x-2iy3/first-flash.md#3-probe-odi-from-ram) | give every `diag` call `</dev/null`, or it eats the bridge's end marker and the call runs into its 60 s limit. No `rg_*` blocks; the 2C3's own are in [stick-tests.md](stick-tests.md#odi-probe) |
| [4. Build](../dfp-34x-2iy3/first-flash.md#4-build-the-image) | the sizes are about 2,007,040 bytes for the image, 131 vendor ELFs |
| [5. Write](../dfp-34x-2iy3/first-flash.md#5-write-the-inactive-bank) | there is no `dnsmasq`: `killall boa` and dropping the caches gives about 10 MB free |
| [6. Trial](../dfp-34x-2iy3/first-flash.md#6-trial-boot) | the first ping comes about 55 s after `reboot` |
| [7. Checks](../dfp-34x-2iy3/first-flash.md#7-checks-on-the-new-firmware) | below; those of the PON wait for light |
| [8. Keep it, or go back](../dfp-34x-2iy3/first-flash.md#8-keep-it-or-go-back) | go back: any reboot. To restore a bank from a backup, `fw/scripts/flash-script.sh rootfs-mod.bin dfp-34x-2c3` |

## Checks

- `odi version`: `device dfp-34x-2c3`.
- `/var/log/odi-init.log`: the steps `forwarding engine` (not `RG`), `OMCI driver`,
  `management`, `switch`, `OMCI`, then `laser driver`; there is no `host EEPROM`.
  `odi init: done, 0 failures`, whatever [the laser step's exit
  status](README.md#the-laser-step).
- Under `management`, one line per rule: `switch ACL 2: LAN port, <br0's MAC>, to the
  CPU` and `switch ACL 9: ... ARP for <address> ...`. `NOT in the switch` is a refused
  rule: no init failure, a `mgmtRule` fault. Report it with `odi probe`.
- `odi show status`: `br0 port    eth0 ok`; with the fibre out, no fault but the PON's.

## Debug image

As [the 2IY3's](../dfp-34x-2iy3/first-flash.md#debug-image), but:

- the boot log also has the switch's templates, selectors, flood ports, rules, `br0`'s
  L2 entry and ports, before odi's rules and after its last write;
- `skip-rg` and `trap-action` do nothing: there is no RG;
- there are no `rg-*` lines, and `eth0` stands where the 2IY3 has `eth0.2`;
- in [the management ladder](../dfp-34x-2iy3/first-flash.md#the-management-ladder),
  `acl-trap` uses switch ACL 0, and the VLAN 4009 steps have nothing to do.

## Stock's telnet

One session, as on the 2IY3. After a session that wasn't logged out, the next connection
closes at once until a power cycle. Stop a running bridge before you start another.
