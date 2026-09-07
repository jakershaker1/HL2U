#!/usr/bin/env python3
"""Dump a GFD (.gsh) shader container and disassemble its control flow.

Why this exists: shaders for this port are assembled on the host and run on a
console. Between those two points there is no compiler diagnostic and no
validation layer - a shader that exports the wrong GPR looks exactly like a
shader that works, until nothing appears on screen. This reads back what
tools/latte-assembler actually produced, so an edit to a .vsh can be confirmed
before it costs a device round trip.

    python tools/gsh_dump.py build/engine_port/generated/shaders/debug_pos_col.gsh

Covers the container, the vertex shader's attribute metadata, and the CF
(control flow) clause, which is where exports, GPR selection and clause
structure live. ALU and TEX clause bodies are printed as raw words - decoding
those is a bigger job and the CF layer is where the bring-up mistakes are.

**Check the attribute table.** A shader whose ATTRIB_VARS are empty and whose
num_sq_vtx_semantic is 0 assembles cleanly, loads cleanly, and draws nothing -
it consumes no vertex attributes at all. That is what a dropped '$' directive
looks like, and it is invisible everywhere else.

Two encoding details, both of which will waste an afternoon if assumed:
  - GFD container fields are big-endian.
  - Shader microcode is little-endian. It is uploaded to the GPU verbatim, and
    the GPU reads it little-endian regardless of the CPU it shares a bus with.
"""

import struct
import sys

GFD_FILE_MAGIC = 0x47667832   # 'Gfx2'
GFD_BLOCK_MAGIC = 0x424C4B7B  # 'BLK{'

BLOCK_NAMES = {
    1: "END_OF_FILE",
    2: "PADDING",
    3: "VERTEX_SHADER_HEADER",
    5: "VERTEX_SHADER_PROGRAM",
    6: "PIXEL_SHADER_HEADER",
    7: "PIXEL_SHADER_PROGRAM",
    8: "GEOMETRY_SHADER_HEADER",
    9: "GEOMETRY_SHADER_PROGRAM",
}

# SQ_CF_INST / SQ_CF_EXP_INST, the subset an assembled shader realistically uses.
CF_INST = {
    0x00: "NOP",
    0x01: "TEX",
    0x02: "VTX",
    0x03: "VTX_TC",
    0x04: "LOOP_START",
    0x05: "LOOP_END",
    0x08: "JUMP",
    0x0A: "ELSE",
    0x0D: "CALL",
    0x13: "CALL_FS",
    0x14: "RETURN",
    0x1A: "POP",
    # The alloc/export encoding. Confirmed against assembled output: a
    # non-final export is 0x27 and a final one 0x28, not the 0x20/0x21 pair a
    # reading of the ISA docs might suggest.
    0x27: "EXPORT",
    0x28: "EXPORT_DONE",
}

# CF_ALU_WORD1.CF_INST, a 4-bit field in its own encoding.
ALU_CF_INST = {
    8: "ALU",
    9: "ALU_PUSH_BEFORE",
    10: "ALU_POP_AFTER",
    11: "ALU_POP2_AFTER",
    13: "ALU_CONTINUE",
    14: "ALU_BREAK",
    15: "ALU_ELSE_AFTER",
}

EXPORT_TYPE = {0: "PIXEL", 1: "POS", 2: "PARAM"}
SEL = {0: "x", 1: "y", 2: "z", 3: "w", 4: "0", 5: "1", 7: "_"}

# GX2ShaderVarType, only the float types a vertex attribute realistically uses.
VAR_TYPE = {0: "void", 1: "bool", 2: "int", 3: "uint", 4: "float",
            9: "vec2", 10: "vec3", 11: "vec4"}

# Field offsets within the serialised GX2VertexShader block. Pointer fields
# hold an offset from the start of the block payload, tagged in the high byte
# (GFDPatchData 0xD0600000 for data, GFDPatchText 0xCA700000 for strings) so
# the loader knows what to relocate. The tag occupies the top 12 bits, so the
# offset is the low 20 - masking off only the top byte leaves 0x60 behind and
# sends the read into the weeds.
GFD_PTR_OFFSET_MASK = 0x000FFFFF
VSH_NUM_SQ_VTX_SEMANTIC = 0x40
VSH_SQ_VTX_SEMANTIC     = 0x44
VSH_ATTRIB_VAR_COUNT    = 0x104
VSH_ATTRIB_VARS         = 0x108


def cstring(payload, offset):
    end = payload.find(b"\x00", offset)
    return payload[offset:end].decode("utf-8", "replace")


def dump_vertex_metadata(p):
    """Prints the attribute table and semantic mapping of a vertex shader."""
    u = lambda off: struct.unpack(">I", p[off:off + 4])[0]

    count = u(VSH_ATTRIB_VAR_COUNT)
    num_semantic = u(VSH_NUM_SQ_VTX_SEMANTIC)

    print("  num_sq_vtx_semantic = %d" % num_semantic)
    if num_semantic:
        ids = [u(VSH_SQ_VTX_SEMANTIC + 4 * i) & 0xFF for i in range(num_semantic)]
        # Semantic i is delivered into R(i+1); R0 holds the vertex index.
        print("  semantic -> gpr     = %s"
              % ", ".join("id %d -> R%d" % (sid, i + 1) for i, sid in enumerate(ids)))

    print("  attribVarCount      = %d" % count)
    if not count:
        print("  *** no attribute metadata: this shader consumes no vertex")
        print("  *** attributes and will draw nothing. See the note above.")
        return

    base = u(VSH_ATTRIB_VARS) & GFD_PTR_OFFSET_MASK
    for i in range(count):
        entry = base + 16 * i
        name_off, vtype, vcount, location = struct.unpack(">4I", p[entry:entry + 16])
        print("    [%d] %-12s %-5s count=%d location=%d  (-> R%d)"
              % (i, cstring(p, name_off & GFD_PTR_OFFSET_MASK),
                 VAR_TYPE.get(vtype, str(vtype)), vcount, location,
                 location + 1))


def read_blocks(data):
    """Yields (type, payload) for each block in the container."""
    if len(data) < 32:
        raise ValueError("file is too short to hold a GFD header")

    magic, header_size, major, minor, gpu, align, _, _ = struct.unpack(">8I", data[:32])
    if magic != GFD_FILE_MAGIC:
        raise ValueError("not a GFD file (magic %08x)" % magic)

    print("GFD v%d.%d  gpu=%d  header=%d bytes  file=%d bytes"
          % (major, minor, gpu, header_size, len(data)))

    offset = header_size
    while offset + 32 <= len(data):
        bmagic, bheader, _, _, btype, bsize, _, _ = struct.unpack(
            ">8I", data[offset:offset + 32])
        if bmagic != GFD_BLOCK_MAGIC:
            raise ValueError("block magic %08x at offset %d" % (bmagic, offset))

        payload = data[offset + bheader:offset + bheader + bsize]
        yield btype, payload

        if btype == 1:
            return
        offset += bheader + bsize


def disassemble_cf(payload):
    """Prints the control flow clause. Microcode words are little-endian.

    ALU clauses use a different word-1 layout from every other CF instruction -
    CF_INST is 4 bits at [29:26] rather than 7 bits at [23:29] - so they have
    to be recognised before the generic decode, or they read as nonsense
    opcodes with stray BARRIER/END_OF_PROGRAM flags.

    The ALU clause body itself is not decoded: it lives at ADDR (in 8-byte
    instruction slots from the start of the program) and the CF word says how
    many instructions are there. The gap between the CF instructions and that
    address is NOP padding, which is collapsed below rather than printed.
    """
    # The CF program runs until the first ALU clause body. Past that point
    # the words are ALU instructions, which this encoding does not describe -
    # decoding them as CF produces convincing nonsense.
    slots = len(payload) // 8

    # Walk the CF program forward rather than scanning every word for something
    # that looks like a CF instruction. Clause bodies are ALU words, and an ALU
    # word can easily decode as a clause instruction pointing at address zero -
    # which collapses the range to nothing and reports a shader as having no CF
    # program at all. That is a bad failure for a tool whose whole job is to say
    # whether a shader assembled into what was intended.
    #
    # The CF program is self-delimiting: it ends at the instruction carrying
    # END_OF_PROGRAM, and no clause body can start before the last CF slot.
    cf_end = slots
    i = 0
    while i < cf_end:
        w0, w1 = struct.unpack("<2I", payload[8 * i:8 * i + 8])

        # An ALU clause word lays its fields out differently from every other
        # CF instruction and carries no END_OF_PROGRAM - bit 21 there belongs
        # to the ALU encoding, so testing it ends the walk on the first ALU
        # clause of most shaders.
        is_alu = ((w1 >> 26) & 0xF) in ALU_CF_INST
        if is_alu or ((w1 >> 23) & 0x7F) in (0x01, 0x02, 0x03):
            # Where the clause bodies begin - which is what the CF listing
            # runs up to, since the slots between are NOP padding worth seeing.
            cf_end = min(cf_end, w0 & 0x3FFFFF)
        elif (w1 >> 21) & 1:                              # END_OF_PROGRAM
            break
        i += 1
        if i >= cf_end:
            break

    nops = 0
    for i in range(0, min(cf_end * 8, len(payload) - 7), 8):
        w0, w1 = struct.unpack("<2I", payload[i:i + 8])

        # ALU clause: CF_ALU_WORD1.CF_INST is [29:26], and 8..15 are the ALU
        # family (ALU, ALU_PUSH_BEFORE, ALU_POP_AFTER, ...).
        alu_inst = (w1 >> 26) & 0xF
        if alu_inst in ALU_CF_INST:
            addr = w0 & 0x3FFFFF
            count = ((w1 >> 18) & 0x7F) + 1
            print("  %02d %-12s ADDR(%d) CNT(%d)%s"
                  % (i // 8, ALU_CF_INST[alu_inst], addr, count,
                     " BARRIER" if (w1 >> 31) & 1 else ""))
            continue

        inst = (w1 >> 23) & 0x7F
        name = CF_INST.get(inst, "0x%02X" % inst)
        barrier = " BARRIER" if (w1 >> 31) & 1 else ""
        end = " END_OF_PROGRAM" if (w1 >> 21) & 1 else ""

        # Padding between the CF instructions and the ALU clause base.
        if w0 == 0 and w1 == 0:
            nops += 1
            continue
        if nops:
            print("  .. %d NOP slots (padding to the clause base)" % nops)
            nops = 0

        if name.startswith("EXPORT"):
            array_base = w0 & 0x1FFF
            etype = (w0 >> 13) & 3
            gpr = (w0 >> 15) & 0x7F
            swizzle = "".join(SEL.get((w1 >> (3 * c)) & 7, "?") for c in range(4))

            target = EXPORT_TYPE.get(etype, str(etype))
            if target == "POS":
                # Position exports live at array base 60-63.
                target = "POS%d" % (array_base - 60)
            elif target == "PARAM":
                target = "PARAM%d" % array_base
            elif target == "PIXEL":
                target = "PIX%d" % array_base

            print("  %02d %-12s %-8s <- R%d.%s%s%s"
                  % (i // 8, name, target, gpr, swizzle, barrier, end))
        else:
            print("  %02d %-12s (%08x %08x)%s%s"
                  % (i // 8, name, w0, w1, barrier, end))

    if cf_end < slots:
        print("  .. clause body from slot %d (%d slots, not decoded)"
              % (cf_end, slots - cf_end))


def main(argv):
    if len(argv) != 2:
        print(__doc__)
        return 2

    data = open(argv[1], "rb").read()
    for btype, payload in read_blocks(data):
        name = BLOCK_NAMES.get(btype, "TYPE_%d" % btype)
        print("\n[%s] %d bytes" % (name, len(payload)))

        if btype == 3:
            dump_vertex_metadata(payload)
        elif btype in (5, 7, 9):
            disassemble_cf(payload)

    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
