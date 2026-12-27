# shellcheck shell=sh
# The part of cli.sh about the host's EEPROM (hw.h's host_eeprom; the 2IY3
# has one), sourced by it.

run 0 show optics
has '^part          (/proc/lan_sds/dump_eeprom not readable: ' "$T/out"
# vendor and part: the host's A0 page as /proc/lan_sds/dump_eeprom prints
# it (the layout a stick printed; the bytes made up); the optics' own (the
# driver's transceiver) apart
mkdir -p "$T/root/proc/lan_sds"
eeprom() { # <rows to drop, as offsets: 0x20 ...>
	python3 -I -c '
import os, sys
m = bytearray(512)
m[0:2] = b"\x03\x04"
m[20:36] = bytes.fromhex(os.environ["EE_VENDOR"]) if "EE_VENDOR" in os.environ else b"ODI".ljust(16)
m[40:56] = bytes.fromhex(os.environ["EE_PART"]) if "EE_PART" in os.environ else b"DFP-34X-2IY3".ljust(16)
m[68:84] = b"SN0123456789".ljust(16)
m[0x160:0x162] = b"\x12\x34"                 # A2h, as DDM would
assert len(m) == 512, "a field is not 16 bytes"
drop = [int(a, 0) for a in sys.argv[1:]]
print("EEPROM:")
print("      " + " ".join("%02x" % c for c in range(16)))
print()
for o in range(0, 512, 16):
    if o not in drop:
        print("%04x  %s " % (o, " ".join("%02x" % b for b in m[o:o + 16])))
' "$@" >"$T/root/proc/lan_sds/dump_eeprom"
}
export ODI_FAKE_ROOT="$T/root"
eeprom
run 0 show optics
has '^vendor        ODI$' "$T/out"
has '^part          DFP-34X-2IY3$' "$T/out"
has '^optics-vendor VENDOR NAME$' "$T/out"
has '^optics-part   DFP-34X-2C2$' "$T/out"
# a field padded with NULs (and a space after them), as a DFP-34X-2C2 pads
# its part number; each field judged on its own: a control or non-ASCII
# byte, or a character after a NUL, makes that field alone unreadable
# (made-up names: EXAMPLE CO, XP-100; hex of 16 bytes)
good_v=4558414d504c4520434f202020202020   # "EXAMPLE CO" + spaces
good_p=58502d3130300000000000000000  # "XP-100" + NULs ...
good_p=${good_p}0020                 # ... and a space
EE_VENDOR=$good_v EE_PART=$good_p eeprom
run 0 show optics
has '^vendor        EXAMPLE CO$' "$T/out"
has '^part          XP-100$' "$T/out"
for v in 4558414d504c4507434f202020202020 4558414d504c45ff434f202020202020; do
	EE_VENDOR=$v EE_PART=$good_p eeprom # a BEL, then a 0xff in the vendor
	run 0 show optics
	has '^vendor        (/proc/lan_sds/dump_eeprom: not ASCII text)$' "$T/out"
	has '^part          XP-100$' "$T/out"
done
EE_VENDOR=$good_v EE_PART=58502d00313030000000000000000020 eeprom # "XP-" NUL "100"
run 0 show optics
has '^vendor        EXAMPLE CO$' "$T/out"
has '^part          (/proc/lan_sds/dump_eeprom: not ASCII text)$' "$T/out"
# A2h's rows only: not the page; a row of the part number missing
eeprom 0x00 0x10 0x20 0x30 0x40 0x50 0x60 0x70 0x80 0x90 0xa0 0xb0 0xc0 0xd0 0xe0 0xf0
run 0 show optics
has '^part          (/proc/lan_sds/dump_eeprom: format not recognised)$' "$T/out"
eeprom 0x30
run 0 show optics
has '^vendor        (/proc/lan_sds/dump_eeprom: format not recognised)$' "$T/out"
# a word that is not a byte (three digits, a non-hex digit) ends its row:
# row 0010 from its first byte (not one of the fields) on missing
for w in 000 0g; do
	eeprom
	sed -i "s/^0010  00 /0010  $w /" "$T/root/proc/lan_sds/dump_eeprom"
	grep -q "^0010  $w 00 " "$T/root/proc/lan_sds/dump_eeprom" || bad "no $w in row 0010"
	run 0 show optics
	has '^vendor        (/proc/lan_sds/dump_eeprom: format not recognised)$' "$T/out"
done
printf 'garbage\n' >"$T/root/proc/lan_sds/dump_eeprom"
run 0 show optics
has '^part          (/proc/lan_sds/dump_eeprom: format not recognised)$' "$T/out"
: >"$T/root/proc/lan_sds/dump_eeprom"
run 0 show optics
has '^part          (/proc/lan_sds/dump_eeprom empty)$' "$T/out"
unset ODI_FAKE_ROOT
