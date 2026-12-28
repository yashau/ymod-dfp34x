# Firmware upgrade

`odi system firmware install --manifest <rootfs.bin.manifest> [<image>]`
does what [tools/flash-inactive-bank.sh](../../tools/flash-inactive-bank.sh)
does, without the script and without a copy in RAM, for images
`fw/build-image.sh` built:

```sh
scp rootfs.bin.manifest root@<stick>:/var/tmp/rootfs.manifest
ssh root@<stick> 'odi system firmware install --manifest /var/tmp/rootfs.manifest' < rootfs.bin
```

**Manifests.** Every image carries `/etc/odi/manifest`, and the build writes
a sidecar `<rootfs.bin>.manifest` next to it:

```
# odi image manifest (fw/scripts/assemble-rootfs.sh)
device = "dfp-34x-2iy3"               # the model's directory in fw/models/
version = "<fw/VERSION>+g<12 hex digits>"  # e.g. 0.1.0+g411080a1b2c3
commit = "<40 hex digits>"
build_time = <SOURCE_DATE_EPOCH: the commit's time>
payload_sha256 = "<sha256 of the tree>"
image_size = <bytes of rootfs.bin>    # sidecar only, from here on
image_sha256 = "<sha256 of rootfs.bin>"
partition_size = 2572288
padded_md5 = "<md5 of the image padded with 0xff to the partition>"
```

`payload_sha256` covers every file, directory and link in the image except
the manifest itself, in a canonical listing
([fw/scripts/payload-sha256.py](../../fw/scripts/payload-sha256.py));
`check-image.sh` recomputes it, and checks the sidecar against the image.
`odi version` prints the running image's manifest. The installer reads the
sidecar: an image without one, or for another device, is refused, so
`odi` installs only images built here.

1. The sidecar must parse, carry every key with a well-formed value, name this
   device (the model's directory in `fw/models/`) and the partition size it was
   built for; otherwise nothing is written. Keys a newer build adds are ignored.
2. The banks come from `/proc/mtd` (`k0`, `r0`, `k1`, `r1`) and the running
   one from `root=31:<N>` on the kernel command line.
3. If `sw_tryactive` is already 0 or 1 (a trial armed by `odi`, or by an
   OLT before `odi`), it refuses: reboot into that trial first.
4. If `sw_commit` is not the running bank (a trial boot not committed yet),
   the bank about to be written is the one a power cycle boots. So
   `nv.real setenv sw_commit <running bank>` comes before the first erase
   and is read back; if that fails, nothing is written. This commits the
   running trial, so it is refused while
   [the trial guard](#the-trial-guard) has not passed it.
5. The image (stdin, or the file) is streamed into the inactive rootfs MTD
   one erase block at a time, padded with `0xff`; the rest of the partition is
   erased; the image's size must equal `image_size` and the partition's MD5
   `padded_md5`, which binds the sidecar to these bytes. An image larger
   than the partition stops it.
6. The running kernel is copied to the inactive kernel MTD and checked (the
   kernel must match the rootfs's modules).
7. `nv.real setenv sw_tryactive <bank>`: the next boot tries the new bank
   once; a power cycle after that returns to the bank that ran the install.

Any failure before step 7 arms nothing ("bank N is not usable now") and
leaves the boot settings alone but for step 4's `sw_commit`. After the trial
boot works, `odi system firmware install --commit` sets `sw_commit` to the
running bank (nothing to do if it already is). `odi system firmware status`
prints what each bank holds, which one runs and is committed, whether this
boot is a trial and the guard's state. Its `olt version` is what the OLT is
told ([decision 30](decisions.md)), not what runs: odi never updates
U-Boot's `sw_version0/1`, so it can name an older stock release than the
stock base. Nothing else may
touch the bank variables: not the OLT, not `nv` from a shell.

The other bank's version is read from its rootfs partition by `odi` itself
(`fw/odi/src/image.c`), never by mounting it: a damaged image then costs a
`no valid image`, not a kernel fault. The partition is open only for each
read, so an install can write the bank meanwhile, and nothing is cached.

## The trial guard

U-Boot boots a `sw_tryactive` bank once, with the hardware watchdog armed
(`run en_wdt`), and the boot after that goes back to `sw_commit`. A kernel
that hangs is caught by the watchdog (with `system.watchdog` off, only until
`odi init`'s last step turns it off). A kernel that runs while its userland
is broken (no PON, no SSH, `odi init` failing) is not: the watchdog is kicked
by a kernel thread, so the stick would stay on the broken bank until someone
power-cycles it. The trial guard closes that gap.

A boot is a trial when the running bank (`root=31:<N>`) is not `sw_commit`.
Then `odi init` forks the guard before its first step (before the config
partition, before the watchdog flag). The guard checks every 5 seconds:

| Check | Healthy when |
|---|---|
| `odi init` | finished with no failures (`/var/run/odi/init-done` holds 0); a management rule the 2C3's switch refuses [is none](../models/dfp-34x-2c3/management.md#rules-to-the-cpu) |
| SSH | something listens on `ssh.port` (`/proc/net/tcp`, `tcp6`) |
| `odi daemon` | its pid in `/var/run/odi/daemon.pid` is alive |
| `omci_app` | running (`system.trial_omci`, default on: without it the stick does no PON) |
| Host link | up: port 0's link AND the SerDes status register `0x021a78` reading `0x111` on the second of two reads, stock boa's two-part check, which the daemon's host SerDes search also makes ([odi init and odi daemon](boot.md#odi-init-and-odi-daemon)) |
| Host unicast | `br0` has received at least one frame addressed to its own MAC (once is enough; kept in `/var/run/odi/trial-guard`) |

- All six at two checks in a row: the guard stands down. The trial keeps
  running; `odi system firmware install --commit` makes it permanent, and a
  power cycle before that still returns to the committed bank.
- `odi init` finishes with failures, or dies before writing its count: reboot at
  the next check, without waiting.
- Not healthy `system.trial_timeout` seconds (default 180) after the guard
  started: reboot. The reason goes to the kernel log and
  `/var/run/odi/trial-guard`. For the host link it says what the read
  saw: `no host link (port down)`, `(port unreadable)`, `(port up,
  SerDes status 0x...)` or `(port up, SerDes status unreadable)`. For
  the unicast it gives the link and what `br0` received instead:
  `no unicast to br0 (link up, 12 other frames)`, or `(link up, br0
  unreadable: <error>)`.
- `odi system firmware install --commit` stops an armed guard; so does a
  `sw_commit` that names the running bank (the environment is re-read at
  every check).

A reboot from the guard lands on the committed bank: U-Boot already reset
`sw_tryactive` to 2 before booting the trial.

### Reporting a failed trial

After the boot that goes back, `odi daemon` reports the version that failed
and why (`trialFailed`, [monitoring.md](../monitoring.md#what-is-not-fine)), until
the next install or `--commit`.

- `odi system firmware install` writes `/var/config/odi.trial` once, right
  after `sw_tryactive`: bank, version, the bank to go back to. The trial guard
  adds its reason just before it reboots; nothing else is written during a
  trial.
- No reason in it means the guard did not reboot the stick: a power cut, a
  reboot before `--commit`, or a hang the watchdog ended. The report says only
  that the guard recorded none.
- A power cut between `sw_tryactive` and the file, or an image armed by
  `tools/flash-inactive-bank.sh`, leaves no file: the armed image and the
  running trial are reported (`image`, `version not recorded`; `trial`), the
  return to the old bank is not.
- The first boot back moves the file to `/var/run/odi/trial-failed` (RAM), so
  one more reboot ends the report.

The host link is required because a trial that never links to the host
carries no traffic and cannot be reached to commit it, which is no better
than a broken userland ([decision 31](decisions.md)). The `auto` search
reaches 7, the last of its first round, about 70 s after `odi init` when no
boot has kept a mode, and the worst case (a kept mode the host no longer
takes) about 120 s after it, inside the default 180 s.
A trial on a bench with no host plugged in rolls back; plug the host in
first.

A link is not enough either: the host's traffic must reach the stick's IP
stack. If `br0`'s MAC is not one the bridge takes as its own (on the
2.6.30 bridge a frame is delivered locally only when its destination is
a port's MAC), the host's unicast to `br0` is forwarded or dropped, never
received: the link is up, broadcasts and ARP requests arrive, and the
stick cannot be reached ([decision 32](decisions.md)). So the guard also waits for one
unicast frame to `br0`'s own MAC. It opens an `AF_PACKET` socket bound to
`br0` (every protocol, a 2 KiB receive buffer, the first 14 bytes of each
frame read) and counts a frame only when the kernel marks it for this
host (`PACKET_HOST`) and its destination is `br0`'s current MAC
(`/sys/class/net/br0/address`, re-read at every check). Broadcasts,
multicasts, frames the stick sends and frames to a port's MAC don't
count. A frame on `br0` with `PACKET_HOST` is one the bridge passed up to
the IP stack, which is what has to work. After the first one the socket
is closed. Interface counters can't tell: `br0`'s `rx_packets` counts
broadcasts and multicasts, and the IP counters in `/proc/net/snmp` are
for every interface, `lo` included. Any unicast does: a ping, the
tester's SSH, the router's ARP reply or DHCP. A host that links but
never sends anything to the stick in the window rolls the trial back.

Why 180 seconds: nothing the guard checks needs the PON to range. The stock
firmware's full time to service after a power cycle is about 3 minutes
(boot, ranging, OMCI provisioning: [calix-axos.md](../olts/calix-axos.md#timing)),
and `odi init`, dropbear, `odi daemon` and the `omci_app` process are all up
well inside the first minute of that, so 180 s from the guard's start is
about three times what a healthy boot needs. It also bounds the outage: a
broken trial is back on the committed bank in roughly the time a stock power
cycle takes to come back. `system.trial_timeout` takes 60 to 3600 seconds.

`odi system firmware status` on a trial boot:

```
trial       yes: bank 1 runs once; a reboot returns to bank 0
guard       armed: reboots in 141 s unless healthy (timeout 180 s)
  health    init ok, ssh ok, daemon ok, omci_app missing, host link down (port down), host unicast none yet
  keep it:  odi system firmware install --commit
```

then `guard       stood down: the boot was healthy`, `guard       stopped:
committed` or `guard       rebooting: <reason>`.
`sw_version<bank>` (what the OMCI software-image ME reports in generic
mode) is left alone: the OLT keeps seeing stock's version string, never
odi's ([decision 30](decisions.md)).

The config is shared, so both banks must accept the same `odi.toml`:
unknown keys (a newer bank's, or ones an older bank had and this one
dropped, such as `switch.aging`) are kept and reported, not rejected.
