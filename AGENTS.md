# AGENTS.md

Guidance for AI agents working on this repo or on an ODI DFP-34X stick.

## Repo conventions

- Docs are a guide, not a log: describe what to configure and why, not the
  history of how it was found.
- This repo is about yMod. Stock firmware appears only where a yMod design
  choice rests on it, or on the way from stock to yMod and back.
- Where a doc goes: `README.md` is the product page and `docs/README.md` the
  index (a new doc gets its line there). Using yMod on any stick: `docs/*.md`
  (the four there do not move, `odi`'s output names them). What is true of
  one stick only: `docs/models/<model>/`, the id of `fw/models/<model>/`;
  `board.h` and `datapath.h` in `fw/odi/src` are the line between the two. An
  OLT or ISP setup:
  `docs/olts/`; a router: `docs/routers/`. How yMod works on every model:
  `docs/design/`. A shared doc that needs a model's fact links its page or
  names the model.
- Every relative link and `#anchor` in the Markdown must resolve:
  `python3 tools/check-links.py` (CI's lint job runs it). It also checks that
  a doc named in any other file (`docs/<path>.md` in a comment) exists.
- Never commit real identities or credentials: GPON serials, PLOAM passwords,
  MACs, `MAC_KEY`s, WAN logins, public IPs, router names, ISP or location
  names. Use placeholders such as `CXNKxxxxxxxx`, `<user>`, `10.0.2.1`.
- Never commit firmware images or partition dumps.
- Everything that runs on the stick or in containers must keep LF line endings
  (`.gitattributes` enforces it). Check scripts with `sh -n`.
- `fw/odi` C code must pass `fw/lint.sh` (strict warnings, clang-tidy,
  scan-build, cppcheck, GCC analyzer, sanitizers, Valgrind, fuzzing) and be
  clang-formatted (`make -C fw/odi format`). CI runs `fw/lint.sh`, and CI is
  the gate: locally run only `make -C fw/odi test`, `format-check`, and
  cppcheck/clang-tidy on the files you changed, then push and read CI. Fix a finding at its cause. A
  targeted cast, `NOLINT` or suppression needs a comment saying why it is
  safe. A new parser of outside input gets a fuzz harness in `fw/odi/fuzz/`.
  See `fw/README.md`.
- `docs/odi-reference.md` is generated from odi's usage text and key
  registry. A change to either (a new or changed key in `fw/odi/src/reg.c`, a
  command in `main.c`'s command table) runs `sh tools/odi-reference.sh --write`
  and commits the result, and so does every merge of main into such a branch:
  CI's `reference` job fails on a stale file.

## Talking to the stick

On yMod (2IY3): `ssh root@<stick>`, key-only (ssh-ed25519), modern
algorithms. At most 2 interactive sessions (legacy PTYs); commands without a
PTY are not limited. Read the log with `odi log` (`odi daemon` owns
`/proc/kmsg`); change settings with `odi set` / `odi config apply`
(`docs/odi-cli.md`), not by editing `odi.toml` (unchecked until the next
boot). Wrap calls in `timeout`. `/proc/omci/*` prints to the kernel log:
`cat /proc/omci/l2; sleep 1; odi log`. yMod has no `diag`.

On stock, for a first flash or the way back (`docs/models/dfp-34x-2iy3/first-flash.md`):

- Telnet only, one session, and a connection closed without a clean login
  blocks telnet until reboot. Never probe port 23; use
  `tools/stick-telnet-bridge.py`, or `tools/stick-telnet-oneshot.py` if the
  bridge's session gets reset.
- Don't run interactive or looping programs: bare `diag`, `europacli`,
  `ShowStatus`. Always give `diag` a full command line.
- BusyBox 1.12 lacks `head`, `tail`, `sort`, `od`, `touch`, `dmesg`, `wc`;
  filter on the PC side.
- Change no settings (`flash set`, `mib set`): yMod imports what it needs.

GPON MAC counters are clear-on-read; switch port counters are not.

## Lockout traps

Each of these cuts off management access until a power cycle or worse:

- On stock, `diag vlan set state enable` while port 0's PVID is 0.
- A `host.sds_mode` the host can't link with. It takes
  `odi config apply --confirm <time>`.
- Changing `identity.mac` without a matching `identity.mac_key` (stops
  `omci_app`, so the stick never activates on the PON). The two change
  together, under `--confirm`.

Ask the user before any of these, before rebooting a router, and before
anything that drops their internet connection.

## Flashing

- Never write the running bank. `/proc/cmdline`: `root=31:5` = bank 0,
  `root=31:7` = bank 1.
- Back up both kernel and rootfs of the target bank first.
- Write kernel and rootfs together; the banks can hold different versions.
- Verify every write against the padded MD5 (`tools/padded-md5.py`).
- Boot the new bank with `sw_tryactive` first; set `sw_commit` only after it's
  confirmed working. From stock, the image's own `<rootfs.bin>.flash.sh`
  (`tools/flash-inactive-bank.sh`) does all of this but the commit; on yMod, `odi system firmware install` and `--commit`.
- Stock has ~2 MB of free RAM: delete uploaded images as soon as
  they're written.

## Timing

After the stick powers up, allow about 3 minutes before the WAN connection is
expected to work (boot, ranging, OMCI provisioning). Don't conclude it
has failed sooner.

PPPoE in the docs is an example; don't assume it's the WAN service in use.
