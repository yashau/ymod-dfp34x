# Login shell

Root's SSH login shell is [yash](https://magicant.github.io/yash/) (C
version, `fw/sources`), for its programmable completion and line editing:
Tab completes `odi`'s commands, options, config keys and values, with
their descriptions, from `odi` itself (`odi __complete`). Everything else
keeps BusyBox ash as `/bin/sh`: `rcS`, `odi`'s own commands, and the
`ttyS0` console (`inittab`), an independent way in.

| What | Where | Why |
|---|---|---|
| yash, static | `/bin/yash` | `/etc/passwd` names it for root; listed in `/etc/shells`, or dropbear refuses the login |
| completion scripts | `/usr/share/yash/completion/` (yash's load path) | yash's `INIT` and its scripts for `cd`, `set` and the job-control built-ins (`fw/yash/completion.list`); ours for `odi` (`fw/yash/completion/odi`). yash's scripts for external commands describe GNU and BSD tools, not BusyBox's applets, so they stay out |
| login profile | `/.yash_profile` (root's home is `/`) | yash reads it instead of `/etc/profile`; it sources `/etc/profile`, so `PATH`, `HOME` and `TERM` match the console's |
| interactive rc | `/.yashrc` | prompt `<hostname>:<dir>#` (the host name is [`system.hostname`](../odi-toml.md#system), `ymod` by default), emacs keys, history (a command typed after a space stays out of it) |
| safe mode's passwd | `/etc/odi/passwd.safe` | root with `/bin/sh` ([Safe mode](../odi-cli.md#system-safe-mode)) |

`ssh stick 'cmd'` runs `yash -c 'cmd'` (no profile, no rc). yash is a
POSIX shell, but its `echo` follows `ECHO_STYLE`, which is unset:
backslashes are interpreted and `-n` is printed, not taken. Commands sent
over SSH use `printf`, or `sh -c '...'` for ash. Files go with `scp` and
`sftp` ([SSH file transfer](#ssh-file-transfer)).

**Terminal handling.** yash's line editing needs terminfo: `setupterm`,
`tigetflag`, `tigetnum`, `tigetstr`, `tparm`, `tputs` and `del_curterm`, no
more of curses. The build (`fw/scripts/build-yash.sh`) makes ncurses 6.6's
`libtinfo` alone, static, with no terminfo database (`--disable-database`):
the entries for `linux`, `vt100`, `xterm` and `xterm-256color` are compiled
into it (`--with-fallbacks`), so the stick needs no terminfo files and no
`TERMINFO` setting. A host build of the same ncurses supplies the `tic`
and `infocmp` that make those entries, from `terminfo.src` without its
optional padding (`$<2>`; the mandatory `$<2/>` stays): `tputs` outside
curses pads every delay with NULs at the line's speed, which put hundreds
of NULs on each `vt100` prompt. Curses skips that padding on `xon`
terminals such as `vt100`, and no terminal on an SSH session needs it;
`linux` and `xterm` have none. With any other `TERM` yash has no
line editing and reads lines as ash does; the shell still works. Terminals
that call themselves something else (`screen`, `tmux-256color`, `rxvt`)
log in with `TERM=xterm-256color ssh ...`, or `export TERM=xterm` once in.

**Characters.** musl has wide characters and its locales built in, with no
locale files: the `C` locale is single-byte, and any other name (`C.UTF-8`)
is UTF-8. Logins get no `LANG`, so yash edits bytes; `LC_CTYPE=C.UTF-8`
in the session makes it edit UTF-8 characters.

**Left out of the build:** native language support (gettext), the `help`
built-in's text, the manual, `/dev/tcp` and `/dev/udp` redirections, the
directory stack (`pushd`, `popd`, `dirs`), and `[[ ]]` (`[ ]` stays). Kept:
line editing, history, arrays, `printf`/`echo`/`test` (completion calls
`printf` and `[` in loops, which as BusyBox applets would fork each time)
and `ulimit`. Completion scripts ship for `odi` and for `cd`, `set` and
the job-control built-ins; other commands complete file names.

**History** is `/var/run/yash_history`, in RAM (`/var` is a ramfs): shared
by the sessions, 500 commands at most, gone at a reboot. It is never on
the config partition: yash rewrites the file as commands are entered, and
that would wear the flash for no gain on a box that is rebuilt from its
config.

**Safe mode logs in with ash.** In [safe mode](../odi-cli.md#system-safe-mode) `odi init`
bind-mounts `/etc/odi/passwd.safe` (root's shell `/bin/sh`) over
`/etc/passwd`, so an SSH login gets the same BusyBox ash as the console:
the fewest programs between a broken boot and a shell. A mount that fails
is an init failure, and logins keep yash, which works too.

**No lockout.** `fw/scripts/check-image.sh`, run on every image, refuses
one where root's shell in `/etc/passwd` or in `/etc/odi/passwd.safe` is not
in the image, not executable, not in `/etc/shells`, or does not run
`-c 'echo ok'` under qemu, or where `inittab` has no `ttyS0` shell that
runs. `fw/scripts/test-image.sh` checks that it does, on images broken each
of those ways.

**Size and memory.** The build log's packed-part table gives yash (with
`libtinfo`) and its completion scripts on their own; the stripped binary
has a size ceiling in `build-yash.sh`. Each interactive session is one
yash process; with at most 2 interactive sessions (2 PTYs), that is at
most 2 at once, plus one short-lived `odi __complete` per Tab on `odi`'s
arguments. Measured on a stick (stock firmware): a session is 508 kB
resident idle (`VmRSS`) and about 950 kB at its peak (`VmHWM`, after
completion); all four `TERM`s edit without a single NUL byte.

## Login message

An interactive SSH login starts with who the stick is and what is not fine,
from `odi daemon`'s [list](../monitoring.md#what-is-not-fine), most urgent
first; with nothing wrong, the logo and the identity are all of it:

```
                  __  ___          __
    ----   __  __/  |/  /___  ____/ /    yMod  0.2.0+g411080a1b2c3
   -----  / / / / /|_/ / __ \/ __  /     model DFP-34X-2IY3
  -----  / /_/ / /  / / /_/ / /_/ /      pon   O5 for 3d 4h
 ----    \__, /_/  /_/\____/\__,_/       rx/tx -21.6 / 2.6 dBm
        /____/                           vlan  91 (from the OLT)

REBOOT PENDING  changed settings: vlan.mode, ssh.port; a reboot puts them into
                use
```

- `/etc/profile` runs `odi __motd` when the shell is interactive, stdout is
  a terminal and `SSH_TTY` is set (dropbear sets it with a PTY). Both yash
  and safe mode's ash read that file, once per login: a shell started from
  the session does not. `ssh stick 'cmd'`, `scp`, `sftp` and the console get
  no byte of it.
- It reads run files (`/var/run/odi/attention`, rewritten every 10 s and at
  each change), so it waits for no hardware and no lock, and is killed after
  2 s. Once `odi system firmware` has changed a bank variable in this boot it
  also reads the U-Boot environment, so its `TRIAL` line is right at once.
  With no `odi daemon`, or a list older than 60 s, it says that instead. If
  it fails, the shell starts without it.
- `rx/tx` is the optical power received and sent. Each can be `no light` (the
  optics read 0) or `not read` on its own, said once when it is so for both.
- 80 columns at most; a narrower terminal gets it without the logo. Colour
  needs `TERM` (not `dumb`); a `TERM` ending in `256color` gets the faded
  logo.

## SSH file transfer

`sftp`, `scp` and SFTP clients (WinSCP, FileZilla, Termius) work as root.
dropbear serves the `sftp` subsystem with OpenSSH portable's
`sftp-server` at `/usr/libexec/sftp-server` (`SFTPSERVER_PATH`), built
static without OpenSSL; OpenSSH's `scp` uses SFTP by default. Legacy `scp
-O` runs `scp -t`/`-f` on the stick, dropbear's own `scp` in
`dropbearmulti`. These sessions have no PTY, so the 2-session limit doesn't
apply. dropbear runs both through root's login shell
(`<shell> -c <command>`, as any command), so they work with whichever
shell `/etc/passwd` names, ash in safe mode included; `-c` reads no
profile, so the [login message](#login-message) never gets into the transfer. `/var/tmp` is
RAM: a firmware image goes into `odi system firmware install` through stdin
([Firmware upgrade](upgrade.md)), not as a copy.
