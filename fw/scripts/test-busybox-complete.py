#!/usr/bin/env python3
"""Drive an interactive BusyBox ash through a pty and check its Tab
completion of odi's words (fw/busybox/odi-completion.patch) and the login
message it prints as root's shell in safe mode.

usage: test-busybox-complete.py <busybox> <dir with odi> <etc/profile>

Each case types keys (Tab single and double), then turns the line into
echo 'LINE:<line>@E' (Ctrl-A, Ctrl-E) and runs it, so the line the editor
holds is printed exactly, trailing space included (so the cases quote
with " and \\, never '). Runs in the current directory, which it puts
files in. Only the standard library's core
(os, fcntl, select, struct): the builder image has python3-minimal.
"""
import fcntl
import os
import re
import select
import struct
import sys
import time

TIOCSCTTY = 0x540E
TIOCSWINSZ = 0x5414
PROMPT = b"PROMPT> "


class Shell:
    def __init__(self, busybox, path, argv=("ash", "-i"), extra=()):
        self.fd, slave = os.openpty()
        fcntl.ioctl(slave, TIOCSWINSZ, struct.pack("HHHH", 50, 200, 0, 0))
        env = {"PATH": path + ":/usr/bin:/bin", "PS1": PROMPT.decode(), "HOME": os.getcwd(),
               "TERM": "vt100"}
        env.update(extra)
        self.pid = os.fork()
        if self.pid == 0:
            os.setsid()
            fcntl.ioctl(slave, TIOCSCTTY, 0)
            for fd in (0, 1, 2):
                os.dup2(slave, fd)
            os.close(self.fd)
            os.execve(busybox, list(argv), env)
        os.close(slave)
        self.buf = b""
        self.banner = self.until(PROMPT)

    def read(self, quiet=0.4, cap=10.0):
        """Read until nothing comes for `quiet` seconds."""
        out, end = b"", time.time() + cap
        while time.time() < end:
            r, _, _ = select.select([self.fd], [], [], quiet)
            if not r:
                break
            try:
                data = os.read(self.fd, 4096)
            except OSError:
                break
            if not data:
                break
            out += data
        self.buf += out
        return out

    def until(self, pat, cap=10.0):
        end = time.time() + cap
        while pat not in self.buf and time.time() < end:
            self.read(quiet=0.2, cap=1.0)
        if pat not in self.buf:
            raise RuntimeError("no %r in %r" % (pat, self.buf[-400:]))
        before, _, self.buf = self.buf.partition(pat)
        return before.decode(errors="replace").replace("\r", "")

    def type(self, parts):
        """Send each part, letting the editor answer (a Tab runs odi)."""
        seen = b""
        for p in parts:
            os.write(self.fd, p.encode())
            seen += self.read()
        return seen

    def line(self):
        """The line the editor holds, by running echo 'LINE:<line>@E'."""
        self.buf = b""
        os.write(self.fd, b"\x01echo 'LINE:\x05@E'\r")
        end = time.time() + 10
        m = None
        while time.time() < end:
            self.read(quiet=0.2, cap=1.0)
            m = re.search(rb"(?:^|\n)LINE:(.*?)@E\r?\n", self.buf, re.S)
            if m and PROMPT in self.buf[m.end():]:
                break
        if not m:
            raise RuntimeError("no LINE in %r" % self.buf[-400:])
        self.buf = b""
        return m.group(1).decode()


fails = 0
checks = 0


def check(name, ok, detail=""):
    global fails, checks
    checks += 1
    if ok:
        print("busybox-complete: %s: ok" % name)
    else:
        fails += 1
        print("busybox-complete: %s: FAIL %s" % (name, detail), file=sys.stderr)


def case(sh, name, parts, want, listing=(), unlisted=()):
    shown = sh.type(parts).decode(errors="replace").replace("\r", "")
    for pat in listing:
        check("%s: lists %r" % (name, pat), re.search(pat, shown, re.M) is not None,
              "in %r" % shown[-600:])
    for pat in unlisted:
        check("%s: does not list %r" % (name, pat), re.search(pat, shown, re.M) is None,
              "in %r" % shown[-600:])
    got = sh.line()
    check(name, got == want, "line %r, want %r" % (got, want))


def main():
    busybox, odidir = sys.argv[1], sys.argv[2]
    with open("zzfile1", "w") as f:
        f.write("x\n")
    sh = Shell(busybox, odidir)

    # commands, nested subcommands, options
    case(sh, "odi <Tab><Tab>", ["odi ", "\t", "\t"], "odi ",
         [r"^show +the stick's state$", r"^config +diff, apply, confirm, save$", r"^--version "],
         [r"^(init|daemon|sshd|clock|flash) ", r"[()]"])
    case(sh, "partial command", ["odi sh", "\t"], "odi show ")
    case(sh, "nested", ["odi sh co", "\t"], "odi sh counters ")
    case(sh, "nested twice", ["odi system firmware st", "\t"], "odi system firmware status ")
    case(sh, "option", ["odi config apply --c", "\t"], "odi config apply --confirm ")
    case(sh, "ambiguous: common prefix, double Tab lists", ["odi s", "\t", "\t"], "odi s",
         [r"^set +change the pending config$", r"^show +", r"^system +"], [r"^sshd"])
    case(sh, "ambiguous, then one more letter", ["odi s", "\t", "e", "\t"], "odi set ")
    # dotted keys: no space after a table
    case(sh, "key table", ["odi set vl", "\t"], "odi set vlan.")
    case(sh, "key path, enum value", ["odi set vl", "\t", "m", "\t", "p", "\t"],
         "odi set vlan.mode pvid ")
    case(sh, "table listing", ["odi set omci.custom.", "\t", "\t"], "odi set omci.custom.",
         [r"^omci\.custom\.bdp +omci_app -cb$", r"^omci\.custom\.me +"])
    case(sh, "key that is a prefix of another", ["odi set omci.log", "\t", "\t"],
         "odi set omci.log", [r"^omci\.log +omci_app -f$", r"^omci\.log_mask "])
    case(sh, "enum listing with the default", ["odi set vlan.mode ", "\t", "\t"],
         "odi set vlan.mode ", [r"^auto +the default$", r"^pvid *$"])
    case(sh, "bool", ["odi set snmp.enable f", "\t"], "odi set snmp.enable false ")
    case(sh, "abbreviated words before", ["odi se vl.mo a", "\t"], "odi se vl.mo auto ")
    # other commands, and odi with nothing to offer: the usual completion
    case(sh, "non-odi command: file names", ["cat zzf", "\t"], "cat zzfile1 ")
    case(sh, "odi in a longer name is not odi", ["odix sh", "\t"], "odix sh")
    case(sh, "free-form word: file names", ["odi system backup zzf", "\t"],
         "odi system backup zzfile1 ")
    case(sh, "after ;", ["true; odi sh", "\t"], "true; odi show ")
    # quoting and odd input: words are unquoted, never run
    case(sh, "quoted word", ['odi "sh" co', "\t"], 'odi "sh" counters ')
    case(sh, "escaped word", ["odi s\\how co", "\t"], "odi s\\how counters ")
    case(sh, "open quote", ['odi set "vl', "\t"], 'odi set "vlan.')
    case(sh, "$() is not run", ["odi set $(touch pwned1) vl", "\t"], "odi set $(touch pwned1) vl")
    case(sh, "quoted ; is not run", ['odi set ";touch pwned2;" x', "\t"],
         'odi set ";touch pwned2;" x')
    case(sh, "backquote is not run", ["odi `touch pwned3` x", "\t"], "odi `touch pwned3` x")
    for f in ("pwned1", "pwned2", "pwned3"):
        check("nothing ran: %s" % f, not os.path.exists(f))
    # a long line
    long = "odi sh co " + "--all " * 50 + "l"
    case(sh, "long line", [long, "\t"], long + "an ")

    os.write(sh.fd, b"exit\r")

    # Safe mode logs in with ash: dropbear starts "-sh" (here "-ash") with SSH_TTY set.
    # The image's profile is $HOME/.profile here (/etc/profile is the
    # container's own), with the test's PATH, HOME and prompt. No odi daemon
    # runs, so the message says so.
    with open(sys.argv[3]) as f:
        text = f.read()
    home = os.getcwd()
    for a, b in (("PATH=/bin:/etc/scripts", "PATH=%s:/usr/bin:/bin" % odidir),
                 ("HOME=/ ", "HOME=%s " % home),
                 ("PS1='\\h:\\w\\$ '", "PS1='%s'" % PROMPT.decode())):
        check("profile has %s" % a.strip(), text.count(a) == 1)
        text = text.replace(a, b)
    with open(".profile", "w") as f:
        f.write(text)
    logo, dead = "/ /_/ / /  / / /_/ / /_/ /", "odi daemon is not running"
    for name, argv, extra, want in (
            ("ash login over SSH", ["-ash"], {"SSH_TTY": "/dev/pts/0"}, 1),
            ("ash login on the console", ["-ash"], {}, 0),
            ("ash in the session", ["ash", "-i"], {"SSH_TTY": "/dev/pts/0"}, 0)):
        login = Shell(busybox, odidir, argv, extra)
        check("%s: %s" % (name, "the login message, once" if want else "no login message"),
              login.banner.count(logo) == want and (dead in login.banner) == bool(want),
              "in %r" % login.banner)
        os.write(login.fd, b"exit\r")

    time.sleep(0.5)
    print("busybox-complete: %d checks, %d failed" % (checks, fails))
    return 1 if fails else 0


if __name__ == "__main__":
    sys.exit(main())
