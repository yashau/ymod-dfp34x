# AGENTS.md

For AI agents working on this repo or on an ODI DFP-34X stick.

yMod is custom firmware for a family of GPON SFP sticks: the stock kernel and
the Realtek OMCI stack, and one static C program, `odi`, in place of the rest.

| Model | `MODEL=` | Status |
|---|---|---|
| [DFP-34X-2IY3](docs/models/dfp-34x-2iy3/README.md) | `dfp-34x-2iy3` | supported |
| [DFP-34X-2C3 and 2C2](docs/models/dfp-34x-2c3/README.md) | `dfp-34x-2c3` | boots; [untested with light](docs/models/dfp-34x-2c3/README.md#status), not for a live line |

## Rules

- **Neither model is the default in shared code.** What differs goes behind
  `board.h` (hardware) or `datapath.h` (forwarding engine), in a file of the model's.
  Name both models or none.
- **One `odi.toml` is valid on every model.** The board and the datapath decide how
  a setting is carried out, never whether it is valid
  ([models.md](docs/design/models.md)).
- Derive facts per stick, from that model's own dump. Never carry one over from the
  other model or from a listing.
- Never commit firmware images, partition dumps or anything taken out of them.
- Never commit real identities or credentials: GPON serials, PLOAM passwords, MACs,
  `MAC_KEY`s, WAN logins, public IPs, router names, ISP or location names. Use
  placeholders such as `CXNKxxxxxxxx`, `<user>`, `10.0.2.1`.
- LF line endings in everything that runs on the stick or in containers
  (`.gitattributes` enforces it).

## Layout

| Path | What |
|---|---|
| `fw/models/<model>/` | `model.conf` (its values), `keep` (files taken from stock), `stock.sha256`, `patches/`; `fw/models/default` is only what a build without `MODEL` takes |
| `fw/odi/src/` | `odi`, shared but for `board_<board>.c` and `dp_<datapath>*.c`: `2iy3` and `rg` for the 2IY3, `2c3` and `rtk` for the 2C3 |
| `fw/odi/tests/`, `fw/odi/fuzz/` | suites (all run for each model), one fake switch per datapath, fuzz harnesses |
| `fw/image/`, `fw/scripts/`, `fw/build/` | files laid into the image, its assembly and checks, the toolchain |
| `tools/` | host and stick scripts, repo checks |
| `.github/workflows/` | `ci.yml` calls `model.yml` once per model; `tools/ci-changes.sh` picks the models a change needs |

## Build and test

[fw/README.md](fw/README.md) has the details. `MODEL=<model>` works for each of these:

```sh
MODEL=dfp-34x-2c3 make -C fw/odi test                # host suites, no Docker
make -C fw/odi format-check                          # clang-format from mise.toml
MODEL=dfp-34x-2c3 fw/lint.sh boundary cppcheck tidy  # in the lint image
MODEL=dfp-34x-2c3 fw/build-image.sh rN.bin keys.pub rootfs.bin
```

- Run the host suites for **both** models after a change to shared code. CI is the
  gate and runs the rest of `fw/lint.sh`: push and read it.
- Fix a finding at its cause. A cast, `NOLINT` or suppression needs a comment
  saying why it is safe. A new parser of outside input gets a fuzz harness.
- A new or changed key (`reg.c`) or command (`main.c`) changes
  `docs/odi-reference.md`: `sh tools/odi-reference.sh --write`, also after merging
  main into such a branch.
- Scripts: `sh tools/check-shell.sh`. Models: `sh tools/test-models.sh`.

## Docs

- A guide, not a log: what is true now, what to configure and why. No history.
- Stock firmware appears only where a yMod design choice rests on it, or on the way
  from stock to yMod and back.
- True of one stick only: `docs/models/<model>/`. Using yMod on any stick:
  `docs/*.md` (those four don't move, `odi`'s output names them). How yMod works:
  `docs/design/`. OLT or ISP setups: `docs/olts/`. Routers: `docs/routers/`. A shared
  doc that needs a model's fact links its page or names the model.
- A new doc gets its line in `docs/README.md`.
- `python3 tools/check-links.py` checks every link, `#anchor` and doc path, those in
  code comments too.
- PPPoE is an example; don't assume it's the WAN service in use.

## Talking to a stick

**On yMod**, every model: `ssh root@<stick>`, key-only (ssh-ed25519). At most 2
interactive sessions; commands without a PTY are not limited.

- Wrap calls in `timeout`.
- Read the log with `odi log` (`odi daemon` owns `/proc/kmsg`). `/proc/omci/*` prints
  to the kernel log: `cat /proc/omci/l2; sleep 1; odi log`.
- Change settings with `odi set` and `odi config apply` ([odi-cli.md](docs/odi-cli.md)),
  not by editing `odi.toml` (unchecked until the next boot).
- There is no `diag`: `odi show` and `odi probe`.

**On stock**, for a first flash or the way back:

- Telnet only, one session. A connection closed without a clean login blocks telnet
  until a power cycle. Never probe port 23; use `tools/stick-telnet-bridge.py`, or
  `tools/stick-telnet-oneshot.py` if the bridge's session gets reset.
- Don't run interactive or looping programs: bare `diag`, `europacli`, `ShowStatus`.
  Give `diag` a full command line, and on the 2C3 `</dev/null` too, or it eats the
  bridge's end marker.
- BusyBox lacks `head`, `tail`, `sort`, `od`, `touch`, `dmesg`, `wc`; filter on the PC.
- Change no settings (`flash set`, `mib set`): yMod imports what it needs.

GPON MAC counters clear on read; switch port counters don't.

A stick needs about 3 minutes from power-up to a working WAN (boot, ranging, OMCI).
Don't conclude it has failed sooner.

## Lockout traps

Each cuts off management until a power cycle or worse:

- On stock, `diag vlan set state enable` while port 0's PVID is 0.
- A `host.sds_mode` the host can't link with. It takes
  `odi config apply --confirm <time>`.
- `identity.mac` without its matching `identity.mac_key`: `omci_app` stops, so the
  stick never activates on the PON. The two change together, under `--confirm`.

**Ask the user** before any of these, before rebooting a router, and before
anything that drops their internet connection, a reboot of the stick included.

## Flashing

First flash: [the runbook](docs/models/dfp-34x-2iy3/first-flash.md), and
[what differs on the 2C3](docs/models/dfp-34x-2c3/first-flash.md). On yMod:
`odi system firmware install --manifest`, then `--commit`.

- An image fits one model. Go by the stick, not its name
  ([2IY3](docs/models/dfp-34x-2iy3/README.md#how-to-tell),
  [2C3](docs/models/dfp-34x-2c3/README.md#how-to-tell)).
- Never write the running bank. `/proc/cmdline`: `root=31:5` = bank 0,
  `root=31:7` = bank 1.
- Back up both kernel and rootfs of the target bank first.
- Write kernel and rootfs together; the banks can hold different versions.
- Verify every write against the padded MD5 (`tools/padded-md5.py`).
- Boot the new bank with `sw_tryactive` first; commit only once it's confirmed
  working. Never commit a debug image.
- From stock, the image's own `<rootfs.bin>.flash.sh` does all of this but the backup
  and the commit.
- Stock has 1 to 3 MB of free RAM: free some before an upload, and delete uploaded
  images as soon as they're written.
