#!/bin/sh
# yash, root's interactive login shell (docs/custom-firmware.md, "Login
# shell"), static, with its line editing on ncurses' terminfo library.
# Runs in the builder container (fw/build.sh). Output: $OUT/yash and
# $OUT/yash-lib/ (what the image installs as /usr/share/yash: the
# completion scripts in fw/yash/completion.list, from yash's own share/,
# and fw/yash/completion/*).
#
# Terminfo: yash's line editing calls setupterm, tigetflag, tigetnum,
# tigetstr, tparm, tputs and del_curterm, nothing else of curses. So only
# ncurses' libtinfo is built, static, with no terminfo database at all
# (--disable-database): the entries for TERMS below are compiled into it
# (--with-fallbacks), and setupterm finds no other. The stick then needs no
# terminfo files, and an unknown TERM leaves yash without line editing,
# reading lines as ash does. The fallback entries are made by tic and
# infocmp, which a cross build cannot run, so a native build of the same
# ncurses, configured the same way, provides them first.
set -eu
# shellcheck source=env.sh
. "${FW:-/repo/fw}/scripts/env.sh"

TERMS="linux vt100 xterm xterm-256color"
YV=$(src_version yash)
NV=$(src_version ncurses)
YSRC=$(src_unpack yash "$YV")
NSRC=$(src_unpack ncurses "$NV")
LOG=$WORK/yash.log
: > "$LOG"
fail() { echo "yash: $*" >&2; tail -30 "$LOG" >&2; exit 1; }

# The same ncurses configuration for both builds: narrow characters (yash
# needs only libtinfo's narrow API), no C++/Ada, no tests. With the same
# options both builds lay out a terminal entry alike, so the host
# infocmp's C (MKfallback.sh) fits the target's library. The host build
# keeps the database code: without it ncurses builds no tic.
NC_OPTS="--without-shared --with-normal --without-debug --without-profile
	--without-cxx --without-cxx-binding --without-ada --without-tests
	--without-manpages --without-pkg-config --disable-db-install
	--with-termlib --disable-widec --disable-termcap --disable-home-terminfo
	--without-gpm --without-dlsym --without-pthread"

# Code for the stick: small, each function and object in its own section
# for --gc-sections, and no unwind tables (C, no exceptions; strip keeps
# .eh_frame).
CF="-Os $RLX_CFLAGS -ffunction-sections -fdata-sections -fno-asynchronous-unwind-tables -fno-unwind-tables"

# 1. Host tic and infocmp (only to make the fallback entries).
NH=$WORK/ncurses-host
rm -rf "$NH" && mkdir -p "$NH"
# shellcheck disable=SC2086 # $NC_OPTS is a list of options
(cd "$NH" && "$NSRC/configure" $NC_OPTS) >> "$LOG" 2>&1 || fail "ncurses: host configure failed"
{ make -C "$NH/include" && make -j"$(nproc)" -C "$NH/ncurses" libs &&
	make -j"$(nproc)" -C "$NH/progs"; } >> "$LOG" 2>&1 || fail "ncurses: host tic/infocmp failed"
[ -x "$NH/progs/tic" ] && [ -x "$NH/progs/infocmp" ] || fail "ncurses: no host tic/infocmp"

# 2. libtinfo for the stick, with the fallback entries.
NT=$WORK/ncurses-target
rm -rf "$NT" && mkdir -p "$NT"
# shellcheck disable=SC2086
(cd "$NT" && CC=$T-gcc AR=$T-ar RANLIB=$T-ranlib \
	CFLAGS="$CF" \
	"$NSRC/configure" --host="$T" --build="$(sh "$NSRC/config.guess")" --with-build-cc=gcc \
	$NC_OPTS --disable-database --with-fallbacks="$(echo "$TERMS" | tr ' ' ,)" \
	--with-tic-path="$NH/progs/tic" --with-infocmp-path="$NH/progs/infocmp") >> "$LOG" 2>&1 ||
	fail "ncurses: target configure failed"
# configure drops the fallbacks with only a warning when it can't use tic
# or infocmp; that library would leave yash without line editing anywhere.
grep -q 'ignoring fallback option' "$NT/config.log" && fail "ncurses: configure dropped the fallbacks"
# The entries come from terminfo.src without its optional padding ($<N>,
# $<N*>; the mandatory $<N/> stay). tputs() called without a curses
# SCREEN, as yash calls it, pads every delay, xon or not, with NULs at the
# line's speed: vt100's $<2> and $<50> put hundreds of NULs on every
# prompt of an SSH session (38400 baud). Curses itself skips that padding
# on xon terminals (vt100 is one), and no terminal on an SSH session needs
# it. linux and xterm have none.
sed -E 's/\$<[0-9.]+\*?>//g' "$NSRC/misc/terminfo.src" > "$WORK/terminfo-nopad.src"
{ make -C "$NT/include" &&
	make -j"$(nproc)" -C "$NT/ncurses" TERMINFO_SRC="$WORK/terminfo-nopad.src" libs; } >> "$LOG" 2>&1 ||
	fail "ncurses: libtinfo failed"
for t in $TERMS; do
	grep -qF "/* $t */" "$NT/ncurses/fallback.c" || fail "ncurses: no fallback entry for $t"
done
grep -qE '\$<[0-9.]+\*?>' "$NT/ncurses/fallback.c" && fail "ncurses: optional padding left in the fallback entries"
[ -f "$NT/lib/libtinfo.a" ] || fail "ncurses: no lib/libtinfo.a"

# 3. yash. Its configure is its own script: told the host (the cross
# compiler's prefix), it still decides "cross compiling" by running a test
# program, which succeeds on a build host with qemu in binfmt_misc. It is
# always a cross build here, so that every check is answered the same way
# on every host (reproducible), never by running MIPS code.
cd "$YSRC"
n=$(grep -c '^cross_compiling=false$' configure || true)
[ "$n" -eq 1 ] || fail "configure: expected one 'cross_compiling=false' line, found $n"
sed -i 's/^cross_compiling=false$/cross_compiling=true/' configure
# --disable-nls: no gettext; --disable-help: the help built-in's text (the
# manual is online); --disable-doc: no manual build; --disable-socket: no
# /dev/tcp, /dev/udp redirections (nc is there); --disable-dirstack: no
# pushd/popd/dirs; --disable-double-bracket: no [[ ]] ([ ] stays). Line
# editing, history, arrays, printf/echo/test and ulimit stay: completion
# calls printf and [ in loops, which as BusyBox applets would fork each
# time.
CC=$T-gcc AR=$T-ar \
CFLAGS="$CF" \
CPPFLAGS="-I$NT/include" LDFLAGS="-static -Wl,--gc-sections" LDLIBS="-L$NT/lib -ltinfo" \
sh ./configure --host="$T" --prefix=/usr --default-loadpath=/usr/share/yash \
	--disable-nls --disable-help --disable-doc \
	--disable-socket --disable-dirstack --disable-double-bracket >> "$LOG" 2>&1 ||
	fail "configure failed"
grep -q 'define YASH_ENABLE_LINEEDIT 1' config.h || fail "configured without line editing"
# signum.h from cross-signum.h (the target's <signal.h> constants), never
# by running makesignum: an empty makesignum, older than signum.h, is up
# to date for make (the rule has no prerequisites).
: > makesignum
cp cross-signum.h signum.h
make -j"$(nproc)" yash >> "$LOG" 2>&1 || { grep -iE 'error' "$LOG" | head -30 >&2; fail "make failed"; }
warn_summary "$LOG"
mkdir -p "$OUT"
"$T-strip" -o "$OUT/yash" yash
SIZE=$(wc -c < "$OUT/yash")
echo "yash $YV (ncurses $NV libtinfo, fallbacks: $TERMS): $SIZE bytes"

# The load path: the completion scripts we ship, and ours.
L=$OUT/yash-lib
rm -rf "$L" && mkdir -p "$L/completion"
grep -vE '^[[:space:]]*(#|$)' "$FW/yash/completion.list" | while read -r f; do
	cp "share/completion/$f" "$L/completion/$f" || exit 1
done
cp "$FW"/yash/completion/* "$L/completion/"
echo "yash-lib: $(find "$L" -type f | wc -l) files, $(cat "$L"/completion/* | wc -c) bytes"

# Guard the size, as for dropbear: raise the ceiling on purpose, with the
# reason, when it must grow.
# 612000: 583168 bytes (CI job 155957940257, PR #87 at 44ad4dd) plus 5%.
MAX=612000
[ "$SIZE" -le "$MAX" ] || { echo "yash: $SIZE bytes, over its $MAX-byte ceiling" >&2; exit 1; }
