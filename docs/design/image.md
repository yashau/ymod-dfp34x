# The yMod image

A replacement userland: the stock kernel and the Realtek pieces the PON needs,
and nothing else. No web UI, telnet, DHCP server, PPP or router code; the stick
is always a bridge. What is kept from stock is the model's `keep`; the files,
sizes and RAM are in its page ([2IY3](../models/dfp-34x-2iy3/image.md),
[2C3](../models/dfp-34x-2c3/README.md#image-and-ram)).

`odi` is C, one static binary built with the repo's MIPS-I musl toolchain
([why](../../fw/README.md#the-cpu)). With 1 to 3 MB of free RAM on stock and a
kernel that has no `rdhwr` emulation, a Go or Python runtime is out of the
question; nothing found argues against C.

**128 KiB blocks ([decision 2](decisions.md)).** Squashfs 4.0 as in mainline 2.6.30
allocates one data block and three fragment blocks of cache at mount time and keeps them
for the life of the mount, so its fixed cost is four blocks: 1 MiB at the stock 256 KiB,
512 KiB at 128 KiB. Smaller blocks also mean less to decompress per page fault. The
images leave 492 KB (2IY3) and 565 KB (2C3) of the partition free. Realtek's
LZMA squashfs may differ from mainline here; comparing the slab on yMod and on the stock
bank settles it ([Verify](stick-tests.md#verify-on-a-stick)).

## Patched stock binaries

Some stock files get a patched copy in `/lib/odi`, which `odi init` bind-mounts
over the original. The repository holds only the patch, never the file:
`fw/models/<model>/patches/<name>.patch` names the input, its md5, each hunk's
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

## The dump is verified

The build only accepts the model's own stock firmware. Before anything of ours
is placed, `fw/scripts/assemble-rootfs.sh` checks the extracted keep set against
the model's record, or fails:

- the first word of the dump's `/etc/version` equals the model's
  `MODEL_STOCK_VERSION` (`fw/models/<model>/model.conf`);
- every kept file's sha256 equals the one recorded in
  `fw/models/<model>/stock.sha256` — a changed, added or missing file fails the
  build, naming the paths that differ.

`stock.sha256` holds hashes and paths only, no vendor bytes (the same precedent
as the `.patch` files' stock md5s). Regenerate it for a model from that model's
stock dump, by the method the check uses — the keep set extracted, sorted,
hashed:

```
grep -vE '^[[:space:]]*(#|$)' fw/models/<model>/keep > keep.list
unsquashfs -n -d r -ef keep.list <dump>
(cd r && find . -type f | LC_ALL=C sort | xargs -d '\n' sha256sum) > fw/models/<model>/stock.sha256
```

## Building

[fw/README.md](../../fw/README.md) describes the build: `fw/build.sh` builds BusyBox,
dropbear, OpenSSH's `sftp-server`, yash and `odi` with the RLX toolchain, and
`fw/build-image.sh` assembles the keep set from the owner's dumped stock rootfs (no
vendor files are committed) and packs it with `-comp lzma -b 131072 -all-root
-no-xattrs`, reproducibly. [first-flash.md](../models/dfp-34x-2iy3/first-flash.md) takes
an image from a backup to a committed bank on a stick ([on a
2C3](../models/dfp-34x-2c3/first-flash.md)). Built images stay with whoever built them:
they are never published or committed ([Decisions](decisions.md)). The version is
`fw/VERSION` (semver, bumped by hand) plus the commit, as in `0.1.0+g411080a1b2c3`
([fw/README.md, Versioning](../../fw/README.md#versioning)). `make -C fw/odi test`
builds `odi` against a fake backend and runs the unit and shell suites under ASan and
UBSan on the host, then again on the debug build; `tests/cli.sh` checks the CLI against
its goldens, `tests/guard.sh` the trial guard, `tests/boot.sh` runs `odi init`, `odi
daemon`, the `flash` shim, `odi import` and `odi system firmware` on a fake root with
fake MTD files; `tests/lognet.sh` runs the daemon against fake NTP, DNS and syslog
servers (`tests/fakenet.py`) and checks the lines that reach the collector.
