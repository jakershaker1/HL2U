#!/usr/bin/env python3
"""Check Latte (R700) ALU instruction groups for read-port conflicts.

Real Wii U hardware reads an ALU instruction group's operands through a small
number of read ports, and the program says which cycle each operand is read in
(the per-instruction BANK_SWIZZLE). latte-assembler encodes whatever the source
says - BANK_SWIZZLE defaults to VEC_012 / SCL_210 - and validates nothing.
Cemu's shader recompiler ignores read ports entirely, so a program that breaks
these rules renders correctly in Cemu and reads wrong operands on a console.

The rules are Mesa's r600 back end (src/gallium/drivers/r600/r600_asm.c,
check_and_set_bank_swizzle / check_vector / check_scalar / reserve_cfile /
reserve_gpr) for the R700 family:

  - GPR reads: one register per (cycle, channel) read port per group. A vector
    slot with swizzle VEC_abc reads src0 in cycle a, src1 in b, src2 in c; the
    trans slot with SCL_abc likewise. Reading the same register again on the
    same port is free.
  - Constant-file (C#) reads: two ports per group on R700, each one address
    and one channel pair (xy or zw).
  - The trans slot may reference at most two constants (cfile, literal or
    inline), and its GPR operands may not be read in a cycle below that count.

It also enforces the slot rule (fix_units): the hardware puts each vector
instruction in the ALU slot its DST_CHAN names, so "x: DOT4 R13.y" is a Y
instruction and its masked "y: DOT4 ____" neighbour lands in the trans unit.

With --fix the tool searches every combination of bank swizzles for each
offending group and writes the first legal one into the source as a
BANK_SWIZZLE property; a group no swizzle can fix is reported (it has to be
split by hand).

Usage: latte_readport_check.py [--fix] file.vsh|file.psh ...
"""

import itertools
import re
import sys

VEC = {"VEC_012": (0, 1, 2), "VEC_021": (0, 2, 1), "VEC_120": (1, 2, 0),
       "VEC_102": (1, 0, 2), "VEC_201": (2, 0, 1), "VEC_210": (2, 1, 0)}
SCL = {"SCL_210": (2, 1, 0), "SCL_122": (1, 2, 2), "SCL_212": (2, 1, 2),
       "SCL_221": (2, 2, 1)}
CHAN = {"x": 0, "y": 1, "z": 2, "w": 3}

GROUP_RE = re.compile(r"^(\s*)(\d+)(\s+)([xyzwt]):\s*(.*)$")
SLOT_RE = re.compile(r"^(\s+)([xyzwt]):\s*(.*)$")
CLAUSE_RE = re.compile(r"^\s*\d+\s+[A-Z_]+")


def split_operands(text):
    """Split 'OP DST, a, b, c PROPS' into (op, [dst, srcs...], props)."""
    text = text.split(";")[0].strip()
    m = re.match(r"(\S+)\s+(.*)$", text)
    if not m:
        return text, [], ""
    op, rest = m.group(1), m.group(2)
    parts, depth, cur = [], 0, ""
    for ch in rest:
        if ch == "(":
            depth += 1
        elif ch == ")":
            depth -= 1
        if ch == "," and depth == 0:
            parts.append(cur.strip())
            cur = ""
        else:
            cur += ch
    cur = cur.strip()
    # The last operand may carry properties after it.
    props = ""
    pm = re.match(r"(\S+(?:\s*\([^)]*\))?)\s*(.*)$", cur)
    if pm and parts:
        cur, props = pm.group(1), pm.group(2)
    parts.append(cur)
    return op, parts, props


def parse_src(s):
    s = s.strip().lstrip("-").strip("|").strip()
    m = re.match(r"R(\d+)(?:\[AL\])?\.([xyzw])", s)
    if m:
        return ("gpr", int(m.group(1)), CHAN[m.group(2)])
    m = re.match(r"C(\d+)(\[AR\.[xyzw]\])?\.([xyzw])", s)
    if m:
        return ("cfile", int(m.group(1)) + (1000 if m.group(2) else 0),
                CHAN[m.group(3)])
    if s.startswith("KC"):
        return ("kcache", 0, 0)
    if s.startswith("PV") or s.startswith("PS"):
        return ("pv", 0, 0)
    return ("const", 0, 0)  # literal or inline constant


class Slot:
    def __init__(self, unit, text, lineno):
        self.unit, self.lineno = unit, lineno
        self.op, ops, self.props = split_operands(text)
        self.srcs = [parse_src(o) for o in ops[1:]]
        sw = re.search(r"\b(VEC_\d{3}|SCL_\d{3})\b", self.props)
        self.swizzle = sw.group(1) if sw else None


def check_group(slots, choice):
    gpr = {}
    cfile = []

    def reserve_gpr(sel, chan, cycle):
        key = (cycle, chan)
        if key in gpr and gpr[key] != sel:
            return False
        gpr[key] = sel
        return True

    def reserve_cfile(sel, chan):
        key = (sel, chan // 2)
        if key in cfile:
            return True
        if len(cfile) >= 2:
            return False
        cfile.append(key)
        return True

    for slot, sw in zip(slots, choice):
        if slot.unit != "t":
            cyc = VEC[sw]
            for i, (kind, sel, ch) in enumerate(slot.srcs):
                if kind == "gpr":
                    if i == 1 and slot.srcs[0] == (kind, sel, ch):
                        continue
                    if not reserve_gpr(sel, ch, cyc[i]):
                        return False
                elif kind == "cfile":
                    if not reserve_cfile(sel, ch):
                        return False
        else:
            cyc = SCL[sw]
            const_count = 0
            for kind, sel, ch in slot.srcs:
                if kind in ("cfile", "const"):
                    if const_count >= 2:
                        return False
                    const_count += 1
                if kind == "cfile" and not reserve_cfile(sel, ch):
                    return False
            for i, (kind, sel, ch) in enumerate(slot.srcs):
                if kind == "gpr":
                    if cyc[i] < const_count:
                        return False
                    if not reserve_gpr(sel, ch, cyc[i]):
                        return False
                if const_count and kind == "pv" and cyc[i] < const_count:
                    return False
    return True


def default_choice(slots):
    return [s.swizzle or ("SCL_210" if s.unit == "t" else "VEC_012")
            for s in slots]


def solve(slots):
    options = [list(SCL) if s.unit == "t" else list(VEC) for s in slots]
    for choice in itertools.product(*options):
        if check_group(slots, choice):
            return choice
    return None


def groups_of(lines):
    cur = None
    for i, line in enumerate(lines):
        m = GROUP_RE.match(line)
        if m:
            if cur:
                yield cur
            cur = [Slot(m.group(4), m.group(5), i)]
            continue
        m = SLOT_RE.match(line)
        if m and cur is not None:
            cur.append(Slot(m.group(2), m.group(3), i))
            continue
        if cur:
            yield cur
        cur = None
    if cur:
        yield cur


NO_SPLIT = ("DOT4", "CUBE", "MAX4", "MOVA", "KILL", "PRED", "SET")


def splittable(slots, texts):
    """A group may be split when no slot reads what another slot writes, and
    no slot is a reduction or flow instruction that needs its group."""
    writes = {}
    for slot, text in zip(slots, texts):
        if slot.op.startswith(NO_SPLIT):
            return False
        _, ops, _ = split_operands(text)
        m = re.match(r"R(\d+)\.([xyzw])", ops[0]) if ops else None
        if m:
            writes[(int(m.group(1)), CHAN[m.group(2)])] = slot
    for slot in slots:
        for kind, sel, ch in slot.srcs:
            if kind == "gpr" and (sel, ch) in writes and writes[(sel, ch)] is not slot:
                return False
    return True


def split(slots):
    parts = [[slots[0]]]
    for slot in slots[1:]:
        if solve(parts[-1] + [slot]) is not None:
            parts[-1].append(slot)
        else:
            parts.append([slot])
    return parts


def default_swizzle(slot):
    return "SCL_210" if slot.unit == "t" else "VEC_012"


def slot_text(slot, text, sw):
    text = re.sub(r"\s+(VEC|SCL)_\d{3}\b", "", text).rstrip()
    if sw != default_swizzle(slot):
        text += " " + sw
    return text


def clause_fixups(lines):
    """USES_WATERFALL on every ALU clause that indexes the constant file by
    AR, and the clause-size check. Returns (lines, changed, problems)."""
    out, changed, problems = list(lines), False, []
    cf = [i for i, l in enumerate(out) if re.match(r"^\d+\s+[A-Z_]+", l)]
    cf.append(len(out))
    for a, b in zip(cf, cf[1:]):
        m = re.match(r"^(\d+\s+ALU[A-Z_]*:)(.*)$", out[a])
        if not m:
            continue
        body = out[a + 1:b]
        if any("[AR." in l for l in body) and "USES_WATERFALL" not in m.group(2):
            out[a] = out[a].rstrip() + " USES_WATERFALL"
            changed = True
        # Clause length in 64-bit slots: one per instruction plus the
        # literal pairs of each group. CF_ALU's COUNT field is 7 bits.
        words, lits = 0, set()
        for l in body:
            if GROUP_RE.match(l):
                words += (len(lits) + 1) // 2
                lits = set()
            if GROUP_RE.match(l) or SLOT_RE.match(l):
                words += 1
                lits.update(re.findall(r"\(0x[0-9A-Fa-f]+", l))
        words += (len(lits) + 1) // 2
        if words > 128:
            problems.append("line %d: ALU clause is %d slots (max 128)"
                            % (a + 1, words))
    return out, changed, problems


TRANS_ONLY = ("RECIP", "RECIPSQRT", "SQRT", "LOG", "EXP", "SIN", "COS",
              "MULLO", "MULHI", "INT_TO_FLT", "UINT_TO_FLT", "FLT_TO_INT",
              "FLT_TO_UINT")
VECTOR_ONLY = ("DOT4", "CUBE", "MAX4", "MOVA")


def fix_units(lines, log, path):
    """Put every vector instruction in the slot its destination channel names.

    The hardware has no slot field: it assigns a group's instructions to
    ALU.X/Y/Z/W by DST_CHAN, in order, and sends one whose channel is
    already taken (or a transcendental) to ALU.Trans. latte-assembler takes
    DST_CHAN from the register's swizzle when there is one and from the unit
    letter only for a masked "____" destination. So "x: DOT4 R13.y, ..." next
    to "y: DOT4 ____, ..." is two Y instructions: the second lands in the
    trans unit, which cannot do DOT4, and the dot product is garbage on the
    console. Cemu goes by the letters and never notices. The fix gives each
    written instruction its own channel's letter and the masked ones the
    letters left over; a DOT4's lanes sum the same in any slot order.
    Returns (lines, groups changed, problems)."""
    out = list(lines)
    changed = problems = 0
    for slots in groups_of(lines):
        vec = [sl for sl in slots if sl.unit != "t"]
        trans = [sl for sl in slots if sl.unit == "t"]
        texts = {}
        chan_of = {}
        for sl in slots:
            m = GROUP_RE.match(lines[sl.lineno]) or SLOT_RE.match(lines[sl.lineno])
            texts[sl.lineno] = m.groups()[-1]
            _, ops, _ = split_operands(texts[sl.lineno])
            d = re.match(r"R\d+(?:\[AL\])?\.([xyzw])", ops[0]) if ops else None
            chan_of[sl.lineno] = d.group(1) if d else None
        where = "%s:%d" % (path, slots[0].lineno + 1)
        for sl in trans:
            if sl.op.startswith(VECTOR_ONLY):
                log("%s: %s in the trans slot" % (where, sl.op))
                problems += 1
        for sl in vec:
            if sl.op.startswith(TRANS_ONLY):
                log("%s: transcendental %s in a vector slot" % (where, sl.op))
                problems += 1
        assign = {}
        ok = True
        for sl in vec:
            c = chan_of[sl.lineno]
            if c is None:
                continue
            if c in assign:
                # The hardware sends the second one to ALU.Trans; say so.
                if not trans and not sl.op.startswith(VECTOR_ONLY):
                    trans.append(sl)
                    continue
                log("%s: two vector instructions write channel %s" % (where, c))
                problems += 1
                ok = False
                break
            assign[c] = sl
        if not ok:
            continue
        free = [c for c in "xyzw" if c not in assign]
        for sl in vec:
            if chan_of[sl.lineno] is not None or sl in trans:
                continue
            c = sl.unit if sl.unit in free else (free[0] if free else None)
            if c is None:
                log("%s: more than four vector instructions" % where)
                problems += 1
                ok = False
                break
            free.remove(c)
            assign[c] = sl
        if not ok:
            continue
        order = [(c, assign[c]) for c in "xyzw" if c in assign] + [("t", t) for t in trans]
        if all(sl.unit == c for c, sl in order) and \
                [sl.lineno for _, sl in order] == [sl.lineno for sl in slots]:
            continue
        changed += 1
        num = GROUP_RE.match(lines[slots[0].lineno]).group(2)
        new = []
        for k, (c, sl) in enumerate(order):
            if k == 0:
                new.append("    %-2s %s: %s" % (num, c, texts[sl.lineno]))
            else:
                new.append("       %s: %s" % (c, texts[sl.lineno]))
        for k, sl in enumerate(slots):
            out[sl.lineno] = new[k]
    return out, changed, problems


def process(path, fix, log=print):
    """Check one file; with fix, rewrite it. Returns (conflicts, unfixed)."""
    with open(path, newline="") as f:
        lines = f.read().split("\n")
    if any("latte_readport_check: skip" in l for l in lines):
        return 0, 0   # a deliberate counter-example (dbg_badslot.vsh)
    lines, nUnits, nUnitProblems = fix_units(lines, log, path)
    if nUnits:
        log("%s: %d group(s) with instructions in the wrong slot" % (path, nUnits))
    texts = {}
    for i, line in enumerate(lines):
        m = GROUP_RE.match(line) or SLOT_RE.match(line)
        if m:
            texts[i] = m.groups()[-1]
    bad, unfixed = nUnits, nUnitProblems
    replace = {}
    for slots in groups_of(lines):
        if check_group(slots, default_choice(slots)):
            continue
        bad += 1
        where = "%s:%d" % (path, slots[0].lineno + 1)
        choice = solve(slots)
        if choice is not None:
            log("%s: read-port conflict -> %s" % (where, " ".join(choice)))
            parts = [(slots, choice)]
        else:
            tx = [texts[s.lineno] for s in slots]
            if not splittable(slots, tx):
                log("%s: read-port conflict, NO legal bank swizzle, "
                    "cannot split" % where)
                unfixed += 1
                continue
            parts = [(p, solve(p)) for p in split(slots)]
            if any(ch is None for _, ch in parts):
                log("%s: read-port conflict inside one instruction, "
                    "cannot split" % where)
                unfixed += 1
                continue
            log("%s: read-port conflict -> split into %d groups"
                % (where, len(parts)))
        new = []
        for p, ch in parts:
            for k, (slot, sw) in enumerate(zip(p, ch)):
                t = slot_text(slot, texts[slot.lineno], sw)
                if k == 0:
                    new.append("    #GROUP %s: %s" % (slot.unit, t))
                else:
                    new.append("       %s: %s" % (slot.unit, t))
        replace[slots[0].lineno] = (len(slots), new)

    out, i = [], 0
    while i < len(lines):
        if i in replace:
            n, new = replace[i]
            out.extend(new)
            i += n
        else:
            out.append(lines[i])
            i += 1
    if replace:
        # Renumber the clause-local instruction counters (ALU groups and
        # TEX instructions, the indented numbered lines) sequentially:
        # latte-assembler insists on it.
        pc = 0
        for i, line in enumerate(out):
            m = re.match(r"^(\s+)(\d+)(\s+)(\S.*)$", line)
            g = re.match(r"^    #GROUP (.*)$", line)
            if g:
                out[i] = "    %-2d %s" % (pc, g.group(1))
                pc += 1
            elif m and not SLOT_RE.match(line):
                out[i] = "    %-2d %s" % (pc, m.group(4))
                pc += 1
    out, wf, problems = clause_fixups(out)
    if wf:
        log("%s: ALU clause indexes constants by AR without USES_WATERFALL"
            % path)
        bad += 1
    for p in problems:
        log("%s: %s" % (path, p))
        unfixed += 1
    if fix and (replace or wf or nUnits):
        with open(path, "w", newline="") as f:
            f.write("\n".join(out))
    return bad, unfixed


def fix_files(paths):
    """For the program generators: legalise what they just wrote."""
    unfixed = 0
    for p in paths:
        unfixed += process(p, True, log=lambda s: None)[1]
    if unfixed:
        raise SystemExit("latte_readport_check: %d group(s) could not be "
                         "legalised; run it on the output for details" % unfixed)


def main(argv):
    fix = "--fix" in argv
    files = [a for a in argv if a != "--fix"]
    bad = unfixed = 0
    for path in files:
        b, u = process(path, fix)
        bad += b
        unfixed += u
    print("%d problem(s), %d not fixable" % (bad, unfixed))
    return 1 if (bad and not fix) or unfixed else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
