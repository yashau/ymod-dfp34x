#!/bin/sh
# OpenSSH portable's sftp-server, static, for dropbear's "sftp" subsystem
# (SFTPSERVER_PATH in fw/dropbear/localoptions.h; the image installs it at
# $SFTP_SERVER). SFTP clients (sftp, OpenSSH's scp, WinSCP, FileZilla,
# Termius) all use it. Runs in the builder container (fw/build.sh). Output:
# $OUT/sftp-server.
#
# Only the sftp-server target is built, and with nothing it doesn't need:
# no OpenSSL (sftp-server does no cryptography: the SSH transport is
# dropbear's), no zlib, no PAM, no PKCS#11 or FIDO keys, no hardening flags
# (stack protector, PIE, relro: as for the other static programs), no
# seccomp sandbox (sshd only). It is single-threaded, as the RLX musl
# requires (fw/README.md, "The CPU").
set -eu
# shellcheck source=env.sh
. "${FW:-/repo/fw}/scripts/env.sh"

V=$(src_version openssh)
SRC=$(src_unpack openssh "$V")
LOG=$WORK/sftp-server.log
: > "$LOG"
fail() { echo "sftp-server: $*" >&2; tail -30 "$LOG" >&2; exit 1; }
cd "$SRC"

# As yash's: small code, each function and object in its own section for
# --gc-sections, no unwind tables (C, no exceptions).
CF="-Os $RLX_CFLAGS -ffunction-sections -fdata-sections -fno-asynchronous-unwind-tables -fno-unwind-tables"
# --build as well as --host: a cross build for configure whatever the host,
# so no check is answered by running MIPS code (which works on a host with
# qemu in binfmt_misc, and not on one without): reproducible.
CC=$T-gcc AR=$T-ar RANLIB=$T-ranlib STRIP=$T-strip \
CFLAGS="$CF" LDFLAGS="-static -Wl,--gc-sections" \
./configure --host="$T" --build="$(sh ./config.guess)" \
	--prefix=/usr --libexecdir="$(dirname "$SFTP_SERVER")" \
	--without-openssl --without-zlib --without-pam --without-selinux \
	--without-kerberos5 --without-libedit --without-ldns --without-audit \
	--without-hardening --without-stackprotect --without-retpoline --without-pie \
	--with-sandbox=no --disable-pkcs11 --disable-security-key \
	--disable-lastlog --disable-utmp --disable-utmpx --disable-wtmp \
	--disable-wtmpx --disable-pututline --disable-pututxline >> "$LOG" 2>&1 ||
	fail "configure failed"
grep -q '^#define WITH_OPENSSL' config.h && fail "configured with OpenSSL"
grep -q '^#define WITH_ZLIB' config.h && fail "configured with zlib"
make -j"$(nproc)" sftp-server >> "$LOG" 2>&1 || { grep -iE 'error' "$LOG" | head -30 >&2; fail "make failed"; }
# Expected warnings, all upstream's and harmless: GCC's -Wformat-truncation
# on bounded snprintf calls that truncate on purpose (log.c's message
# buffers; misc.c's fmt_timeframe, whose 9-byte buffer overflows only past
# 99 weeks), and GNU make on OpenSSH's ".c.lo: Makefile.in config.h" suffix
# rule (libtool objects, not built here).
warn_summary "$LOG"
mkdir -p "$OUT"
"$T-strip" -o "$OUT/sftp-server" sftp-server
SIZE=$(wc -c < "$OUT/sftp-server")
echo "sftp-server (OpenSSH $V): $SIZE bytes"

# Guard the size, as for dropbear and yash: raise the ceiling on purpose,
# with the reason, when it must grow.
# 171000: 163308 bytes (CI run 50625338285, PR #93 at bc42b88) plus 5%.
MAX=171000
[ "$SIZE" -le "$MAX" ] || { echo "sftp-server: $SIZE bytes, over its $MAX-byte ceiling" >&2; exit 1; }
