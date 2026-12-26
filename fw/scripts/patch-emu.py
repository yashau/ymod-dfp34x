"""Run the code a byte patch changes, stock and patched, under Unicorn.

    patch-emu.py <spec> <root>   after patch-bin.py wrote <root>/<out>

The spec's emu key names the test. Each test loads the real file (in, then
out) as the stick's loader would (a shared object's segments and GOT, a
module's section and its relocations), calls the patched code with fake
inputs, stubs the functions it calls, and checks what it passes on. Each
test must pass on out and fail on in (the stock code has the fault the
patch fixes); either one going the other way fails the build. Needs
python3-unicorn (the builder image has it).
"""
import calendar
import importlib.util
import os
import struct
import sys
import time

try:
    import unicorn as uc
    from unicorn import mips_const as M
except ImportError:
    sys.stderr.write("patch-emu: python3-unicorn is not installed\n")
    sys.exit(1)

STACK, STACK_SIZE = 0x7f000000, 0x100000
STUBS = 0x60000000     # one 8-byte "jr ra; nop" per stubbed function
DATA = 0x50000000      # sections, undefined data, the tests' buffers
SENTINEL = 0x5ff00000  # the return address the calls come back to
JR_RA_NOP = bytes.fromhex("03e0000800000000")
REG = {n: getattr(M, "UC_MIPS_REG_" + n.upper()) for n in (
    "zero at v0 v1 a0 a1 a2 a3 t0 t1 t2 t3 t4 t5 t6 t7 s0 s1 s2 s3 s4 s5 s6 s7 "
    "t8 t9 gp sp fp ra pc").split()}


def die(msg):
    sys.stderr.write("patch-emu: %s\n" % msg)
    sys.exit(1)


def load(name):
    path = os.path.join(os.path.dirname(os.path.abspath(__file__)), name + ".py")
    spec = importlib.util.spec_from_file_location(name.replace("-", "_"), path)
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    return mod


class Fail(Exception):
    pass


def check(cond, msg):
    if not cond:
        raise Fail(msg)


class Machine:
    """A big-endian MIPS32 Unicorn with stubs and a bump allocator."""

    def __init__(self, elf):
        self.elf, self.e = elf, elf.e
        self.u = uc.Uc(uc.UC_ARCH_MIPS, uc.UC_MODE_MIPS32 + uc.UC_MODE_BIG_ENDIAN)
        self.u.mem_map(STACK - STACK_SIZE, STACK_SIZE)
        self.u.mem_map(STUBS, 0x10000)
        self.u.mem_map(DATA, 0x1000000)
        self.u.mem_map(SENTINEL, 0x1000)
        self.next_data, self.next_stub = DATA, STUBS
        self.kpages = set()       # kernel(): the pages mapped
        self.stubs = {}           # address -> (name, python function)
        self.u.hook_add(uc.UC_HOOK_CODE, self._stub_hook, begin=STUBS, end=STUBS + 0xffff)

    def alloc(self, n, data=b""):
        a = self.next_data
        self.next_data = (a + max(n, 4) + 15) & ~15
        self.u.mem_write(a, bytes(data) + bytes(n - len(data)))
        return a

    def stub(self, name, fn=None):
        a = self.next_stub
        self.next_stub += 8
        self.u.mem_write(a, JR_RA_NOP)
        self.stubs[a] = (name, fn)
        return a

    def replace(self, addr, fn):
        """Replace the function at addr (one the file defines): fn runs, and
        its result returns to ra in v0."""
        def hook(u, a, size, _):
            self.w("v0", fn(self))
            self.w("pc", self.r("ra"))
        self.u.hook_add(uc.UC_HOOK_CODE, hook, begin=addr, end=addr)

    def kernel(self, addr, fn=None, word=None):
        """The 2IY3's kernel at addr (kseg0): a function fn runs as (it
        returns to ra with fn's result), or only one word of its code."""
        page = addr & 0x1ffff000
        if page not in self.kpages:
            self.kpages.add(page)
            self.u.mem_map(page, 0x1000)
        if word is not None:
            self.u.mem_write(addr & 0x1fffffff, struct.pack(">I", word))
        if fn:
            self.u.mem_write(addr & 0x1fffffff, JR_RA_NOP)
            self.u.hook_add(uc.UC_HOOK_CODE, lambda u, a, size, _: self.w("v0", fn(self) or 0),
                            begin=addr, end=addr)
        return addr

    def _stub_hook(self, u, addr, size, _):
        if addr in self.stubs:
            name, fn = self.stubs[addr]
            u.reg_write(REG["v0"], fn(self) & 0xffffffff if fn else 0)

    def r(self, n):
        return self.u.reg_read(REG[n])

    def w(self, n, v):
        self.u.reg_write(REG[n], v & 0xffffffff)

    def rd32(self, a):
        return struct.unpack(">I", self.u.mem_read(a, 4))[0]

    def wr32(self, a, v):
        self.u.mem_write(a, struct.pack(">I", v & 0xffffffff))

    def rd16(self, a):
        return struct.unpack(">H", self.u.mem_read(a, 2))[0]

    def call(self, pc, args, until=SENTINEL, regs=None, sp=STACK - 0x1000, count=50000000):
        for k, v in zip(("a0", "a1", "a2", "a3"), args):
            self.w(k, v)
        for k, v in (regs or {}).items():
            self.w(k, v)
        self.w("sp", sp)
        self.w("ra", SENTINEL)
        self.w("t9", pc)
        try:
            self.u.emu_start(pc, until, count=count)
        except uc.UcError as e:
            raise Fail("emulation stopped at 0x%x: %s" % (self.r("pc"), e))
        check(self.r("pc") == until, "did not reach 0x%x (stopped at 0x%x)" % (until, self.r("pc")))


# ---- shared objects: segments, GOT, R_MIPS_REL32 -----------------------

DT_PLTGOT, DT_SYMTAB, DT_STRTAB, DT_REL, DT_RELSZ = 3, 6, 5, 17, 18
DT_MIPS_LOCAL_GOTNO, DT_MIPS_SYMTABNO, DT_MIPS_GOTSYM = 0x7000000a, 0x70000011, 0x70000013
SO_BASE = 0x10000000


def cstr(d, o):
    return d[o:d.index(b"\0", o)].decode()


def load_so(path, elfmod, imports):
    """A Machine with the shared object at SO_BASE (an executable at the
    addresses it is linked for); imports maps an undefined symbol's name
    to a python stub (a function) or a size (data, zeroed). Other
    undefined functions return 0. Returns (machine, {name: address} of
    its dynamic symbols)."""
    with open(path, "rb") as f:
        d = f.read()
    elf = elfmod.Elf(os.path.basename(path), d)
    m = Machine(elf)
    base = 0 if elf.type == 2 else SO_BASE      # ET_EXEC: linked where it runs
    low = min(p[2] for p in elf.ph if p[0] == 1) & ~0xffff
    top = max(p[2] + p[5] for p in elf.ph if p[0] == 1)
    m.u.mem_map(base + low, (top - low + 0xffff) & ~0xffff)
    dyn = {}
    for p in elf.ph:
        if p[0] == 1:
            m.u.mem_write(base + p[2], d[p[1]:p[1] + p[4]])
        if p[0] == 2:
            for k in range(p[4] // 8):
                t, v = struct.unpack_from(">ii", d, p[1] + 8 * k)
                dyn.setdefault(t & 0xffffffff, v & 0xffffffff)

    def off(vaddr):
        for p in elf.ph:
            if p[0] == 1 and p[2] <= vaddr < p[2] + p[4]:
                return p[1] + vaddr - p[2]
        die("%s: vaddr 0x%x not in the file" % (path, vaddr))

    symtab, strtab = off(dyn[DT_SYMTAB]), off(dyn[DT_STRTAB])
    nsym, gotsym, local = dyn[DT_MIPS_SYMTABNO], dyn[DT_MIPS_GOTSYM], dyn[DT_MIPS_LOCAL_GOTNO]
    syms, addr = [], {}
    for k in range(nsym):
        st_name, st_value, st_size, st_info, _, st_shndx = struct.unpack_from(">IIIBBH", d, symtab + 16 * k)
        name = cstr(d, strtab + st_name)
        if st_shndx:
            a = base + st_value
        elif name in imports:
            v = imports[name]
            a = m.alloc(v) if isinstance(v, int) else m.stub(name, v)
        elif name and st_info & 0xf == 2:           # FUNC: returns 0
            a = m.stub(name)
        elif name:                                  # data: zeros
            a = m.alloc(64)
        else:
            a = 0
        syms.append(a)
        if name:
            addr[name] = a
    got = base + dyn[DT_PLTGOT]
    for k in range(local):
        if k >= 2:
            m.wr32(got + 4 * k, m.rd32(got + 4 * k) + base)
    for k in range(gotsym, nsym):
        m.wr32(got + 4 * (local + k - gotsym), syms[k])
    if DT_REL in dyn:                       # .rel.dyn, as the loader finds it
        rel = off(dyn[DT_REL])
        for k in range(dyn.get(DT_RELSZ, 0) // 8):
            r_off, info = struct.unpack_from(">II", d, rel + 8 * k)
            if info & 0xff == 3:            # R_MIPS_REL32
                a = base + r_off
                m.wr32(a, m.rd32(a) + (syms[info >> 8] if info >> 8 else base))
    return m, addr


# ---- relocatable objects (kernel modules) --------------------------------

R_MIPS_32, R_MIPS_26, R_MIPS_HI16, R_MIPS_LO16 = 2, 4, 5, 6
KO_TEXT = 0x00400000


def load_ko_section(path, elfmod, secname, imports):
    """A Machine with the module loaded as Linux 2.6.30
    (arch/mips/kernel/module.c) loads it: the named section at KO_TEXT,
    every other allocated section in DATA (its bytes, zeros for NOBITS),
    every relocation applied; undefined symbols as in load_so, or at a
    kernel address: (address, function). Returns
    (machine, {section index: address}, {undefined name: address},
    {defined name: address})."""
    with open(path, "rb") as f:
        d = f.read()
    elf = elfmod.Elf(os.path.basename(path), d)
    m = Machine(elf)
    shstr = elf.sh[struct.unpack_from(">H", d, 0x32)[0]]
    names = [cstr(d, shstr[4] + s[0]) for s in elf.sh]
    if names.count(secname) != 1:
        die("%s: %d sections named %s" % (path, names.count(secname), secname))
    idx = names.index(secname)
    sec = elf.sh[idx]
    m.u.mem_map(KO_TEXT, (sec[5] + 0xffff) & ~0xffff)
    m.u.mem_write(KO_TEXT, d[sec[4]:sec[4] + sec[5]])
    placed = {idx: KO_TEXT}
    for i, s in enumerate(elf.sh):
        if i != idx and s[2] & 2 and s[5]:      # SHF_ALLOC; alloc aligns to 16
            if s[8] > 16:
                die("%s: section %s is aligned to %d" % (path, names[i], s[8]))
            placed[i] = m.alloc(s[5], b"" if s[1] == 8 else d[s[4]:s[4] + s[5]])
    symsec = next(s for s in elf.sh if s[1] == 2)
    strsec = elf.sh[symsec[6]]
    undef, defined = {}, {}

    def sym_addr(k):
        st_name, st_value, _, _, _, st_shndx = struct.unpack_from(">IIIBBH", d, symsec[4] + 16 * k)
        name = cstr(d, strsec[4] + st_name)
        if st_shndx and st_shndx < 0xff00:
            a = placed.get(st_shndx, 0) + st_value
            if name:
                defined.setdefault(name, a)
            return a, name
        if name not in undef:
            v = imports.get(name)
            undef[name] = (m.alloc(v) if isinstance(v, int) else m.kernel(*v) if isinstance(v, tuple)
                           else m.stub(name, v))
        return undef[name], name

    for k in range(symsec[5] // 16):
        sym_addr(k)
    for s in elf.sh:
        if s[1] != 9 or s[7] not in placed:     # SHT_REL for a placed section
            continue
        base, hi = placed[s[7]], []
        for k in range(s[5] // 8):
            r_off, info = struct.unpack_from(">II", d, s[4] + 8 * k)
            t, (sv, _) = info & 0xff, sym_addr(info >> 8)
            p = base + r_off
            insn = m.rd32(p)
            if t == R_MIPS_32:
                m.wr32(p, insn + sv)
            elif t == R_MIPS_26:
                v = ((insn & 0x03ffffff) << 2) + sv
                check((v & 0xf0000000) == ((p + 4) & 0xf0000000), "R_MIPS_26 out of range")
                m.wr32(p, (insn & ~0x03ffffff) | ((v >> 2) & 0x03ffffff))
            elif t == R_MIPS_HI16:
                hi.append((p, sv))
            elif t == R_MIPS_LO16:
                lo = insn & 0xffff
                lo = lo - 0x10000 if lo & 0x8000 else lo
                for hp, hsv in hi:
                    check(hsv == sv, "R_MIPS_HI16 at 0x%x without its LO16" % (hp - base))
                    hinsn = m.rd32(hp)
                    val = ((hinsn & 0xffff) << 16) + lo + sv
                    m.wr32(hp, (hinsn & 0xffff0000) | (((val + 0x8000) >> 16) & 0xffff))
                hi = []
                m.wr32(p, (insn & 0xffff0000) | ((lo + sv) & 0xffff))
            else:
                die("%s: relocation type %d not handled" % (path, t))
        check(not hi, "R_MIPS_HI16 without a LO16 in %s" % names[s[7]])
    return m, placed, undef, defined


# ---- the tests -----------------------------------------------------------

def test_pf_rg_untag(path, elfmod):
    """pf_rg.ko, both of its hunks; both parts run, and all their faults
    are reported together."""
    return _parts((_pr_untag, _pr_alarm), path, elfmod)


def _parts(parts, path, elfmod):
    faults, out = [], []
    for part in parts:
        try:
            out.append(part(path, elfmod))
        except Fail as e:
            faults.append(str(e))
    if faults:
        raise Fail("; ".join(faults))
    return "; ".join(out)


def _pr_alarm(path, elfmod):
    """pf_rtl96xx_InitPlatform on the 2IY3's kernel (the addresses and the
    words it checks): the PLOAM handler registered as in stock, then one
    handler for alarm types 4 (SF) and 5 (SD). That handler, called as the
    BER timer calls it, sends {type, state} to user app 16 once. With
    another address, or another word at either place, only the PLOAM
    handler is registered; and stock's error path registers nothing."""
    PLOAM, ALARM, STORE, SEND, ANDI = 0x8017e820, 0x8017e5c8, 0x8017e63c, 0x8018afc8, 0x8018afdc

    def init(ploam=PLOAM, store=0xae320004, andi=0x3084ffff, initial=0):
        reg, sent = [], []

        def send(m):
            sent.append((m.r("a0"), m.r("a1"), m.r("a2"), bytes(m.u.mem_read(m.r("a3"), m.r("a2")))))
            return 0xffffffff               # no odi daemon: an unknown app

        m, placed, undef, defined = load_ko_section(
            path, elfmod, ".text.pf_rtl96xx_InitPlatform",
            {"rtk_gponapp_evtHdlPloam_reg": (ploam, lambda m: reg.append(("ploam", m.r("a0")))),
             "rtk_gponapp_initial": lambda m: initial, "gDrvCtrl": 4})
        m.kernel(ALARM, lambda m: reg.append((m.r("a0"), m.r("a1"))))
        m.kernel(STORE, word=store)
        m.kernel(SEND, send)
        m.kernel(ANDI, word=andi)
        m.call(KO_TEXT, [], regs={"s0": 0x1111, "s1": 0x2222})
        check(m.r("v0") == (1 if initial else 0), "init returned %d" % m.r("v0"))
        check((m.r("s0"), m.r("s1"), m.r("sp")) == (0x1111, 0x2222, STACK - 0x1000),
              "init changed s0, s1 or sp")
        return m, reg, sent, defined["omci_ploam_callback"]

    m, reg, sent, ploam_cb = init()
    check(reg[:1] == [("ploam", ploam_cb)], "the PLOAM handler: %s" % reg[:1])
    check([r[0] for r in reg[1:]] == [4, 5], "SF and SD handlers registered: %s, want 4 and 5" % reg[1:])
    cb = reg[1][1]
    check(reg[2][1] == cb and KO_TEXT <= cb < KO_TEXT + 0x1000, "handlers at 0x%x, 0x%x" % (cb, reg[2][1]))
    for t, state in ((5, 1), (4, 0), (5, 0), (4, 1)):
        del sent[:]
        m.call(cb, [t, state], regs={"s0": 0x1111, "s1": 0x2222})
        check(sent == [(16, 1, 8, struct.pack(">II", t, state))], "type %d state %d sent %s" % (t, state, sent))
        check((m.r("s0"), m.r("s1"), m.r("sp")) == (0x1111, 0x2222, STACK - 0x1000),
              "the handler changed s0, s1 or sp")
    for what, kw in (("another kernel", {"ploam": PLOAM + 0x40}), ("another evtHdlAlarm_reg", {"store": 0}),
                     ("another sendPkt", {"andi": 0})):
        _, reg, _, ploam_cb = init(**kw)
        check(reg == [("ploam", ploam_cb)], "%s: registered %s" % (what, reg))
    check(init(initial=1)[1] == [], "registered after rtk_gponapp_initial failed")
    return "SF and SD changes to user app 16; none on another kernel"


def _pr_untag(path, elfmod):
    """omci_MaintainVlanTable from its delete loop to its frees (0xa0..
    0x7a0), run several times against a fake RG: per run, what each VID is
    left with after the OLT's rule list changes.

    The fake RG does what the 2IY3's kernel does (addresses in
    pf-rg-untag.patch): a get refuses a VID outside 1..4094 and a VLAN that
    does not exist, and never writes addedAsCustomerVLAN (struct +24), so
    pf_rg's delete loop (0xbc..0x148) deletes nothing; an add refuses RG's
    reserved VIDs, creates a missing VLAN and replaces both masks; a del
    refuses a VLAN no add created. So the members only grow, as in stock,
    and the LAN port's untag bit must follow the current rules."""
    PON, EXT, LAN, CPU = 2, 0x40, 0x01, 0x08
    SYSTEM = (4001, 4005) + tuple(range(4012, 4018))  # VLAN_USED_BY_SYSTEM
    # VID: member, untag, made by an add. RG's own (lanInterface_add makes
    # 4005 too); there is no VLAN 1, which RG's init destroys.
    own = {4001: [0x0f, 0x0f, 0], 4005: [LAN | CPU, LAN | CPU, 0],
           4009: [0x19, LAN | CPU, 0],               # the untagged LAN interface
           300: [0x19, CPU, 0]}                      # the tagged one (management.vlan)
    rg = {vid: list(v) for vid, v in own.items()}
    calls = {"del": [], "add": 0, "refused": []}

    def memset(m):
        m.u.mem_write(m.r("a0"), bytes([m.r("a1") & 0xff]) * m.r("a2"))
        return m.r("a0")

    def cvlan_get(m):
        a = m.r("a0")
        vid = m.rd32(a)
        if not 1 <= vid <= 4094:
            return 0x10007      # INVALID_PARAM
        if vid not in rg:
            return 0x100a6
        m.wr32(a + 8, rg[vid][0])
        m.wr32(a + 12, rg[vid][1])
        return 0

    def cvlan_del(m):
        vid = m.r("a0")
        calls["del"].append(vid)
        if vid not in rg or not rg[vid][2]:
            return 0x1005f
        del rg[vid]
        return 0

    def cvlan_add(m):
        a = m.r("a0")
        vid = m.rd32(a)
        calls["add"] += 1
        if vid in SYSTEM:
            calls["refused"].append(vid)
            return 0x10088      # VLAN_USED_BY_SYSTEM
        flag = rg[vid][2] if vid in rg else 1
        rg[vid] = [m.rd32(a + 8), m.rd32(a + 12), flag]
        return 0

    imports = {"memset": memset, "rtk_rg_cvlan_get": cvlan_get, "rtk_rg_cvlan_add": cvlan_add,
               "rtk_rg_cvlan_del": cvlan_del, "rtk_rg_portBasedCVlanId_get": lambda m: 1,
               "gDrvCtrl": 4}
    m, placed, _, _ = load_ko_section(path, elfmod, ".text.omci_MaintainVlanTable", imports)
    bss = next(a for i, a in placed.items() if elfmod_name(m.elf, i) == ".bss")
    plat = bss + 12             # gPlatformDb: the rule list's head at +0
    m.wr32(plat + 168, PON)
    m.wr32(plat + 184, 0)       # allPortMin
    m.wr32(plat + 188, 3)       # allPortMax
    m.wr32(plat + 204, EXT)
    m.wr32(plat + 284, 0)

    def rule(cfilter, cact, cvid, fvid):
        # l2_service_t: filter mode +44 (5: extended VLAN), C filter mode
        # +76 (4: untagged, 8: VID), filter C VID +64, C action +108 (1:
        # add), its VID +124, the UNI mask +172, the list node +176
        e = m.alloc(256)
        for o, v in ((44, 5), (76, cfilter), (64, fvid), (108, cact), (124, cvid), (172, LAN)):
            m.wr32(e + o, v)
        return e

    def want(step, vid, member, untag):
        check(vid in rg, "%s: VID %d is gone" % (step, vid))
        got = tuple(rg[vid][:2])
        check(got == (member, untag), "%s: VID %d member 0x%x untag 0x%x, want 0x%x 0x%x" % (
            (step, vid) + got + (member, untag)))

    def run(rules, adds=4093):
        prev = plat
        m.wr32(plat, plat)
        for e in rules:
            m.wr32(prev if prev == plat else prev + 176, e + 176)
            prev = e
        m.wr32(prev if prev == plat else prev + 176, plat)
        calls["add"], calls["refused"] = 0, []
        mem, unt = m.alloc(4 * 4096), m.alloc(4 * 4096)
        m.call(KO_TEXT + 0xa0, [], until=KO_TEXT + 0x7a0,
               regs={"s0": 0, "s1": unt, "s2": mem, "v0": 1, "fp": 0})
        check(m.r("s1") == unt and m.r("s2") == mem, "the arrays' registers differ at the end")
        # once per VID 0..4094 but 4002 and 4008; none with no rules
        check(calls["add"] == adds, "rtk_rg_cvlan_add called %d times, want %d" % (calls["add"], adds))
        check(calls["refused"] == (list(SYSTEM) if adds else []), "RG refused %s" % calls["refused"])
        check(not calls["del"], "pf_rg deleted VLANs %s" % calls["del"])
        for vid in (4001, 4005):
            want("RG's own", vid, *own[vid][:2])

    add66 = rule(4, 1, 66, 0)           # untagged in, add C-VID 66
    add300 = rule(4, 1, 300, 0)         # untagged in, add C-VID 300 (RG's VLAN)
    f10 = rule(8, 0, 0, 10)             # C-VID 10 in, kept
    f66 = rule(8, 0, 0, 66)             # C-VID 66 in, kept: 66 now tagged
    out = []

    BOTH = EXT | LAN | 1 << PON
    run([add66, f10, add300])
    want("rules added", 66, BOTH, LAN)
    want("rules added", 10, BOTH, 0)
    want("rules added", 4009, 0x19 | 1 << PON, LAN | CPU)
    want("rules added", 300, 0x19 | 1 << PON, LAN | CPU)
    want("rules added", 200, EXT | 1 << PON, 0)
    want("rules added", 1, EXT | 1 << PON, 0)
    out.append("added: 66 untag 0x%x" % rg[66][1])

    # the function's last loop (0x7a0..0xb30, not run here) adds the CPU
    # port to the untag set of the VID the LAN port's PVID moves to
    rg[66][1] |= CPU
    run([add66, f10, add300])
    want("rules unchanged", 66, BOTH, LAN | CPU)
    want("rules unchanged", 10, BOTH, 0)
    want("rules unchanged", 300, 0x19 | 1 << PON, LAN | CPU)

    run([f10])
    want("rule 66 removed", 66, BOTH, CPU)
    want("rule 66 removed", 300, 0x19 | 1 << PON, CPU)
    want("rule 66 removed", 4009, 0x19 | 1 << PON, LAN | CPU)
    out.append("removed: 0x%x" % rg[66][1])

    run([add66, f10])
    want("rule 66 back", 66, BOTH, LAN | CPU)
    run([f10, f66])
    want("untagged to tagged", 66, BOTH, CPU)
    out.append("back: 0x%x, tagged: 0x%x" % (LAN | CPU, rg[66][1]))

    # odi's learning cycle in vlan.mode pvid, on a line with one service:
    # the manual rule goes (no rule left: pf_rg writes no VLAN), the OLT's
    # own rule comes and goes, the manual rule comes back
    for step, rules, untag in (("manual PVID on", [add66], LAN | CPU),
                               ("its rule deleted", [], LAN | CPU),
                               ("the OLT's rule", [f66], CPU),
                               ("the OLT's rule deleted", [], CPU),
                               ("manual PVID on again", [add66], LAN | CPU)):
        run(rules, adds=4093 if rules else 0)
        want(step, 66, BOTH, untag)
    want("manual PVID on again", 4009, 0x19 | 1 << PON, LAN | CPU)
    out.append("learning cycle: 0x%x" % rg[66][1])
    return ", ".join(out)


def elfmod_name(elf, i):
    d = elf.d
    shstr = elf.sh[struct.unpack_from(">H", d, 0x32)[0]]
    return cstr(d, shstr[4] + elf.sh[i][0])


# The Traffic Descriptor (ME 280) rows of the rate tests: (CIR, PIR, CBS,
# PBS) for the three rates of one ME 298 row (unknown-unicast flood,
# broadcast, multicast payload). The first is a Calix AXOS one (PIR
# only, no burst).
RATE_CASES = [
    [(0, 3000, 0, 0), (5000, 2000, 800, 100), (0, 0, 0, 0)],
    [(1000, 1000, 64, 64), (100, 200000, 9000, 10), (0xffffffff, 1, 1, 0xffffffff)],
    [(0, 3000, 0, 1500), (2000, 0, 0, 0), (7, 7, 0, 0x3fff0)],
]
BUCKET_DEFAULT = 0x3fff     # RG's share meter bucket (rate-limiter-pir.patch)


def td_rows(rows):
    """omci_is_traffic_descriptor_existed(id, row) on the rows {id: (CIR,
    PIR, CBS, PBS)}: the ME 280 row is EntityId +0, CIR +4, PIR +8, CBS
    +12, PBS +16."""
    def td(m):
        tid = m.r("a0") & 0xffff
        if tid not in rows:
            return 1
        m.u.mem_write(m.r("a1"), struct.pack(">HHIIII", tid, 0, *rows[tid]))
        return 0
    return td


def check_rates(case, sets, mask):
    """sets: the (port mask, type, rate, burst) of each
    omci_wrapper_setDot1RateLimiter call, one per row of case: the rate
    must be max(CIR, PIR), the burst max(CBS, PBS) or, when both are 0,
    BUCKET_DEFAULT."""
    check(len(sets) == 3, "%d calls to omci_wrapper_setDot1RateLimiter, want 3" % len(sets))
    for k, (r, s) in enumerate(zip(case, sets)):
        want = (mask, k, max(r[0], r[1]), max(r[2], r[3]) or BUCKET_DEFAULT)
        check(s == want, "row %d CIR %d PIR %d CBS %d PBS %d: got port 0x%x type %d rate %d burst %d, "
              "want port 0x%x type %d rate %d burst %d" % ((k,) + r + s + want))
    return " ".join("%d/%d" % (s[2], s[3]) for s in sets)


def test_rate_limiter_pir(path, elfmod):
    """dot1_rate_limiter_drv_cfg_handler (0x2508), op 4 (set), with three
    Traffic Descriptor rows per call: what omci_wrapper_setDot1RateLimiter
    gets for each (port mask, type, rate, burst)."""
    rows, sets = {}, []

    def mask(m):
        m.wr32(m.r("a1"), 0x1)
        return 0

    def setrl(m):
        a = m.r("a0")
        sets.append(tuple(m.rd32(a + k) for k in (0, 4, 8, 12)))
        return 0

    imports = {"omci_is_traffic_descriptor_existed": td_rows(rows), "omci_wrapper_setDot1RateLimiter": setrl,
               "omci_get_pptp_eth_uni_port_mask_in_bridge": mask,
               "omci_get_eth_uni_port_mask_behind_veip": mask}
    m, addr = load_so(path, elfmod, imports)
    fn = addr["dot1_rate_limiter_drv_cfg_handler"]
    out = []
    for c in RATE_CASES:
        rows.clear()
        del sets[:]
        for k, r in enumerate(c):
            rows[0x100 + k] = r
        new = m.alloc(16, struct.pack(">HHBBHHH", 1, 0x201, 1, 0, 0x100, 0x101, 0x102))
        old = m.alloc(16)
        m.call(fn, [old, new, 4, 0])
        out.append(check_rates(c, sets, 0x1))
    return "rate/burst " + ", ".join(out)


def test_ext_vlan_off(path, elfmod):
    """ExtVlanTagOperCfgDataConnCheck (0x2bb0) with an Extended VLAN ME
    (171) row that matches the connection: the 2C3's returns 0 without
    attaching it (conn +48 untouched)."""
    row = {}

    def search(m):
        # MIB_AvlTreeSearch(class, 3): a tree with one node whose entry's
        # row is an ME 171 associated with the connection's ME (type 0:
        # association type 2, associated ME 0x101 at +28)
        if m.r("a1") != 3:
            return 0
        return row["tree"]

    imports = {"MIB_AvlTreeSearch": search}
    m, addr = load_so(path, elfmod, imports)
    r = m.alloc(64)
    m.u.mem_write(r + 2, b"\x02")
    m.u.mem_write(r + 28, struct.pack(">H", 0x101))
    entry = m.alloc(16)
    m.wr32(entry + 8, r)
    node = m.alloc(16)
    m.wr32(node, entry)
    tree = m.alloc(16)
    m.wr32(tree + 8, node)
    row["tree"] = tree
    me = m.alloc(16, struct.pack(">I", 171))
    conn = m.alloc(64)
    m.call(addr["ExtVlanTagOperCfgDataConnCheck"], [me, conn, 0x101, 0])
    check(m.r("v0") == 0, "returned %d, want 0" % m.r("v0"))
    check(m.rd32(conn + 48) == 0, "attached the ME 171 row (conn +48 = 0x%x)" % m.rd32(conn + 48))
    check(m.rd32(conn + 44) == 0, "wrote conn +44")
    return "returns 0, conn +44/+48 untouched"



def test_libomci_mib(path, elfmod):
    """libomci_mib.so, both of its hunks; each part runs, and all their
    faults are reported together.

    A: omci_update_dot1_rate_limiter_port_mask (0x28b64) as
    mib_MacBriPortCfgData.so calls it when a UNI joins bridge 1 (new mask
    0x1, old 0), with one ME 298 row whose three Traffic Descriptor rows
    are each case of RATE_CASES: what omci_wrapper_setDot1RateLimiter gets.

    B: omci_UpdateTrafficRuleByManual (0x27d38) with PrivateVlanCfg Manual
    and Tagging (vlan.mode pvid) on a bidirectional VID filter rule; its
    rule (the kernel's OMCI_VLAN_OPER_ts is the rule's 124 bytes at +20)
    then goes through the stock pf_rg.ko (lib/modules; the pf-rg-untag
    copy differs only in omci_MaintainVlanTable): the downstream rule
    omci_SetUsRuleInvert2Ds makes of it must remove the tag
    (omci_SetClassifyDsAct: RG's UNTAG), and the upstream classifier
    (omci_SetClassifyUsRule, omci_SetClassifyUsAct) must get the same
    entry as from the rule with the filter C pri left as it was.

    auto: the same function with any other PrivateVlanCfg, or a rule of
    another VID, leaves the rule as it was."""
    return _parts((_lm_rates, _lm_pvid, _lm_auto), path, elfmod)


def _lm_rates(path, elfmod):
    rows, sets = {}, []
    # the ME 298 row (as the MIB keeps it): EntityId, ParentMePtr (bridge
    # 1), TpType 1, then the Traffic Descriptor of each rate
    drl = struct.pack(">HHBxHHH", 0x3010, 0x0001, 1, 0x3011, 0x3012, 0x3013)

    def get_first(m):
        m.u.mem_write(m.r("a1"), drl)
        return 0

    def setrl(m):
        a = m.r("a0")
        sets.append(tuple(m.rd32(a + k) for k in (0, 4, 8, 12)))
        return 0

    m, addr = load_so(path, elfmod, {})
    for name, fn in (("MIB_GetTableEntrySize", lambda m: 16), ("MIB_GetFirst", get_first),
                     ("MIB_GetNext", lambda m: 1), ("omci_is_traffic_descriptor_existed", td_rows(rows)),
                     ("omci_wrapper_setDot1RateLimiter", setrl), ("omci_wrapper_delDot1RateLimiter", lambda m: 0)):
        m.replace(addr[name], fn)
    out = []
    for c in RATE_CASES:
        rows.clear()
        del sets[:]
        for k, r in enumerate(c):
            rows[0x3011 + k] = r
        m.call(addr["omci_update_dot1_rate_limiter_port_mask"], [0x0001, 0x1, 0x0])
        try:
            out.append(check_rates(c, sets, 0x1))
        except Fail as e:
            raise Fail("A: " + str(e))
    return "A: rate/burst " + ", ".join(out)


RULE = 256              # libomci's omci_vlan_rule_t, more than it uses
OPER, OPER_SIZE = 20, 124
CPRI = OPER + 16        # the rule's filter C tag: pri, vid, tpid


def _lm_manual(path, elfmod, cfg, rule):
    """omci_UpdateTrafficRuleByManual on rule (bytes) with the
    PrivateVlanCfg cfg (bytes, None: no object): (return, the rule after)."""
    def get_cfg(m):
        m.wr32(m.r("a0"), m.alloc(16, cfg) if cfg is not None else 0)
        return 0

    m, addr = load_so(path, elfmod, {})
    m.replace(addr["omci_GetPrivateVlanCfgObj"], get_cfg)
    r = m.alloc(RULE, rule)
    m.call(addr["omci_UpdateTrafficRuleByManual"], [0, 0, r])
    return m.r("v0"), bytes(m.u.mem_read(r, RULE))


def _lm_rule(pri, vid):
    """A bidirectional (+16 = 3) rule filtering C-VID vid (C filter mode
    +52 = 8) with p-bit index pri, as omci_GenVlanFilterRulePerIngress
    makes it."""
    b = bytearray(RULE)
    for o, v in ((16, 3), (CPRI, pri), (CPRI + 4, vid), (52, 8)):
        struct.pack_into(">I", b, o, v)
    return bytes(b)


def _lm_cfg(manual, tagging, vid, pri):
    return struct.pack(">xxBBHH", manual, tagging, vid, pri)


def _lm_pf_rg(elfmod, us):
    """us: a kernel OMCI_VLAN_OPER_ts; the stock pf_rg's downstream
    (sTagAct, cTagAct of the inverted rule, cvlanTagIfDecision of its
    classify entry) and its upstream classify entry's bytes."""
    path = os.path.join(ROOT, "lib/modules/pf_rg.ko")

    def memset(m):
        m.u.mem_write(m.r("a0"), bytes([m.r("a1") & 0xff]) * m.r("a2"))
        return m.r("a0")

    def memcmp(m):
        x = bytes(m.u.mem_read(m.r("a0"), m.r("a2")))
        y = bytes(m.u.mem_read(m.r("a1"), m.r("a2")))
        return 0 if x == y else (1 if x > y else -1)

    def memcpy(m):
        m.u.mem_write(m.r("a0"), bytes(m.u.mem_read(m.r("a1"), m.r("a2"))))
        return m.r("a0")

    imports = {"memset": memset, "memcmp": memcmp, "memcpy": memcpy, "gDrvCtrl": 4}
    m, _, _, sym = load_ko_section(path, elfmod, ".text.omci_SetUsRuleInvert2Ds", imports)
    ua, da = m.alloc(OPER_SIZE, us), m.alloc(OPER_SIZE)
    m.call(sym["omci_SetUsRuleInvert2Ds"], [da, ua])
    dcf = m.alloc(512)
    m.call(sym["omci_SetClassifyDsAct"], [da, 0x1, dcf])
    ds = (m.rd32(da + 40), m.rd32(da + 64), m.rd32(dcf + 68))
    ucf, cnt = m.alloc(512), m.alloc(16)
    m.call(sym["omci_SetClassifyUsRule"], [ua, 0, ucf, cnt])
    m.call(sym["omci_SetClassifyUsAct"], [ua, 0x1, ucf])
    return ds, bytes(m.u.mem_read(ucf, 512)) + bytes(m.u.mem_read(cnt, 16))


def _lm_pvid(path, elfmod):
    REMOVE, UNTAG = 2, 4                    # pf_rg's vlanAct; RG's C decision
    out = []
    for idx, mpri in ((0, 0), (5, 5), (3, 0)):
        base = _lm_rule(idx, 66)
        rc, rule = _lm_manual(path, elfmod, _lm_cfg(1, 1, 66, mpri), base)
        what = "B: p-bit index %d, ManualTagPri %d" % (idx, mpri)
        check(rc == 0, "%s: returned %d, want 0" % (what, rc))
        # the stock upstream rewrite (0x27e18..0x27e54): untagged in (S, C
        # filter 4), filter mode 5, S transparent (4), C add (1) with
        # {ManualTagPri, 66}, one tag out {ManualTagPri, 66}
        want = bytearray(base)
        for o, v in ((20, 5), (48, 4), (52, 4), (60, 4), (84, 1), (88, 0), (92, 0), (96, mpri),
                     (100, 66), (116, 1), (132, mpri), (136, 66)):
            struct.pack_into(">I", want, o, v)
        got = bytearray(rule)
        got[CPRI:CPRI + 4] = base[CPRI:CPRI + 4]
        check(got == want, "%s: the rule differs from the stock rewrite beyond its filter C pri" % what)
        oper = rule[OPER:OPER + OPER_SIZE]
        (sact, cact, cdec), us = _lm_pf_rg(elfmod, oper)
        _, us_stock = _lm_pf_rg(elfmod, bytes(want[OPER:OPER + OPER_SIZE]))
        check(us == us_stock, "%s: the upstream classify entry is not the stock rule's" % what)
        check((sact, cact, cdec) == (REMOVE, REMOVE, UNTAG),
              "%s: downstream S %d C %d, C decision %d; want S %d C %d (remove), decision %d (untag)"
              % (what, sact, cact, cdec, REMOVE, REMOVE, UNTAG))
        out.append("%d/%d: ds %d/%d %d" % (idx, mpri, sact, cact, cdec))
    return "B: " + ", ".join(out) + ", upstream as stock"


def _lm_auto(path, elfmod):
    out = []
    for what, cfg, vid in (("auto", _lm_cfg(0, 0, 66, 0), 66), ("manual, not tagging", _lm_cfg(1, 0, 66, 0), 66),
                           ("pvid, another VID", _lm_cfg(1, 1, 66, 0), 10), ("no PrivateVlanCfg", None, 66)):
        base = _lm_rule(0, vid)
        rc, rule = _lm_manual(path, elfmod, cfg, base)
        check(rule == base, "auto: %s: the rule changed" % what)
        out.append("%s %d" % (what, rc))
    return "auto: rule unchanged (" + ", ".join(out) + ")"


def test_omci_no_settime(path, elfmod):
    """omci_app's OMCI_OnSync (0x410ca0), the handler of G.988's
    Synchronize time (message type 24), with a message whose contents
    (msg+16) are 2026-12-20 19:00:08: the clock is never set, and the
    OLT gets the response stock gives when it set the clock (the PM
    interval sync requested, contents cleared, flag 1 at msg+17). Before
    it, all-zero contents: no clock, the same PM sync, flag 0 (stock and
    patched alike)."""
    calls = {"settime": [], "pm": [], "resp": []}

    def memset(m):
        m.u.mem_write(m.r("a0"), bytes([m.r("a1") & 0xff]) * m.r("a2"))
        return m.r("a0")

    def all_zero(m):
        # libomci_gos.so's (0x1850): 1 when a byte is not zero, despite its name
        return int(any(m.u.mem_read(m.r("a0"), m.r("a1"))))

    def mktime(m):
        # uClibc's mktime with no TZ and no /etc/TZ (the image's): UTC
        sec, mn, hour, mday, mon, year = struct.unpack(">6i", m.u.mem_read(m.r("a0"), 24))
        return calendar.timegm((year + 1900, mon + 1, mday, hour, mn, sec))

    def settime(m):
        calls["settime"].append((m.r("a0"), m.rd32(m.r("a1"))))
        return 0

    def pm(m):
        calls["pm"].append((m.r("a0"), m.rd32(m.r("a1"))))
        return 0

    def resp(m):
        calls["resp"].append(bytes(m.u.mem_read(m.r("a0") + 16, 32)))
        return 0

    imports = {"memset": memset, "omci_util_is_allZero": all_zero, "GOS_Htons": lambda m: m.r("a0") & 0xffff,
               "mktime": mktime, "clock_settime": settime}
    m, addr = load_so(path, elfmod, imports)
    m.replace(addr["omci_pm_sync_request_updater"], pm)     # omci_app's own
    m.replace(addr["OMCI_ResponseMsg"], resp)
    for what, body, flag in (("all-zero contents", b"", 0),
                             ("2026-12-20 19:00:08", struct.pack(">HBBBBB", 2026, 12, 20, 19, 0, 8), 1)):
        for v in calls.values():
            del v[:]
        msg = m.alloc(64, bytes(16) + body)
        m.call(addr["OMCI_OnSync"], [msg])
        if calls["settime"]:
            clk, sec = calls["settime"][0]
            raise Fail("%s: clock_settime(%d, %s UTC): the OLT's fields taken as UTC" % (
                what, clk, time.strftime("%Y-%m-%d %H:%M:%S", time.gmtime(sec))))
        check(calls["pm"] == [(1, 1)], "%s: PM sync requests %s, want [(1, 1)]" % (what, calls["pm"]))
        want = bytes([0, flag]) + bytes(30)
        check(calls["resp"] == [want], "%s: responses %s, want contents %s" % (
            what, [r.hex() for r in calls["resp"]], want.hex()))
    return "clock never set; PM sync requested, response flag 1 (stock's after a set)"


def emu_cstr(m, addr, maxlen=4096):
    """A NUL-terminated string read from the machine's memory."""
    out = bytearray()
    while len(out) < maxlen:
        b = m.u.mem_read(addr + len(out), 1)[0]
        if not b:
            break
        out.append(b)
    return out.decode("latin1")


def test_olt_no_remote_cmd(path, elfmod):
    """onu_remote_dbg_drv_cfg_handler (0x2658) with the OLT setting the ONU
    Remote Debug ME's Command attribute: the stock plugin hands the OLT's
    text to popen, the patched one runs nothing and returns 0.

    MIB_IsInAttrSet says the attribute is present and mib_FindEntry returns
    a zeroed entry; popen returns NULL so stock takes its "popen failed"
    path. The test passes only when popen was never called."""
    popen_calls = []
    entry = {}

    def find_entry(m):          # mib_FindEntry(table, id, &entry): write one, 1
        entry.setdefault("e", m.alloc(64))
        m.wr32(m.r("a2"), entry["e"])
        return 1

    def strcmp(m):
        a, b = emu_cstr(m, m.r("a0")), emu_cstr(m, m.r("a1"))
        return 0 if a == b else (1 if a > b else -1)

    def popen(m):
        popen_calls.append(emu_cstr(m, m.r("a0")))
        return 0                # NULL

    imports = {"MIB_IsInAttrSet": lambda m: 1, "mib_FindEntry": find_entry,
               "strcmp": strcmp, "popen": popen,
               "printf": lambda m: 0, "putchar": lambda m: 0}
    m, addr = load_so(path, elfmod, imports)
    cmd = "id; echo marker"        # anything but the "help" guard
    attr = m.alloc(64, b"\0\0\0" + cmd.encode() + b"\0")        # command at +3
    m.call(addr["onu_remote_dbg_drv_cfg_handler"], [0, attr, 0, 0])
    check(not popen_calls, "the OLT's Command reached popen: %r" % popen_calls)
    return "no popen; the OLT's Command %r is not run" % cmd


def test_olt_no_hsq_flashset(path, elfmod):
    """HSQDefDrvCfg (0x256c) with the OLT setting the vendor id (attribute
    5) and the GPON serial (attribute 6): the stock plugin builds
    "flash set <key> <value>" from the OLT's text and runs it with system;
    the patched one runs no flash set, while the identity read path
    popen("flash get ...") still runs.

    strchr returns NULL so attribute 6 stops after its flash-get read (its
    parse and writes are proven dead by the .proof, not exercised here)."""
    system_calls, popen_calls = [], []

    def memset(m):
        m.u.mem_write(m.r("a0"), bytes([m.r("a1") & 0xff]) * m.r("a2"))
        return m.r("a0")

    def strncpy(m):
        n = m.r("a2")
        src = bytes(m.u.mem_read(m.r("a1"), n))
        z = src.find(b"\0")
        z = n if z < 0 else z
        m.u.mem_write(m.r("a0"), src[:z] + b"\0" * (n - z))
        return m.r("a0")

    def snprintf(m):
        buf, size, fmt = m.r("a0"), m.r("a1"), emu_cstr(m, m.r("a2"))
        args = [m.r("a3"), m.rd32(m.r("sp") + 16)]      # only %s is used here
        out, ai, i = "", 0, 0
        while i < len(fmt):
            if fmt[i:i + 2] == "%s":
                out += emu_cstr(m, args[ai] if ai < len(args) else 0)
                ai += 1
                i += 2
            else:
                out += fmt[i]
                i += 1
        out = out.encode("latin1")[:max(0, size - 1)]
        m.u.mem_write(buf, out + b"\0")
        return len(out)

    def system(m):
        system_calls.append(emu_cstr(m, m.r("a0")))
        return 0

    def popen(m):
        popen_calls.append(emu_cstr(m, m.r("a0")))
        return m.alloc(64)          # a non-NULL FILE *

    def fgets(m):
        m.u.mem_write(m.r("a0"), b"GPON_SN=OLDSN\n\0")
        return m.r("a0")

    imports = {"MIB_IsInAttrSet": lambda m: 1 if m.r("a1") in (5, 6) else 0,
               "memset": memset, "strncpy": strncpy, "snprintf": snprintf,
               "system": system, "popen": popen, "fgets": fgets,
               "strchr": lambda m: 0, "pclose": lambda m: 0,
               "strlen": lambda m: 0, "strncat": lambda m: 0, "strcat": lambda m: 0,
               "printf": lambda m: 0, "putchar": lambda m: 0}
    m, addr = load_so(path, elfmod, imports)
    vendor = "ACME"
    attr = m.alloc(64, b"\0\0\0\0\0" + vendor.encode() + b"\0")  # bytes 3,4 = 0
    m.call(addr["HSQDefDrvCfg"], [0, attr, 0, 0])
    bad = [c for c in system_calls if "flash set" in c]
    check(not bad, "the OLT's attribute reached a flash-set shell-out: %r" % bad)
    check(any("flash get" in c for c in popen_calls),
          "the flash-get read path did not run: %r" % popen_calls)
    return "no flash set (system calls %r); reads ran (%r)" % (system_calls, popen_calls)


TESTS = {"pf-rg-untag": test_pf_rg_untag, "rate-limiter-pir": test_rate_limiter_pir,
         "ext-vlan-off": test_ext_vlan_off, "libomci-mib": test_libomci_mib,
         "omci-no-settime": test_omci_no_settime,
         "olt-no-remote-cmd": test_olt_no_remote_cmd,
         "olt-no-hsq-flashset": test_olt_no_hsq_flashset}
ROOT = None             # the root the files are in (main)


def main(argv):
    if len(argv) != 2:
        die("usage: patch-emu.py <spec> <root>")
    global ROOT
    ROOT = argv[1]
    pb, pe = load("patch-bin"), load("patch-elf")
    s = pb.spec_read(argv[0])
    name = s.get("emu")
    if name not in TESTS:
        die("%s: emu %s is not a test here (%s)" % (argv[0], name, " ".join(sorted(TESTS))))
    bad = 0
    for k, want in (("out", True), ("in", False)):
        path = os.path.join(argv[1], s[k])
        try:
            what, ok = TESTS[name](path, pe), True
        except Fail as e:
            what, ok = str(e), False
        if ok == want:
            print("patch-emu: %s: %s %s: %s" % (name, s[k], "passes" if ok else "fails, as it must", what))
        else:
            bad = 1
            sys.stderr.write("patch-emu: %s: %s %s: %s\n" % (
                name, s[k], "fails" if want else "passes, so the test does not catch the fault", what))
    sys.exit(bad)


if __name__ == "__main__":
    main(sys.argv[1:])
