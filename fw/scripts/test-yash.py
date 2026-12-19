"""yash on a pseudo-terminal, as an SSH session gives it one: line editing
with each terminal type compiled into its libtinfo, history across
sessions, and completion, yash's own and odi's (fw/yash/completion/odi)
against a stub odi that answers `odi __complete` in the format cli.h
gives. Runs the MIPS yash under qemu-user, in the builder container
(fw/scripts/test-yash.sh); only os, re, sys and time, which the image's
python3-minimal has.

    test-yash.py <yash> <yash-lib dir> <yashrc> <scratch dir>
"""

import os
import re
import sys
import time

YASH, LIB, RC, TMP = sys.argv[1:5]
TERMS = ["linux", "vt100", "xterm", "xterm-256color"]
TIMEOUT = 60
fails = 0

# A stub odi: `odi __complete <words>` answers like odi's cli_complete (the
# candidates for the last word, filtered by it, "word<TAB>description"; a
# key table ends in "."); any other call prints its arguments. Every
# __complete call is logged.
STUB = r"""#!/bin/sh
if [ "${1-}" = __complete ]; then
	printf '%s|' "$@" >> "$TMP/complete.log"; echo >> "$TMP/complete.log"
	# an odi without __complete: its usage on stdout, status 2
	if [ -e "$TMP/old-odi" ]; then echo "usage: odi <command>"; exit 2; fi
	shift
	ctx=
	while [ $# -gt 1 ]; do ctx="$ctx $1"; shift; done
	p=${1-}
	case $ctx in
	"") list='set	change a config key
show	show state
system	firmware, backup, safe mode
version	the version' ;;
	" set")
		case $p in
		vlan.*) list='vlan.mode	VLAN mode
vlan.pvid	the LAN port VLAN' ;;
		*) list='ssh.	1 keys
system.	4 keys
vlan.	2 keys' ;;
		esac ;;
	" set vlan.mode") list='auto	the default
pvid' ;;
	*) list= ;;
	esac
	printf '%s\n' "$list" | while IFS= read -r l; do
		case $l in "$p"*) [ -n "$l" ] && printf '%s\n' "$l" ;; esac
	done
	exit 0
fi
printf 'odi-stub:'; printf ' [%s]' "$@"; echo
"""

ESC = re.compile(r"\x1b(\[[0-?]*[ -/]*[@-~]|\][^\x07\x1b]*(\x07|\x1b\\)|[()][0-9A-Za-z]|[=>78DEHMNOZc])")


def plain(b):
    """The terminal output as text: escape sequences, CRs and bells gone."""
    return ESC.sub("", b.decode("utf-8", "replace")).replace("\r", "").replace("\x07", "")


class Session:
    def __init__(self, term, rc):
        env = {
            "PATH": TMP + "/bin:/usr/bin:/bin",
            "HOME": TMP + "/home",
            "TERM": term,
            "YASH_LOADPATH": LIB,
            "TMP": TMP,
        }
        self.out = b""
        self.pid, self.fd = os.forkpty()
        if self.pid == 0:
            try:
                os.chdir(TMP + "/home")
                os.execvpe("qemu-mips", ["qemu-mips", YASH, "-i", "--rcfile=" + rc], env)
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
    f.write(STUB)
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

# odi: Tab lists the commands with their descriptions, a second Tab
# picks the first.
open(TMP + "/complete.log", "w").close()
m = s.type("odi \t", 1)
check("odi Tab: lists the commands", all(s.expect(w, m) for w in ["set", "show", "system", "version"]), s)
check("odi Tab: with descriptions", s.expect("change a config key", m) and s.expect("show state", m), s)
s.type("\t", 1)
m = s.type("\r")
check("odi Tab Tab: picks the first, set", line(s, "odi-stub: [set]", m), s)

# a partial word with one candidate
s.type("odi sh\t", 1)
m = s.type("\r")
check("odi sh Tab: show", line(s, "odi-stub: [show]", m), s)

# a key table: "vlan." takes no space, so the key goes on; then its values
s.type("odi set vl\t", 1)
s.type("mo\t", 1)
s.type("pv\t", 1)
m = s.type("\r")
check("odi set vl Tab mo Tab pv Tab: set vlan.mode pvid", line(s, "odi-stub: [set] [vlan.mode] [pvid]", m), s)
calls = open(TMP + "/complete.log").read().split("\n")
for c in ["__complete||", "__complete|sh|", "__complete|set|vl|", "__complete|set|vlan.mo|",
          "__complete|set|vlan.mode|pv|"]:
    check("odi __complete called as %s" % c, c in calls)

# an odi without __complete offers nothing (not its usage text)
open(TMP + "/old-odi", "w").close()
open(TMP + "/complete.log", "w").close()
m = s.type("odi \t", 2)
check("odi without __complete: asked, no candidates",
      open(TMP + "/complete.log").read() != "" and "usage" not in plain(s.out[m:]), s)
os.remove(TMP + "/old-odi")
s.type("\x15")
status = s.close()
check("exit status 0", os.WIFEXITED(status) and os.WEXITSTATUS(status) == 0)

if fails:
    print("test-yash: %d failure(s)" % fails, file=sys.stderr)
    sys.exit(1)
print("test-yash: all passed")
