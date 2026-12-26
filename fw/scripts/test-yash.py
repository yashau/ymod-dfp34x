"""yash on a pseudo-terminal, as an SSH session gives it one: line editing
with each terminal type compiled into its libtinfo, history across
sessions, and completion, yash's own and odi's (fw/yash/completion/odi)
from the built odi's `odi __complete` (docs/odi-cli.md, "Shorthand and
completion"), run under qemu-user like yash; and the login message
(docs/design/ssh.md, "Login message") from the image's profile. Runs in the
builder container (fw/scripts/test-yash.sh); only os, re, sys and time,
which the image's python3-minimal has.

    test-yash.py <yash> <yash-lib dir> <image root> <odi> <scratch dir>
"""

import os
import re
import sys
import time

YASH, LIB, ROOT, ODI, TMP = sys.argv[1:6]
RC = ROOT + "/.yashrc"
TERMS = ["linux", "vt100", "xterm", "xterm-256color"]
TIMEOUT = 60
fails = 0

# odi on PATH: the built odi under qemu, for `odi __complete` and the
# login's `odi __motd` only (the tests never run an odi command: the line is
# echoed instead). Each call for completion is
# logged, to check the words yash passes. With $TMP/old-odi it acts as an
# odi from before __complete: its usage and status 2.
WRAP = r"""#!/bin/sh
[ "${1-}" != __motd ] || exec qemu-mips '%s' "$@"
[ "${1-}" = __complete ] || { echo "test-yash: odi run as a command: $*" >&2; exit 2; }
printf '%%s|' "$@" >> "$TMP/complete.log"; echo >> "$TMP/complete.log"
if [ -e "$TMP/old-odi" ]; then echo "usage: odi <command>"; exit 2; fi
exec qemu-mips '%s' "$@"
"""

ESC = re.compile(r"\x1b(\[[0-?]*[ -/]*[@-~]|\][^\x07\x1b]*(\x07|\x1b\\)|[()][0-9A-Za-z]|[=>78DEHMNOZc])")


def plain(b):
    """The terminal output as text: escape sequences, CRs and bells gone."""
    return ESC.sub("", b.decode("utf-8", "replace")).replace("\r", "").replace("\x07", "")


class Session:
    def __init__(self, term, rc, args=("-i",), arg0=YASH, extra=()):
        env = {
            "PATH": TMP + "/bin:/usr/bin:/bin",
            "HOME": TMP + "/home",
            "TERM": term,
            "YASH_LOADPATH": LIB,
            "TMP": TMP,
        }
        env.update(extra)
        self.out = b""
        self.pid, self.fd = os.forkpty()
        if self.pid == 0:
            try:
                os.chdir(TMP + "/home")
                os.execvpe("qemu-mips", ["qemu-mips", "-0", arg0, YASH] + list(args) +
                          ["--rcfile=" + rc], env)
            finally:
                os._exit(127)
        os.set_blocking(self.fd, False)

    def read(self):
        try:
            b = os.read(self.fd, 65536)
        except BlockingIOError:
            return True
        except OSError:  # EIO: the shell has gone
            return False
        if not b:
            return False
        self.out += b
        return True

    def expect(self, text, since=0):
        """Wait until text shows in the output after byte offset since."""
        end = time.time() + TIMEOUT
        while time.time() < end:
            if text in plain(self.out[since:]):
                return True
            if not self.read():
                break
            time.sleep(0.02)
        return text in plain(self.out[since:])

    def type(self, keys, settle=0.3):
        """Type keys, then let the shell react (qemu is slow)."""
        mark = len(self.out)
        os.write(self.fd, keys.encode())
        end = time.time() + settle
        while time.time() < end:
            self.read()
            time.sleep(0.02)
        return mark

    def close(self):
        """End the session with ^D on an empty line: EOF, not a command, so
        the history's last command stays the test's own."""
        os.write(self.fd, b"\x04")
        end = time.time() + TIMEOUT
        while time.time() < end and self.read():
            time.sleep(0.02)
        os.close(self.fd)
        return os.waitpid(self.pid, 0)[1]


def check(name, ok, s=None):
    global fails
    if ok:
        print("test-yash: %s: ok" % name)
    else:
        fails += 1
        print("test-yash: %s: FAIL" % name, file=sys.stderr)
        if s is not None:
            print("--- output ---\n%s\n--- end ---" % plain(s.out)[-3000:], file=sys.stderr)


def line(s, text, since=0):
    """Whether text is a whole line of the output (a command's output, not
    the command line that typed it)."""
    end = time.time() + TIMEOUT
    while True:
        if text in plain(s.out[since:]).split("\n"):
            return True
        if time.time() > end or not s.read():
            return text in plain(s.out[since:]).split("\n")
        time.sleep(0.02)


os.makedirs(TMP + "/bin", exist_ok=True)
os.makedirs(TMP + "/home", exist_ok=True)
with open(TMP + "/bin/odi", "w") as f:
    f.write(WRAP % (ODI, ODI))
os.chmod(TMP + "/bin/odi", 0o755)

# The image's yashrc, with the history file moved out of /var/run.
hist = TMP + "/history"
rc_text = open(RC).read()
want = "HISTFILE=/var/run/yash_history"
check("yashrc sets %s" % want, rc_text.count(want) == 1)
rc = TMP + "/yashrc"
with open(rc, "w") as f:
    f.write(rc_text.replace(want, "HISTFILE=" + hist))
host = open("/proc/sys/kernel/hostname").read().strip()
prompt = "%s:%s$ " % (host, TMP + "/home")

# Line editing with every compiled-in terminal type: Tab completes "ech" to
# the echo built-in only when yash edits the line itself.
for t in TERMS:
    s = Session(t, rc)
    check("%s: the prompt is host:dir$" % t, s.expect(prompt), s)
    m = s.type("ech\t")
    s.type("ok-%s\r" % t)
    check("%s: line editing (Tab completes ech)" % t, line(s, "ok-" + t, m), s)
    # tputs pads optional delays with NULs unless the entry has none
    # (fw/scripts/build-yash.sh)
    check("%s: no NUL padding" % t, b"\0" not in s.out, s)
    s.close()

# A terminal type without an entry: no line editing, but a working shell.
s = Session("no-such-term", rc)
check("unknown TERM: the prompt", s.expect(prompt), s)
m = s.type("echo ok-plain\r")
check("unknown TERM: commands run", line(s, "ok-plain", m), s)
s.close()

# Editing (emacs keys): Ctrl-A, Backspace (DEL), Ctrl-E, Ctrl-W.
s = Session("xterm", rc)
s.expect(prompt)
m = s.type("cho edit-okX\x7f\x01e\x05 junk\x17\r")
check("editing: ^A, DEL, ^E, ^W", line(s, "edit-ok", m), s)
m = s.type("echo hist-one\r")
check("history: a command", line(s, "hist-one", m), s)
s.close()
check("history: saved to HISTFILE", os.path.exists(hist) and "echo hist-one" in open(hist, errors="replace").read())

# History in the next session: Up (xterm's kcuu1 in keypad mode) and ^P.
s = Session("xterm", rc)
s.expect(prompt)
m = s.type("\x1bOA\r")
check("history: Up recalls the last session's command", line(s, "hist-one", m), s)
m = s.type("\x10\r")
check("history: ^P", line(s, "hist-one", m), s)
s.close()

# Completion: yash's own (completion/set, loaded through completion/INIT).
s = Session("xterm", rc)
s.expect(prompt)
m = s.type("set --hist-sp\t", 1)
check("yash's completion: set --hist-sp -> --hist-space", s.expect("--hist-space", m), s)
s.type("\x15")  # ^U: drop the line

# odi, from the built odi's tables. Each case types keys, then shows the
# line the editor holds by turning it into echo 'LINE:<line>@E' (^A, ^E),
# trailing space included; so no case has a ' or a \.
with open(TMP + "/home/zzfile1", "w") as f:
    f.write("x\n")


def held(s):
    m = s.type("\x01echo 'LINE:\x05@E'\r")
    end = time.time() + TIMEOUT
    while True:
        r = re.search(r"(?:^|\n)LINE:(.*?)@E\n", plain(s.out[m:]), re.S)
        if r or time.time() > end or not s.read():
            return r.group(1) if r else None
        time.sleep(0.02)


def case(s, name, keys, want, listing=(), unlisted=()):
    m = len(s.out)
    for k in keys:
        s.type(k, 1 if "\t" in k else 0.3)
    shown = plain(s.out[m:])
    for w in listing:
        check("%s: lists %r" % (name, w), w in shown, s)
    for w in unlisted:
        check("%s: does not list %r" % (name, w), w not in shown, s)
    got = held(s)
    check("%s: %r" % (name, want), got == want, s)
    if got != want:
        print("    line %r" % got, file=sys.stderr)


open(TMP + "/complete.log", "w").close()
case(s, "odi Tab", ["odi \t"], "odi ",
     ["show", "the stick's state", "config", "diff, apply, confirm, save", "set",
      "change the pending config"],
     # the image's own commands are hidden; yash adds the only parentheses
     ["init", "daemon", "sshd", "clock", "flash", "((", "))"])
case(s, "partial command", ["odi sh\t"], "odi show ")
case(s, "nested", ["odi sh co\t"], "odi sh counters ")
case(s, "nested twice", ["odi system firmware st\t"], "odi system firmware status ")
case(s, "option", ["odi config apply --c\t"], "odi config apply --confirm ")
case(s, "ambiguous: lists, keeps the prefix", ["odi s\t"], "odi s", ["set", "show", "system"],
     ["sshd"])
case(s, "ambiguous, then one more letter", ["odi s\t", "e\t"], "odi set ")
# dotted keys: a table takes no space, the next Tab goes on into it
case(s, "key table: no space after .", ["odi set vl\t"], "odi set vlan.")
case(s, "key path, enum value", ["odi set vl\t", "m\t", "p\t"], "odi set vlan.mode pvid ")
case(s, "enum values with the default", ["odi set vlan.mode \t"], "odi set vlan.mode ",
     ["auto", "(the default)", "pvid"], ["((the default))"])
case(s, "bool", ["odi set snmp.enable f\t"], "odi set snmp.enable false ")
case(s, "key description, plain", ["odi set system.\t"], "odi set system.",
     ["system.hostname", "(the stick's host name"], ["(("])
case(s, "abbreviated words before", ["odi se vl.mo a\t"], "odi se vl.mo auto ")
# nothing from odi: file names, as in ash
case(s, "free-form word: file names", ["odi system backup zzf\t"], "odi system backup zzfile1 ")
# words are parsed, never run
s.type("odi set $(touch pwned1) `touch pwned2` vl\t", 1)
held(s)
for f in ("pwned1", "pwned2"):
    check("nothing ran: %s" % f, not os.path.exists(TMP + "/home/" + f))
calls = open(TMP + "/complete.log").read().split("\n")
for c in ["__complete||", "__complete|sh|", "__complete|sh|co|", "__complete|set|vl|",
          "__complete|set|vlan.m|", "__complete|set|vlan.mode|p|", "__complete|se|vl.mo|a|"]:
    check("odi __complete called as %s" % c, c in calls)

# an odi without __complete: its usage never shows; file names instead
open(TMP + "/old-odi", "w").close()
open(TMP + "/complete.log", "w").close()
m = len(s.out)
case(s, "odi without __complete: file names", ["odi zzf\t"], "odi zzfile1 ")
check("odi without __complete: asked, no usage text",
      open(TMP + "/complete.log").read() != "" and "usage" not in plain(s.out[m:]), s)
os.remove(TMP + "/old-odi")
status = s.close()
check("exit status 0", os.WIFEXITED(status) and os.WEXITSTATUS(status) == 0)

# The login message, from the image's own profile (only its PATH and HOME are
# the test's). dropbear starts "-yash" with SSH_TTY set for a login on a
# terminal. No odi daemon runs here, so the message says so.
with open(ROOT + "/etc/profile") as f:
    text = f.read()
for a, b in (("PATH=/bin:/etc/scripts", "PATH=" + TMP + "/bin:/usr/bin:/bin"),
             ("HOME=/ ", "HOME=" + TMP + "/home ")):
    check("profile sets %s" % a.strip(), text.count(a) == 1)
    text = text.replace(a, b)
with open(TMP + "/profile", "w") as f:
    f.write(text)
with open(ROOT + "/.yash_profile") as f:
    text = f.read()
check(".yash_profile reads /etc/profile", text.count("\n. /etc/profile\n") == 1)
with open(TMP + "/home/.yash_profile", "w") as f:
    f.write(text.replace(". /etc/profile", ". " + TMP + "/profile"))
LOGO = "/ /_/ / /  / / /_/ / /_/ /"
DEAD = "odi daemon is not running: no monitoring, log or traps"
SSH = {"SSH_TTY": "/dev/pts/0"}

s = Session("xterm-256color", rc, args=(), arg0="-yash", extra=SSH)
check("login: the prompt", s.expect(prompt), s)
out = plain(s.out)
check("login: the logo, once", out.count(LOGO) == 1, s)
check("login: the daemon is not running", re.search("^FAULT +" + DEAD + "$", out, re.M), s)
check("login: before the prompt", out.find(DEAD) < out.find(prompt), s)
check("login: 256 colours", b"\x1b[38;5;51m" in s.out, s)
m = s.type("%s '%s' --rcfile='%s'\r" % ("qemu-mips", YASH, rc), 1)
s.type("echo nes''ted\r", 1)
check("a yash in the session: the prompt", line(s, "nested", m), s)
check("a yash in the session: no message", LOGO not in plain(s.out[m:]), s)
s.close()

s = Session("xterm", rc, args=(), arg0="-yash")
check("a login that is not SSH's: the prompt", s.expect(prompt), s)
check("a login that is not SSH's: no message", LOGO not in plain(s.out), s)
bare = plain(s.out).split(prompt)[0]  # yash's own mark of a line's start
s.close()

s = Session("xterm", rc, args=("-c", "echo only"), extra=SSH)
while s.read():
    time.sleep(0.02)
check("a command on a terminal: not one extra byte", s.out == b"only\r\n", s)
os.close(s.fd)
os.waitpid(s.pid, 0)

# a login without a terminal (a script on ssh's stdin)
r, w = os.pipe()
pid = os.fork()
if pid == 0:
    os.dup2(os.open("/dev/null", os.O_RDONLY), 0)
    os.dup2(w, 1)
    os.dup2(w, 2)
    os.close(r)
    os.execvpe("qemu-mips", ["qemu-mips", "-0", "-yash", YASH, "-i", "--rcfile=" + rc],
               {"PATH": TMP + "/bin:/usr/bin:/bin", "HOME": TMP + "/home", "TERM": "xterm",
                "YASH_LOADPATH": LIB, "TMP": TMP, "SSH_TTY": "/dev/pts/0"})
os.close(w)
out = b""
while True:
    b = os.read(r, 65536)
    if not b:
        break
    out += b
os.waitpid(pid, 0)
check("no terminal: no message", LOGO not in plain(out) and "FAULT" not in plain(out))

# odi missing, or failing: the shell starts, and says nothing of it
for name, body in (("failing", "#!/bin/sh\necho broken >&2\nexit 1\n"), ("missing", None)):
    os.remove(TMP + "/bin/odi")
    if body:
        with open(TMP + "/bin/odi", "w") as f:
            f.write(body)
        os.chmod(TMP + "/bin/odi", 0o755)
    s = Session("xterm", rc, args=(), arg0="-yash", extra=SSH)
    check("odi %s: the prompt" % name, s.expect(prompt), s)
    check("odi %s: no other text" % name, plain(s.out).split(prompt)[0] == bare, s)
    s.close()

if fails:
    print("test-yash: %d failure(s)" % fails, file=sys.stderr)
    sys.exit(1)
print("test-yash: all passed")
