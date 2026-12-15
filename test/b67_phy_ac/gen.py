#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0
"""
The tables of b67-next/tables_phy_ac.[ch] and the rows of their chanspecs,
from the BCM4366c0's own firmware (b43-next-traces
bcm43664-rev4/askey-rtv1907, traces/efw-full).

    gen.py CAPTURE.ops

CAPTURE.ops is trace.py's decoding of full.txt.gz. The files are rewritten
between their generated-part markers.

The switch to channel 40 is the reference. The 23 other switches of the
scan and the way back to 36 are aligned to it, and give each of its sites
the value of each channel: a constant, or a field of the channel's row. The
up is aligned to it too: the sites it has give the init's values where they
differ from the switch's, its other blocks are the init's own steps. The
up's calibration is left out (its results are measured).

The capture names the accessor of each access by its PC, in this firmware
build (10.10.122.309): the PHY's read-modify-write, OR and AND. A run of
reads of a register that is polled anywhere is a poll.
"""
import collections
import difflib
import sys

PHY_MOD = ('0022c8f2', '0022c902')
PHY_OR = ('0022c8cc', '0022c8d4')
PHY_AND = ('0022c8b2', '0022c8b8')
GATE = 0x019e

# The chanspec writes of the scan, the way back to 36 included: a switch
# runs from one to the next
SCAN = [0x26519, 0x2da75, 0x34fc2, 0x3c598, 0x43aeb, 0x4b037, 0x525f9,
        0x59b4b, 0x6109a, 0x6861d, 0x6fb33, 0x77042, 0x7e5c6, 0x85adb,
        0x8cfeb, 0x94576, 0x9ba86, 0xa2f9a, 0xaa51e, 0xb1a2d, 0xb8f3d,
        0xc0c89, 0xc8199, 0xcf6a8, 0xd6c38]
# The up, from its chanspec, and the way back, up to its calibration
UP = (0x18426, 0x26519)
RET = (0xd6c38, 0xdd630)
HOME = 0xd024
# The up's calibration, by its first access
CALIBRATION = '00023639'

REPO = None


# ------------------------------------------------------------- statements

def hv(x):
    v = x.split('=')[1]
    return None if v.startswith('?') else int(v, 16)


class St:
    """A statement: kind, address, value(s), first seq, extra"""
    __slots__ = ('k', 'a', 'v', 'seq', 'extra', 'poll')

    def __init__(self, k, a, v=None, seq=None, extra=None):
        self.k, self.a, self.v, self.seq, self.extra = k, a, v, seq, extra
        self.poll = None


def load(ops, lo, hi):
    return [f for f in ops if lo <= int(f[0], 16) < hi]


def table_burst(ops, i, n, gated):
    """A table access from the ID write at i: (statement, next index)"""
    j = i
    tid = hv(ops[j][4])
    j += 1
    toff = None
    if j < n and ops[j][2] == 'PHY.WR' and hv(ops[j][3]) == 0x0e:
        toff = hv(ops[j][4])
        j += 1
    vals, kind, width = [], None, None
    while j < n and ops[j][2] in ('PHY.WR', 'PHY.RD') and \
            hv(ops[j][3]) in (0x0f, 0x10, 0x11):
        a = hv(ops[j][3])
        wr = ops[j][2] == 'PHY.WR'
        if kind and (kind == 'TW') != wr:
            break
        if a == 0x11:
            w, step = 48, 3
        elif a == 0x10 or (not wr and j + 1 < n and
                           ops[j + 1][2] == 'PHY.RD' and
                           hv(ops[j + 1][3]) == 0x10):
            w, step = 32, 2
        else:
            w, step = 16, 1
        if width not in (None, w) or j + step > n:
            break
        cell = [hv(ops[j + q][4]) or 0 for q in range(step)]
        if w == 48:
            vals.append(tuple(cell))
        elif w == 32:
            vals.append(cell[0] << 16 | cell[1] if wr else
                        cell[0] | cell[1] << 16)
        else:
            vals.append(cell[0])
        width, kind = w, 'TW' if wr else 'TR'
        j += step
    if kind is None or toff is None:
        return None, i
    return St(kind + ('' if gated else 'L'), tid, vals, ops[i][0],
              (toff, width)), j


def parse(ops):
    st = []
    i, n = 0, len(ops)
    while i < n:
        f = ops[i]
        seq, pc, c = f[0], f[1], f[2]
        nx = ops[i + 1] if i + 1 < n else None
        if c == 'PHY.RD' and nx and nx[2] == 'PHY.WR' and nx[3] == f[3] and \
           (pc, nx[1]) in (PHY_MOD, PHY_OR, PHY_AND):
            kind = {PHY_MOD: 'PM', PHY_OR: 'PO', PHY_AND: 'PA'}[(pc, nx[1])]
            st.append(St(kind, hv(f[3]), (hv(f[4]), hv(nx[4])), seq))
            i += 2
            continue
        gated = c == 'PHY.RD' and hv(f[3]) == GATE and nx and \
            nx[2] == 'PHY.WR' and hv(nx[3]) == 0x0d
        if gated or (c == 'PHY.WR' and hv(f[3]) == 0x0d):
            t, j = table_burst(ops, i + 1 if gated else i, n, gated)
            if t:
                st.append(t)
                i = j
                continue
        if c == 'RAD.RD' and nx and nx[2] == 'RAD.WR' and nx[3] == f[3]:
            st.append(St('RM', hv(f[3]), (hv(f[4]), hv(nx[4])), seq))
            i += 2
            continue
        if c in ('PHY.WR', 'PHY.RD', 'RAD.WR', 'RAD.RD'):
            st.append(St(c[0] + c[4], hv(f[3]), hv(f[4]), seq))
        elif c.startswith('REG'):
            st.append(St('M' + c[4], int(f[3][4:], 16), hv(f[5]), seq,
                         int(f[4][2:])))
        elif c.startswith('OBJ'):
            st.append(St('O' + c[4], int(f[4][2:], 16), hv(f[6]), seq,
                         (int(f[3][4:]), int(f[5][2:]))))
        i += 1
    return st


def fold_locks(st):
    """The gate's bit 1: held (after its read) and released"""
    out = []
    for s in st:
        if s.k == 'PM' and s.a == GATE:
            r, w = s.v
            if not r & 2 and w & 2:
                if out and out[-1].k == 'PR' and out[-1].a == GATE:
                    out.pop()
                    out.append(St('LOCK', GATE, None, s.seq))
                else:
                    out.append(St('LOCK1', GATE, None, s.seq))
                continue
            if r & 2 and not w & 2:
                out.append(St('UNLOCK', GATE, None, s.seq))
                continue
        out.append(s)
    return out


def fold_cells(st):
    """One-cell bursts at the next offsets of a table: cells"""
    out = []
    for s in st:
        if s.k in ('TW', 'TWL') and len(s.v) == 1 and s.extra[1] != 48 and \
           out:
            p = out[-1]
            if p.k in (s.k, s.k + 'C') and p.a == s.a and \
               p.extra[1] == s.extra[1] and \
               p.extra[0] + len(p.v) == s.extra[0] and \
               (p.k.endswith('C') or len(p.v) == 1):
                if not p.k.endswith('C'):
                    p.k += 'C'
                p.v = p.v + s.v
                continue
        out.append(s)
    return out


def fold_polls(st):
    """Runs of reads of a register polled somewhere: a poll, then the read
    of the value reached once more where the run has it twice"""
    def run_end(i):
        j = i
        while j + 1 < len(st) and st[j + 1].k == st[i].k and \
                st[j + 1].a == st[i].a and st[j + 1].extra == st[i].extra:
            j += 1
        return j
    polled = set()
    i = 0
    while i < len(st):
        j = run_end(i)
        if st[i].k in ('PR', 'RR', 'MR') and \
           len(set(x.v for x in st[i:j + 1])) > 1:
            polled.add((st[i].k, st[i].a))
        i = j + 1
    out = []
    i = 0
    while i < len(st):
        s = st[i]
        if s.k not in ('PR', 'RR', 'MR') or (s.k, s.a) not in polled:
            out.append(s)
            i += 1
            continue
        j = run_end(i)
        vals = [x.v for x in st[i:j + 1]]
        n = len(vals)
        again = n > 1 and vals[-1] == vals[-2]
        if again:
            n -= 1
        p = St(s.k, s.a, vals[n - 1], s.seq, s.extra)
        p.poll = (vals[0], vals[n - 1], n)
        out.append(p)
        if again:
            out.append(St(s.k, s.a, vals[-1], st[j].seq, s.extra))
        i = j + 1
    return out


def stmts(ops, lo, hi):
    return fold_cells(fold_polls(fold_locks(parse(load(ops, lo, hi)))))


# ------------------------------------------------------------------- sites

def key(s):
    return (s.k, s.a)


def alignment(ref, st):
    sm = difflib.SequenceMatcher(None, [key(s) for s in ref],
                                 [key(s) for s in st], autojunk=False)
    return sm.get_opcodes()


def written(s):
    if s.k in ('PM', 'RM', 'PO', 'PA'):
        return s.v[1]
    if s.k[0] == 'T' and s.k[1] == 'W':
        return tuple(s.v)
    if s.k in ('PW', 'RW', 'OW', 'MW'):
        return s.v
    return None


def poll_bit(first, last):
    bits = last & ~first or first & ~last
    return bits & -bits


class Site:
    """A statement of the reference, and the same one in each capture:
    obs[chanspec], obs['up'], obs['ret']"""
    def __init__(self, s):
        self.s = s
        self.obs = {}
        self.mask = None
        self.poll = None

    def finish(self):
        """The bits a read-modify-write changes anywhere; a poll's bit"""
        polls = [x.poll for x in self.obs.values() if x.poll]
        if polls and self.s.k in ('PR', 'RR', 'MR'):
            m = 0
            for first, last, _ in polls:
                m |= poll_bit(first, last)
            vals = set(last & m for _, last, _ in polls)
            if m and len(vals) == 1:
                self.poll = (m, vals.pop())
        m = 0
        for x in self.obs.values():
            if self.s.k in ('PM', 'RM'):
                m |= x.v[0] ^ x.v[1]
            elif self.s.k == 'PO':
                m |= x.v[1] & ~x.v[0]
            elif self.s.k == 'PA':
                m |= x.v[0] & ~x.v[1]
        self.mask = m

    def val(self, label):
        x = self.obs.get(label)
        if x is None:
            return None
        if self.s.k in ('PM', 'RM'):
            return x.v[1] & self.mask
        if self.s.k in ('PO', 'PA'):
            return self.mask
        return written(x)

    def reads(self, labels):
        return [self.obs[x].v for x in labels if x in self.obs]


def build(ops):
    """The reference's sites, the init's own blocks before each, the sites
    the init does not have"""
    scans = []
    for i in range(len(SCAN) - 1):
        st = stmts(ops, SCAN[i], SCAN[i + 1])
        scans.append((st[0].v, st))
    ref = scans[0][1]
    sites = [Site(s) for s in ref]
    others = [(cs, st) for cs, st in scans] + \
        [('ret', stmts(ops, *RET))]
    for label, st in others:
        for t, i1, i2, j1, _ in alignment(ref, st):
            if t == 'equal':
                for q in range(i2 - i1):
                    sites[i1 + q].obs[label] = st[j1 + q]
    up = stmts(ops, *UP)
    blocks = collections.defaultdict(list)
    sw_only = set()
    for t, i1, i2, j1, j2 in alignment(ref, up):
        if t == 'equal':
            for q in range(i2 - i1):
                sites[i1 + q].obs['up'] = up[j1 + q]
            continue
        if j2 > j1:
            blocks[i1].append(up[j1:j2])
        sw_only.update(range(i1, i2))
    for si in sites:
        si.finish()
    # What fewer than half of the switches have came in between (the MAC's
    # interrupts, a frame received)
    half = len(scans) // 2
    keep = [i for i, si in enumerate(sites)
            if sum(1 for k in si.obs if k not in ('up', 'ret')) > half]
    remap = {old: new for new, old in enumerate(keep)}
    after = {}
    nxt = len(keep)
    for i in range(len(sites), -1, -1):
        if i in remap:
            nxt = remap[i]
        after[i] = nxt
    moved = collections.defaultdict(list)
    for i, b in blocks.items():
        moved[after[i]].extend(b)
    sw_only = set(remap[i] for i in sw_only if i in remap)
    sites = [sites[i] for i in keep]
    # Up to the MAC's enable: what follows is the MAC's, and the visit's
    end = next(i for i, si in enumerate(sites)
               if i > 1000 and si.s.k == 'MW' and si.s.a == 0x120 and
               si.obs[scans[0][0]].v & 1)
    return ([cs for cs, _ in scans], sites[:end],
            {i: b for i, b in moved.items() if i < end},
            set(i for i in sw_only if i < end))


# --------------------------------------------------------------- rendering

def core_unit(k, a):
    """(base, unit, 'core' or 'pll') of a per-core address, or None"""
    if k[0] == 'P':
        if a & 0x4000:
            return None
        for lo in (0x0600, 0x1600):
            if lo <= a < lo + 0x800:
                u = (a - lo) // 0x200
                return (a - u * 0x200, u, 'core')
        return None
    if k[0] == 'R':
        if a < 0x800:
            return (a & 0x1ff, a >> 9, 'core')
        if a < 0xc00:
            return (0x800 | (a & 0x1ff), (a - 0x800) >> 9, 'pll')
    return None


class Line:
    """A statement as C: a template with {A} for its address and {U} for
    its core"""
    def __init__(self, tmpl, k=None, a=None):
        self.tmpl, self.k, self.a = tmpl, k, a

    def addr(self, a):
        return f"0x{a:03x}" if self.k[0] in 'RM' else f"0x{a:04x}"

    def text(self, cv=None):
        if self.a is None:
            return self.tmpl
        if cv is None:
            u = core_unit(self.k, self.a)
            t = self.tmpl.replace('{U}', str(u[1]) if u else '0')
            return t.replace('{A}', self.addr(self.a))
        base = core_unit(self.k, self.a)[0]
        t = self.tmpl.replace('{U}', f"{cv} / B67_PHY_AC_CORE_STRIDE")
        return t.replace('{A}', f"{self.addr(base)} + {cv}")


def render(s, v):
    """s as a Line; v: the value's C, or (mask[, value's C])"""
    k, a = s.k, s.a
    if k == 'PW':
        return Line(f"b67_phy_write(wl, {{A}}, {v});", k, a)
    if k == 'PR':
        return Line("b67_phy_read(wl, {A});", k, a)
    if k in ('PM', 'RM'):
        fn = 'b67_phy' if k == 'PM' else 'b67_radio'
        if not v[0]:
            return Line(f"{fn}_ac_rewrite(wl, {{A}});", k, a)
        return Line(f"{fn}_rmw(wl, {{A}}, 0x{v[0]:04x}, {v[1]});", k, a)
    if k == 'PO':
        return Line(f"b67_phy_set(wl, {{A}}, 0x{v[0]:04x});", k, a)
    if k == 'PA':
        return Line(f"b67_phy_clear(wl, {{A}}, 0x{v[0]:04x});", k, a)
    if k == 'RW':
        return Line(f"b67_radio_write(wl, {{A}}, {v});", k, a)
    if k == 'RR':
        return Line("b67_radio_read(wl, {A});", k, a)
    if k in ('OW', 'OR'):
        sel, w = s.extra
        mem = 'B67_SHM_SHARED' if sel == 1 else str(sel)
        off = a if sel == 1 else a // 4
        if k == 'OW':
            return Line(f"b67_shm_write{w * 8}(wl, {mem}, 0x{off:04x}, {v});")
        return Line(f"b67_shm_read{w * 8}(wl, {mem}, 0x{off:04x});")
    if k == 'MW':
        return Line(f"b67_write{s.extra * 8}(wl, 0x{a:03x}, {v});")
    if k == 'MR':
        return Line(f"b67_read{s.extra * 8}(wl, 0x{a:03x});")
    if k == 'LOCK':
        return Line("b67_phy_ac_tbl_lock(wl);")
    if k == 'LOCK1':
        return Line("b67_phy_set(wl, B67_PHY_AC_TBL_GATE, "
                    "B67_PHY_AC_TBL_GATE_LOCK);")
    if k == 'UNLOCK':
        return Line("b67_phy_ac_tbl_unlock(wl);")
    off, width = s.extra
    lk = '_locked' if 'L' in k[1:] else ''
    n = len(s.v)
    if k[1] == 'R':
        return Line(f"b67_actab_peek{lk}(wl, 0x{a:02x}, 0x{off:03x}, "
                    f"{width}, {n});")
    if k.endswith('C'):
        return Line(f"b67_actab_write_cells{lk}(wl, 0x{a:02x}, 0x{off:03x}, "
                    f"{width}, {n}, {v});")
    if n == 1 and width != 48:
        return Line(f"b67_actab_write{lk}(wl, 0x{a:02x}, 0x{off:03x}, "
                    f"{width}, {v});")
    return Line(f"b67_actab_write_bulk{lk}(wl, 0x{a:02x}, 0x{off:03x}, "
                f"{width}, {n}, {v});")


def poll_line(k, a, m, v):
    if k == 'MR':
        return Line(f"b67_ac_poll_mmio(wl, 0x{a:03x}, 0x{m:04x}, 0x{v:04x});")
    fn = 'b67_phy_ac_poll' if k == 'PR' else 'b67_radio_ac_poll'
    return Line(f"{fn}(wl, {{A}}, 0x{m:04x}, 0x{v:04x});", k, a)


def fold(lines, maxbody=80):
    """The loops over the cores (or the PLLs) of identical lines"""
    def unit(l):
        return core_unit(l.k, l.a) if l.a is not None and l.k else None
    out = []
    i, n = 0, len(lines)
    while i < n:
        best = None
        for units, kind in ((4, 'core'), (2, 'pll')):
            for L in range(1, maxbody + 1):
                if i + L * units > n:
                    break
                ok = True
                for q in range(L):
                    c0 = unit(lines[i + q])
                    if not c0 or c0[1] or c0[2] != kind:
                        ok = False
                        break
                    for k in range(1, units):
                        o = lines[i + k * L + q]
                        ck = unit(o)
                        if not ck or ck[0] != c0[0] or ck[1] != k or \
                           ck[2] != kind or o.tmpl != lines[i + q].tmpl:
                            ok = False
                            break
                    if not ok:
                        break
                if ok and (not best or L * units > best[0] * best[1]):
                    best = (L, units, kind)
            if best:
                break
        if best:
            L, units, kind = best
            out.append(('loop', kind, lines[i:i + L]))
            i += L * units
        else:
            out.append(('line', lines[i]))
            i += 1
    return out


LISTS = (
    ('b67_radio_write(wl, {A}, 0x', 'b67_radio_ac_write_list', 'pair'),
    ('b67_phy_write(wl, {A}, 0x', 'b67_phy_ac_write_list', 'pair'),
    ('b67_phy_ac_rewrite(wl, {A});', 'b67_phy_ac_rewrite_list', 'reg'),
    ('b67_radio_ac_rewrite(wl, {A});', 'b67_radio_ac_rewrite_list', 'reg'),
)
MIN_LIST = 5


def list_family(line):
    for prefix, fn, kind in LISTS:
        if line.tmpl.startswith(prefix):
            return fn, kind
    return None


class Body:
    """A step's body: its lines, the loops, the lists of literal writes and
    of rewrites as arrays"""
    def __init__(self):
        self.decls = []

    def run(self, lines, cv, indent):
        fn, kind = list_family(lines[0])
        name = f"list{len(self.decls) + 1}"
        addrs = [l.a if cv is None else core_unit(l.k, l.a)[0]
                 for l in lines]
        if kind == 'pair':
            vals = [l.tmpl.rsplit(', ', 1)[-1].rstrip(');') for l in lines]
            items = [f"{{ {lines[0].addr(a)}, {v} }}"
                     for a, v in zip(addrs, vals)]
        else:
            items = [lines[0].addr(a) for a in addrs]
        self.decls.append((kind, name, items))
        return f"{indent}{fn}(wl, {cv or 0}, {name}, ARRAY_SIZE({name}));"

    def seq(self, lines, cv, indent):
        out = []
        i = 0
        while i < len(lines):
            fam = list_family(lines[i])
            j = i
            while fam and j < len(lines) and list_family(lines[j]) == fam \
                    and (cv is not None or lines[j].a is not None):
                j += 1
            if fam and j - i >= MIN_LIST:
                out.append(self.run(lines[i:j], cv, indent))
                i = j
            else:
                out.append(indent + lines[i].text(cv))
                i += 1
        return out

    def emit(self, lines):
        out = []
        uses_co = False
        items = fold(lines)
        k = 0
        while k < len(items):
            if items[k][0] == 'loop':
                uses_co = True
                out.append(f"\tfor_each_{items[k][1]}(co) {{")
                out.extend(self.seq(items[k][2], 'co', '\t\t'))
                out.append("\t}")
                k += 1
                continue
            j = k
            while j < len(items) and items[j][0] == 'line':
                j += 1
            out.extend(self.seq([x[1] for x in items[k:j]], None, '\t'))
            k = j
        decl = []
        for kind, name, its in self.decls:
            decl.append(f"\tstatic const u16 {name}[]{'[2]' if kind == 'pair' else ''} = {{")
            row, width = [], 0
            for it in its:
                piece = it + ','
                if row and width + len(piece) + 1 > 64:
                    decl.append('\t\t' + ' '.join(row))
                    row, width = [], 0
                row.append(piece)
                width += len(piece) + 1
            if row:
                decl.append('\t\t' + ' '.join(row))
            decl.append("\t};")
        if uses_co:
            decl.append("\tu16 co;")
        return decl, out


# ----------------------------------------------------------------- program

class Prog:
    def __init__(self, scans, sites, blocks, sw_only):
        self.scans = scans
        self.sites = sites
        self.idx = {id(si): i for i, si in enumerate(sites)}
        self.blocks = blocks
        self.sw_only = sw_only
        self.chans = sorted(scans + [HOME], key=lambda cs: cs & 0xff)
        self.fields = {}
        self.field_order = []
        self.arrays = {}
        self.array_order = []
        self.names = collections.Counter()
        self.derive()

    def name(self, base):
        self.names[base] += 1
        n = self.names[base]
        return base if n == 1 else f"{base}_{n}"

    def vector(self, si):
        """The site's value of each row, 36's from the way back; or None"""
        vals = []
        for cs in self.chans:
            v = si.val('ret' if cs == HOME else cs)
            if v is None and cs == HOME:
                v = si.val('up')
            if v is None:
                return None
            vals.append(v)
        return vals

    def field(self, si, vec):
        key = (si.s.k[0], tuple(vec))
        if key not in self.fields:
            s = si.s
            if s.k[0] == 'T':
                base = f"tab_{s.a:02x}_{s.extra[0]:03x}"
            elif s.k[0] == 'P':
                base = f"phy_{s.a & 0x3fff:04x}"
            elif s.k[0] == 'R':
                base = f"radio_{s.a:03x}"
            elif s.k[0] == 'O':
                base = f"shm_{s.a:04x}"
            else:
                base = f"mmio_{s.a:03x}"
            self.fields[key] = (self.name(base), s)
            self.field_order.append(key)
        return self.fields[key][0]

    def array(self, tid, off, width, vals):
        key = (width, tuple(vals))
        if key not in self.arrays:
            self.arrays[key] = self.name(f"b67_actab_{tid:02x}_{off:03x}")
            self.array_order.append(key)
        return self.arrays[key]

    def lit(self, s, v):
        if s.k[0] == 'T':
            if len(v) == 1 and s.extra[1] != 48:
                return f"0x{v[0]:x}"
            return self.array(s.a, s.extra[0], s.extra[1], v)
        if (s.k == 'MW' and s.extra == 4) or \
           (s.k == 'OW' and s.extra[1] == 4):
            return f"0x{v:08x}"
        return f"0x{v:04x}"

    def value(self, si):
        """A literal, or the row's field; with the init's own, a choice"""
        s = si.s
        vec = self.vector(si)
        upv = si.val('up')
        if vec is None:
            ref = next(k for k in si.obs if k not in ('up', 'ret'))
            return self.lit(s, si.val(ref))
        if s.k == 'OW' and s.a == 0x00a0:
            return "t->c->chanspec"
        if len(set(vec)) == 1:
            e, home = self.lit(s, vec[0]), vec[0]
        else:
            e = f"t->c->{self.field(si, vec)}"
            home = vec[self.chans.index(HOME)]
        if upv is not None and upv != home:
            return f"b67_phy_ac_sel(t, {self.lit(s, upv)}, {e})"
        return e

    def derive(self):
        """The writes of a value read before: three reads of the PLL's
        radio 0x94d into the shared memory, and each core's TX power loop
        index from its estimate"""
        self.saves, self.derived = {}, {}
        n94d = 0
        est = set()
        for i, si in enumerate(self.sites):
            s = si.s
            varies = s.k in ('PR', 'RR') and \
                len(set(si.reads(self.scans))) > 1
            if s.k == 'RR' and s.a == 0x94d and not si.poll and varies and \
               n94d < 3:
                self.saves[i] = f"t->radio_94d[{n94d}] = "
                n94d += 1
            elif s.k == 'OW' and s.a in (0x0c44, 0x0c4c, 0x0c54, 0x0c5c) \
                    and n94d == 3:
                k = {0x0c44: 0, 0x0c4c: 1, 0x0c54: 2, 0x0c5c: 2}[s.a]
                self.derived[i] = f"0x1000 | t->radio_94d[{k}]"
            elif s.k == 'PR' and s.a in (0x0640, 0x0840, 0x0a40, 0x0c40) \
                    and varies:
                self.saves[i] = "t->tpc_est[{U}] = "
                est.add(s.a)
            elif s.k == 'PM' and s.a in (0x0644, 0x0844, 0x0a44, 0x0c44) \
                    and s.a - 4 in est:
                self.derived[i] = "b67_phy_ac_tpc_start(t, {U})"
                si.mask = 0x107f

    def site_line(self, si):
        s = si.s
        i = self.idx[id(si)]
        if i in self.saves:
            fn = 'b67_phy_read' if s.k == 'PR' else 'b67_radio_read'
            return Line(f"{self.saves[i]}{fn}(wl, {{A}});", s.k, s.a)
        if i in self.derived:
            if s.k == 'OW':
                return Line(f"b67_shm_write16(wl, B67_SHM_SHARED, "
                            f"0x{s.a:04x}, {self.derived[i]});")
            return Line(f"b67_phy_rmw(wl, {{A}}, 0x{si.mask:04x}, "
                        f"{self.derived[i]});", s.k, s.a)
        if si.poll:
            return poll_line(s.k, s.a, *si.poll)
        if s.k[0] == 'T' and s.k[1] == 'R':
            return self.peek_line(si)
        if s.k in ('PM', 'RM'):
            return render(s, (si.mask, si.mask and self.value(si)))
        if s.k in ('PO', 'PA'):
            m = si.mask or (s.v[1] if s.k == 'PO' else ~s.v[1] & 0xffff)
            return render(s, (m,))
        if written(s) is not None:
            return render(s, self.value(si))
        return render(s, None)

    def peek_line(self, si):
        """A table read, at an offset of the channel's where they differ"""
        s = si.s
        offs = []
        for cs in self.chans:
            x = si.obs.get('ret' if cs == HOME else cs) or si.obs.get('up')
            if x is None:
                return render(s, None)
            offs.append(x.extra[0])
        if len(set(offs)) == 1:
            return render(s, None)
        key = ('peek', tuple(offs))
        if key not in self.fields:
            self.fields[key] = (self.name(f"peek_{s.a:02x}"), s)
            self.field_order.append(key)
        lk = '_locked' if 'L' in s.k[1:] else ''
        return Line(f"b67_actab_peek{lk}(wl, 0x{s.a:02x}, "
                    f"t->c->{self.fields[key][0]}, {s.extra[1]}, "
                    f"{len(s.v)});")

    def init_line(self, s):
        if s.poll and s.poll[0] != s.poll[1]:
            first, last, _ = s.poll
            m = poll_bit(first, last)
            return poll_line(s.k, s.a, m, last & m)
        if s.k in ('PM', 'RM'):
            m = s.v[0] ^ s.v[1]
            return render(s, (m, f"0x{s.v[1] & m:04x}"))
        if s.k == 'PO':
            return render(s, (s.v[1] & ~s.v[0] or s.v[1],))
        if s.k == 'PA':
            return render(s, (s.v[0] & ~s.v[1] or ~s.v[1] & 0xffff,))
        if written(s) is not None:
            return render(s, self.lit(s, written(s) if s.k[0] != 'T'
                                      else s.v))
        return render(s, None)

    def chunks(self, soft=140):
        """The steps: (kind, lines), kind 'common', 'sw' or 'init'"""
        out = []
        cur, kind, depth = [], None, 0

        def flush():
            if cur:
                out.append((kind, list(cur)))
            cur.clear()
        for i in range(len(self.sites) + 1):
            for blk in self.blocks.get(i, []):
                if blk[0].seq == CALIBRATION:
                    continue
                flush()
                out.append(('init', [self.init_line(s) for s in blk]))
                kind = None
            if i == len(self.sites):
                break
            k = 'sw' if i in self.sw_only else 'common'
            if k != kind or (len(cur) >= soft and depth == 0):
                flush()
                kind = k
            si = self.sites[i]
            cur.append(self.site_line(si))
            if si.s.k in ('LOCK', 'LOCK1'):
                depth += 1
            elif si.s.k == 'UNLOCK':
                depth -= 1
        flush()
        return out

    # ------------------------------------------------------------- output

    def steps(self):
        funcs, calls = [], []
        count = collections.Counter()
        for kind, lines in self.chunks():
            count[kind] += 1
            tag = {'common': 's', 'sw': 'w', 'init': 'i'}[kind]
            name = f"b67_phy_ac_{tag}{count[kind]:02d}"
            decl, body = Body().emit(lines)
            args = "struct b67_wl *wl" if kind == 'init' else \
                "struct b67_wl *wl, struct b67_phy_ac_tune *t"
            funcs.append('\n'.join([f"static void {name}({args})", "{"] +
                                   decl + ([""] if decl else []) + body +
                                   ["}"]))
            if kind == 'init':
                calls.append(f"\tif (!t->sw)\n\t\t{name}(wl);")
            elif kind == 'sw':
                calls.append(f"\tif (t->sw)\n\t\t{name}(wl, t);")
            else:
                calls.append(f"\t{name}(wl, t);")
        tune = ["/* The steps of an init (!t->sw) or a switch, in turn */",
                "static int b67_phy_ac_run_phases(struct b67_wl *wl, "
                "struct b67_phy_ac_tune *t)",
                "{", "\tunsigned int timeouts = wl->ac.timeouts;", ""] + \
            calls + ["", "\treturn wl->ac.timeouts == timeouts ? 0 : "
                     "-ETIMEDOUT;", "}"]
        return '\n\n'.join(funcs) + '\n\n' + '\n'.join(tune) + '\n'

    def rows(self):
        st = ["struct b67_phy_ac_chan {", "\tu16 chanspec;"]
        for key in self.field_order:
            name, s = self.fields[key]
            if key[0] == 'peek':
                st.append(f"\tu16 {name};")
            elif s.k[0] == 'T':
                ty = 'u32' if s.extra[1] == 32 else 'u16'
                single = len(s.v) == 1 and s.extra[1] != 48
                st.append(f"\t{ty} {name};" if single else
                          f"\tconst {ty} *{name};")
            elif (s.k == 'OW' and s.extra[1] == 4) or \
                    (s.k == 'MW' and s.extra == 4):
                st.append(f"\tu32 {name};")
            else:
                st.append(f"\tu16 {name};")
        st.append("};")
        rows = ["const struct b67_phy_ac_chan b67_phy_ac_chans[] = {"]
        for ci, cs in enumerate(self.chans):
            rows += ["\t{", f"\t\t.chanspec = 0x{cs:04x},"]
            for key in self.field_order:
                name, s = self.fields[key]
                v = key[1][ci]
                lit = f"0x{v:03x}" if key[0] == 'peek' else self.lit(s, v)
                rows.append(f"\t\t.{name} = {lit},")
            rows.append("\t},")
        rows.append("};")
        return st, rows

    def tables(self):
        st, rows = self.rows()
        out_c, out_h = [], []
        for key in self.array_order:
            width, vals = key
            flat = [x for v in vals for x in (v if isinstance(v, tuple)
                                              else (v,))]
            ty = 'u32' if width == 32 else 'u16'
            fmt, per = ('0x%08x', 4) if ty == 'u32' else ('0x%04x', 8)
            name = self.arrays[key]
            out_c.append(f"const {ty} {name}[{len(flat)}] = {{")
            for i in range(0, len(flat), per):
                out_c.append('\t' + ', '.join(fmt % x for x in
                                              flat[i:i + per]) + ',')
            out_c += ["};", ""]
            out_h.append(f"extern const {ty} {name}[{len(flat)}];")
        return ('\n'.join(out_c + rows) + '\n',
                '\n'.join(st + [""] + out_h) + '\n')


# ------------------------------------------------------------------ files

BEGIN = '/* gen.py: begin */\n'
END = '/* gen.py: end */\n'


def splice(path, text):
    src = open(path).read()
    a = src.index(BEGIN) + len(BEGIN)
    b = src.index(END)
    open(path, 'w').write(src[:a] + text + src[b:])


def main():
    if len(sys.argv) != 3:
        sys.exit(__doc__ + '\nusage: gen.py CAPTURE.ops REPO')
    ops = [line.split() for line in open(sys.argv[1])
           if not line.startswith('MARK')]
    repo = sys.argv[2]
    p = Prog(*build(ops))
    # The steps are no longer written: phy_ac.c is written by hand. Their
    # model is what names the tables and the row's fields.
    p.steps()
    tab_c, tab_h = p.tables()
    splice(f'{repo}/b67-next/tables_phy_ac.c', tab_c)
    splice(f'{repo}/b67-next/tables_phy_ac.h', tab_h)


if __name__ == '__main__':
    main()
