# First flash of yMod (2IY3)

A runbook for putting yMod ([README](../../../README.md), [docs](../../README.md)) on a
DFP-34X-2IY3 for the first time, testing it, and keeping it or going back. On a 2C3 the
way is the same but for [these differences](../dfp-34x-2c3/first-flash.md): read them
first. It is written for someone with the stick, this repository and no other context.
Work through it in order; each step says what you should see. When something differs,
stop, keep the output and report it: don't improvise a fix on the stick.

The order goes from no risk to some:

| Stage | Changes the stick? |
|---|---|
| [1. Look](#1-look) | no |
| [2. Back up](#2-back-up) | no |
| [3. Probe odi from RAM](#3-probe-odi-from-ram) | no (RAM only) |
| [4. Build the image](#4-build-the-image) | no (your machine) |
| [5. Write the inactive bank](#5-write-the-inactive-bank) | writes the bank that is **not** running; boot settings: a one-time trial |
| [6. Trial boot](#6-trial-boot) | reboots into the new bank once; drops the internet for a few minutes |
| [7. Checks on the new firmware](#7-checks-on-the-new-firmware) | no |
| [8. Keep it, or go back](#8-keep-it-or-go-back) | commits a bank |

## Rules

Read [AGENTS.md](../../../AGENTS.md) first. What matters most here:

- **One telnet session.** Stock has telnet only, and allows one session. A
  connection dropped without a clean login (a port scan, a TCP probe) holds
  the slot, and telnet is blocked until a reboot: never probe port 23, use the
  bridge below. Don't log in while the stick is still booting: wait for ping,
  then about a minute more. On yMod, one SSH call at a time, every call
  wrapped in `timeout`.
- **Ask the owner before every reboot.** A reboot drops their internet for
  about 3 minutes (boot, PON ranging, OMCI provisioning). Don't conclude a
  boot has failed before 3 minutes are up, except where this runbook says so.
- **Never write the running bank.** `tools/flash-inactive-bank.sh` checks
  this itself; don't write partitions by hand.
- **Don't change settings.** No `flash set`, `mib set`, `odi set`, `odi
  unset`, `odi config apply`, `odi show counters --clear`, no `diag` command
  that sets anything. Three changes lock management out until a power cycle
  or worse (VLAN filtering with PVID 0, a SerDes mode the host can't link
  with, a MAC without its matching `MAC_KEY`); none of them is needed here.
- **Keep identities private.** Backups, `odi show identity`, the GPON serial,
  MACs and passwords stay with the owner. Never commit, paste or upload them;
  in what you send back, replace them with placeholders (`ABCDxxxxxxxx`).
- **Stock's shell is BusyBox 1.12**: no `head`, `tail`, `sort`, `od`, `touch`,
  `dmesg` or `wc`. Filter on your machine.
- **Images and dumps are never published or committed** (the image contains
  the vendor's binaries).

## Before you start: it's the ISP's OLT

The stick is tested on the owner's real fibre, against their ISP's live OLT;
there is no test OLT. So:

- **Each trial boot drops the WAN for minutes**, and the ISP's BNG may
  refuse a new PPPoE or DHCP session until the stale one times out, which can
  stretch the outage past the boot itself. Log PPPoE off before the reboot
  ([Planned reboots](../../routers/mikrotik.md#wan)).
- **Never reboot in a loop.** Repeated reboots, `omci_app` restarts or fibre
  pulls make the ONU flap on the OLT, and some ISPs flag or disable a
  flapping ONU: one trial, its checks, then a decision.
- **Never change the PON side** during a first flash: the GPON identity
  (serial, PLOAM password, LOID), the MAC and `MAC_KEY`, the OLT mode and
  other OMCI options stay exactly as the stick already has them. The new
  firmware imports them from the stock settings on its first boot; check the
  import (stage 7), never edit it.

**A stick as shipped** (serial `XPON...`) needs no setup on stock: yMod is
always a bridge, and the identity goes into `odi.toml`. Run the trial with the
fibre out, so the factory serial never reaches the OLT, and skip the checks
that need the PON. After the commit, set
[`[identity]`](../../odi-toml.md#identity) (the ONT's serial and password; `mac` and
`mac_key` stay on `auto`), [`[omci]`](../../odi-toml.md#omci) and
[`[vlan]`](../../odi-toml.md#vlan), for example as for [Calix](../../olts/calix-axos.md) or
[Huawei](../../olts/huawei.md), reboot, put the fibre in and check that the PON reaches
O5 (stage 7, check 3).

## Prerequisites

- The stick in its host (router SFP cage), reachable at its management
  address. Below it is `$STICK`; the examples use `10.0.2.1`. As shipped it is
  `192.168.1.1/24`, login `admin` / `admin`; give the router an address in that
  subnet ([mikrotik.md](../../routers/mikrotik.md#stick-management)).
- A Linux or macOS machine (or WSL) on the same network with Docker, git,
  Python 3, an OpenSSH client and about 5 GB free. The first build compiles a
  cross toolchain: 15 to 25 minutes.
- This repository at the commit you were asked to test (`git status` clean).
- An ssh-ed25519 key pair ([making one, several
  keys](../../odi-toml.md#adding-ssh-keys)); its public key goes into the image. It
  is the only way into the new firmware besides the serial console (no
  passwords).
- Optional but useful: a serial console on the stick's `ttyS0` pins. The
  new firmware gives a root shell there without a password and prints its boot
  log there.
- A working directory for this run, kept private:

  ```sh
  mkdir -p ~/first-flash/backup && cd ~/first-flash
  export STICK=10.0.2.1 REPO=~/ymod-dfp34x
  ```

## 1. Look

Stock has telnet only: run the bridge once, in its own terminal, and send every
command through it. It prompts for the telnet password, or takes it from the
script `STICK_ASKPASS` names.

```sh
python3 $REPO/tools/stick-telnet-bridge.py serve      # leave running
old() { python3 $REPO/tools/stick-telnet-bridge.py run "$*"; }
old 'cat /proc/cmdline; cat /proc/mtd; cat /etc/version'
```

A command may take 60 s; run longer ones in the background, as stage 5 does.
The bridge doesn't survive a reboot of the stick: stop it with Ctrl-C, and
start it again once stock has been back for a minute.

If the bridge's session is reset on its first command (seen after a factory
reset), power-cycle the stick and use `tools/stick-telnet-oneshot.py`, which
logs in and out for each command. It has `run` and `push`; `stick-nc.py` needs
the bridge.

Expected: `/proc/cmdline` contains `root=31:5` (bank 0 is running) or
`root=31:7` (bank 1), and `/proc/mtd` lists these partitions with these
sizes (the 2C3 has the same; the erase-size column doesn't matter; stop if a name,
number or size differs):

| Line starts | Size (hex) | Name |
|---|---|---|
| `mtd3:` | `0003c000` | `"config"` |
| `mtd4:` | `0014c000` | `"k0"` |
| `mtd5:` | `00274000` | `"r0"` |
| `mtd6:` | `0014c000` | `"k1"` |
| `mtd7:` | `00274000` | `"r1"` |

Then make sure it is a 2IY3, whatever it was sold as; a 2C3 has the same
partitions but another kernel and forwarding engine:

```sh
old 'ls -d /proc/rg; grep MemTotal /proc/meminfo'
```

The name in the SFP's EEPROM, which a router shows as the part number, doesn't
help: a 2IY3 calls itself `DFP-34X-2C2` there.

Expected: `/proc/rg` exists and `MemTotal` is 23296 kB. A 2C3 has no
`/proc/rg` and 27528 kB: go on with [its page](../dfp-34x-2c3/first-flash.md), as a
2IY3's image is not for it. Stop if
`/etc/version` does not start with `V1.1.4-250620`, the only stock version yMod has been
built on and tested with.

The two banks can hold different firmware versions, and a rootfs's kernel
modules must match its kernel: kernel and rootfs are always written together.

Then the boot settings:

```sh
old 'nv getenv sw_active; nv getenv sw_commit; nv getenv sw_tryactive'
```

`sw_commit` is the bank of every normal boot; `sw_tryactive` 0 or 1 boots that
bank once, then goes back to `2`. `sw_commit` should name the running bank (if
it doesn't, the script in stage 5 sets it) and `sw_tryactive` should be `2`. If
it is 0 or 1, a trial is already armed: stop and report.

Write down: the version, the running bank, the three variables.

## 2. Back up

Both banks (kernel and rootfs) and the config partition, each checked against
the stick's own MD5. This is the way back from anything below, so don't skip
it, and keep the files private (the config partition holds the stick's
identity).

Reading every partition fills stock's little RAM and can stall a busy stick for
a while, dropping the line. Do it some time before the flash, not right before.

With the bridge running:

```sh
python3 $REPO/tools/stick-nc.py dump backup config:3:3c000 k0:4:14c000 r0:5:274000 \
    k1:6:14c000 r1:7:274000
```

Expected: every partition's two MD5s are equal (`stick-nc.py` compares them
itself and says so), and the sizes are exact: `config.bin` 245,760 bytes,
`k0.bin`/`k1.bin` 1,359,872, `r0.bin`/`r1.bin` 2,572,288. Then:

```sh
(cd backup && md5sum *.bin > MD5SUMS && sha256sum *.bin >> MD5SUMS && cat MD5SUMS)
```

Copy `backup/` somewhere off this machine too.

**Which rootfs to build from.** `tools/flash-inactive-bank.sh` copies the
*running* kernel to the new bank, and the image takes the vendor's kernel
modules from the dump, so the dump must be the rootfs of a bank whose kernel
is identical to the running one. Compare `k0.bin` and `k1.bin` in `MD5SUMS`:
the running bank's own `r<N>.bin` always qualifies. If both kernels are
identical, either rootfs works. Call the chosen file `backup/rN.bin` below.

## 3. Probe odi from RAM

Before anything touches flash, check that `odi` reads the hardware the way
the vendor's `diag` does. The new firmware has no `diag`, so this comparison
is only possible now. Nothing is written: the binary runs from `/var/tmp`
(RAM) and only reads.

Build `fw/out/odi` (and BusyBox and dropbear; the first run builds the
toolchain image):

```sh
export MODEL=dfp-34x-2iy3      # for every build below
(cd $REPO && fw/build.sh) 2>&1 | tail -5
```

Expected last lines: `smoke: all passed`, `test-image: all passed` and a
listing of `fw/out/` with `busybox`, `dropbearmulti` and `odi`.

Copy it to the stick and run it:

```sh
python3 $REPO/tools/stick-nc.py push $REPO/fw/out/odi
old 'chmod 755 /var/tmp/odi'
old '/var/tmp/odi --version'
old '/var/tmp/odi probe' > probe.txt
old '/var/tmp/odi probe -v' > probe-v.txt
```

Expected: `odi <fw/VERSION>+g<commit>` (for example `odi 0.1.0+g411080a1b2c3`:
the first 12 hex digits of the commit you built, `.dirty` after it if the tree
had changes), then `probe.txt` with one block per call. Compare each block with
its `diag` command exactly as the table in [Testing on a
stick](../../design/stick-tests.md#testing-on-a-stick) says (the `rg_*` blocks
in [its RG part](stick-tests.md#the-rg-blocks-of-odi-probe); one `diag` call at
a time through `old`, full command lines only: bare `diag` is interactive and
holds the session), and fill in a match/mismatch line per block. Then:

```sh
old '/var/tmp/odi show; /var/tmp/odi show pon; /var/tmp/odi show optics' > show-old.txt
old 'rm -f /var/tmp/odi'
```

A mismatch doesn't stop the run (the RTDRV values are only displayed by
`odi` today), but record it with the block's `raw` line and `diag`'s output.

## 4. Build the image

```sh
cd $REPO
fw/build-image.sh ~/first-flash/backup/rN.bin ~/.ssh/id_ed25519.pub ~/first-flash/rootfs.bin \
  2>&1 | tee ~/first-flash/build.log | tail -14
```

The keys file must hold ssh-ed25519 keys only: dropbear is built without RSA
and ECDSA, and the build stops at once on any other key type.

Expected (the sizes and counts move with the commit, and the MD5 is your own):

```
rootfs: 2080768 bytes, partition 2572288, 491520 free
size of each part packed alone (LZMA, 128 KiB blocks):
  vendor keep set (lib, OMCI, etc)    1056768
  vendor laser tools                   110592
  busybox                              331776
  dropbearmulti                        155648
  sftp-server                           65536
  odi                                  204800
  yash (with libtinfo)                 204800
  yash completion (/usr/share/yash)     12288
  fw/image/root + keys                   4096
expected padded md5: <32 hex digits>
manifest: /img/rootfs.bin.manifest
check-image: 361 entries, tree in /img/rootfs.bin.tree
check-image: ok (5 audited binaries, 135 vendor ELFs from the keep list, 1 empty libmib, all NEEDED present, manifest verified, root's shells /bin/yash /bin/sh and the console's /bin/sh run, sftp-server at /usr/libexec/sftp-server, scp)
```

Next to `rootfs.bin` the build writes `rootfs.bin.manifest`: the device, the
version and commit, the build time, the payload's sha256 (the same lines the
image carries as `/etc/odi/manifest`), and the image's size, sha256 and
padded MD5. Keep it with the image: installing a later image from the new
firmware needs it.

Any `assemble:` or `check-image:` error stops here: report it.

The build is reproducible: the same commit, dump and key file give the same
bytes. Check it, and record what you built:

```sh
fw/build-image.sh ~/first-flash/backup/rN.bin ~/.ssh/id_ed25519.pub ~/first-flash/rootfs-2.bin > /dev/null 2>&1
sha256sum ~/first-flash/rootfs.bin ~/first-flash/rootfs-2.bin      # must be equal
git rev-parse HEAD; git status --short                              # commit, and nothing listed
rm ~/first-flash/rootfs-2.bin
```

`rootfs.bin.flash.sh`, also next to it, is stage 5's script for this image.

## 5. Write the inactive bank

`rootfs.bin.flash.sh` (`tools/flash-inactive-bank.sh`, made for this one image)
runs on the stick: it writes the image to the
bank that is not running, copies the running kernel next to it, checks both
against their MD5s, and arms a one-time trial boot (`sw_tryactive`). It never
touches the running bank. It refuses, with nothing written, on a stick whose
kernel or `/etc/version` is not the 2IY3's stock `V1.1.4-250620`, and for any
other image. If `sw_commit` is not the running bank, it sets it
to that before erasing anything (`sw_commit was not the running bank: set to
N`), or stops with nothing written: a power cut or a failed trial then always
ends on the running bank. If anything fails before the last step, no other
boot setting changes.

The image (about 2 MB) is in `/var/tmp`, in RAM, only until the script has
written it. Stock may have less free than that, above all after days of uptime
or right after the backup; the stick then stalls and the line drops. Look
first, and free some:

```sh
old 'grep MemFree /proc/meminfo'
old 'killall boa; killall dnsmasq; echo 1 > /proc/sys/vm/drop_caches; grep MemFree /proc/meminfo'
```

That stops the web UI and the DNS proxy until the next boot. Push with at least
4 MB free.

The bridge times out on long commands, so run the script in the background and
poll:

```sh
cp rootfs.bin rootfs-mod.bin; cp rootfs.bin.flash.sh flash.sh
python3 $REPO/tools/stick-nc.py push rootfs-mod.bin flash.sh
old '(sh /var/tmp/flash.sh > /var/tmp/flash.log 2>&1; echo EXIT=$? >> /var/tmp/flash.log) &'
old 'cat /var/tmp/flash.log' | tee flash.log     # repeat every 20 s until EXIT= appears
```

Expected (here bank 1 running, bank 0 written; the numbers swap otherwise):

```
running bank 1, writing bank 0 (mtd4 kernel, mtd5 rootfs)
erasing rootfs mtd5
rootfs md5 <padded-md5> (want <padded-md5>)
erasing kernel mtd4, copying /dev/mtdblock6
kernel md5 <md5> (want <md5>)
armed: sw_tryactive=0, sw_commit=1
reboot to try bank 0; commit afterwards with: nv setenv sw_commit 0
```

(Ignore the last line's commit advice: on the new firmware the commit is
`odi system firmware install --commit`, stage 8; its `nv` refuses bank
variables.) An `ERROR:` line means nothing was armed; report it. Write down
the trial bank (the one written) and the committed bank (the running one).

## 6. Trial boot

**Ask the owner** before this: the internet drops for a few minutes.

**On a Calix line** the router needs no static ARP entry for the stick: the
rate-limiter patch turns Calix's 0-kbps broadcast meter into a 16-kbps one,
which lets the router's ARP through
([calix-axos.md](../../olts/calix-axos.md#management)).

```sh
old reboot
```

The bridge loses its session; stop it with Ctrl-C.

What happens:

1. U-Boot boots the trial bank once, with the hardware watchdog armed, and
   resets `sw_tryactive` to 2, so any reboot after this lands on the
   committed (old) bank.
2. `/etc/init.d/rcS` mounts the base filesystems and runs `odi init`. On a
   trial boot `odi init` first starts the **trial guard**, then mounts the
   config partition, imports the stock settings (`lastgood*.xml`, which stays
   untouched) into `/var/config/odi.toml` on this first boot, loads the
   OMCI driver, sets up management on `br0` at the same address as before,
   starts `omci_app` and writes SSH's authorized keys.
3. `init` starts `odi daemon` and `odi sshd` (dropbear, key-only, port 22,
   the same host key as before: it lives in the config partition).

The trial guard checks every 5 s that `odi init` finished with status 0, that
SSH listens, that `odi daemon` runs, that `omci_app` runs and that the host
link is up (port 0 up and the SerDes status register at `0x111`, the check
the daemon's SerDes search makes), and that `br0` has received at least one
unicast frame addressed to its own MAC (broadcasts don't count: this proves
your traffic reaches the stick's IP stack). When all six hold at two checks
in a row it **stands down** (the trial keeps running; it's
yours to commit). If `odi init` fails it reboots at its next check; if the boot isn't
healthy **180 s** after the guard started (`system.trial_timeout`, default
180, range 60 to 3600; `system.trial_omci`, default on, makes `omci_app` part
of "healthy"), it reboots. Either reboot returns to the committed bank. Don't
change either key in this run: `odi.toml` doesn't exist before this boot, so
the defaults apply.

**Send traffic to the stick during the window**: the `ping $STICK` below is
enough, and so is an SSH attempt. A trial on a bench with no host, or with a
host that never sends anything to the stick, is not healthy and rolls back.

The new firmware's login is **root with your key**:

```sh
new() { timeout "${T:-30}" ssh -o ConnectTimeout=8 -o BatchMode=yes -o StrictHostKeyChecking=accept-new "root@$STICK" "$@"; }
```

Root's login shell is yash, so the commands below run in `yash -c`; an
interactive `ssh root@$STICK` gets yash with Tab completion, and the serial
console (and SSH in safe mode) BusyBox ash
([Login shell](../../design/ssh.md)). Files go both ways with
`scp` and `sftp` (and SFTP clients such as WinSCP, FileZilla, Termius), for
example `scp probe.txt root@$STICK:/var/tmp/`. Stock has
neither: there, files go through `tools/stick-nc.py`.

Start polling about 40 s after the reboot (`ping $STICK` shows when it's
back), then:

```sh
new 'cat /proc/cmdline; odi system firmware status'
```

Expected within the first minute or so: `root=31:<trial bank>` and

```
running     bank 0 (mtd4 kernel, mtd5 rootfs)
banks       0: yMod <version> (running); 1: stock V1.1.4-250620 (committed)
olt version V1.1.4-250620
trial       yes: bank 0 runs once; a reboot returns to bank 1
guard       armed: reboots in 141 s unless healthy (timeout 180 s)
  health    init ok, ssh ok, daemon ok, omci_app ok, host link ok, host unicast ok
  keep it:  odi system firmware install --commit
```

and, a few seconds later, `guard       stood down: the boot was healthy`.
No bank is marked `trial at the next boot`: U-Boot has already reset
`sw_tryactive`. `olt version` stays stock's version string, so the OLT sees
what it already accepted.

**If SSH doesn't answer**, or the stick is reachable but `ssh root@` is
refused, wait: within 180 s of boot (plus about a minute of boot) the guard
reboots it, and about a minute after that the old firmware answers ping again.
A minute later, start the bridge again. Then check `old 'cat /proc/cmdline'`
shows the committed bank, and report: how long until the reboot, what you saw on the console if wired
(`no unicast to br0 (link up, ...)` in the guard's reason means the link
came up but nothing you sent reached the stick), and whether ping answered
during the trial. Don't retry the trial without being
asked.

**If `status` shows `guard       rebooting: <reason>`**, copy the line (and
`new 'cat /var/log/odi-init.log'` if you get it in time); the stick goes back
to the old bank by itself.

## 7. Checks on the new firmware

All read-only; run them in this order, one SSH call each, and save each
output to a file (names in brackets). Mask identities before sending.

1. Boot and init [`init.txt`]:

   ```sh
   new 'cat /proc/cmdline; odi version; cat /var/run/odi/init-done; cat /var/log/odi-init.log'
   ```

   Expected: the trial bank's `root=31:<N>`; `odi version` showing `odi`
   and `image` as the version you built, `commit` and `device dfp-34x-2iy3`
   as in `rootfs.bin.manifest`; `0`; and a log of
   `odi init: <step>` lines ending in `odi init: done, 0 failures`. On the
   first boot the config step says `odi init:   imported N stock settings
   into /var/config/odi.toml`. The `odi init: RG`, `odi init: OMCI driver` and `odi init: management`
   steps show no `failed` line, and the management step names `RG LAN
   interface 0:` with the management address and has a `management trap:
   LAN port -> <br0's MAC> to the CPU (action 4)` line. The `odi init: laser pins`
   step has no `CRIT:` line under it ([decision 17](../../design/decisions.md)).

2. Status [`status.txt`]:

   ```sh
   new 'odi system firmware status; odi show status'
   ```

   Expected: `guard       stood down: the boot was healthy`; `management`
   is the address you reach it on; `omci_app    running (pid N)`.

3. PON and optics, after 3 minutes from boot [`pon.txt`]:

   ```sh
   new 'odi show pon; odi show optics; odi show omci'
   ```

   Expected: O5 (operation) on a working fibre, receive power in the same
   range as in `show-old.txt`, and `omci_app`'s arguments (secrets masked).
   Also ask the owner whether their internet works again.

   VLAN: `odi show status`'s `vlan` line shows what the OLT expects on the
   LAN side. With `vlan.mode = "auto"` the router tags that VLAN. For an
   untagged router on a single-VLAN service, set `vlan.mode = "pvid"` and
   `vlan.vid` to the PON-side VID the line names (`-> PON 91`), never the
   LAN-side one ([odi-toml.md](../../odi-toml.md#vlan)).

   **The PON must reach O5.** It is the check that `odi init` clears the
   laser's TX-disable and TX-power pins as stock does (decision 17). If
   the stick stays below O5 where stock reached it, with transmit power
   absent or far below `show-old.txt`, stop: send `init.txt` and
   `pon.txt` and let the trial guard take the stick back to stock.

4. Config [`config.txt`]:

   ```sh
   new 'odi config show startup; odi config show applied --all'
   ```

   Expected: the imported settings (identity, VLAN mode, SerDes mode,
   management address) match the stock firmware's (the owner can compare with
   the stock web UI or `flash get` on the old firmware). Mask the identity
   section before sending.

5. Processes and memory [`mem.txt`]:

   ```sh
   new 'ps; cat /proc/meminfo; for p in $(pidof omci_app) $(cat /var/run/odi/daemon.pid); do grep -E "Name|VmRSS|VmData|RssAnon" /proc/$p/status; done'
   ```

   Expected: `init`, `odi daemon`, `odi sshd`/`dropbear`, `omci_app`, the
   console shell and kernel threads; nothing from the stock list (`configd`,
   `boa`, `systemd`, `udhcpd`, `dnsmasq`, `inetd`, `telnetd`). Report
   `MemFree` and the `VmRSS` lines as they are.

6. Kernel log [`dmesg.txt`]:

   ```sh
   new 'dmesg'
   ```

   Look for `odi:` lines, oopses, `Illegal instruction`, `segfault`,
   `Unable to handle kernel`. Send it whole.

7. A second SSH key check: a login with a key that is *not* in the image must
   be refused (`ssh -i <other key> root@$STICK true` fails with `Permission
   denied (publickey)`), and a password login must not be offered.

8. The login shell [`shell.txt`]: `ssh root@$STICK` (interactive), then
   `echo $YASH_VERSION`, `odi <Tab><Tab>`, Up for the last command, and
   `grep -E 'VmRSS|VmHWM' /proc/$$/status; grep MemFree /proc/meminfo`.
   Expected: the version, `odi`'s commands with descriptions, the
   history, and the memory lines as they are.

Leave it running for a while (an hour if the owner agrees) and repeat checks
2 and 3, then decide with the owner.

## 8. Keep it, or go back

### Keep it

Only when every check passed and the owner agrees:

```sh
new 'odi system firmware install --commit; odi system firmware status'
```

Expected: `committed: bank N boots from now on` and then `trial       no
(bank N is committed)`. From now on the old firmware stays in the other bank
untouched, and later images go in with `odi system firmware install
--manifest <rootfs.bin.manifest>`
([odi-cli.md, system firmware](../../odi-cli.md#system-firmware)),
not with `tools/flash-inactive-bank.sh`.

If the owner agrees to one more reboot, check that it comes back on the same
bank (`root=31:<N>`), with `trial       no` and checks 1 and 2 as before.

### Go back before committing

Any reboot or power cycle returns to the committed bank:

```sh
new reboot
```

then, about 2 minutes later, start the bridge again ([stage 1](#1-look)):
`old 'cat /proc/cmdline'` shows the committed
bank and the old firmware behaves as before (the config partition now also
holds `odi.toml`, which the old firmware ignores; its `lastgood*.xml` was
never written).

### Go back after committing

The old firmware is still in the other bank. Boot it once as a trial (the one
time `nv.real` is used by hand; the new firmware's `nv` refuses bank
variables on purpose):

```sh
new 'nv.real setenv sw_tryactive <old bank>; nv.real getenv sw_tryactive'
new reboot
```

When it's up and works, start the bridge again and commit it with its own `nv`
(the real one there):

```sh
old 'nv setenv sw_commit <old bank>; nv getenv sw_commit'
```

If it doesn't come up, the next power cycle returns to the new firmware.

On a Calix line, stock with `DEVICE_TYPE=0` (bridge) stops answering a few
seconds after the fibre goes in: boot it with the fibre out to reach it.

### Restore a bank from the backup

Only if a bank's contents are lost, and only for the bank that is **not**
running. From the old firmware (`root=31:5` running means bank 1 is the
inactive one: kernel `mtd6`, rootfs `mtd7`; `root=31:7` means bank 0: `mtd4`,
`mtd5`), write the rootfs with the script (it also copies the running kernel,
which is right when both kernels in `MD5SUMS` are identical):

```sh
cp backup/r<inactive>.bin rootfs-mod.bin
sh $REPO/fw/scripts/flash-script.sh rootfs-mod.bin dfp-34x-2iy3 > flash.sh
python3 $REPO/tools/stick-nc.py push rootfs-mod.bin flash.sh
old '(sh /var/tmp/flash.sh > /var/tmp/flash.log 2>&1; echo EXIT=$? >> /var/tmp/flash.log) &'
old 'cat /var/tmp/flash.log'          # repeat every 20 s until EXIT= appears
```

Then reboot into the trial and commit with `nv setenv sw_commit <bank>` as above. The new firmware
can't do this: `odi system firmware install` only takes images built here,
with their manifest, and a backup has none. From the new firmware, first go
back to the old one ([after committing](#go-back-after-committing)) and
restore from there. If the backed-up kernels differ, report before writing
anything. The config partition is never restored by hand: ask the owner.

## Debug image

When a trial boot fails without a console (no network, then a reboot back to
the old bank), the normal image leaves nothing behind: its log was in RAM.
The debug image is the same firmware plus a boot log on the config partition,
which the old firmware still mounts after the fallback. Use it only when you
were asked to, for trial boots: never keep it (no `--commit`).

### Build it

As in [stage 4](#4-build-the-image), with `ODI_DEBUG=1`:

```sh
cd $REPO
ODI_DEBUG=1 fw/build-image.sh ~/first-flash/backup/rN.bin ~/.ssh/id_ed25519.pub ~/first-flash/rootfs-debug.bin \
  2>&1 | tee ~/first-flash/build-debug.log | tail -14
```

Its version is `<fw/VERSION>-debug+g<commit>` (`odi --version`, the
manifest). The build refuses to mix flavours: a debug image with a normal
`odi`, or the other way round. Without `ODI_DEBUG` the build is the normal
image, byte for byte. Write and boot it as in stages 5 and 6.

### What it does differently

- `odi init` sets `/proc/watchdog/watchdog_flag` to 1 right after starting
  the trial guard, instead of last, so that the guard's timeout, not the
  hardware watchdog, ends a trial that goes wrong.
- `odi init`'s output, `rcS`'s stages, each start of `odi daemon` and
  `odi sshd` by `init`, and a shutdown through `init` go to
  `/var/config/odi-debug/boot-<n>.log`, each line stamped with the uptime
  (`[    12.345]`) and synced to flash as it is written. Every `odi init` step
  gets a line with its duration and how many problem lines it printed.
- Before odi reboots the stick (the trial guard, a config apply), it writes
  `reboot: <reason> at up <s> s` there. **A log that ends without a
  `reboot:` line ended in a watchdog reset, a kernel panic or a power cut.**
- `/etc/odi/debug.sh snap` reads the GPON state every second for the
  first 30 minutes of uptime (`pon O5 operation sd=1 sync=1 alarms=none
  rx=-21.90dBm`: O-state, signal, sync, alarms such as LOS, rx power). The
  first reading and every change of O-state go into `boot-<n>.log`
  (`pon: O1 -> O5: ...`), and a change starts a **fast window**: a snapshot
  every second for 30 s in `/var/config/odi-debug/fast-<n>.log` (see below).
  A window starts a file of its own and stops early at 7 KiB, about 10 to
  15 s (`debug.sh: fast window ends at +<s> s: <bytes> bytes, 7168 at
  most`), so the ring keeps the window before the newest whole. A change
  during a window carries it on (its `+<s>` keeps counting from the first
  change).
- A change to O5 also starts the **O5 capture**, into
  `/var/config/odi-debug/pon-<n>.log` (`boot-<n>.log` says `debug.sh: O5:
  into pon-<n>.log /proc/omci devMode and l2 and the state now, 10 s and 30
  s later (the state whole the boot's first time, else what changed), the
  kernel log now and 10 s later, counters every 1 s for 20 s`):
  - At once, 10 s and 30 s later, right after each dump's header and PON
    state line, OMCI's view: `/proc/omci/devMode` and `/proc/omci/l2` (the
    OLT's classification rules, `OMCI L2 Service Rule ...`). `omcidrv`
    answers a read of either with nothing and prints the answer to the
    kernel log, so `debug.sh` writes a marker line to `/dev/kmsg` before and
    after each read and takes what the kernel logged between them from
    `dmesg`, without timestamps; at most 150 lines, each cut at 120 bytes.
    Each is printed in full (`-- omci l2:` and its lines) when it differs
    from the last one printed this boot, else as `-- omci l2: the same as at
    <uptime>`; `-- omci l2: none` when the entry doesn't exist.
  - At once, the whole state (`== [<uptime>] pon dump +<s> s`, `odi
    debug-probe pon`): the PON state line; storm control,
    its meters and the MIB counters; the bridge-mode reads below; the switch's
    whole VLAN table and RG's, as runs of VLANs that read the same (`vlan
    2-4095: member=0x9 untag=0x0 fid=1`, `rg-vlan 1: ivl=0 member=0x9
    untag=0x9`); every switch and RG share meter, as runs (`meter
    0-7: rate=1000 ifg=0 mode=pps`, `rg-meter 0-7: rate=2000 ifg=1`; RG's
    only as many as the switch has, as RG logs a
    `RT_ERR_RG_SHAREMETER_GET_FAILED` line for each meter it lacks, and
    none after one it refuses: `rg-meter 16: ?(...); the rest not read`); the
    switch ACL entries in use (`acl 95 template=0 ports=0x4 fwd=0 act=0
    to=0x0`); `brctl showmacs br0`; `eth0`, `eth0.2` and `br0`'s MAC, flags
    and counters and the IP, ICMP and UDP counters (`path ...`, `snmp ...`,
    as in `link-<n>.log`); the ARP table (`arp ...`).
  - 10 s and 30 s later, what changed since: the dump's header and PON
    state line, then `-- changed since the first dump:`, the lines of the
    first dump that are gone (`- path eth0.2 ... flags=0x1103 ...`) and the
    new ones (`+ path eth0.2 ... flags=0x1003 ...`). The VLAN tables and
    meters, which rarely change, are in the first dump only, so all three
    fit the file. A later O5 in the same boot (the ONU re-ranged, say after
    an `omci_app` restart) starts another capture whose dumps, its first
    included, are all what changed since the boot's first dump.
  - At once and 10 s later, the kernel log (`-- kmsg (bridge, eth0, ports,
    rg; last 12):`), read before OMCI's floods push O5's lines out of the
    kernel's ring: without the `wanif[...]` lines and pf_rg's rule dumps
    (`UNI ports:`, `TagVID:`, `====`...), only the lines with `br0:`,
    `eth0`, `port`, `entering` or `rg` (such as `br0: port 1(eth0.2)
    entering disabled state`); the last 12, each cut at 120 bytes. RG's
    failed share meter reads (`RT_ERR_RG_SHAREMETER_GET_FAILED`) are left
    out and counted (`kmsg: 30 RT_ERR_RG_SHAREMETER_GET_FAILED lines in the
    ring, left out`); the snapshots' kernel lines leave them out too.
  - Every second from O5 to 20 s after, one line of counters (`[<uptime>]
    +<s> eth0.2 rx=... tx=... br0 rx=... tx=... lan in=... out=... drop=...
    tpD=... cpu in=... out=... icmp echo=... reply=... br0 ports=1 eth0.2
    brport=yes promisc=yes`, `odi debug-probe counters` and sysfs): packets
    in and out of `eth0.2` and `br0`, the LAN port's unicast, multicast and
    broadcast packets in and out with its drops, the CPU port's in and out,
    the ICMP echo requests the kernel received and the replies it sent, how
    many ports `br0` has, and whether `eth0.2` is a bridge port and
    PROMISC (a bridge port's flag). A ping from the PC that stops getting
    answers shows there as `lan in` still counting while `cpu out` or `br0
    rx` stop; replies that stop getting out, as `icmp reply` counting while
    `cpu in` and `lan out` stop; `eth0.2` taken out of `br0`, as `br0
    ports=0 eth0.2 brport=no promisc=no`.
  - Nothing writes `pon-<n>.log` before the first O5. A later drop out of O5
    and back starts another capture, as far as the file's 20 KiB go.
- After the PON first reaches O5, `odi daemon` notes in `boot-<n>.log` what
  each of its checks found and did (`daemon: PON in O5: the daemon's checks
  are noted here from now`, then `daemon: check: the management trap is there
  (or off)`, `daemon: check: storm control as configured, nothing to
  restore` or `... not enforced ...`, `daemon: storm control: <n> settings
  changed; re-asserted`, `daemon: eth0.2 had left br0; added it back (<n>
  since boot): eth0.2 brport=yes promisc=yes`). A result is noted when it changes; the same
  result again at most every 5 minutes, the same action at most every
  minute. The limit holds back lines, not checks: every line after a
  kind's first says how many checks of that kind ran since its last line
  (`daemon: check: the management trap is there (30 checks in 300 s since
  the last line)`; one every 10 s).
- Outside fast windows it appends a snapshot to
  `/var/config/odi-debug/snap-<n>.log` every 10 s for the first 180 s of
  uptime, then every 60 s until 30 minutes: the PON state line, the counters
  of `eth0`, `eth0.2`, `br0`, `nas0` and `pon0` from `/proc/net/dev`, the
  `/proc/watchdog` values, the memory totals from `/proc/meminfo` (`mem kB
  MemTotal=... MemFree=... Buffers=... Cached=... Slab=... SUnreclaim=...
  Committed_AS=...`), the pids of `odi`, `omci_app` and `dropbear`; every
  60 s the switch's MIB counters of the LAN, PON and CPU ports (`mib lan
  inU=... drop=... tpD=...`) and the resident memory of every process (`rss
  kB <name>/<pid>=<VmRSS> ...`, kernel threads left out); whenever they change:
  links, addresses, neighbours, `brctl show`, storm control (the global
  enables, each port's enable and meter per type: `storm lan uc=1/m1023
  ...`) with the meters it uses (`meter 1023 rate=1000 ifg=0 mode=pps`), the
  bridge-mode reads below and odi's `/proc/rg` settings; `ifconfig -a` at the start and at 180 s, and
  the new kernel log lines: those after the last line the previous snapshot
  saw, or, when that line has left the kernel's ring, its last 20 (`kmsg
  (ring wrapped) ...`).
- Once the host link is up (`odi debug-probe state`'s second line, `host up
  (port up, SerDes status 0x00000111)`, the trial guard's check), `boot-<n>.log`
  says `debug.sh: host up (...): snapshots into link-<n>.log from now`, a
  snapshot is taken at once, and the regular snapshots go to
  `/var/config/odi-debug/link-<n>.log`, with the whole state again at the
  first one. Each one there adds the kernel's view of the management path:
  per device MAC, flags and counters (`path eth0.2 mac=... flags=0x1003
  rx=... rxdrop=... tx=... txdrop=... txerr=...` for `eth0`, `eth0.2` and
  `br0`), the IP, ICMP and UDP counters of `/proc/net/snmp` (`snmp Ip
  InReceives=... InHdrErrors=... InAddrErrors=... InDiscards=...
  InDelivers=... OutRequests=...`, `snmp Icmp ...`, `snmp Udp ...`), and,
  at the first one and whenever they change (`-- path changed:`), `ip
  route`, `/proc/net/arp` (`arp ...`), `rp_filter`, `arp_ignore`,
  `arp_filter` and `accept_local` for `all`, `br0` and `eth0.2` (`-` where
  the kernel has none), the names under `/proc/rtl8686gmac` and its
  `dev_port_mapping`. If the 64 KiB total leaves `link-<n>.log` no room, a
  snapshot goes to `snap-<n>.log` instead.
- A fast-window snapshot (`== [<uptime>] fast +<s> s`) has the PON state
  line, the `/proc/net/dev` packet and drop counters on one line, the MIB
  counters of the LAN and CPU ports (`tpD` is dot1dTpPortInDiscards, the
  bridge's own drops), the whole switch, link, bridge and RG state at +0 s and then
  whatever of it changed, the `/proc/omci` entries that exist (`devMode`,
  `wanInfo`, `veip`, `l2`, `uniQos`, `macFilter`, 1 KiB each) every second
  for the first 10 s and then every 10 s, and the new kernel log lines
  (several `/proc/omci` entries print there).
- The bridge-mode reads, the same as at the end of `odi probe`'s output and
  `odi debug-probe switch`: the PVID of the LAN and CPU ports from the switch
  and from RG and whether VLANs are on (`pvid lan=1 cpu=1 rg-lan=1 rg-cpu=1
  vlan-function=1`); for VLANs 4009, 4001, the OLT's (`odi.pvid`) and the
  LAN PVID, the member and untagged ports and FID in the switch and in RG (`vlan 4009
  member=9 untag=0 fid=1 rg ivl=0 member=9 untag=0`, port masks);
  `br0`'s MAC in the L2 table, looked up in the FID of the LAN PVID and of
  VLAN 4009, where RG keeps it (`l2 br0 vid 1 fid 1: port=3 flags=0x4
  index=37`, or `miss`; port 3 is the CPU, flag 0x4 static); RG's storm control entries and
  the share meters they use, each rate with its unit (kbps or pps, by the
  meter's mode) and the bucket (`rg-storm 0 valid=1 port=0 type=3 meter=30`,
  `rg-meter 30 rate=2000 kbps ifg=1 bucket=16383`); and a checksum of each RG ACL and
  interface (`rg-acl 0 sum=...`), so that one changing shows; each port's
  VLAN ingress and ACL state (`port lan accept=0 igr-filter=1 acl=1`: which
  frames it accepts, 0 being all; whether it drops frames of VLANs it isn't
  a member of; whether its switch ACLs apply); and
  [br0's port](../../design/management.md#br0s-port) (`pin br0 port eth0.2: ok
  (brport=yes promisc=yes flags=0x1103, re-added 0 times)`).
- The [management ladder](#the-management-ladder) is off unless
  `/var/config/odi-debug/ladder` exists.
- `<n>` counts boots of the debug image (`/var/config/odi-debug/seq`). The
  files of up to the last 4 boots are kept; at each boot the previous
  boots' files are gzipped (`boot-<n>.log.gz`, `snap-<n>.log.1.gz`).

**The snapshot files are rings.** `snap-<n>.log`, `fast-<n>.log` and
`link-<n>.log` each keep their newest 16 KiB, not their first: each is two
files, `<kind>-<n>.log.1` (older) and `<kind>-<n>.log` (newer), of at most
8 KiB. When the newer one is full, it replaces the older one and a new one
starts. So after a power cut the minutes before it are still on flash.
**Read `<kind>-<n>.log.1` first, then `<kind>-<n>.log`.** `boot-<n>.log` and
`pon-<n>.log` are not rings: they keep their first 16 KiB (`odi init`, then
the PON changes, the daemon's and the ladder's lines) and 20 KiB (the O5
capture, then the ladder's lines).

The config partition also holds the stick's identity, and the old firmware
erases it if its JFFS2 doesn't mount. So the log keeps to fixed limits: 88
KiB under `odi-debug/` in all, and per boot 16 KiB of boot log, 20 KiB of
O5 capture and three rings of 16 KiB (snap, fast and link); nothing is
written once the partition would have less than 64 KiB free. What the boot
log may still grow by is kept free of snapshots, so `odi init`, the PON
state changes, the daemon's lines and the reboot reason always have room;
what `link-<n>.log` may still grow by is kept free of the other snapshots,
so when the total runs short it is the snapshots before the link and the
fast windows that are refused, not the state after the link; and what
`pon-<n>.log` may still grow by is kept free of everything else, the boot
log included, so the O5 capture lands however full the rest is. One O5
capture is about 16 KiB of its 20 (a whole dump of about 6 KiB, two dumps of what
changed and two of the kernel log of up to 1.5 KiB each, 21 counter lines
of about 180 bytes), plus `/proc/omci/l2` once (a few hundred bytes a
rule); the ladder's lines follow it there. A second O5 capture in a boot
gets what room is left: its OMCI lines come first in each dump, then what
changed. Two ring files of
the same size are snapshots of about the same size: a ring that turns over
moves its newer file over the older one, it copies nothing. A full ring only turns over, so it needs no
more room; one that the total leaves short turns over early. A fast
snapshot is about 0.5 KiB, the first of a window about 2.5 KiB, so a 7 KiB
window covers 10 to 15 s with its `/proc/omci` and kernel lines. At boot,
the previous boots' logs count at an eighth of their size, as they are
about to be gzipped, so a full trial boot is kept for the boot after it. A
full boot leaves little room for older ones, so read the logs after each
trial. What a limit kept out is marked in the file: `debug: cap reached,
<bytes> bytes dropped` in the boot log and `pon-<n>.log`, `debug: no room,
<bytes> bytes dropped` (or `too big`) in a ring; a boot that found too
little free space keeps no log and says `debug: no persistent log this
boot` on the console.

**Flash wear.** The partition is JFFS2 on NOR rated for about 100,000 erase
cycles per block. After 180 s of uptime the snapshots (one about every 60 s,
3-4 KiB with the network path) write about 60 bytes/s, about 210 KiB an
hour. JFFS2 spreads that over the partition's blocks: with 4 KiB erase
blocks (240 KiB is not a multiple of 64 KiB), about 50 erases an hour, under
one per block per hour. The first 180 s (a snapshot every 10 s, about 200
bytes/s), the fast windows (about 450 bytes/s, 7 KiB at most each) and the
O5 capture (about 14 KiB over 30 s) add about 70 KiB a boot. The snapshots
stop at 30 minutes, so a trial boot writes about 160 KiB in all. Each
append is synced, and JFFS2 adds a node header of about 70 bytes to each,
so about 200 KiB of flash writes: about 50 erases of the partition's 60
blocks, under one per block per trial boot.

### Before the trial

From the old firmware, remove what an earlier trial left on the config
partition, so that this boot starts like a first one: `odi.toml` is imported
again from the stock settings, and the unhealthy-boot count
(`odi.boots`, [safe mode](../../odi-cli.md#system-safe-mode)) starts at 0:

```sh
old 'rm -f /var/config/odi.boots /var/config/odi.toml; ls /var/config'
```

Keep `odi-debug/` if it is there: the boot numbers carry on, and the ring
drops the oldest boots by itself.

**Without RG** (only when asked to): `odi init` then leaves `pf_rg.ko`,
every `/proc/rg` setting and every RG call alone (`rtk_rg_initParam_set`,
the control-packet ACLs and their share meter, the RG LAN interface, the
gateway service ports), keeps br0 for management and loads only
`omcidrv.ko`, to tell whether
RG is what breaks the boot. Switch it on from the old firmware before the
trial, and off again afterwards:

```sh
old 'mkdir -p /var/config/odi-debug; echo x > /var/config/odi-debug/skip-rg'   # on
old 'rm -f /var/config/odi-debug/skip-rg'                                      # off
```

`boot-<n>.log` says `debug: skip-rg` when it was used.

### Trial variables

Two settings change what a fibre trial tests. Choose them before each
trial and send them with its logs.

- **`/var/config/odi-debug/trap-action`**: the action of the [management
  trap](management.md#rg-init-and-the-lan-interface).
  - What it holds: `4` (trap to the protocol stack), `2` (the plain trap)
    or `off`.
  - What `off` does: no rule is added, and `odi daemon` doesn't check for
    one.
  - Without the file the action is 4. Normal builds ignore the file.
  - When to set it: from the old firmware before the trial. It sits on
    the config partition, so it carries over to later trials until you
    remove it:

    ```sh
    old 'mkdir -p /var/config/odi-debug; echo 2 > /var/config/odi-debug/trap-action'
    old 'rm -f /var/config/odi-debug/trap-action'
    ```

  - Interaction with skip-rg: with `skip-rg` there is no trap at all.
- **`switch.enforce_storm_control`**: re-asserts storm control every 10 s
  after OMCI changes it ([calix-axos.md](../../olts/calix-axos.md#storm-control)).
  - Default: off.
  - When to set it: the trial boot imports `odi.toml` afresh, so set it on
    the trial boot, before the fibre goes in (step 3 below):

    ```sh
    new 'odi set switch.enforce_storm_control true; odi config apply'
    ```

How to read the results:

- **Trap state.** `boot-<n>.log` has `odi init`'s `management trap:` line
  with the action. Each snapshot's `rg-acl` lines show the trap, which is
  the rule with `fields=0x0/0x81`, the LAN port and br0's MAC. In a fast
  window a change to these lines appears the second it happens.
- **Daemon re-adds.** The daemon's `the management trap is gone from RG`
  lines are noted in `boot-<n>.log` (`daemon: ...`) with the uptime. Those
  from the daemon's log since the last snapshot are in `fast-<n>.log`
  (`daemon ...`).
- **Storm re-asserts.** The `storm` and `rg-storm` lines show what OMCI set
  and what the daemon put back.

### The management ladder

**Off unless `/var/config/odi-debug/ladder` exists.** The loss it was
made for is stock's `mib_EthUni.so` running `brctl delif br0 eth0.2` when
the OLT configures the PPTP Ethernet UNI, which none of its steps touches;
it is kept for a loss of another kind. Turn it on from the old firmware
before the trial, and off again after:

```sh
old 'mkdir -p /var/config/odi-debug; echo x > /var/config/odi-debug/ladder'   # on
old 'rm -f /var/config/odi-debug/ladder'                                      # off
```

Without the file it says `ladder: off (no odi-debug/ladder)` once and does
nothing more. On the trial firmware, `new 'rm /var/config/odi-debug/ladder'`
stops a running ladder within a second, undoing a step that is in place;
creating the file once the daemon runs does not start it. Normal builds
have no ladder.

When management is lost after the PON reaches O5, `odi daemon` tries
changes to the LAN side of the switch one at a time and logs which one
brings it back. It touches only the LAN port, the CPU port and RG's LAN
side, never the PON.

**When it runs.** All of these must hold:

- the PON has reached O5 at least 15 s ago;
- `br0` has received unicast to its own MAC since the daemon started
  (management worked once);
- `br0` has received no unicast to its own MAC for 5 s.

Unicast is counted as the trial guard counts it (frames the kernel takes
as addressed to the stick), and an ICMP echo request that reached the stack
counts too. Keep the 1 s ping running, from power-on: with no unicast
before O5 + 15 s, the ladder says it is not armed and waits for the first.

The ladder never removes the management trap, and undoing a step leaves
it alone. Its own RG ACL (step 2) is deleted by its index, and only while
that index still holds the ladder's rule.

**The steps, in order.** Each is put in place, given 15 s, then judged.

| Step | Name | What it does |
|---|---|---|
| 1 | `rg-trap` | adds the RG [management trap](management.md#rg-init-and-the-lan-interface) again if it is gone |
| 2 | `acl-trap` | adds an RG ACL at weight 1000, above every other rule `odi` adds: from port 0 to br0's MAC, trap to the CPU (action 2, where the management trap has 4). Not a raw switch ACL: RG owns that table |
| 3 | `vlan-off` | turns the VLAN function off, with PVID 0 on ports 0 and 3, as the 2C3's stock firmware runs. The switch refuses PVID 0 while there is no VLAN 0, and RG makes none: expect `step 3 vlan-off failed`, with nothing changed |
| 4 | `vlan-4009` | makes port 0 an untagged member of VLAN 4009, with the CPU port a member (diagnostic) |
| 5 | `pvid-4009` | sets port 0's PVID back to 4009 (diagnostic) |
| 6 | `meters` | turns port 0's storm control off and lifts every RG share meter at rate 0 to the maximum (diagnostic) |

- A step that brings unicast back stays in place, and the ladder stops.
- A step that doesn't is undone before the next one. Step 1 is the
  exception: the trap is `odi init`'s own rule, so it is kept.
- A step with nothing to change (for example, the trap is still there) is
  passed over at once.

**What you see.** Once management is lost, the ping stops. From
O5 + 15 s the steps follow every 15 s, so all six take about 90 s. If one
works, the ping comes back within that step's 15 s and stays. If none
works, the ping stays dead: power-cycle as usual.

**How to read the `ladder:` lines.** They are in `pon-<n>.log` after the
O5 capture (stamped, every line, within that file's 20 KiB), in
`boot-<n>.log` (stamped, at most 8 at once and then one per 3 s; a line
held back is in `odi log`, and the next one that lands says how many were
held back) and in `odi log` (`odi daemon: ladder: ...`).

- `ladder: O5; watching unicast to br0 from O5+15 s (seen so far)`. With
  `none so far`, management hasn't worked yet on this boot.
- `ladder: not armed at O5+15 s: no unicast to br0 seen since odi daemon
  started (<k> other frames); it arms at the first`. Nothing reached the
  stick, so there is no management to lose; check the ping ran from
  power-on. `ladder: armed at O5+<s> s: unicast to br0 seen` follows if
  unicast comes later.
- `ladder: management lost at O5+<s> s: no unicast to br0 for <s> s (<k>
  other frames); trying the steps`. The other frames are what br0 still
  received, such as broadcasts.
- `ladder: step <N> <name>: before <state>; after <state>`. The step is in
  place. The state is what the step touches, read back from the switch:
  - `rg trap present|gone`;
  - `acl <i> valid= ports= fwd= act= to=` and `lan acl-state` (port 0's ACL
    state, 1 when on);
  - `vlan-function= pvid lan= cpu=`;
  - `vlan 4009 member= untag=` (port masks: bit 0 is the LAN port, 3 the
    CPU);
  - `pvid lan=`;
  - `storm lan uc= umc= mc= bc=; rg meters at 0: <indices>`.

  `?` is a read that failed.
- `ladder: step <N> <name>: <state>, nothing to change` and `ladder: step
  <N> <name> failed: before ...; after ...`. The ladder goes on to the next
  step.
- `ladder: step <N> <name>: <k> unicast to br0 in 15 s (resumed|none); icmp
  InEchos <a>-><b> OutEchoReps <c>-><d>; eth0.2 rx <e>-><f> tx <g>-><h>`.
  This is the verdict:
  - `InEchos` rising means the pings reach the stack;
  - `OutEchoReps` rising means it answers them;
  - `eth0.2` rx rising with no unicast means the frames reach the CPU but
    not br0.
- `ladder: step <N> restored management`. **This is the answer.** The
  steps before it were undone, and this one stays in place until a reboot.
- `ladder: step <N> <name> undone: before ...; after ...`. The `after` part
  should match the step's own `before`. Step 2's says `acl <i> no longer
  the ladder's; left alone` if something else holds that entry by then.
- `ladder: no step restored management; each was undone`.
- `ladder: off (no odi-debug/ladder)`.

### The fibre trial

To see what happens to management when the PON comes up (on some OLTs
stock bridge mode loses it seconds after light arrives), boot the trial
with the fibre unplugged and plug it in once management answers. Ask the
owner first: it drops their internet.

1. From the old firmware, the steps in [Before the trial](#before-the-trial).
2. Unplug the fibre from the stick. Reboot into the trial ([stage
   6](#6-trial-boot)).
3. Wait for `ping $STICK`, then record: `new 'odi system firmware status;
   odi show pon; cat /var/config/odi-debug/seq'` (`pon O1 initial`, no
   signal; the guard stands down without the fibre).
   Set the [trial variables](#trial-variables) for this trial, and record
   them.
4. Keep a ping running, one per second with a timestamp, for example
   `ping -D $STICK | tee ping.txt` (Linux) and plug the fibre in. Note the
   time you plugged it.
5. Watch the ping for 3 minutes (the [management
   ladder](#the-management-ladder), if turned on, takes about 2). Note
   when it stopped and when, if ever, it came back. A gap of a second or
   two a few seconds after O5 is expected: OMCI takes `eth0.2` out of
   `br0` and `odi daemon` puts it back within a second ([br0's
   port](../../design/management.md#br0s-port)). If management stays or
   comes back, record `new 'odi show pon; odi show status; odi log | grep
   "ladder\|br0"'`: the `br0 port` line says `br0 port    eth0.2 ok
   (re-added <n> times)`, and `odi log` has `odi daemon: uptime <s> s:
   eth0.2 had left br0, so the stick's address did not answer; added it
   back` with the time it happened (the 1st, 2nd, 4th, 8th... time).
6. Then, whether it stayed or not: unplug the fibre and power-cycle the
   stick (it is not committed, so it comes back on the old firmware), and
   [read the logs](#read-the-logs-after-a-fallback). Send `ping.txt` and
   the time the fibre went in with them.

`boot-<n>.log` has the `pon:` lines with the uptime of each O-state
change, the daemon's checks after O5 and the `ladder:` lines;
`fast-<n>.log.1` and `fast-<n>.log` the second-by-second state around each
change; `pon-<n>.log` the whole state at O5 and what changed 10 s and 30 s
later, the filtered kernel log at O5 and 10 s later, the counters every
second for the first 20 s, then any `ladder:` lines;
`link-<n>.log.1` and `link-<n>.log` the last minutes before the power
cycle.

### Read the logs after a fallback

Back on the old firmware with the bridge started again, list them, and read the
current boot's plain files directly:

```sh
old 'cat /var/config/odi-debug/seq; ls -l /var/config/odi-debug'
old 'cat /var/config/odi-debug/boot-<n>.log' > boot-<n>.log
for k in snap fast link; do
  old "cat /var/config/odi-debug/$k-<n>.log.1 /var/config/odi-debug/$k-<n>.log" > $k-<n>.log
done
old 'cat /var/config/odi-debug/pon-<n>.log' > pon-<n>.log
```

(A ring's older file may not exist yet; `cat` then says so and prints the
newer one.)

The stock BusyBox has no `gunzip`, so copy the `.gz` files off and unpack
them on your machine (the telnet bridge isn't binary safe, `pull` is):

```sh
python3 $REPO/tools/stick-nc.py pull debug-logs /var/config/odi-debug/boot-<n>.log.gz \
  /var/config/odi-debug/snap-<n>.log.gz
gunzip debug-logs/*.gz
```

Send back every `boot-*`, `snap-*`, `fast-*`, `link-*` and `pon-*` file with the rest (they
hold the stick's addresses but no identities; mask any MAC in them). Leave
the files on the stick; when the owner no longer needs them, `old 'rm -rf
/var/config/odi-debug'` removes them all.

## What to send back

One message (or archive) with, identities masked:

- the commit you built (`git rev-parse HEAD`), `rootfs.bin.manifest` (it
  holds the image's sha256 and padded MD5; no identities), and the result of
  the two-build comparison;
- stage 1: stock version, running bank, `sw_*` variables;
- stage 2: `MD5SUMS` (checksums only, never the dumps) and which `rN.bin` you
  built from;
- stage 3: `probe.txt`, `probe-v.txt`, `show-old.txt` and the match/mismatch
  line per block;
- `build.log`, `flash.log`;
- stage 6: the time from reboot to SSH, every `odi system firmware status`
  output you took, and the guard's end state (stood down, or rebooting with
  its reason);
- stage 7: `init.txt`, `status.txt`, `pon.txt`, `config.txt`, `mem.txt`,
  `dmesg.txt`, the key check, and whether the internet worked;
- stage 8: what was decided and its output;
- anything that differed from this runbook, with the exact output.

The trial guard's own tests (a healthy and a
deliberately broken trial) need a second, broken test image and several
reboots; they are in [Trial guard and watchdog](../../design/stick-tests.md#trial-guard-and-watchdog)
and are a separate run.
