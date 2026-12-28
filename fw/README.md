# Custom firmware: build

Sources of yMod. The stock kernel and Realtek blobs are kept; the programs here
are built from source. What is specific to a stick model is in [one
directory](#models), and `MODEL=<model>` selects it for the builds and odi's checks.

## Build

Needs Docker and a POSIX shell.

```sh
fw/build.sh
```

This:

1. builds the builder image if it's missing (`fw/build/Dockerfile`: Debian,
   the cross toolchain, qemu-user). The toolchain takes 15-25 minutes; the image
   is tagged `dfp34x-builder:<hash of fw/build/>` and reused until a file in
   `fw/build/` changes;
2. builds static BusyBox (`fw/busybox/config`, with the patches in
   `fw/busybox/*.patch`: ash's Tab completion of odi's words, and upstream
   fixes newer than the release), dropbear
   (`fw/dropbear/localoptions.h`; server, `dropbearkey` and `scp`),
   OpenSSH's `sftp-server` ([SFTP and scp](#sftp-and-scp)) and yash (below)
   into `fw/out/`; runs odi's host tests (`make -C fw/odi test`, under ASan
   and UBSan) and builds `fw/out/odi`;
3. audits every binary in `fw/out/` (`fw/build/audit.sh`);
4. checks the toolchain and audit themselves (`fw/scripts/test-audit.sh`);
5. runs the binaries under qemu-user (`fw/scripts/smoke.sh`);
6. drives an interactive ash through a pty to test Tab completion of odi's
   words and safe mode's login message, with BusyBox and odi built for the
   host
   (`fw/scripts/test-busybox-complete.sh`);
7. runs yash on a pseudo-terminal under qemu-user
   (`fw/scripts/test-yash.sh`, `test-yash.py`): line editing with each
   compiled-in terminal type, history across sessions, Tab completion of
   yash's built-ins and of `odi` (the built `fw/out/odi`, under qemu), and
   the login message;
8. tests the image assembler on a synthetic stock rootfs
   (`fw/scripts/test-image.sh`).

### yash

Root's SSH login shell ([Login
shell](../docs/design/ssh.md)), built by
`fw/scripts/build-yash.sh`:

- ncurses' `libtinfo` alone, static, narrow characters, with no terminfo
  database: the entries for `linux`, `vt100`, `xterm` and `xterm-256color`
  are compiled in (`--with-fallbacks`). Their C is made by `tic` and
  `infocmp`, which the cross build can't run, so a host build of the same
  ncurses, configured the same way, comes first. The entries come from
  `terminfo.src` without its optional `$<N>` padding, which `tputs`
  outside curses would send as NULs. The build fails if configure drops
  the fallbacks (it only warns), an entry is missing, or padding is left.
- yash with `--disable-nls --disable-help --disable-doc --disable-socket
  --disable-dirstack --disable-double-bracket`, no unwind tables, linked
  `-static -Wl,--gc-sections` against that `libtinfo`. yash's configure
  decides "cross compiling" by running a test program, which a host with
  qemu in binfmt_misc would run; the build makes it a cross build always,
  and takes `signum.h` from yash's `cross-signum.h`, so the binary is the
  same on every host. It fails if configure leaves line editing out.
- `fw/out/yash-lib/completion/`: yash's `INIT` and its scripts for `cd`,
  `set` and the job-control built-ins (`fw/yash/completion.list`), and `fw/yash/completion/odi`;
  the image installs it as `/usr/share/yash`, yash's default load path.
- The stripped binary has a size ceiling (`MAX` in the script), as
  dropbear's has.

`ODI_DEBUG=1 fw/build.sh` (and `ODI_DEBUG=1 fw/build-image.sh ...`) builds
the debug flavour instead: odi built with `make DEBUG=1`, versioned
`<VERSION>-debug+g<commit>`, and an image with `fw/image/debug` laid over
`fw/image/root` (a persistent boot log for trial boots; see
[first-flash.md, Debug image](../docs/models/dfp-34x-2iy3/first-flash.md#debug-image)). Without
it the build is the normal one, byte for byte. Step 2 also runs
`fw/scripts/test-debug.sh`, the debug image's script against odi's debug
host build, in either flavour.

`fw/build.sh image` only makes sure the builder image exists; `fw/build.sh tag` prints its tag;
`fw/build.sh vars` prints the version, commit and timestamp a build embeds.
Downloads are cached in `fw/dl/`. CI (`.github/workflows/model.yml`) runs the same
script, one job per flavour, with the image cached between runs, and then `fw/scripts/test-sftp.sh`
([SFTP and scp](#sftp-and-scp)).

### SFTP and scp

dropbear serves the `sftp` subsystem with OpenSSH portable's `sftp-server`
(`fw/scripts/build-sftp-server.sh`), installed at `/usr/libexec/sftp-server`,
the `SFTPSERVER_PATH` in `fw/dropbear/localoptions.h` (`SFTP_SERVER` in
`fw/scripts/env.sh`; `build-dropbear.sh` checks the two agree). That covers
`sftp`, OpenSSH's `scp` (over SFTP since OpenSSH 9.0), WinSCP, FileZilla
and Termius. Legacy `scp -O` runs `scp -t` or `scp -f` on the stick: that is
dropbear's `scp`, built into `dropbearmulti` and linked as `/bin/scp`.

`sftp-server` is built alone (`make sftp-server`), static, with yash's
size flags (`-Os`, a section per function and object, `--gc-sections`, no
unwind tables) and without OpenSSL, zlib, PAM, PKCS#11, FIDO, hardening
flags or a sandbox: the cryptography is dropbear's. It is audited like the
other binaries and has a size ceiling in its build script.

dropbear starts the subsystem as `<login shell> -c /usr/libexec/sftp-server`,
as it starts any command (`run_shell_command` in its `dbutil.c`), and `scp
-t` the same way, through `PATH`. Any POSIX shell does: ash (root's shell and
the safe-mode one) and yash. Nothing the shell prints at login reaches the
SFTP stream: `-c` reads no profile.

`fw/scripts/smoke.sh` checks that `dropbearmulti scp` runs and that
`sftp-server` answers an SFTP `INIT` with version 3 under qemu-user.
`fw/scripts/test-sftp.sh` (CI, as root on the runner) runs the host's
OpenSSH `sftp`, `scp` and `scp -O` against the built dropbear and
`sftp-server` in a chroot laid out like the image, through binfmt_misc
(qemu-user can't follow dropbear's shell into another MIPS program, the
kernel can): `put`, `ls`, `rename`, `get`, `rm`, `mkdir`, `rmdir`; a text
file, a file with every byte value and runs of NULs, and 4 MiB of random
data, each compared by sha256 after the round trip and with the stick's own
`sha256sum`; under each login shell (ash, and yash when the build has it).
dropbear runs there with `execveat` answering `ENOSYS` (seccomp), as on the
stick's 2.6.30 kernel, so its per-connection re-exec takes the stick's path:
musl's `fexecve` falls back to `/proc/self/fd/<fd>`. A modern kernel
refuses `execveat` on dropbear's close-on-exec descriptor of a binary run
through binfmt_misc; the test prints a probe of both paths.

### Versioning

The firmware's version is `fw/VERSION` (semver, `0.1.0`) plus the commit it
was built from: `fw/build.sh` stamps `ODI_VERSION=<VERSION>+g<12 hex digits
of the commit>`, with `.dirty` appended when the tree has uncommitted changes,
for example `0.1.0+g411080a1b2c3`. Outside a git checkout it is
`<VERSION>+unknown`; an `ODI_VERSION` already in the environment is used as
it is (letters, digits and `._+-`, at most 64). That one value is what `odi
--version`, `odi version`, `/etc/odi/manifest`, SNMP (sysDescr and odi's
version object), the `/metrics` odi version label and backups show. Bump
`fw/VERSION` by hand, following semver; there are no git tags or releases.
`smoke.sh` and `test-image.sh` check that the binary and the manifest carry
the stamped form.

Host-side tools (Python, shellcheck, actionlint, clang-format) are pinned in
`mise.toml`; `tools/check-shell.sh` runs `sh -n` and shellcheck on every shell
script. It also enforces one rule for scripts: a script the docs run by path
(`fw/build-image.sh ...`) has a `#!` line and is mode 755 in git
(`git update-index --chmod=+x`); one that is not executable is written
`sh <script>` in the docs.

## Models

`fw/models/<model>/` holds everything specific to a stick model, and the
directory's name is its device id:

| File | What it holds |
| --- | --- |
| `model.conf` | device id, display name, stock version, rootfs partition size, stock kernel build, odi's board and datapath. `KEY=value`, read by sh and make |
| `keep` | the files taken from the stock rootfs dump |
| `stock.sha256` | sha256 of each kept file of the model's stock dump; the build fails unless the dump matches it and the stock version ([The dump is verified](../docs/design/image.md#the-dump-is-verified)) |
| `patches/` | byte patches for kept files, each with its `.proof` ([how they are applied and checked](../docs/design/image.md#patched-stock-binaries)) |

`MODEL=<model>` selects it for `fw/build.sh`, `fw/build-image.sh`,
`fw/lint.sh` and `make -C fw/odi`; without it `fw/models/default` names the
model. An unknown name fails with the list of known ones.

| Model | Status |
| --- | --- |
| `dfp-34x-2iy3` | [supported](../docs/models/dfp-34x-2iy3/README.md) |
| `dfp-34x-2c3` | [not yet for a live line](../docs/models/dfp-34x-2c3/README.md#status) |

A new model needs:

- the files above, read from that stick's own dump: sticks sold under similar
  names differ in hardware, kernel modules and libraries
  ([What differs between models](../docs/design/models.md)); record `stock.sha256`
  by the recipe in [The dump is verified](../docs/design/image.md#the-dump-is-verified);
- a functional test in `fw/scripts/patch-emu.py` for each patch;
- its board: `fw/odi/src/board_<MODEL_BOARD>.c`, everything `board.h` declares;
- its datapath, the code for its forwarding engine:
  `fw/odi/src/dp_<MODEL_DATAPATH>.c` and `dp_<MODEL_DATAPATH>_*.c`, everything
  `datapath.h` declares.
  The rest of `fw/odi/src` is shared. The board and the datapath carry settings
  out and never decide whether one is valid: one `odi.toml` is good on every model
  ([What differs between models](../docs/design/models.md));
- its docs, `docs/models/<model>/`, with a `README.md`: status, stock base, how to
  tell the stick, what is its own; and its line in the index
  ([docs/README.md](../docs/README.md)) and in the top README's hardware table;
- tests for it: the suites in `fw/odi/tests` run for every model. A new datapath needs
  its fake (`fake_rg.c`, `fake_rtk.c`: `fake_dp.h`), its unit tests and its
  `boot_mgmt_<MODEL_DATAPATH>.sh`; a new board, its part of `boot.sh`.

`tools/flash-inactive-bank.sh` runs alone on the stick, so the build makes a
copy of it for each image (`fw/scripts/flash-script.sh`) with the kernel build
and stock version of the image's model and the image's MD5s: it writes no other
image, and nothing on another model's stick or on other stock firmware.
`tools/test-flash-inactive-bank.sh` tests that with every pair of models, and
`tools/test-models.sh` tests the selection, and that the code that checks a
config includes no board or datapath header. CI finds the models by their
`model.conf` ([Checking odi](#checking-odi)).

## Checking odi

`fw/odi` (the `odi` program) is built with a strict warning set under
`-Werror`, for the MIPS cross build and for every host build, with both GCC
and clang. The Makefile has one target per check, and each one fails on any
finding. The checks run in the lint image, `fw/lint/Dockerfile`. It holds
GCC 15, clang/LLVM 21 (clang-tidy, scan-build, the sanitizer runtimes,
libFuzzer, llvm-cov), cppcheck, Valgrind and AFL++, each pinned to a version
from a dated Ubuntu snapshot. `fw/lint.sh` builds the image if it is missing
and runs make targets in it:

```sh
fw/lint.sh                    # make check: lint, sanitize, fuzz-ci, cov
fw/lint.sh lint               # boundary, analyze, tidy, scan, cppcheck
fw/lint.sh sanitize           # clang ASan+UBSan, MSan, Valgrind
fw/lint.sh -j4 fuzz-ci        # every fuzzer for FUZZ_TIME seconds (60), 4 at once
fw/lint.sh cov                # coverage report
fw/lint.sh fuzz FUZZER=xml FUZZ_TIME=3600   # one long fuzzing run
```

| Target | What it does |
| --- | --- |
| `test` | unit and the shell suites (`SUITES`: `tests/cli.sh`, `banks.sh`, `boot.sh`, `guard.sh`, `lognet.sh`, `attn.sh`, `debug.sh`) with GCC ASan+UBSan (no recovery), `_FORTIFY_SOURCE=3`, `-fstack-protector-strong`; replays every fuzz seed; checks `coverage.tsv` (`tests/coverage.sh`). `fw/build.sh` runs it too. |
| `boundary` | only `src/dp_*` and `src/board_*` name a forwarding engine's calls, files or modules. |
| `analyze` | GCC `-fanalyzer` on every file, built both with fake and with real hardware. |
| `tidy` | clang-tidy with `fw/odi/.clang-tidy`. Each disabled check has a comment saying why. |
| `scan` | clang's scan-build with the security, unix and nullability checkers. |
| `cppcheck` | `--enable=all --inconclusive`; `fw/odi/cppcheck.supp` gives the reason for each suppression. |
| `format-check` / `format` | clang-format with `fw/odi/.clang-format`. These run on the host with mise's clang-format, not in the lint image: `mise exec -- make -C fw/odi format`. |
| `test-clang`, `test-msan`, `test-valgrind` | the suites under clang ASan+UBSan (with implicit-conversion, local-bounds, nullability), MSan, and Valgrind memcheck (leaks, fds, origins). `sanitize` runs all three. |
| `fuzz-ci`, `fuzz`, `afl` | libFuzzer harnesses `fuzz/fuzz_*.c`, one per untrusted-input parser: TOML config, vendor XML import, U-Boot env, the RTDRV and procfs decoders, CLI argv, SNMP request datagrams, image manifests, the image on a firmware bank, `/metrics` HTTP requests, resource files in `/proc`. `fuzz_apply` runs the config life cycle: `odi init` on an arbitrary `odi.toml`, then `config apply` of an arbitrary `pending.toml` (and `applied.toml`); it checks that an invalid config changes nothing, that `applied.toml` ends equal to what was applied, and that a second apply writes no hardware. `fuzz` runs one for as long as you like, `afl` runs it under AFL++. |
| `cov` | llvm-cov over the host suites: `build/cov/report.txt`, `build/cov/html/`. Fails when the lines of `src/` covered fall below `COV_MIN` (80 %). |
| `DEBUG=1 <target>` | any of the above on the debug build (`-DODI_DEBUG`, `src/dbg.c`). `test` also runs every suite on a debug `odi-host` (`test-debug`), and `lint` runs the analysers on the debug build too (`lint-debug`). |

Results land in `fw/odi/build/` (git-ignored). Fuzzers keep the inputs they
find in `build/fuzz/corpus/<name>/` and write crashes to
`build/fuzz/crash-*`. A crash is a bug: fix it, and add the input to
`fw/odi/fuzz/corpus/<name>/` (synthetic data only), so that `make test`
replays it from then on. The checked-in seeds are small, made-up inputs.

`fw/lint.sh` runs the container with `seccomp=unconfined`. MSan needs
`personality(ADDR_NO_RANDOMIZE)`, and Docker's default seccomp profile
refuses that call. With GCC and the clang-format from mise on the host,
`make -C fw/odi test format-check` runs without Docker.

CI (`.github/workflows/ci.yml`) calls `model.yml` once per stick model: odi's
checks, the firmware in both flavours, and SNMP and metrics interop, listed as
`<model> / <job>`. lint, reference (`docs/odi-reference.md`, from the default
model) and the two Docker images run once. `tools/ci-changes.sh` picks what a
change runs:

| Changed | Runs |
| --- | --- |
| docs only: `*.md`, their images, `LICENSE`, `.gitignore`, `.git-blame-ignore-revs` | lint |
| `docs/odi-reference.md` | lint, reference |
| `fw/models/<model>/` | everything, for that model |
| `fw/odi/src/board_<board>.*` | everything, for the models with that `MODEL_BOARD` |
| anything else, `fw/odi/coverage.md` included (`tests/coverage.sh` checks it) | everything, for every model |

odi's checks are a job per group: static, sanitize, fuzz and coverage,
plus static-debug (`lint-debug`) and sanitize-debug (`DEBUG=1 sanitize
fuzz-replay`). A
weekly workflow (`.github/workflows/fuzz-weekly.yml`, also run by hand) fuzzes
every harness for 30 minutes (`fuzz-ci FUZZ_TIME=1800`). The
format check runs in the lint job, with mise. The
lint image is cached the same way as the builder image. The coverage HTML and
the fuzz logs are uploaded as artifacts.

## Image

```sh
fw/build-image.sh <stock-rootfs-dump.bin> <authorized_keys> <rootfs.bin>
```

builds `fw/out/` and then the rootfs ([docs/design/image.md](../docs/design/image.md)): it takes
exactly the files listed in the [model](#models)'s `keep` (the vendor OMCI stack, its
libraries and modules) from your own stock rootfs dump (the `r0` or `r1`
partition, from `tools/stick-nc.py dump`), adds BusyBox, dropbear (with
`scp`), `sftp-server`, odi (also installed as the `nv`, `flash` and `mib` shims;
the stock `nv` becomes `nv.real`), yash with `/usr/share/yash`, and
`fw/image/root/` (inittab, `rcS`, `/etc` files, root's yash profile and
rc), writes the byte-patched
copies of kept vendor files (the model's `patches/`, applied by
`fw/scripts/patch-bin.py`, which fails the build if the stock file or the
patched bytes are not the ones a patch is for), bakes `<authorized_keys>` in
as `/etc/odi/authorized_keys` (ssh-ed25519 only: `fw/scripts/check-keys.sh`
refuses the file otherwise), and packs it as squashfs (LZMA, 128 KiB
blocks).
Before it places any of our files it verifies the dump is the model's recorded
stock firmware — the stock `/etc/version` and the sha256 of every kept file
against `stock.sha256` — and fails on a wrong or altered dump
([The dump is verified](../docs/design/image.md#the-dump-is-verified)).
It fails if the image doesn't fit the model's rootfs partition with 64 KiB
to spare (`MIN_FREE`), and prints a size breakdown and the padded MD5. The
script that writes the image from stock is `<rootfs.bin>.flash.sh`
(`tools/flash-inactive-bank.sh`).

Builds are reproducible: the binaries, and the image for a given dump and
keys file, are byte-identical for the same commit. Embedded timestamps
(BusyBox's banner, the squashfs) are `SOURCE_DATE_EPOCH`, which `fw/build.sh`
and `fw/build-image.sh` set to the last commit's time unless it is set already;
odi's version is `fw/VERSION` plus the commit ([Versioning](#versioning)).

`fw/scripts/check-image.sh` then checks the image: no web UI, telnetd, diag,
configd, mib tools and the like; our five binaries (BusyBox, dropbear,
`sftp-server`, yash, odi) pass the audit; every other ELF is from the keep
list and finds its interpreter and NEEDED libraries; the manifest; no
lockout: root's login shell, in `/etc/passwd` and in safe mode's
`/etc/odi/passwd.safe`, is in the image, executable, in `/etc/shells` and
runs `-c 'echo ok'` under qemu, and so does the `ttyS0` console's shell;
and SFTP and scp: dropbear's sftp subsystem path is the executable
`sftp-server`, and `/bin/scp` is dropbear's. The tree is written to
`<rootfs.bin>.tree`.

Every image carries `/etc/odi/manifest` (the model's device id, version,
commit, build time, and the sha256 of everything else in it,
`fw/scripts/payload-sha256.py`), and the build writes `<rootfs.bin>.manifest`
next to the image: the same, plus the image's size, sha256 and padded MD5.
`odi system firmware install --manifest <rootfs.bin.manifest>` refuses an
image without one or for another device; `odi version` shows the running
image's.

**The image contains the vendor's binaries: never commit or publish it, nor the
dump, nor anything taken out of it.**

## The CPU

The stick's Realtek RLX core is MIPS-I, big-endian, soft-float, and has two
gaps an ordinary MIPS toolchain trips over:

- **No `lwl`/`lwr`/`swl`/`swr`.** A stock GCC uses them for every unaligned
  access, e.g. a packed struct field, whatever the optimization flags. The
  toolchain is patched never to emit them
  (`fw/build/gcc-rlx-no-lwl-lwr.patch`); GCC then uses byte loads, as it does
  for MIPS R6.
- **No `rdhwr` emulation in the kernel.** musl reads its thread pointer with
  `rdhwr $29`; it's patched to keep it in a global
  (`fw/build/musl-rlx-tp.patch`). That is only valid for **single-threaded
  static programs**: don't build anything that uses threads or `__thread`.

qemu emulates all five instructions, so a binary that runs under qemu can still
crash on the stick: `fw/build/audit.sh` is the guard. It fails on any of them
(matched by encoding, so a raw `.word` is caught too), and on an executable that
isn't 32-bit big-endian MIPS-I, static and soft-float.

## Pinned sources

Every download is pinned by sha256 and checked by `fw/build/fetch.sh`:
the toolchain's in `fw/build/toolchain.sources`, the programs' in
`fw/sources`. The base image is pinned by tag and digest in the Dockerfile.

To update a program, change its line in `fw/sources` (file name, sha256 from a
download you've verified, URLs). For BusyBox, the build fails if
`fw/busybox/config` isn't complete for the new version and shows the
difference: regenerate the config with `make oldconfig` in the new BusyBox
tree, review the new options, and copy `.config` back. For yash, check that
every name in `fw/yash/completion.list` is still in its `share/completion/`
(the build fails otherwise).

## Known CVEs

`python3 tools/check-cves.py` asks NVD for the CVEs of every program in
`fw/sources`, and of musl, which is linked into each of them, at the pinned
version. For a program on GitHub (yash) it also reads the repo's published
security advisories. `.github/workflows/cves.yml` runs it weekly, by hand, and
when a file that decides the result changes. It fails on:

- a CVE that is neither accepted nor patched, with its severity and link;
- an entry in `fw/cve/accepted` that is past its date or matches nothing any
  more, and a program in `fw/sources` without a line in `fw/cve/components`;
- a service that is down or answers oddly, after retries: "could not check",
  exit status 3 instead of 1.

A newer upstream release is a warning with its link.

For a CVE it finds, in this order:

1. update the program;
2. carry upstream's fix as `fw/busybox/<name>.patch`, with the CVE id in the
   first line: the check then counts it as patched;
3. accept it in `fw/cve/accepted`, with a last day and a reason that is true of
   yMod's build. A reason that says something is not built has to be read again
   when that program's build options change.

It can't see:

- the stock kernel and the vendor's binaries, whose sources aren't published;
- a CVE NVD hasn't yet assigned to a product, which can take weeks;
- anything about yash beyond its own advisories: NVD doesn't list it;
- the build-only toolchain, left out on purpose.

## Licences

The repo is MIT ([LICENSE](../LICENSE)). The programs the image is built
from keep their own licences; the sources are the pinned upstream releases
in `fw/sources` and `fw/build/toolchain.sources`, unmodified but for the
patches in `fw/build/` and `fw/busybox/`:

| Program | Licence |
| --- | --- |
| BusyBox | GPL-2.0 |
| yash | GPL-2.0-or-later |
| ncurses (`libtinfo`, linked into yash) | MIT (X11 style) |
| dropbear (with its `scp`, from OpenSSH) | MIT, with parts under other permissive licences (its `LICENSE`) |
| OpenSSH portable's `sftp-server` | BSD-style (its `LICENCE`: ISC and BSD terms per file) |
| musl (linked into every program) | MIT |
| GCC's `libgcc` (linked statically) | GPL-3.0 with the GCC Runtime Library Exception |

Images are built by their owner from their own stock dump and are never
published ([Decisions](../docs/design/decisions.md)).
