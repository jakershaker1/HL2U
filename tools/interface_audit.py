#!/usr/bin/env python3
"""Find interface VERSION strings that two InterfaceReg objects register.

Why this exists: EXPOSE_SINGLE_INTERFACE_GLOBALVAR / EXPOSE_INTERFACE (see
engine_port/nilusr/public/tier1/interface.h) each expand to a file-local
static InterfaceReg whose constructor prepends (versionString, factory) onto
one process-wide linked list, InterfaceReg::s_pInterfaceRegs, from ordinary
C++ static-initialisation order. On PC that list is one-per-DLL; here it is
one for the whole statically-linked image (docs/ENGINE_BRINGUP.md SS3.4). If
two translation units register the same version string, CreateInterface()
silently returns whichever constructor happened to run first - a coin flip
decided by static-init order, not a link error. The InterfaceReg objects are
file-local statics: there are no duplicate SYMBOLS for the linker to catch,
and powerpc-eabi-nm ... | grep '_reg$' (docs/TESTING.md SS9) does not see it
either, because the *symbol* names it lists are unique per translation unit
even when the *string arguments* collide. This tool reads the string that
was actually handed to each InterfaceReg constructor and reports any string
more than one constructor registers.

    python tools/interface_audit.py build/engine_port/hl2u.elf
    python tools/interface_audit.py build_full/engine_port/hl2u.elf
    python tools/interface_audit.py build_full/engine_port/lib*.a
    python tools/interface_audit.py --verbose some.elf some.a some.o

Exit status is 1 if any version string is registered more than once, 0
otherwise (including when a file registers nothing at all) - so this can
gate a build the same way the other docs/TESTING.md SS9 checks do.

How the string is recovered - the interesting and unobvious part
------------------------------------------------------------------
InterfaceReg::InterfaceReg(InstantiateInterfaceFn fn, const char *pName) is
an ordinary PowerPC EABI call: pName arrives in r5 (r3 is the implicit
`this`, r4 is fn). The version string is never a symbol - it is a string
literal living in .rodata (or, for a relocatable .o, a per-translation-unit
mergeable .rodata.<TU>.str1.4 section) - so there is no symbol table entry to
just look up. This reads the actual machine code that sets r5 before each
call to InterfaceReg::InterfaceReg and reconstructs the address it loads:

  1. Find InterfaceReg::InterfaceReg's address (linked ELF) or its symbol
     table entry (relocatable .o) by mangled name prefix - the constructor is
     ABI-stable (_ZN12InterfaceRegC1E / C2E; a trivial, non-virtual class
     merges C1 and C2 into one definition, which is why both prefixes are
     checked rather than assumed distinct).
  2. Scan .text for every branch (`b`/`bl`, PowerPC opcode 18) that targets
     it. Both forms appear: an ordinary call when other registrations follow
     in the same function, and a sibling-call tail branch (`b`, no link) when
     it is the last statement before the function returns.
  3. Walk backward from the call for the nearest instruction pair that loads
     r5: `addis r5,r0,HI` / `addi r5,r5,LO` (LO occasionally `ori`), i.e. the
     standard @ha/@l split GCC emits for a 32-bit constant address. This is
     decoded directly from the raw instruction words (opcode/RT/RA field
     extraction - see _reconstruct_pname_exec/_rel), not from a disassembler's
     text output, so it does not depend on binutils being installed or on its
     output format.
  4. Read the resulting address:
       - EXEC (a linked hl2u.elf): the immediates ARE the final address -
         resolve it against the section table and read a NUL-terminated
         string directly. (hl2u.elf carries .rela.* sections despite being
         ET_EXEC, because this build passes --emit-relocs so elf2rpl can
         retile it into a relocatable .rpx later; the ELF handed to this tool
         is otherwise a normal, already-resolved, fixed-address executable,
         confirmed below.)
       - REL (an unlinked .o, standalone or inside a .a): the lis/addi
         immediates are placeholders. The R_PPC_ADDR16_HA/_LO relocation at
         that instruction is what carries the real target - a section index
         (almost always an STT_SECTION symbol naming the TU's own merged
         string section) plus an addend, which is read directly out of the
         RELA entry (no linker needed).

  Both walks stop at a hard boundary rather than an arbitrary instruction
  count: for EXEC, the enclosing function's start (from the symbol table);
  for REL, the start of the .text.startup.<TU> section, which -ffunction-
  sections guarantees holds exactly one static initializer. A short fixed
  window was tried first and is wrong: GCC's scheduler is free to hoist the
  lis/addi pair many instructions ahead of the call when nothing in between
  touches r5 (observed here - 30 instructions, in one case), so cutting the
  walk off early silently drops real registrations instead of just being
  slow. The walk also aborts if it crosses an intervening `bl` before finding
  r5's load: r5 is caller-saved on this ABI, so a call in between means the
  value in r5 at the point of our call cannot be attributed to an earlier
  write without risking a wrong answer, and a wrong answer is worse than
  reporting nothing.

Verified, not assumed: every string this tool extracts from
build/engine_port/hl2u.elf (see the worked comparison in
docs/TESTING.md SS9) was independently confirmed against the version-string
macro that defines it in engine_port source - all 37 of them, including one
(cmaterialsystem.cpp's CReplacementProxy) built from two adjacent string
literals ("replace_proxy" IMATERIAL_PROXY_INTERFACE_VERSION) that the
compiler concatenates into a single .rodata string, which this tool reads
back correctly as one string because it just follows the pointer - it does
not need to know C++ string literal concatenation happened at all.

Known limitation: this recognises exactly the lis+addi/ori pattern GCC 16
(devkitPPC, -std=c++11 -fpermissive, see docs/PORTING_NOTES.md) emits for loading a
32-bit constant into r5 ahead of a direct call. A different compiler, a
different optimisation level that keeps the string pointer in a differently
allocated register across a spill, or PIC-style GOT-indirect addressing
would not be recognised and the registration would be silently skipped
rather than mis-attributed - the tool reports "resolved" and "unresolved"
counts for exactly this reason (see main()). On every input measured for
this audit (hl2u.elf x2, and every .a in HL2U_WHOLE_ARCHIVE_LIBS plus
libnilusr_engine.a and libnilusr_engine_bootstrap.a) the unresolved count is
zero; treat a nonzero count on a future input as "this file needs a human
to check", not as "no more collisions than reported".

Fixed, not just known: an earlier version of this tool read e_shnum/
e_shstrndx unconditionally, which is wrong once a relocatable object's
section count reaches the ELF32 "extended section header indices" case
(generic ABI: e_shnum reads as 0 and/or e_shstrndx reads as SHN_XINDEX
(0xffff) once the real count is >= SHN_LORESERVE (0xff00), and the real
values move to section header index 0's sh_size/sh_link; a symbol *defined*
in one of the high-numbered sections gets the same treatment in reverse, via
a SHT_SYMTAB_SHNDX (".symtab_shndx") section). This is not exotic on this
project's own output: `ld -r --whole-archive` over libnilusr_game_server.a's
~490 -ffunction-sections members (docs/ENGINE_BRINGUP.md §3.5 B2) produces
nilusr_game_server_module.o at just over 81500 sections, comfortably past
the threshold. Unhandled, Elf32.__init__ silently built zero sections and
zero symbols from that file - not an "unresolved" count (main() never saw
anything to count), a file that looked empty and audited nothing, which is
worse than any of the discrepancies this docstring already lists, because
nothing about the output said so. See Elf32.__init__ for the fix; verified
against docs/TESTING.md §9's own worked case
(nilusr_game_server_module.o now reports the real ServerGameTags001 x8 - see
docs/ENGINE_BRINGUP.md §3.6) and re-checked against every file this
docstring's other "Verified" paragraph already lists, none of which cross
the threshold and none of which changed count.
"""

import argparse
import struct
import sys
from collections import defaultdict

# ---------------------------------------------------------------------------
# ELF32 big-endian, just the parts this tool touches.
# ---------------------------------------------------------------------------
SHT_SYMTAB = 2
SHT_STRTAB = 3
SHT_RELA = 4
SHT_PROGBITS = 1
SHT_NOBITS = 8
SHF_ALLOC = 0x2

ET_REL = 1
ET_EXEC = 2
ET_DYN = 3

# PowerPC ELF relocation types (SysV PPC ABI; stable across binutils
# versions - this is the psABI's numbering, not a binutils implementation
# detail).
R_PPC_ADDR16_LO = 4
R_PPC_ADDR16_HI = 5
R_PPC_ADDR16_HA = 6
R_PPC_REL24 = 10

# InterfaceReg::InterfaceReg(InstantiateInterfaceFn, char const*). Matched by
# prefix: a trivial, non-virtual class gets C1/C2 folded into one definition
# by this compiler (observed: identical address in every EXEC checked), but
# nothing guarantees that, so both are treated as ctor entry points.
CTOR_PREFIXES = ("_ZN12InterfaceRegC1E", "_ZN12InterfaceRegC2E")


class Elf32(object):
    """Minimal ELF32 big-endian reader: header, sections, symbols."""

    def __init__(self, data, label):
        self.data = data
        self.label = label
        if data[:4] != b"\x7fELF":
            raise ValueError("%s: not an ELF file" % label)
        if data[4] != 1:
            raise ValueError("%s: not ELFCLASS32" % label)
        if data[5] != 2:
            raise ValueError("%s: not big-endian (expected powerpc-eabi)" % label)

        (self.e_type, self.e_machine, _e_version, _e_entry, _e_phoff,
         e_shoff, _e_flags, _e_ehsize, _e_phentsize, _e_phnum,
         e_shentsize, e_shnum, e_shstrndx) = struct.unpack_from(
            ">HHIIIIIHHHHHH", data, 16)

        # Generic ABI "extended section header indices": e_shnum and
        # e_shstrndx are 16-bit fields, so a file with >= SHN_LORESERVE
        # (0xff00) sections can't state its real count there. When that
        # happens e_shnum reads as 0 and/or e_shstrndx reads as SHN_XINDEX
        # (0xffff), and the real values live in section header index 0's
        # sh_size/sh_link instead (that header always exists when e_shoff is
        # non-zero, even though the loop below wouldn't otherwise reach it).
        # Not a corner case here: `ld -r --whole-archive` over
        # libnilusr_game_server.a's ~490 -ffunction-sections members produces
        # a single relocatable object north of 80000 sections (measured:
        # nilusr_game_server_module.o). Reading e_shnum/e_shstrndx unchecked
        # silently produced zero sections and zero symbols on that file - not
        # an error, not a resolved-vs-unresolved discrepancy, just a
        # file that looked emptier than it is and audited nothing.
        SHN_XINDEX = 0xFFFF
        real_shnum, real_shstrndx = e_shnum, e_shstrndx
        if e_shoff and (e_shnum == 0 or e_shstrndx == SHN_XINDEX):
            (_sh0_name, _sh0_type, _sh0_flags, _sh0_addr, _sh0_offset,
             sh0_size, sh0_link, _sh0_info, _sh0_align, _sh0_entsize) = \
                struct.unpack_from(">IIIIIIIIII", data, e_shoff)
            if e_shnum == 0:
                real_shnum = sh0_size
            if e_shstrndx == SHN_XINDEX:
                real_shstrndx = sh0_link

        self.sections = []
        for i in range(real_shnum):
            off = e_shoff + i * e_shentsize
            (sh_name, sh_type, sh_flags, sh_addr, sh_offset, sh_size,
             sh_link, sh_info, _sh_addralign, _sh_entsize) = \
                struct.unpack_from(">IIIIIIIIII", data, off)
            self.sections.append(dict(
                name_off=sh_name, type=sh_type, flags=sh_flags, addr=sh_addr,
                offset=sh_offset, size=sh_size, link=sh_link, info=sh_info))

        if real_shnum:
            shstrtab = self.sections[real_shstrndx]
            for sh in self.sections:
                start = shstrtab["offset"] + sh["name_off"]
                end = data.index(b"\0", start)
                sh["name"] = data[start:end].decode("latin1")
        else:
            for sh in self.sections:
                sh["name"] = ""

        self.symtab = self.section(".symtab")
        self.strtab = self.section(".strtab")
        # Companion to the section-index extension above, for the same
        # >= SHN_LORESERVE-sections files: a symbol *defined* in one of the
        # high-numbered sections can't fit its section index in st_shndx
        # either, and gets SHN_XINDEX there with the real index in the
        # matching entry (same symbol index) of a SHT_SYMTAB_SHNDX section
        # (".symtab_shndx", one uint32 per symtab entry, present iff any
        # symbol needed it - confirmed present on nilusr_game_server_module.o).
        # scan_rel() resolves a registered string by indexing
        # elf.sections[sym["shndx"]]; left un-rewritten this either points at
        # the wrong section (silently misattributing the string) or raises,
        # for exactly the symbols most likely to matter here.
        shndx_tab = self.section(".symtab_shndx")
        shndx_overrides = {}
        if shndx_tab:
            raw = self.section_bytes(shndx_tab)
            for i in range(len(raw) // 4):
                (real_ndx,) = struct.unpack_from(">I", raw, i * 4)
                if real_ndx:
                    shndx_overrides[i] = real_ndx
        self.syms = []
        if self.symtab:
            count = self.symtab["size"] // 16
            for i in range(count):
                off = self.symtab["offset"] + i * 16
                (st_name, st_value, st_size, st_info, _st_other,
                 st_shndx) = struct.unpack_from(">IIIBBH", data, off)
                if st_shndx == SHN_XINDEX:
                    st_shndx = shndx_overrides.get(i, st_shndx)
                if st_name:
                    nstart = self.strtab["offset"] + st_name
                    nend = data.index(b"\0", nstart)
                    name = data[nstart:nend].decode("latin1")
                else:
                    name = ""
                self.syms.append(dict(name=name, value=st_value,
                                       size=st_size, info=st_info,
                                       shndx=st_shndx))

    def section(self, name):
        for sh in self.sections:
            if sh["name"] == name:
                return sh
        return None

    def section_bytes(self, sh):
        return self.data[sh["offset"]:sh["offset"] + sh["size"]]

    def ctor_addr_set(self):
        return {s["value"] for s in self.syms if s["name"].startswith(CTOR_PREFIXES)}

    def ctor_sym_indices(self):
        return {i for i, s in enumerate(self.syms) if s["name"].startswith(CTOR_PREFIXES)}


def _sign_extend(value, bits):
    m = 1 << (bits - 1)
    return (value ^ m) - m


# A found (or attempted) InterfaceReg registration.
class Registration(object):
    __slots__ = ("origin", "locator", "where", "version")

    def __init__(self, origin, locator, where, version):
        self.origin = origin      # file, or "archive.a(member.o)"
        self.locator = locator    # enclosing function (EXEC) or section (REL)
        self.where = where        # hex address (EXEC) or byte offset (REL)
        self.version = version    # the registered string, or None if unresolved

    def describe(self):
        return "%s: %s @ %s" % (self.origin, self.locator, self.where)


# ---------------------------------------------------------------------------
# Method (b): a linked, already-resolved ELF executable.
# ---------------------------------------------------------------------------
def scan_exec(elf, origin):
    text = elf.section(".text")
    if text is None or text["type"] != SHT_PROGBITS:
        return []
    ctor_addrs = elf.ctor_addr_set()
    if not ctor_addrs:
        return []

    tdata = elf.section_bytes(text)
    base = text["addr"]
    words = struct.unpack(">%dI" % (len(tdata) // 4), tdata)

    func_syms = sorted(
        (s for s in elf.syms if (s["info"] & 0xF) == 2 and s["value"] >= base
         and s["value"] < base + text["size"]),
        key=lambda s: s["value"])
    func_starts = [s["value"] for s in func_syms]

    def enclosing_function(addr):
        import bisect
        idx = bisect.bisect_right(func_starts, addr) - 1
        if idx < 0:
            return None, None
        return func_syms[idx]["name"], (func_starts[idx] - base) // 4

    def section_for_addr(addr):
        for sh in elf.sections:
            if sh["type"] in (SHT_PROGBITS, SHT_NOBITS) and (sh["flags"] & SHF_ALLOC):
                if sh["addr"] <= addr < sh["addr"] + sh["size"]:
                    return sh
        return None

    def read_cstr(addr):
        sh = section_for_addr(addr)
        if sh is None or sh["type"] == SHT_NOBITS:
            return None
        foff = sh["offset"] + (addr - sh["addr"])
        try:
            end = elf.data.index(b"\0", foff)
        except ValueError:
            return None
        return elf.data[foff:end].decode("latin1")

    def reconstruct_r5(call_idx, func_start_idx):
        lower = func_start_idx if func_start_idx is not None else max(0, call_idx - 500)
        hi = lo = None
        for j in range(call_idx - 1, lower - 1, -1):
            w = words[j]
            opcode = w >> 26
            if opcode == 18 and (w & 1) == 1:
                return None  # intervening bl: r5 may have been clobbered
            rt = (w >> 21) & 0x1F
            ra = (w >> 16) & 0x1F
            imm = w & 0xFFFF
            if opcode == 14 and rt == 5 and ra == 5 and lo is None:   # addi
                lo = _sign_extend(imm, 16)
            elif opcode == 24 and rt == 5 and ra == 5 and lo is None:  # ori
                lo = imm
            elif opcode == 15 and rt == 5 and ra == 0 and hi is None:  # addis/lis
                hi = imm
            if hi is not None and lo is not None:
                return ((hi << 16) + lo) & 0xFFFFFFFF
        return None

    out = []
    for i, w in enumerate(words):
        if (w >> 26) != 18:
            continue
        aa = (w >> 1) & 1
        li = _sign_extend((w >> 2) & 0xFFFFFF, 24) * 4
        addr = base + i * 4
        target = (li if aa else addr + li) & 0xFFFFFFFF
        if target not in ctor_addrs:
            continue
        fname, fstart_idx = enclosing_function(addr)
        pname_addr = reconstruct_r5(i, fstart_idx)
        version = read_cstr(pname_addr) if pname_addr is not None else None
        out.append(Registration(origin, fname or "?", hex(addr), version))
    return out


# ---------------------------------------------------------------------------
# Method (a): a relocatable object (.o), standalone or inside a .a.
# ---------------------------------------------------------------------------
def scan_rel(elf, origin):
    ctor_syms = elf.ctor_sym_indices()
    if not ctor_syms:
        return []

    out = []
    for sh in elf.sections:
        if sh["type"] != SHT_RELA:
            continue
        target_sh = elf.sections[sh["info"]]
        if target_sh["type"] != SHT_PROGBITS or not (target_sh["name"].startswith(".text")):
            continue

        raw = elf.section_bytes(sh)
        relocs = []
        for i in range(sh["size"] // 12):
            r_offset, r_info, r_addend = struct.unpack_from(">III", raw, i * 12)
            relocs.append(dict(offset=r_offset, sym=r_info >> 8,
                                type=r_info & 0xFF, addend=r_addend))

        tdata = elf.section_bytes(target_sh)

        def reconstruct_pname(call_off):
            # Bounded by the section rather than a fixed window: with
            # -ffunction-sections, a .text.startup.<TU> section IS one
            # static initializer, so nothing before it is relevant, and
            # nothing stops the scheduler from hoisting the load of r5
            # arbitrarily far ahead of the call within that section.
            for r in sorted((r for r in relocs if r["offset"] < call_off),
                             key=lambda r: -r["offset"]):
                if r["type"] == R_PPC_REL24:
                    return None  # intervening call: r5 may be clobbered
                if r["type"] not in (R_PPC_ADDR16_LO, R_PPC_ADDR16_HA):
                    continue
                insn_off = r["offset"] & ~3
                word = struct.unpack_from(">I", tdata, insn_off)[0]
                rt = (word >> 21) & 0x1F
                ra = (word >> 16) & 0x1F
                if rt != 5:
                    continue
                if r["type"] == R_PPC_ADDR16_LO and ra != 5:
                    continue
                if r["type"] == R_PPC_ADDR16_HA and ra != 0:
                    continue
                sym = elf.syms[r["sym"]]
                if sym["shndx"] >= len(elf.sections):
                    return None
                sec = elf.sections[sym["shndx"]]
                secdata = elf.section_bytes(sec)
                str_off = sym["value"] + r["addend"]
                try:
                    end = secdata.index(b"\0", str_off)
                except ValueError:
                    return None
                return secdata[str_off:end].decode("latin1")
            return None

        for r in relocs:
            if r["type"] != R_PPC_REL24 or r["sym"] not in ctor_syms:
                continue
            version = reconstruct_pname(r["offset"])
            out.append(Registration(origin, target_sh["name"], r["offset"], version))
    return out


# ---------------------------------------------------------------------------
# ar(1) archive walking (GNU/System V format - what powerpc-eabi-ar writes).
# ---------------------------------------------------------------------------
def iter_ar_members(data):
    if data[:8] != b"!<arch>\n":
        return
    off = 8
    longnames = b""
    n = len(data)
    while off + 60 <= n:
        hdr = data[off:off + 60]
        name = hdr[0:16].decode("ascii", "replace").rstrip()
        size_field = hdr[48:58].decode("ascii", "replace").strip()
        size = int(size_field) if size_field else 0
        body_off = off + 60
        body = data[body_off:body_off + size]
        if name == "//":
            longnames = body
        elif name == "/" or name == "/SYM64/":
            pass  # symbol table, not a member
        else:
            if name.startswith("/"):
                idx = int(name[1:])
                end = longnames.index(b"/\n", idx)
                realname = longnames[idx:end].decode("ascii", "replace")
            else:
                realname = name[:-1] if name.endswith("/") else name
            yield realname, body
        off = body_off + size
        if off % 2:
            off += 1  # members are 2-byte aligned


# ---------------------------------------------------------------------------
# Driver
# ---------------------------------------------------------------------------
def scan_path(path):
    """Returns a list of Registration for one .elf/.o file or .a archive."""
    with open(path, "rb") as f:
        data = f.read()

    out = []
    if data[:8] == b"!<arch>\n":
        for member_name, body in iter_ar_members(data):
            if body[:4] != b"\x7fELF":
                continue
            origin = "%s(%s)" % (path, member_name)
            elf = Elf32(body, origin)
            if elf.e_type == ET_REL:
                out.extend(scan_rel(elf, origin))
            # A .a should only ever hold relocatable members; a linked
            # EXEC/DYN inside one would be unusual enough to be worth
            # ignoring rather than guessing about.
        return out

    if data[:4] != b"\x7fELF":
        raise ValueError("%s: neither an ar archive nor an ELF file" % path)

    elf = Elf32(data, path)
    if elf.e_type == ET_REL:
        out.extend(scan_rel(elf, path))
    elif elf.e_type in (ET_EXEC, ET_DYN):
        out.extend(scan_exec(elf, path))
    else:
        raise ValueError("%s: unhandled e_type %d" % (path, elf.e_type))
    return out


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("paths", nargs="+",
                     help="hl2u.elf, a .a archive, or a standalone .o")
    ap.add_argument("-v", "--verbose", action="store_true",
                     help="list every registration found, not just collisions")
    args = ap.parse_args()

    all_regs = []
    for path in args.paths:
        try:
            regs = scan_path(path)
        except ValueError as e:
            print("error: %s" % e, file=sys.stderr)
            return 2
        all_regs.extend(regs)

    resolved = [r for r in all_regs if r.version is not None]
    unresolved = [r for r in all_regs if r.version is None]

    by_version = defaultdict(list)
    for r in resolved:
        by_version[r.version].append(r)

    if args.verbose:
        for version in sorted(by_version):
            print(version)
            for r in by_version[version]:
                print("    " + r.describe())

    collisions = {v: rs for v, rs in by_version.items() if len(rs) > 1}

    print("interface_audit: %d InterfaceReg call site(s) across %d input(s), "
          "%d version string(s), %d resolved, %d unresolved"
          % (len(all_regs), len(args.paths), len(by_version),
             len(resolved), len(unresolved)))

    if unresolved:
        print("unresolved (see 'Known limitation' in this tool's docstring):")
        for r in unresolved:
            print("    " + r.describe())

    if not collisions:
        print("interface_audit: PASS - no version string is registered more than once")
        return 0

    print("interface_audit: FAIL - %d version string(s) registered more than once:"
          % len(collisions))
    for version in sorted(collisions):
        print("  %r registered %d times:" % (version, len(collisions[version])))
        for r in collisions[version]:
            print("      " + r.describe())
    return 1


if __name__ == "__main__":
    sys.exit(main())
