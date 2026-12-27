#!/bin/sh
# Test the image assembler on a synthetic stock rootfs, in the builder
# container (CI has no real dump, and none may be committed). The fake dump
# has the stock layout: the keep set as small MIPS ELFs (dynamic, with the
# uClibc interpreter and NEEDED entries) or dummy files, plus things that must
# never ship (web UI, telnetd, diag, configd, mib and libmib, the stock busybox).
set -eu
# shellcheck source=env.sh
. "${FW:-/repo/fw}/scripts/env.sh"

# What the model's dump has: its forwarding engine's module, and on the 2IY3
# a rtkbosa linked against libmib with the script that asks the mib command.
case $MODEL_DATAPATH in
rg) MODULE=pf_rg ;;
rtk) MODULE=pf_rtk ;;
*) echo "test-image: no module known for MODEL_DATAPATH=$MODEL_DATAPATH" >&2; exit 1 ;;
esac
with_mib() { grep -qx etc/scripts/rtkbosa.sh "$MODEL_DIR/keep"; }

D=$WORK/test-image
F=$D/fake
rm -rf "$D" && mkdir -p "$F/bin" "$F/lib/omci" "$F/lib/features/internal" \
	"$F/lib/modules/features" "$F/etc/scripts" "$F/home/httpd/web"
fails=0
pass() { echo "test-image: $*: ok"; }
fail() { echo "test-image: $*: FAIL" >&2; fails=$((fails + 1)); }
# set -e stops the script at a command that fails outside a check: say so,
# or the build ends with a bare exit status
stopped() {
	rc=$1
	[ "$rc" -eq 0 ] || [ "$fails" -gt 0 ] ||
		echo "test-image: stopped by a failing command (exit $rc); run it with sh -x to see which" >&2
}
trap 'stopped $?' EXIT

# Vendor-like ELFs: shared libraries with a soname, and dynamic executables
# using the uClibc loader.
echo 'int f(void) { return 0; }' > "$D/lib.c"
echo 'int f(void); int main(void) { return f(); }' > "$D/exe.c"
solib() { # <file> <soname> [<needed lib>...]
	out=$1 so=$2; shift 2
	"$T-gcc" -shared -fPIC -nostdlib -Wl,-soname,"$so" -o "$out" "$D/lib.c" -L"$F/lib" "$@"
}
exe() { # <file> <needed lib>...
	out=$1; shift
	"$T-gcc" -nostdlib -Wl,--dynamic-linker=/lib/ld-uClibc.so.0 -Wl,-e,main -o "$out" "$D/exe.c" \
		-L"$F/lib" "$@"
}
solib "$F/lib/libuClibc-0.9.30.3.so" libc.so.0
ln -s libuClibc-0.9.30.3.so "$F/lib/libc.so.0"
for l in pthread dl m rt; do
	solib "$F/lib/lib$l-0.9.30.3.so" "lib$l.so.0" -l:libc.so.0
	ln -s "lib$l-0.9.30.3.so" "$F/lib/lib$l.so.0"
done
solib "$F/lib/ld-uClibc-0.9.30.3.so" ld-uClibc.so.0
ln -s ld-uClibc-0.9.30.3.so "$F/lib/ld-uClibc.so.0"
solib "$F/lib/libgcc_s.so.1" libgcc_s.so.1 -l:libc.so.0
for l in rtk omci_gos omci_fal omci_mib omci_api pr; do
	solib "$F/lib/lib$l.so" "lib$l.so" -l:libc.so.0
done
exe "$F/bin/omci_app" -lomci_gos -lomci_fal -lomci_mib -lpr -lrtk -l:libpthread.so.0 \
	-l:libdl.so.0 -l:libc.so.0 -l:libgcc_s.so.1
exe "$F/bin/omcicli" -lomci_gos -lomci_api -l:libc.so.0
exe "$F/bin/nv" -l:libc.so.0
# stock's libmib: never shipped, but the 2IY3's rtkbosa needs one by its soname
solib "$F/lib/libmib.so" libmib.so.0 -l:libc.so.0
if with_mib; then
	exe "$F/bin/rtkbosa" -lrtk -l:libmib.so -l:libc.so.0
	echo "fake etc/scripts/rtkbosa.sh" > "$F/etc/scripts/rtkbosa.sh"
else
	exe "$F/bin/rtkbosa" -lrtk -l:libc.so.0
fi
exe "$F/bin/europacli" -lrtk -l:libpthread.so.0 -l:libc.so.0
solib "$F/lib/omci/me_a.so" me_a.so -lomci_mib -lrtk -l:libc.so.0
solib "$F/lib/omci/mib_ExtVlanTagOperCfgData.so" mib_ExtVlanTagOperCfgData.so -lomci_mib -l:libc.so.0
solib "$F/lib/omci/mib_Dot1RateLimiter.so" mib_Dot1RateLimiter.so -lomci_mib -l:libc.so.0
solib "$F/lib/features/internal/bdp_00000080.so" bdp_00000080.so -lomci_mib -l:libc.so.0
# a kernel module as pf_rg.ko and pf_rtk.ko are: a relocatable object, a section per
# function, with relocations (the call and the global's address)
printf 'extern int g; int h(int);\nint f(int x) { return h(x) + g; }\n' > "$D/ko.c"
"$T-gcc" -c -O1 -fno-pic -mno-abicalls -ffunction-sections -o "$F/lib/modules/$MODULE.ko" "$D/ko.c"
for f in lib/omci/me_b.so lib/modules/features/me_00100000.ko lib/modules/omcidrv.ko \
	lib/modules/europa_drv.ko etc/scripts/insert_europa.sh \
	etc/omci_mib.cfg etc/omci_custom_opt.conf etc/version etc/buildtime; do
	echo "fake $f" > "$F/$f"
done
# The stock-firmware check (fw/scripts/assemble-rootfs.sh) reads the first word
# of etc/version; the synthetic dump carries the model's stock version.
echo "$MODEL_STOCK_VERSION -- synthetic" > "$F/etc/version"
# Never shipped.
for f in bin/boa bin/diag bin/configd bin/telnetd bin/inetd bin/busybox bin/mib \
	home/httpd/web/index.html etc/scripts/flash etc/inittab; do
	echo "stock $f" > "$F/$f"
done
mksquashfs "$F" "$D/dump.bin" -comp lzma -b 262144 -all-root -noappend -quiet -no-progress
echo 'ssh-ed25519 AAAAC3NzaC1lZDI1NTE5AAAAIFakeFakeFakeFakeFakeFakeFakeFakeFakeFakeFake test' > "$D/keys"

# The stock-firmware check compares the kept files against a recorded sha256
# list ($MODEL_DIR/stock.sha256). CI's dump is synthetic, so record a matching
# list over the synthetic keep set and point the assembler at it (STOCK).
# mkstock records the list for a given keep file, by the method the check uses.
mkstock() { # <keep file> <out sha256>
	grep -vE '^[[:space:]]*(#|$)' "$1" > "$D/stock.keep"
	rm -rf "$D/stockr"
	unsquashfs -n -d "$D/stockr" -ef "$D/stock.keep" "$D/dump.bin" > /dev/null 2>&1
	(cd "$D/stockr" && find . -type f | LC_ALL=C sort | xargs -d '\n' sha256sum) > "$2"
}
mkstock "$MODEL_DIR/keep" "$D/stock.sha256"
export STOCK="$D/stock.sha256"

# The byte patches ($MODEL_DIR/patches): the real one is for the stock
# library, so these tests patch the fake one with a spec made for it: the
# real patch's new bytes at the start of the fake's .text.
EV=lib/omci/mib_ExtVlanTagOperCfgData.so
mkdir -p "$D/patches"
EVOFF=$(( 0x$("$T-readelf" -SW "$F/$EV" | sed -n 's/.* \.text  *PROGBITS  *[0-9a-f]* \([0-9a-f]*\) .*/\1/p') ))
python3 -I - "$F/$EV" "$D/patches/ev.patch" "$EVOFF" <<'PY'
import hashlib, sys
d = bytearray(open(sys.argv[1], "rb").read())
o = int(sys.argv[3])
old, new = bytes(d[o:o + 8]).hex(), "03e0000800001021"
md5 = hashlib.md5(d).hexdigest()
d[o:o + 8] = bytes.fromhex(new)
open(sys.argv[2], "w").write(
    "in lib/omci/mib_ExtVlanTagOperCfgData.so\nout lib/odi/mib_ExtVlanTagOperCfgData.so\n"
    "md5 %s\noffset %d\nold %s\nnew %s\nmd5_out %s\nproof %d:16\n"
    % (md5, o, old, new, hashlib.md5(d).hexdigest(), o))
PY
# a spec with two hunks, as rate-limiter-pir.patch has five: the first
# and third word of the fake rate limiter's .text become nops
RL=lib/omci/mib_Dot1RateLimiter.so
RLOFF=$(( 0x$("$T-readelf" -SW "$F/$RL" | sed -n 's/.* \.text  *PROGBITS  *[0-9a-f]* \([0-9a-f]*\) .*/\1/p') ))
python3 -I - "$F/$RL" "$D/patches/rl.patch" "$RLOFF" <<'PY'
import hashlib, sys
d = bytearray(open(sys.argv[1], "rb").read())
o = int(sys.argv[3])
md5 = hashlib.md5(d).hexdigest()
spec = "in lib/omci/mib_Dot1RateLimiter.so\nout lib/odi/mib_Dot1RateLimiter.so\nmd5 %s\n" % md5
for at in (o, o + 8):
    spec += "offset %d\nold %s\nnew 00000000\n" % (at, bytes(d[at:at + 4]).hex())
    d[at:at + 4] = bytes(4)
open(sys.argv[2], "w").write(spec + "md5_out %s\nproof %d:16\n" % (hashlib.md5(d).hexdigest(), o))
PY
# a spec that moves a module's section to the end of the file and grows
# it, as pf-rg-untag.patch does: a copy of .text.f, 8 bytes of code after
# it ("jr ra; nop"), and the section header's sh_offset and sh_size.
# rgbad.patch also overwrites a word a relocation writes.
RG=lib/modules/$MODULE.ko
python3 -I - "$F/$RG" "$D/patches/rg.patch" "$D/rgbad.patch" "$MODULE" <<'PY'
import hashlib, struct, sys
d = open(sys.argv[1], "rb").read()
shoff, = struct.unpack_from(">I", d, 0x20)
shnum, shstrndx = struct.unpack_from(">HH", d, 0x30)
sh = [struct.unpack_from(">10I", d, shoff + 40 * i) for i in range(shnum)]
name = lambda i: d[sh[shstrndx][4] + sh[i][0]:].split(b"\0")[0].decode()
t = next(i for i in range(shnum) if name(i) == ".text.f")
rel = next(s for s in sh if s[1] == 9 and s[7] == t)
roff = struct.unpack_from(">I", d, rel[4])[0]
off, size = sh[t][4], sh[t][5]
to = (len(d) + 3) & ~3
hdr = shoff + 40 * t + 16
out = bytearray(d) + bytes(to - len(d)) + d[off:off + size] + bytes.fromhex("03e0000800000000")
out[hdr:hdr + 8] = struct.pack(">II", to, size + 8)
spec = ("in lib/modules/%s.ko\nout lib/odi/%s.ko\nmd5 %s\nsize %d\ncopy %d:%d:%d\n"
        "offset %d\nold %s\nnew %s\noffset %d\nold 0000000000000000\nnew 03e0000800000000\n"
        "proof_section .text.f\n" % (sys.argv[4], sys.argv[4], hashlib.md5(d).hexdigest(), len(out), off, size, to, hdr,
                                      d[hdr:hdr + 8].hex(), out[hdr:hdr + 8].hex(), to + size))
open(sys.argv[2], "w").write(spec + "md5_out %s\n" % hashlib.md5(out).hexdigest())
w = to + roff
bad = bytearray(out)
bad[w:w + 4] = bytes(4)
open(sys.argv[3], "w").write(spec + "offset %d\nold %s\nnew 00000000\nmd5_out %s\n" % (
    w, out[w:w + 4].hex(), hashlib.md5(bad).hexdigest()))
PY
# each fake patch's proof: the difference its own copy shows
mkdir -p "$D/pre"
cp -R "$F/lib" "$D/pre/"
for p in "$D/patches"/*.patch; do
	if python3 -I "$FW/scripts/patch-bin.py" "$p" "$D/pre" > /dev/null &&
		sh "$FW/scripts/patch-proof.sh" --print "$p" "$D/pre" > "${p%.patch}.proof" &&
		[ -s "${p%.patch}.proof" ]; then :; else
		fail "proof of $(basename "$p") made"
	fi
done
export PATCHES="$D/patches"

A="$FW/scripts/assemble-rootfs.sh"
if sh "$A" "$D/dump.bin" "$D/keys" "$D/rootfs.bin" > "$D/ok.log" 2>&1; then
	pass "assemble + check"
else
	cat "$D/ok.log" >&2; fail "assemble + check"
fi
tree=$D/rootfs.bin.tree
# the shim and the stub for the 2IY3's rtkbosa
if with_mib; then set -- "/etc/scripts/rtkbosa.sh" "/bin/mib -> odi" "/lib/libmib.so.0"; else set --; fi
for want in "/bin/nv.real" "/bin/nv -> odi" "/etc/scripts/flash -> /bin/odi" \
	"/.ssh/authorized_keys -> /var/run/odi/authorized_keys" "/etc/odi/authorized_keys" "/etc/odi/manifest" \
	"/etc/passwd" "/bin/flash -> odi" "/dev/console" "/sbin -> bin" "/bin/sh -> busybox" \
	"/bin/dropbear -> dropbearmulti" "/bin/scp -> dropbearmulti" "$SFTP_SERVER" "/etc/init.d/rcS" "/lib/omci/me_a.so" "/$EV" \
	"/lib/odi/mib_ExtVlanTagOperCfgData.so" "/$RL" "/lib/odi/mib_Dot1RateLimiter.so" "/$RG" \
	"/lib/odi/$MODULE.ko" "/bin/yash" "/usr/share/yash/completion/INIT" \
	"/usr/share/yash/completion/odi" "/usr/share/yash/completion/cd" "/.yashrc" "/.yash_profile" \
	"/etc/shells" "/etc/odi/passwd.safe" "/bin/rtkbosa" "/bin/europacli" \
	"/etc/scripts/insert_europa.sh" "/lib/modules/europa_drv.ko" "$@"; do
	if [ -f "$tree" ] && awk '{ $1 = ""; print substr($0, 2) }' "$tree" | grep -qxF "$want"; then
		pass "has $want"
	else
		fail "has $want"
	fi
done
if with_mib; then set --; else set -- /etc/scripts/rtkbosa.sh /bin/mib /lib/libmib.so.0; fi
for no in /bin/boa /bin/diag /bin/configd /home/httpd /lib/libmib.so "$@"; do
	if [ -f "$tree" ] && awk '{ print $2 }' "$tree" | grep -qx "$no"; then fail "lacks $no"; else pass "lacks $no"; fi
done

# The shells (docs/design/ssh.md, "Login shell"): yash is root's
# login shell for SSH, executable, in /etc/shells, and runs a command;
# safe mode's passwd, the ttyS0 console and /bin/sh stay BusyBox ash.
S=$D/s
rm -rf "$S" && unsquashfs -n -d "$S" "$D/rootfs.bin" etc bin/yash > /dev/null 2>&1 || true
if grep -qxF 'root:*:0:0::/:/bin/yash' "$S/etc/passwd" 2>/dev/null; then
	pass "root's login shell is /bin/yash"
else
	fail "root's login shell is /bin/yash ($(cat "$S/etc/passwd" 2>/dev/null))"
fi
if grep -qxF /bin/yash "$S/etc/shells" 2>/dev/null; then pass "/bin/yash in /etc/shells"; else fail "/bin/yash in /etc/shells"; fi
if [ -f "$tree" ] && grep -qE '^-rwxr-xr-x /bin/yash$' "$tree"; then
	pass "/bin/yash is executable"
else
	fail "/bin/yash is executable"
fi
if [ "$(qemu-mips "$S/bin/yash" -c 'echo ok' 2>&1)" = ok ]; then pass "yash -c 'echo ok'"; else fail "yash -c 'echo ok'"; fi
if grep -qxF 'root:*:0:0::/:/bin/sh' "$S/etc/odi/passwd.safe" 2>/dev/null; then
	pass "safe mode's login shell is /bin/sh"
else
	fail "safe mode's login shell is /bin/sh"
fi
if grep -qxF 'ttyS0::respawn:-/bin/sh' "$S/etc/inittab" 2>/dev/null &&
	[ -f "$tree" ] && grep -qE ' /bin/sh -> busybox$' "$tree"; then
	pass "the ttyS0 console and /bin/sh are BusyBox ash"
else
	fail "the ttyS0 console and /bin/sh are BusyBox ash"
fi
if grep -qF 'and the console'"'"'s /bin/sh run' "$D/ok.log"; then
	pass "check-image ran the shells"
else
	fail "check-image ran the shells"
fi

# The laser tools are stock's to the byte. The 2IY3's rtkbosa.sh is run by
# odi init with the shims it asks: mib gives the value alone, flash
# name=value.
L=$D/l
rm -rf "$L" && unsquashfs -n -d "$L" "$D/rootfs.bin" bin lib/modules lib/libmib.so.0 etc/scripts > /dev/null 2>&1 || true
if with_mib; then set -- etc/scripts/rtkbosa.sh; else set --; fi
for f in bin/rtkbosa bin/europacli "$@" etc/scripts/insert_europa.sh lib/modules/europa_drv.ko; do
	if cmp -s "$L/$f" "$F/$f"; then pass "$f is the dump's"; else fail "$f is the dump's"; fi
done
if [ "$(qemu-mips -0 flash "$L/bin/odi" get PON_MODE 2>&1)" = PON_MODE=1 ]; then
	pass "flash get PON_MODE"
else
	fail "flash get PON_MODE"
fi
if with_mib; then
	if [ "$(qemu-mips -0 mib "$L/bin/odi" get PON_MODE 2>&1)" = 1 ]; then pass "mib get PON_MODE"; else fail "mib get PON_MODE"; fi
	if [ "$(wc -c < "$L/lib/libmib.so.0")" -lt 2048 ] && ! cmp -s "$L/lib/libmib.so.0" "$F/lib/libmib.so"; then
		pass "libmib.so.0 is the empty stub"
	else
		fail "libmib.so.0 is the empty stub"
	fi
fi

# The patched copy has the new bytes; the stock library is untouched.
P=$D/p
rm -rf "$P" && unsquashfs -n -d "$P" "$D/rootfs.bin" lib/omci lib/odi lib/modules > /dev/null 2>&1 || true
if [ "$(od -An -tx1 -j "$EVOFF" -N 8 "$P/lib/odi/mib_ExtVlanTagOperCfgData.so" 2>/dev/null | tr -d ' \n')" = 03e0000800001021 ] &&
	cmp -s "$P/$EV" "$F/$EV"; then
	pass "patched copy beside the untouched stock library"
else
	fail "patched copy beside the untouched stock library"
fi
if [ "$(od -An -tx1 -j "$RLOFF" -N 12 "$P/lib/odi/mib_Dot1RateLimiter.so" 2>/dev/null |
	tr -d ' \n' | sed 's/^00000000\(........\)00000000$/x/')" = x ] && cmp -s "$P/$RL" "$F/$RL"; then
	pass "every hunk of a two-hunk patch applied"
else
	fail "every hunk of a two-hunk patch applied"
fi

# The moved and grown section: the copy loads it from its new place,
# and the stock module is untouched.
secf() { "$T-readelf" -SW "$1" | sed -n 's/.* \.text\.f  *PROGBITS  *[0-9a-f]* \([0-9a-f]*\) \([0-9a-f]*\) .*/\1 \2/p'; }
# shellcheck disable=SC2046 # two words (offset, size) each
set -- $(secf "$F/$RG") $(secf "$P/lib/odi/$MODULE.ko")
if [ $# -eq 4 ] && [ $((0x$4)) -eq $((0x$2 + 8)) ] && [ $((0x$3)) -gt $((0x$1)) ] &&
	"$T-objdump" -d -j .text.f "$P/lib/odi/$MODULE.ko" | grep -q "^ *$(printf %x $((0x$2))):.*jr" &&
	cmp -s "$P/$RG" "$F/$RG"; then
	pass "a module's section moved and grown"
else
	fail "a module's section moved and grown"
fi
# Each patch is proven: a code difference that is not in its .proof, and
# a hunk on a word a relocation writes, fail the build.
mkdir -p "$D/patches.proof"
cp "$D/patches/ev.patch" "$D/patches.proof/"
sed '$s/^/</' "$D/patches/ev.proof" > "$D/patches.proof/ev.proof"
if PATCHES=$D/patches.proof sh "$A" "$D/dump.bin" "$D/keys" "$D/bad.bin" > "$D/proof.log" 2>&1; then
	fail "patch whose code is not its proof rejected"
elif grep -qF 'patch ev.patch: code differs from ev.proof' "$D/proof.log"; then
	pass "patch whose code is not its proof rejected"
else
	cat "$D/proof.log" >&2; fail "patch whose code is not its proof rejected (for the right reason)"
fi
mkdir -p "$D/patches.rel"
cp "$D/rgbad.patch" "$D/patches.rel/rg.patch"
cp "$D/patches/rg.proof" "$D/patches.rel/"
if PATCHES=$D/patches.rel sh "$A" "$D/dump.bin" "$D/keys" "$D/bad.bin" > "$D/rel.log" 2>&1; then
	fail "patch over a relocated word rejected"
elif grep -qF 'overwrites the word a relocation' "$D/rel.log" &&
	grep -qF 'patch rg.patch: not a sound ELF file' "$D/rel.log"; then
	pass "patch over a relocated word rejected"
else
	cat "$D/rel.log" >&2; fail "patch over a relocated word rejected (for the right reason)"
fi
# A shared library without section headers (as libomci_mib.so is): its
# dynamic symbols are still checked. The fake one with the header table
# dropped, and a hunk on f's dynamic symbol (st_value), in the text
# segment: rejected; a hunk on f's first word: applied.
mkdir -p "$D/nosh/lib"
python3 -I - "$F/lib/libomci_mib.so" "$D/nosh" <<'PY'
import hashlib, struct, sys
d = bytearray(open(sys.argv[1], "rb").read())
d[0x20:0x24] = bytes(4)                                 # e_shoff
d[0x30:0x34] = bytes(4)                                 # e_shnum, e_shstrndx
phoff, = struct.unpack_from(">I", d, 0x1c)
phnum, = struct.unpack_from(">H", d, 0x2c)
ph = [struct.unpack_from(">8I", d, phoff + 32 * i) for i in range(phnum)]
off = lambda v: next(p[1] + v - p[2] for p in ph if p[0] == 1 and p[2] <= v < p[2] + p[4])
dyn = next(p for p in ph if p[0] == 2)
tags = dict(struct.unpack_from(">II", d, dyn[1] + 8 * k) for k in range(dyn[4] // 8))
symtab, strtab = off(tags[6]), off(tags[5])
for k in range(tags[0x70000011]):
    e = symtab + 16 * k
    name, value = struct.unpack_from(">II", d, e)
    if d[strtab + name:].split(b"\0")[0] == b"f":
        break
open(sys.argv[2] + "/lib/libomci_mib.so", "wb").write(d)
md5 = hashlib.md5(d).hexdigest()
for spec, at in (("sym", e + 4), ("code", off(value))):
    new = bytearray(d)
    new[at:at + 4] = bytes(4)
    open("%s/%s.patch" % (sys.argv[2], spec), "w").write(
        "in lib/libomci_mib.so\nout lib/odi/libomci_mib.so\nmd5 %s\noffset %d\nold %s\nnew 00000000\n"
        "md5_out %s\n" % (md5, at, d[at:at + 4].hex(), hashlib.md5(new).hexdigest()))
PY
if python3 -I "$FW/scripts/patch-bin.py" "$D/nosh/sym.patch" "$D/nosh" > /dev/null &&
	! python3 -I "$FW/scripts/patch-elf.py" "$D/nosh/sym.patch" "$D/nosh" > "$D/nosh.log" 2>&1 &&
	grep -qF 'its symbols are not the stock file' "$D/nosh.log" &&
	python3 -I "$FW/scripts/patch-bin.py" "$D/nosh/code.patch" "$D/nosh" > /dev/null &&
	python3 -I "$FW/scripts/patch-elf.py" "$D/nosh/code.patch" "$D/nosh" > "$D/nosh.log" 2>&1; then
	pass "a library without section headers: its dynamic symbols checked"
else
	cat "$D/nosh.log" >&2; fail "a library without section headers: its dynamic symbols checked"
fi
# The real patches, every model's (also of one that has no model.conf yet),
# parse and each have a proof and a functional test; the image build runs
# them on the stock files.
for p in "$FW"/models/*/patches/*.patch; do
	n=${p#"$FW/models/"}
	if python3 -I "$FW/scripts/patch-bin.py" --proof "$p" > /dev/null &&
		[ -s "${p%.patch}.proof" ] && grep -q '^emu ' "$p" &&
		grep -qF "\"$(sed -n 's/^emu  *//p' "$p")\": test_" "$FW/scripts/patch-emu.py"; then
		pass "$n has a proof and a functional test"
	else
		fail "$n has a proof and a functional test"
	fi
done

# A patch refuses a library that is not the one it is for: the real
# patch on the fake library (md5), and one whose md5 matches but whose
# bytes at the offset do not.
# otherlib <patch> <directory of patches>: the build stops at that patch,
# with the library's name and the md5 the patch is for
otherlib() {
	lib=$(sed -n 's/^in  *//p' "$1") md5=$(sed -n 's/^md5  *//p' "$1") n=${1##*/}
	if PATCHES=$2 sh "$A" "$D/dump.bin" "$D/keys" "$D/bad.bin" > "$D/md5.log" 2>&1; then
		fail "$n on another build of the library rejected"
	elif [ -n "$md5" ] && grep -qF "$lib: md5 " "$D/md5.log" && grep -qF "want $md5" "$D/md5.log" &&
		grep -qF "patch $n not applied" "$D/md5.log"; then
		pass "$n on another build of the library rejected"
	else
		cat "$D/md5.log" >&2; fail "$n on another build of the library rejected (for the right reason)"
	fi
}
for p in "$MODEL_DIR"/patches/*.patch; do break; done # the first one stops the build
otherlib "$p" "$MODEL_DIR/patches"
mkdir -p "$D/patches.rl"
cp "$MODEL_DIR/patches/rate-limiter-pir.patch" "$D/patches.rl/"
otherlib "$MODEL_DIR/patches/rate-limiter-pir.patch" "$D/patches.rl"
mkdir -p "$D/patches.old"
sed 's/^old .*/old 0000000000000000/' "$D/patches/ev.patch" > "$D/patches.old/ev.patch"
if PATCHES=$D/patches.old sh "$A" "$D/dump.bin" "$D/keys" "$D/bad.bin" > "$D/old.log" 2>&1; then
	fail "patch whose bytes differ rejected"
elif grep -qF "$EV: bytes at $(printf 0x%x "$EVOFF") are " "$D/old.log"; then
	pass "patch whose bytes differ rejected"
else
	cat "$D/old.log" >&2; fail "patch whose bytes differ rejected (for the right reason)"
fi

# The debug image (ODI_DEBUG=1) has fw/image/debug over fw/image/root; the
# normal one has none of it. Either refuses the other flavour's odi.
X=$D/x
rm -rf "$X" && unsquashfs -n -d "$X" "$D/rootfs.bin" etc > /dev/null 2>&1 || true
if [ "${ODI_DEBUG:-}" = 1 ]; then
	if [ -x "$X/etc/odi/debug.sh" ] && cmp -s "$X/etc/init.d/rcS" "$FW/image/debug/etc/init.d/rcS" &&
		cmp -s "$X/etc/inittab" "$FW/image/debug/etc/inittab"; then
		pass "debug image: debug.sh, the debug rcS and inittab"
	else
		fail "debug image: debug.sh, the debug rcS and inittab"
	fi
	other='' want="is a debug build; this is a normal image"
else
	if [ ! -e "$X/etc/odi/debug.sh" ] && cmp -s "$X/etc/init.d/rcS" "$FW/image/root/etc/init.d/rcS" &&
		cmp -s "$X/etc/inittab" "$FW/image/root/etc/inittab"; then
		pass "normal image: no debug.sh, the normal rcS and inittab"
	else
		fail "normal image: no debug.sh, the normal rcS and inittab"
	fi
	other=1 want="is not a debug build (ODI_DEBUG=1 fw/build.sh)"
fi
if ODI_DEBUG=$other sh "$A" "$D/dump.bin" "$D/keys" "$D/bad.bin" > "$D/flavour.log" 2>&1; then
	fail "the other flavour's odi rejected"
elif grep -qF "$want" "$D/flavour.log"; then
	pass "the other flavour's odi rejected"
else
	cat "$D/flavour.log" >&2; fail "the other flavour's odi rejected (for the right reason)"
fi

# Reproducible: a second assembly, later and under another umask, gives the
# same bytes.
sleep 2
if (umask 077 && sh "$A" "$D/dump.bin" "$D/keys" "$D/again.bin") > "$D/again.log" 2>&1 &&
	[ "$(sha256sum < "$D/rootfs.bin")" = "$(sha256sum < "$D/again.bin")" ]; then
	pass "reproducible ($(sha256sum < "$D/rootfs.bin" | cut -c1-16))"
else
	cat "$D/again.log" >&2
	fail "reproducible: $(sha256sum "$D/rootfs.bin" "$D/again.bin" | cut -c1-16 | tr '\n' ' ')"
fi

# The manifest: in the image and in the sidecar, with the build's values.
M=$D/m
rm -rf "$M" && unsquashfs -n -d "$M" "$D/rootfs.bin" etc/odi/manifest > /dev/null 2>&1 || true
for want in "device = \"$MODEL_DEVICE\"" "version = \"${ODI_VERSION:-dev}\"" \
	"build_time = ${SOURCE_DATE_EPOCH:-0}"; do
	if grep -qxF "$want" "$M/etc/odi/manifest" 2>/dev/null; then pass "manifest has $want"; else fail "manifest has $want"; fi
done
mv=$(sed -n 's/^version = "\(.*\)"$/\1/p' "$M/etc/odi/manifest" 2>/dev/null)
if version_format_ok "$mv"; then pass "manifest version format: $mv"; else fail "manifest version format: $mv"; fi
if grep -qE '^payload_sha256 = "[0-9a-f]{64}"$' "$M/etc/odi/manifest" 2>/dev/null &&
	grep -qxF "image_sha256 = \"$(sha256sum < "$D/rootfs.bin" | cut -d' ' -f1)\"" "$D/rootfs.bin.manifest" &&
	grep -qE '^padded_md5 = "[0-9a-f]{32}"$' "$D/rootfs.bin.manifest"; then
	pass "manifest payload hash and sidecar"
else
	fail "manifest payload hash and sidecar"
fi

# check-image must reject an image whose payload doesn't match its manifest,
# and one for another device. Repacked by hand, as the assembler packs.
repack() { # <name> <sed script for etc/odi/manifest> [<file to append to> [<text>]]
	rm -rf "$D/tamper" && unsquashfs -n -d "$D/tamper" "$D/rootfs.bin" > /dev/null 2>&1 || true
	sed -i "$2" "$D/tamper/etc/odi/manifest"
	[ -z "${3:-}" ] || echo "${4:-tampered}" >> "$D/tamper/$3"
	mksquashfs "$D/tamper" "$D/$1.bin" -comp lzma -b 131072 -all-root -no-xattrs -noappend -quiet -no-progress
}
repack payload '' etc/profile
if sh "$FW/scripts/check-image.sh" "$D/payload.bin" > "$D/payload.log" 2>&1; then
	fail "image with a changed file rejected"
elif grep -q 'payload_sha256 .* but the image' "$D/payload.log"; then
	pass "image with a changed file rejected"
else
	cat "$D/payload.log" >&2; fail "image with a changed file rejected (for the right reason)"
fi
repack device 's/^device = .*/device = "another-model"/'
if sh "$FW/scripts/check-image.sh" "$D/device.bin" > "$D/device.log" 2>&1; then
	fail "image for another device rejected"
elif grep -q "manifest: device 'another-model'" "$D/device.log"; then
	pass "image for another device rejected"
else
	cat "$D/device.log" >&2; fail "image for another device rejected (for the right reason)"
fi
# ... and a dropbear that would allocate UNIX98 PTYs (/dev/ptmx), which the
# stick's kernel lacks: every interactive session would fail.
repack ptmx '' bin/dropbearmulti /dev/ptmx
if sh "$FW/scripts/check-image.sh" "$D/ptmx.bin" > "$D/ptmx.log" 2>&1; then
	fail "dropbear with UNIX98 PTYs rejected"
elif grep -qF "has 'ptmx'" "$D/ptmx.log" && grep -qF 'bin/dropbearmulti: not BSD PTYs' "$D/ptmx.log"; then
	pass "dropbear with UNIX98 PTYs rejected"
else
	cat "$D/ptmx.log" >&2; fail "dropbear with UNIX98 PTYs rejected (for the right reason)"
fi

# ... and an image that would lock root out: a login shell that is not in
# the image, not executable, not in /etc/shells, or does not run, in
# /etc/passwd or in safe mode's passwd, and a console without a shell.
# Each is the good image with one change (sh -c, in the unpacked tree).
lockout() { # <name> <command, run in the tree> <message check-image must print>
	rm -rf "$D/tamper" && unsquashfs -n -d "$D/tamper" "$D/rootfs.bin" > /dev/null 2>&1 || true
	(cd "$D/tamper" && sh -c "$2")
	mksquashfs "$D/tamper" "$D/$1.bin" -comp lzma -b 131072 -all-root -no-xattrs -noappend -quiet -no-progress
	if sh "$FW/scripts/check-image.sh" "$D/$1.bin" > "$D/$1.log" 2>&1; then
		fail "lockout rejected: $1"
	elif grep -qF "$3" "$D/$1.log"; then
		pass "lockout rejected: $1"
	else
		cat "$D/$1.log" >&2; fail "lockout rejected: $1 (for the right reason)"
	fi
}
lockout no-shell 'echo "root:*:0:0::/:/bin/nosuch" > etc/passwd' \
	"/etc/passwd (root's login shell): /bin/nosuch is not in the image"
lockout no-exec 'chmod 644 bin/yash' "/etc/passwd (root's login shell): /bin/yash is not executable"
lockout not-in-shells 'grep -vx /bin/yash etc/shells > s; mv s etc/shells' \
	"/bin/yash is not in /etc/shells: dropbear would refuse the login"
lockout no-run 'printf "#!/bin/nosuch\n" > bin/yash' "/etc/passwd (root's login shell): /bin/yash -c 'echo ok' printed"
lockout safe-shell 'echo "root:*:0:0::/:/bin/nosuch" > etc/odi/passwd.safe' \
	"/etc/odi/passwd.safe (root's login shell): /bin/nosuch is not in the image"
lockout no-root 'echo "nobody:*:65534:65534::/:/bin/sh" > etc/passwd' "/etc/passwd: no root entry (uid 0) with a shell"
lockout no-console 'grep -v ^ttyS0 etc/inittab > i; mv i etc/inittab' "/etc/inittab: no shell respawned on ttyS0"
# ... and images where SFTP or scp would not work: sftp-server missing or
# not executable, /bin/scp missing, a dropbear whose sftp subsystem runs
# another path. retree repacks the image after a command run in its tree.
retree() { # <name> <command...>
	n=$1; shift
	rm -rf "$D/tamper" && unsquashfs -n -d "$D/tamper" "$D/rootfs.bin" > /dev/null 2>&1 || true
	(cd "$D/tamper" && "$@")
	mksquashfs "$D/tamper" "$D/$n.bin" -comp lzma -b 131072 -all-root -no-xattrs -noappend -quiet -no-progress
}
retree nosftp rm "${SFTP_SERVER#/}"
retree sftpmode chmod 644 "${SFTP_SERVER#/}"
retree noscp rm bin/scp
repack sftppath '' bin/dropbearmulti /usr/lib/sftp-server
for t in "nosftp:$SFTP_SERVER: not in the image" "sftpmode:$SFTP_SERVER: not executable" \
	"noscp:/bin/scp: not a link to dropbearmulti" \
	"sftppath:dropbearmulti's sftp subsystem runs '/usr/lib/sftp-server $SFTP_SERVER'"; do
	n=${t%%:*}; want=${t#*:}
	if sh "$FW/scripts/check-image.sh" "$D/$n.bin" > "$D/$n.log" 2>&1; then
		fail "image without working SFTP/scp ($n) rejected"
	elif grep -qF "$want" "$D/$n.log"; then
		pass "image without working SFTP/scp ($n) rejected"
	else
		cat "$D/$n.log" >&2; fail "image without working SFTP/scp ($n) rejected (for the right reason)"
	fi
done

# ... and the vendor settings stack behind the names of our stub and shim:
# the stock libmib, a stub with a function or with a library it needs, a
# program as /bin/mib or none, and a stock europa tool the keep list lacks.
"$T-gcc" -shared -nostdlib -s -Wl,-soname,libmib.so.0 -o "$D/mib-fn.so" "$D/lib.c"
"$T-gcc" -shared -nostdlib -s -Wl,-soname,libmib.so.0 -Wl,--no-as-needed -L"$F/lib" -o "$D/mib-need.so" \
	-x c /dev/null -x none -l:libc.so.0
retree mib-stock cp "$F/lib/libmib.so" lib/libmib.so.0
retree mib-fn cp "$D/mib-fn.so" lib/libmib.so.0
retree mib-need cp "$D/mib-need.so" lib/libmib.so.0
retree mib-name cp "$D/mib-need.so" lib/libmib.so
retree mib-exe sh -c 'rm -f bin/mib; cp bin/omcicli bin/mib'
retree mib-link ln -sf nv.real bin/mib
retree odd-elf cp bin/europacli bin/europa2
if with_mib; then
	retree mib-none rm lib/libmib.so.0
	retree mib-gone rm bin/mib
	set -- "mib-none:bin/rtkbosa: NEEDED libmib.so.0 missing" "mib-gone:/bin/mib: not a link to odi"
else
	set --
fi
for t in "mib-stock:must not ship: /lib/libmib.so.0 that is not the empty stub" \
	"mib-fn:must not ship: /lib/libmib.so.0 that is not the empty stub" \
	"mib-need:must not ship: /lib/libmib.so.0 that is not the empty stub" \
	"mib-name:must not ship: /lib/libmib.so " \
	"mib-exe:must not ship: /bin/mib " "mib-link:must not ship: /bin/mib " \
	"odd-elf:bin/europa2: an ELF that is neither ours nor in the keep list" "$@"; do
	n=${t%%:*}; want=${t#*:}
	if sh "$FW/scripts/check-image.sh" "$D/$n.bin" > "$D/$n.log" 2>&1; then
		fail "image with a wrong mib or europa file ($n) rejected"
	elif grep -qF "$want" "$D/$n.log"; then
		pass "image with a wrong mib or europa file ($n) rejected"
	else
		cat "$D/$n.log" >&2; fail "image with a wrong mib or europa file ($n) rejected (for the right reason)"
	fi
done

# The stock-firmware check: the correct synthetic dump passes (the main
# assemble above), a changed kept file fails naming the path, and a wrong
# /etc/version fails. dumptamper repacks the dump after a command run in its
# unpacked tree; STOCK still points at the list recorded for the pristine dump.
dumptamper() { # <out name> <command run in the dump tree>
	rm -rf "$D/dt" && unsquashfs -n -d "$D/dt" "$D/dump.bin" > /dev/null 2>&1 || true
	(cd "$D/dt" && sh -c "$2")
	mksquashfs "$D/dt" "$D/$1.bin" -comp lzma -b 262144 -all-root -noappend -quiet -no-progress
}
dumptamper changed 'echo tampered > etc/omci_mib.cfg'
if sh "$A" "$D/changed.bin" "$D/keys" "$D/bad.bin" > "$D/changed.log" 2>&1; then
	fail "changed kept file rejected"
elif grep -qF 'changed ./etc/omci_mib.cfg' "$D/changed.log" &&
	grep -qF "the dump is not the recorded stock firmware for $MODEL: 1 file(s) differ" "$D/changed.log"; then
	pass "changed kept file rejected"
else
	cat "$D/changed.log" >&2; fail "changed kept file rejected (for the right reason)"
fi
dumptamper badver 'echo "V0.0.0-000000 synthetic" > etc/version'
if sh "$A" "$D/badver.bin" "$D/keys" "$D/bad.bin" > "$D/badver.log" 2>&1; then
	fail "wrong stock version rejected"
elif grep -qF "stock /etc/version is 'V0.0.0-000000', want '$MODEL_STOCK_VERSION'" "$D/badver.log"; then
	pass "wrong stock version rejected"
else
	cat "$D/badver.log" >&2; fail "wrong stock version rejected (for the right reason)"
fi
# A model must record a stock list; a missing one is a hard failure.
if STOCK=$D/nosuch.sha256 sh "$A" "$D/dump.bin" "$D/keys" "$D/bad.bin" > "$D/nostock.log" 2>&1; then
	fail "missing stock.sha256 rejected"
elif grep -qF "no stock checksum recorded for model $MODEL" "$D/nostock.log"; then
	pass "missing stock.sha256 rejected"
else
	cat "$D/nostock.log" >&2; fail "missing stock.sha256 rejected (for the right reason)"
fi

# The checks must catch a keep list that ships something dropped, and one
# that drops a library a vendor binary needs. A keep list that differs from
# the model's needs a stock list recorded for it too (mkstock).
for bad in bin/diag lib/libmib.so bin/telnetd home/httpd/web/index.html; do
	{ cat "$MODEL_DIR/keep"; echo "$bad"; } > "$D/keep.bad"
	mkstock "$D/keep.bad" "$D/stock.bad"
	if KEEP=$D/keep.bad STOCK=$D/stock.bad sh "$A" "$D/dump.bin" "$D/keys" "$D/bad.bin" > "$D/bad.log" 2>&1; then
		fail "keep list with $bad rejected"
	elif grep -q "must not ship:.* /$bad " "$D/bad.log"; then
		pass "keep list with $bad rejected"
	else
		cat "$D/bad.log" >&2; fail "keep list with $bad rejected (for the right reason)"
	fi
done
grep -v '^lib/librtk.so$' "$MODEL_DIR/keep" > "$D/keep.nortk"
mkstock "$D/keep.nortk" "$D/stock.nortk"
if KEEP=$D/keep.nortk STOCK=$D/stock.nortk sh "$A" "$D/dump.bin" "$D/keys" "$D/bad.bin" > "$D/rtk.log" 2>&1; then
	fail "keep list without librtk.so rejected"
elif grep -q 'bin/omci_app: NEEDED librtk.so missing' "$D/rtk.log"; then
	pass "keep list without librtk.so rejected"
else
	cat "$D/rtk.log" >&2; fail "keep list without librtk.so rejected (for the right reason)"
fi

# dropbear takes ed25519 keys only: other key types and a file with no key
# are refused before anything is assembled.
printf '# a comment\n\nssh-rsa AAAAB3NzaC1yc2EAAAADAQABAAABAQC test\n' > "$D/keys.rsa"
printf 'no-pty ecdsa-sha2-nistp256 AAAAE2VjZHNhLXNoYTItbmlzdHAyNTY test\n' > "$D/keys.ecdsa"
printf '# only a comment\n' > "$D/keys.none"
for k in "rsa:line 3: an ssh-rsa key; the image takes ssh-ed25519 keys only" \
	"ecdsa:line 1: an ecdsa-sha2-nistp256 key; the image takes ssh-ed25519 keys only" \
	"none:no keys; nobody could log in"; do
	t=${k%%:*}; want=${k#*:}
	if sh "$A" "$D/dump.bin" "$D/keys.$t" "$D/bad.bin" > "$D/key.log" 2>&1; then
		fail "authorized_keys with $t rejected"
	elif grep -qF "$want" "$D/key.log"; then
		pass "authorized_keys with $t rejected"
	else
		cat "$D/key.log" >&2; fail "authorized_keys with $t rejected (for the right reason)"
	fi
done

rm -rf "$D"
[ $fails -eq 0 ] || { echo "test-image: $fails failure(s)" >&2; exit 1; }
echo "test-image: all passed"
