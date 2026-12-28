# Decisions

Settled by the owner:

1. **OLT firmware management is refused.** OMCI software download always fails
   (`fwu_starter.sh` refuses), and the `nv` shim refuses the OLT's bank
   activate and commit. Only `odi system firmware install` changes banks.
2. **Squashfs block size: 128 KiB** ([Image size](../models/dfp-34x-2iy3/image.md#image-size)).
3. **`diag` is not shipped**, not even as a debug tool. `odi probe` and
   `odi show` cover what it was used for.
4. **The `ttyS0` console is a root shell with no password.** Physical access
   to the serial pins already means full control.
5. **If the config partition fails to mount, never format it.** Boot on the
   built-in defaults with SSH up, and report it.
6. **`identity.mac` and `mac_key` are editable in v1, guarded.** Only through
   `config apply --confirm <time>`, both together; `config apply` without
   `--confirm` refuses them. In the trial boot, if `omci_app` stops (its
   `mac_check` failed) or the confirm times out, the previous startup config
   comes back and the stick reboots.
7. **First SSH access**: `authorized_keys` are baked into the image at build
   time, and keys from `odi.toml` are added to them. Key-only, never
   passwords, and ed25519 only: dropbear is built without RSA, DSS, ECDSA and
   the finite-field DH groups, which saves about 20 KiB of image and leaves
   key exchange to curve25519 and the post-quantum hybrids mlkem768x25519 and
   sntrup761x25519. `fw/build-image.sh` and `ssh.authorized_keys` refuse other
   key types.
8. **Testing is done by others.** This repository only builds; someone else
   runs things on a real stick, so [Testing on a stick](stick-tests.md#testing-on-a-stick)
   must be enough on its own.
9. **Built images are never published.** The repository ships the sources and
   the build script only.
10. **The SNMP enterprise number is 1187710599**, an unregistered private
    number, not an IANA Private Enterprise Number: a random value far above
    the assigned range, so a collision is practically impossible. No IANA
    registration. It is the first pick, 3335194247, with the top bit cleared:
    net-snmp's MIB parser sign-extends sub-identifiers of 2^31 and over,
    so net-snmp tools could not resolve YMOD-MIB names
    ([SNMP and events](../monitoring.md)).
11. **The host link drop stays off by default**, with a 10 s grace and a
    30 s hold-down when enabled ([Host link drop](daemon.md#host-link-drop)).

Settled by the coordinator (technical):

12. **`host.sds_mode` defaults to `auto`.** Any change needs `--confirm
    <time>`. `odi import` turns any stock `LAN_SDS_MODE` 0..7 into `auto`:
    stock `boa` searches whatever it holds (the 2IY3 holds 0). The search is
    `odi`'s own (owner), not `boa`'s: a short 2.5G try, the mode that last
    held a link, then 6, 1, 3, 4, 7
    ([daemon.md](daemon.md)). `boa`'s starts over at every boot,
    which costs a host that links in 7 some 90 s each time, and takes a
    forced mode's SerDes link alone for a host.
13. **SerDes modes carry the 2IY3 kernel's names** (`sgmii-phy`,
    `hisgmii-phy`, `hisgmii-mac`, `2500base-x`), without aliases for the
    older `mode2`, `mode5`, `mode6`. 2.5G is untested on real hardware.
14. **A live `management.*` change replaces what the forwarding engine holds
    for the addresses** (owner): the 2IY3's RG LAN interfaces, the 2C3's ARP
    rules. `odi init` adds one per management address; `odi config apply` of
    those keys deletes them and adds the new set inside the `--confirm`
    window, so a set that cuts off management rolls back by itself.
15. **Storm control covers the LAN and PON ports only.**
16. **`odi system firmware install` takes only images built here, with no
    override.** An image without a valid manifest for this device is refused
    before anything is written, so another model's image, a truncated file or a stock
    backup never reaches the flash ([Firmware upgrade](upgrade.md)).
    The way back to stock is the older odi firmware (from before manifests)
    or the bootloader.
17. **`odi init` makes stock's two laser pin writes, and no other GPIO
    write.** After `startELan` succeeds, both sticks' stock `/bin/startup`
    (run from `rc32`, once `omci_app` is up) runs
    `diag debug gpio set pin 0 databit 0`, then `pin 13` (2IY3 `startup`
    402cb8 and 402cdc, 2C3 402fa0 and 402fe8). That `diag` command checks
    pin < 72 and value < 2 and makes one call,
    `rtk_gpio_databit_set(pin, value)` (opt 12920, 20 bytes; pin at 0,
    value at 12; the two sticks' `librtk.so` wrappers are identical). Pins
    13 and 0 are the laser's TX disable and TX power (`insert_europa.sh`:
    `TXDIS_PIN=13 TXPWR_PIN=0`). The kernel
    itself drives pin 13 to 0 when the 2IY3's `pf_rg.ko` loads (8018a9a8..8018a9d0)
    and never touches pin 0, whose state before the write is not known
    (`diag debug gpio get pin 0` before that step would show it), so the
    image makes the same two calls at the same point. A failed write is critical: a `CRIT:` line in the init
    log, `KERN_CRIT` in the kernel log, and an init failure for the trial
    guard. `startup`'s other laser write, register `0x22090`, needs
    `LASER_POLARITY_TYPE` 1, and its default is 0 on both sticks
    (`configd`, no XML sets it), so stock does not make it either.

Settled by the owner (PON health):

18. **PON stall recovery is off by default** until a stick has tried it.
    `pon.recovery.stall` is 300 s, and the PON reset is stock `boa`'s:
    deActivate, an OMCI MIB reset, activate from O1, with the MIB reset
    sent to `omci_app`'s queue the way `omcicli` sends it, not by running
    `omcicli` ([PON stall recovery](daemon.md#pon-stall-recovery)).
19. **`/metrics` listens on port 9100** (`metrics.port`), Prometheus'
    usual node port ([Prometheus /metrics](../monitoring.md#prometheus-metrics)).

Settled for the trial guard, logging and time:

20. **A trial whose `odi init` fails, for any reason, is not kept**: the
    guard reboots to the committed bank ([The trial guard](upgrade.md#the-trial-guard)).
21. **Keeping a bank stays a deliberate `odi system firmware install
    --commit`**: a healthy trial is never committed on its own.
22. **odi's SD-IDs are `<name>@1187710599`** (`[gponDown@1187710599 ...]`,
    `[ntp@1187710599 ...]`): RFC 5424 6.3.2 reserves an SD-ID without an
    `@` for names IANA registers (`timeQuality`, `meta`), so a private one
    takes the form `name@<private enterprise number>`, and 1187710599 is
    odi's enterprise number (decision 10, the YMOD-MIB's root): the trap and
    the log line name an event in the same space.
23. **NTP is off until a server is set**: `ntp.servers` is empty by
    default. No public pool is baked in; the clock is the fake-hwclock until
    the owner names a server ([Logging and time](../monitoring.md#syslog)).
24. **Syslog goes over UDP only**, no TCP (RFC 6587): the log ring already
    covers a receiver that is away for a while, and TCP would need a send
    queue per target and connection handling in RAM.
25. **Safe mode takes `[log]` and `[snmp]` from `odi.toml`**, when they are
    valid, and nothing else ([Safe mode](../odi-cli.md#system-safe-mode)): without them the
    safe-mode alarm could not reach anyone.
26. **`omci_app` stays off in safe mode**: the identity is in `odi.toml`, so
    on the defaults it could not register, and it would be one more thing
    that can crash.
27. **Safe mode starts after `system.safe_mode.boots` unhealthy boots in a
    row**, 3 by default; 0 turns it off (the boots are still counted and
    shown). The count is read from `odi.toml` at boot; when that file does
    not parse, the default 3 holds, not 0, so a broken config cannot switch
    safe mode off ([Safe mode](../odi-cli.md#system-safe-mode)).
28. **`odi init` floods unknown multicast as stock does.** On the 2IY3: last
    in its switch setup, the 2IY3's stock `startup` runs `diag l2-table set
    lookup-miss port 2 ip-mcast action flood-in-vlan`, then `port 0`
    (402f34, 402f48). Its `diag` maps that to
    `rtk_l2_portLookupMissAction_set(port, 0, 0)`: type 0 is ip-mcast,
    action 0 is forward, which floods in the VLAN (opt 10832, 516 bytes;
    port at 0x34, type at 0x3c, action at 0x40; the two sticks' wrappers
    are identical). `odi init` makes the same two calls after the laser
    pins. Without them unknown IPv4 multicast stops at the switch: RG's init
    sets it to drop on ports 0 to 2 (kernel 8020a0cc), and traffic that
    relies on flooding (IPv4 multicast without snooping) with it. Unknown
    IPv6 multicast (type 4) is set to drop the same way (8020a110), and
    stays so in stock and here.
    On the 2C3 stock's `startup` writes port 2 only, forward or drop from its
    IGMP snooping setting; odi, which has no snooping, forwards there, IPv4 and
    IPv6 ([Limits](../models/dfp-34x-2c3/management.md#limits)). A
    failed write is an init failure.

Settled by the owner (stock behaviour kept):

29. **`odi init` makes stock's PON LED spec write, with no key.** On both
    sticks stock `startup` calls `startPON` right after `startDaemon` and
    before the laser pins (2IY3 402c98, 2C3 402f70); it reads
    `PON_LED_SPEC` and calls `rtk_pon_led_SpecType_set(value)` (2IY3
    401a44, 2C3 402bc0; opt 13719, 12 bytes, type at 0; the two sticks'
    wrappers are identical). `PON_LED_SPEC` is MIB id 806, default 0 in
    both sticks' `configd` key table, and neither image's default XML sets
    it, so stock writes 0. The chip's PON LED and alarm outputs may be
    wired to SFP pins such as LOS, so `odi init` makes the same write at
    the same point, after `omci_app`, just before the laser pins.
    `pon.led_spec` stays not offered. Stock prints a failure and carries
    on; in `odi init` it is an init failure.
30. **The OLT sees stock's software version, never odi's.** `odi system firmware
    install` leaves U-Boot's `sw_version0/1` alone, and the `flash` shim answers a `0`
    or unset one (stock `chk_swver.sh` fills both when both are `0`) with the model's
    own stock version (`MODEL_STOCK_VERSION`), a constant in `odi`, not the image's
    `/etc/version`. The ISP's OLT already accepted stock's string; a new one could trip
    the OLT's version checks or upgrade pushes. `omci.sw_version` overrides it when an
    ISP needs a specific one.

Settled by the owner (trial guard):

31. **A trial is healthy only with the host link up within the guard
    window.** The guard's health also requires the host link, read as the
    daemon's SerDes search reads it (port 0 up AND the second read of
    `0x021a78` == `0x111`, stock boa's check). A trial that never links to the host is rolled back at
    `system.trial_timeout` with `no host link (<what the read saw>)` as
    the reason ([The trial guard](upgrade.md#the-trial-guard)).
32. **A trial is healthy only once `br0` has received a unicast frame to
    its own MAC within the guard window**, in addition to the five
    checks above. A frame counts only if the kernel delivered it to this
    host (`PACKET_HOST` on an `AF_PACKET` socket bound to `br0`) and its
    destination is `br0`'s current MAC; broadcasts, multicasts and frames
    to a port's MAC don't. It proves a path from the host to the IP
    stack, which a link alone does not: with a port MAC that differs from
    `br0`'s, the 2.6.30 bridge never delivers the host's unicast to
    `br0`, and the stick is unreachable with the link up. The tester sends
    traffic during the window (a ping is enough); a trial with no host
    sending rolls back with `no unicast to br0 (link up, <n> other
    frames)` ([The trial guard](upgrade.md#the-trial-guard)).

Settled by the owner (login shell):

33. **Root's SSH login shell is yash; `/bin/sh` stays BusyBox ash.** yash
    for its programmable completion and line editing; boot scripts,
    `odi`'s own commands and the `ttyS0` console keep ash, and safe mode
    logs in with ash. An image whose login shell could not run is refused
    at build time ([Login shell](ssh.md)).
