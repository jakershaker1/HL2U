#!/usr/bin/env python3
"""Generate the Refract Latte vertex and pixel programs.

HL2U: Valve's Refract_DX90 (refract_vs20.fxc / refract_ps2x.fxc):
  Vertex programs (shared across all static combos):
    refract.vsh          unskinned       (dynamic index 0)
    refractskinned.vsh   one rigid bone  (dynamic index 1)
    refractweighted.vsh  2-3 bones       (dynamic index 2, 3)

  Pixel programs (BLUR 0/1 x ENVMAP 0/1):
    refract_b0_e0.psh    sharp refraction
    refract_b1_e0.psh    4-tap polyphase blur refraction
    refract_b0_e1.psh    sharp refraction + cubemap envmap
    refract_b1_e1.psh    4-tap polyphase blur refraction + cubemap envmap

Samplers:
  s0  $normalmap (or flat normal)
  s1  $basetexture (or _rt_PowerOfTwoFB via TEXTURE_FRAME_BUFFER_FULL_TEXTURE_0)
  s2  $refracttinttexture (or white)
  s3  $envmap (SamplerCube, e1 only)

Vertex constants:
  C2       cEyePos (xyz)
  C4..C7   cModelViewProj (unskinned)
  C8..C11  cViewProj (skinned / weighted)
  C16      cFogParams (fogEnd, 1/(fogEnd - fogStart))
  C48..C49 $bumptransform rows 0 & 1
  C58..C60 cModel[0] rows 0..2 (unskinned)
  C64..C222 bone matrices row-major (skinned / weighted)

Pixel constants:
  C0       scene fog colour (owned by CommitFog)
  C1       (refractAmount, refractAmount, blurFraction=1/512, halfBlurFraction=1/1024)
  C2       refractTint.rgb * (hasTintTex ? 2.0 : 1.0), 1.0
  C3       envmapTint.rgb, envmapContrast (e1)
  C4       envmapSaturation.rgb, 0.0 (e1)
"""

import os
import struct
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import latte_fog  # noqa: E402

DIR = os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', 'shaders', 'latte')


def flit(val):
    """Format a float literal as latte-assembler (0xHEX, valf) without scientific notation."""
    bits = struct.unpack('<I', struct.pack('<f', val))[0]
    s = ('%.9f' % val).rstrip('0').rstrip('.')
    if '.' not in s:
        s += '.0'
    return '(0x%08X, %sf)' % (bits, s)


class Prog:
    """Collects CF clauses and numbers ALU groups / TEX instructions."""

    def __init__(self):
        self.cf = []
        self.n = 0

    def alu(self, groups, header='ALU:'):
        out = []
        for g in groups:
            lines = ['    %-2d %s' % (self.n, g[0])] + ['       ' + x for x in g[1:]]
            self.n += 1
            out.append('\n'.join(lines))
        self.cf.append((header, out))

    def tex(self, insts):
        out = []
        for s in insts:
            out.append('    %-2d %s' % (self.n, s))
            self.n += 1
        self.cf.append(('TEX:', out))

    def text(self, prologue, exports, start_cf=0):
        lines = list(prologue)
        i = start_cf
        for kind, body in self.cf:
            lines.append('%02d %s' % (i, kind))
            lines.extend(body)
            i += 1
        for e in exports:
            lines.append('%02d %s' % (i, e))
            i += 1
        lines.append('END_OF_PROGRAM')
        return '\n'.join(lines) + '\n'


def dot4(dst, a, b, slot='x'):
    g = []
    for c in 'xyzw':
        d = dst if c == slot else '____'
        g.append('%s: DOT4 %s, %s.%s, %s.%s' % (c, d, a, c, b, c))
    return g


def vec_op(op, dst, *srcs, comps='xyz'):
    g = []
    for c in comps:
        args = []
        for s in srcs:
            if isinstance(s, tuple):
                args.append('%s.%s' % s)
            elif s.startswith('(') or s.endswith('f') or s.startswith('-(') or s == '-1.0f':
                args.append(s)
            elif s.startswith('-'):
                args.append('-%s.%s' % (s[1:], c))
            else:
                args.append('%s.%s' % (s, c))
        g.append('%s: %s %s.%s, %s' % (c, op, dst, c, ', '.join(args)))
    return g


#-----------------------------------------------------------------------------
# Vertex programs
#-----------------------------------------------------------------------------
# Inputs:
#   R1 aPosition, R2 aNormal, R3 aTexCoord, R4 aColour,
#   (R5 aBoneIndex, R6 aBoneWeight when skinned/weighted)
# Scratch:
#   R10 clipPos, R11 worldPos, R12 worldNormal,
#   R13 param0 (bumpUV, fog, 1), R14 param2 (refractXYW),
#   R15 param3 (normWorldNormal), R16 param4 (vertToEye),
#   R17 scalar scratch,
#   R20..R22 object-to-world rows, R23..R25 skinning scratch

def vs_rows_unskinned():
    return [
        vec_op('MOV', 'R20', 'C58', comps='xyzw'),
        vec_op('MOV', 'R21', 'C59', comps='xyzw'),
        vec_op('MOV', 'R22', 'C60', comps='xyzw'),
    ]


def vs_rows_rigid():
    g = [
        ['x: MUL R25.x, R5.x, %s' % flit(255.0)],
        ['x: MOVA_FLOOR R25.x, R25.x'],
    ]
    for dst, base in (('R20', 64), ('R21', 117), ('R22', 170)):
        g.append(['%s: MOV %s.%s, C%d[AR.x].%s' % (c, dst, c, base, c) for c in 'xyzw'])
    return g


def vs_rows_weighted():
    g = [
        ['x: MOV R23.x, R6.x', 'y: MOV R23.y, R6.y', 'z: ADD R23.z, 1.0f, -R6.x'],
        ['z: ADD R23.z, R23.z, -R6.y'],
        vec_op('MUL', 'R24', 'R5', flit(255.0)),
        vec_op('MIN', 'R24', 'R24', flit(52.0)),
    ]
    for k, w in enumerate('xyz'):
        g.append(['x: MOVA_FLOOR R25.x, R24.%s' % w])
        for dst, base in (('R20', 64), ('R21', 117), ('R22', 170)):
            if k == 0:
                g.append(['%s: MUL %s.%s, C%d[AR.x].%s, R23.%s' % (c, dst, c, base, c, w)
                          for c in 'xyzw'])
            else:
                g.append(['%s: MULADD %s.%s, C%d[AR.x].%s, R23.%s, %s.%s'
                          % (c, dst, c, base, c, w, dst, c) for c in 'xyzw'])
    return g


def vertex_program(kind):
    p = Prog()
    if kind == 'unskinned':
        p.alu(vs_rows_unskinned(), header='ALU:')
        clip_mats = ('C4', 'C5', 'C6', 'C7')
        clip_src = 'R1'
        attribs = [('aPosition', 'vec4', 0), ('aNormal', 'vec4', 1),
                   ('aTexCoord', 'vec4', 2), ('aColour', 'vec4', 3)]
    elif kind == 'skinned':
        p.alu(vs_rows_rigid(), header='ALU: USES_WATERFALL')
        clip_mats = ('C8', 'C9', 'C10', 'C11')
        clip_src = 'R11'
        attribs = [('aPosition', 'vec4', 0), ('aNormal', 'vec4', 1),
                   ('aTexCoord', 'vec4', 2), ('aColour', 'vec4', 3),
                   ('aBoneIndex', 'vec4', 4)]
    elif kind == 'weighted':
        p.alu(vs_rows_weighted(), header='ALU: USES_WATERFALL')
        clip_mats = ('C8', 'C9', 'C10', 'C11')
        clip_src = 'R11'
        attribs = [('aPosition', 'vec4', 0), ('aNormal', 'vec4', 1),
                   ('aTexCoord', 'vec4', 2), ('aColour', 'vec4', 3),
                   ('aBoneIndex', 'vec4', 4), ('aBoneWeight', 'vec4', 5)]
    else:
        raise ValueError(kind)

    alu2 = [
        # World position R11 = mul4x3(R1, R20..R22)
        dot4('R11.x', 'R1', 'R20', slot='x'),
        dot4('R11.y', 'R1', 'R21', slot='y'),
        dot4('R11.z', 'R1', 'R22', slot='z'),
        ['w: MOV R11.w, 1.0f'],
        # Clip position R10
        dot4('R10.x', clip_src, clip_mats[0], slot='x'),
        dot4('R10.y', clip_src, clip_mats[1], slot='y'),
        dot4('R10.z', clip_src, clip_mats[2], slot='z'),
        dot4('R10.w', clip_src, clip_mats[3], slot='w'),
        # World normal R12 = mul3x3(R2, R20..R22) -> normalized R15
        dot4('R12.x', 'R2', 'R20', slot='x'),
        dot4('R12.y', 'R2', 'R21', slot='y'),
        dot4('R12.z', 'R2', 'R22', slot='z'),
        ['w: MOV R12.w, 0.0f'],
        dot4('R17.x', 'R12', 'R12', slot='x'),
        ['x: MAX R17.x, R17.x, %s' % flit(1e-8)],
        ['t: RECIPSQRT_IEEE R17.y, R17.x'],
        vec_op('MUL', 'R15', 'R12', ('R17', 'y')) + ['w: MOV R15.w, 0.0f'],
        # Eye vector R16 = normalize(cEyePos - worldPos)
        vec_op('ADD', 'R16', 'C2', '-R11') + ['w: MOV R16.w, 0.0f'],
        dot4('R17.x', 'R16', 'R16', slot='x'),
        ['x: MAX R17.x, R17.x, %s' % flit(1e-8)],
        ['t: RECIPSQRT_IEEE R17.y, R17.x'],
        vec_op('MUL', 'R16', 'R16', ('R17', 'y')) + ['w: MOV R16.w, 0.0f'],
        # Bump texcoord + fog -> R13 (PARAM0)
        dot4('R13.x', 'R3', 'C48', slot='x'),
        dot4('R13.y', 'R3', 'C49', slot='y'),
        ['x: ADD R17.x, C16.x, -R10.w'],
        ['x: MUL R17.x, R17.x, C16.y'],
        ['x: MAX R17.x, R17.x, C16.z'],
        ['z: MIN R13.z, R17.x, 1.0f', 'w: MOV R13.w, 1.0f'],
        # vRefractXYW -> R14 (PARAM2): ((x+w)*0.5, (-y+w)*0.5, w, 1)
        ['x: ADD R14.x, R10.x, R10.w',
         'y: ADD R14.y, -R10.y, R10.w',
         'z: MOV R14.z, R10.w',
         'w: MOV R14.w, 1.0f'],
        ['x: MUL R14.x, R14.x, 0.5f',
         'y: MUL R14.y, R14.y, 0.5f'],
    ]
    p.alu(alu2, header='ALU:')

    prologue = [
        '; refract%s.vsh - GENERATED by tools/gen_refract_programs.py; do not edit.' % ('' if kind == 'unskinned' else kind),
        '',
        '; $MODE = "UniformRegister"',
        '',
    ]
    for idx, (aname, atype, aloc) in enumerate(attribs):
        prologue += [
            '; $ATTRIB_VARS[%d].name = "%s"' % (idx, aname),
            '; $ATTRIB_VARS[%d].type = "%s"' % (idx, atype),
            '; $ATTRIB_VARS[%d].location = %d' % (idx, aloc),
        ]
    prologue += [
        '',
        '; $SPI_VS_OUT_CONFIG.VS_EXPORT_COUNT = 4',
        '; $NUM_SPI_VS_OUT_ID = 2',
        '; $SPI_VS_OUT_ID[0].SEMANTIC_0 = 0',
        '; $SPI_VS_OUT_ID[0].SEMANTIC_1 = 1',
        '; $SPI_VS_OUT_ID[0].SEMANTIC_2 = 2',
        '; $SPI_VS_OUT_ID[0].SEMANTIC_3 = 3',
        '; $SPI_VS_OUT_ID[1].SEMANTIC_0 = 4',
        '',
        '00 CALL_FS NO_BARRIER',
    ]
    exports = [
        'EXP_DONE: POS0, R10.xyzw',
        'EXP: PARAM0, R13.xyzw',
        'EXP: PARAM1, R4.xyzw',
        'EXP: PARAM2, R14.xyzw',
        'EXP: PARAM3, R15.xyzw',
        'EXP_DONE: PARAM4, R16.xyzw NO_BARRIER',
    ]
    return p.text(prologue, exports, start_cf=1)


#-----------------------------------------------------------------------------
# Pixel programs
#-----------------------------------------------------------------------------
# Interpolators:
#   R0 (sem 0): (bumpU, bumpV, fogFactor, 1.0)
#   R1 (sem 1): aColour (vertex color or 1,1,1,1)
#   R2 (sem 2): vRefractXYW
#   R3 (sem 3): worldNormal (e1)
#   R4 (sem 4): worldVertToEye (e1)
# Scratch:
#   R5  normal sample (t0) / unpacked XY + alpha in w
#   R6  tint tex sample (t2)
#   R7..R10 refract samples / output R7
#   R11 uvWarp, R12..R16 blur UVs / envmap / scratch

UV_MIN = flit(0.002)
UV_MAX = flit(0.998)
W_4_9 = flit(4.0 / 9.0)
W_2_9 = flit(2.0 / 9.0)
W_1_9 = flit(1.0 / 9.0)


def clamp_uv_xy(reg):
    return [
        ['x: MAX %s.x, %s.x, %s' % (reg, reg, UV_MIN),
         'y: MAX %s.y, %s.y, %s' % (reg, reg, UV_MIN)],
        ['x: MIN %s.x, %s.x, %s' % (reg, reg, UV_MAX),
         'y: MIN %s.y, %s.y, %s' % (reg, reg, UV_MAX)],
    ]


def pixel_program(blur, envmap):
    p = Prog()

    # 00 TEX: sample normal map (t0, s0) and tint texture (t2, s2)
    p.tex([
        'SAMPLE R5.xyzw, R0.xy0x, t0, s0',
        'SAMPLE R6.xyzw, R0.xy0x, t2, s2',
    ])

    # 01 ALU: perturb UVs (plus envmap reflection CUBE if envmap=1)
    alu1 = [
        # Unpack normal xy: [0,1] -> [-1,1]
        ['x: MULADD R5.x, R5.x, %s, -1.0f' % flit(2.0),
         'y: MULADD R5.y, R5.y, %s, -1.0f' % flit(2.0)],
        # scale = normal.w * color.w * refractAmount
        ['z: MUL R17.z, R5.w, R1.w'],
        ['z: MUL R17.z, R17.z, C1.x'],
        # offset = nXY * scale -> R17.xy
        ['x: MUL R17.x, R5.x, R17.z',
         'y: MUL R17.y, R5.y, R17.z'],
        # ooW = 1 / vRefractXYW.z
        ['t: RECIP_IEEE R17.w, R2.z'],
        # uvNoWarp = R2.xy * ooW -> R11.xy
        ['x: MUL R11.x, R2.x, R17.w',
         'y: MUL R11.y, R2.y, R17.w'],
        # uvWarp = uvNoWarp + offset (matching Valve + normal.xy * scale!)
        ['x: ADD R11.x, R11.x, R17.x',
         'y: ADD R11.y, R11.y, R17.y'],
    ]

    if blur == 0:
        alu1 += clamp_uv_xy('R11')
    else:
        # 4 polyphase tap locations packed in R11 (tap0), R12 (tap1), R13 (tap2), R14 (tap3)
        # C1.z = g_BlurFraction (1/512), C1.w = g_HalfBlurFraction (1/1024)
        #   tap0 = uv - (half, half)      -> R14
        #   tap1 = uv + (full, -half)     -> R15
        #   tap2 = uv + (-full, half)     -> R16 (stored in R12)
        #   tap3 = uv + (full, full)      -> R13
        alu1 += [
            ['x: ADD R14.x, R11.x, -C1.w',
             'y: ADD R14.y, R11.y, -C1.w'],
            ['x: ADD R15.x, R11.x, C1.z',
             'y: ADD R15.y, R11.y, -C1.w'],
            ['x: ADD R12.x, R11.x, -C1.w',
             'y: ADD R12.y, R11.y, C1.z'],
            ['x: ADD R13.x, R11.x, C1.z',
             'y: ADD R13.y, R11.y, C1.z'],
        ]
        # Wait: Valve's refract_ps2x.fxc line 148-151 offsets:
        #   upper_2x2 = uv + (-half, -half) -> R14
        #   right_1x2 = uv + (+full, -half) -> R15
        #   lower_2x1 = uv + (-half, +full) -> R12
        #   singleton = uv + (+full, +full) -> R13
        alu1 += clamp_uv_xy('R14')
        alu1 += clamp_uv_xy('R15')
        alu1 += clamp_uv_xy('R12')
        alu1 += clamp_uv_xy('R13')

    if envmap:
        # Compute reflection of eye vector (R4) across worldNormal (R3):
        # First normalize both (linear interpolation can un-normalize), then
        #   R = 2 * dot(N, V) * N - V
        # Wait: note refract_ps2x.fxc uses tangent-space normal or worldNormal;
        # Wait! On refract_ps2x.fxc:
        #   float3 worldSpaceNormal = Vec3TangentToWorld( vNormal.xyz, i.vWorldNormal, i.vWorldTangent, i.vWorldBinormal );
        #Wait - wait: in our vertex format we don't have per-vertex tangent for models/brushes unless we request it, OR wait:
        # Look at plan: we didn't add tangent attributes; we normalize N = R3 and V = R4 and reflect across N = R3!
        # Wait: actually let's make sure N (R3) and V (R4) use registers that don't clobber R12/R13/R14/R15 if blur==1!
        # Let's store CUBE coords in R16.xyz (using R18, R19 as scratch)!
        alu1 += [
            ['w: MOV R3.w, 0.0f'],
            ['w: MOV R4.w, 0.0f'],
            dot4('R18.x', 'R3', 'R3', slot='x'),
            ['x: MAX R18.x, R18.x, %s' % flit(1e-8)],
            ['t: RECIPSQRT_IEEE R18.y, R18.x'],
            vec_op('MUL', 'R18', 'R3', ('R18', 'y')) + ['w: MOV R18.w, 0.0f'],
            dot4('R19.x', 'R4', 'R4', slot='x'),
            ['x: MAX R19.x, R19.x, %s' % flit(1e-8)],
            ['t: RECIPSQRT_IEEE R19.y, R19.x'],
            vec_op('MUL', 'R19', 'R4', ('R19', 'y')) + ['w: MOV R19.w, 0.0f'],
            dot4('R17.x', 'R18', 'R19', slot='x'),
            ['y: ADD R17.y, R17.x, R17.x'],
            vec_op('MULADD', 'R18', 'R18', ('R17', 'y'), '-R19'),
            ['x: CUBE R19.x, R18.z, R18.y',
             'y: CUBE R19.y, R18.z, R18.x',
             'z: CUBE R19.z, R18.x, R18.z',
             'w: CUBE R19.w, R18.y, R18.z'],
            ['t: RECIP_IEEE R17.x, |R19|.z'],
            ['x: MULADD R16.x, R19.y, R17.x, %s' % flit(1.5),
             'y: MULADD R16.y, R19.x, R17.x, %s' % flit(1.5),
             'z: MOV R16.z, R19.w'],
        ]

    p.alu(alu1, header='ALU:')

    # 02 TEX: sample refraction FB (1 or 4 taps) + optional envmap
    tex2 = []
    if blur == 0:
        tex2.append('SAMPLE R7.xyzw, R11.xy0x, t1, s1')
    else:
        tex2 += [
            'SAMPLE R7.xyzw, R14.xy0x, t1, s1',
            'SAMPLE R8.xyzw, R15.xy0x, t1, s1',
            'SAMPLE R9.xyzw, R12.xy0x, t1, s1',
            'SAMPLE R10.xyzw, R13.xy0x, t1, s1',
        ]
    if envmap:
        tex2.append('SAMPLE R18.xyzw, R16.xyzx, t3, s3')
    p.tex(tex2)

    # 03 ALU: combine blur taps, apply tint & vertex modulation, envmap, fog, output alpha
    alu3 = []
    if blur:
        alu3 += [
            vec_op('MUL', 'R7', 'R7', W_4_9),
            vec_op('MULADD', 'R7', 'R8', W_2_9, 'R7'),
            vec_op('MULADD', 'R7', 'R9', W_2_9, 'R7'),
            vec_op('MULADD', 'R7', 'R10', W_1_9, 'R7'),
        ]
    # Modulate by tint texture (R6), C2 refractTint (pre-scaled by 2 if tintTex), and R1 vertex color
    alu3 += [
        vec_op('MUL', 'R7', 'R7', 'R6'),
        vec_op('MUL', 'R7', 'R7', 'C2'),
        vec_op('MUL', 'R7', 'R7', 'R1') + ['w: MUL R7.w, R5.w, R1.w'],
    ]

    if envmap:
        # spec = R18.rgb * R5.w * C3.rgb
        # spec = lerp(spec, spec*spec, C3.w)
        # grey = dot(spec, (0.299, 0.587, 0.114))
        # spec = lerp(grey, spec, C4.rgb)
        # R7.rgb += spec
        alu3 += [
            vec_op('MUL', 'R18', 'R18', ('R5', 'w')),
            vec_op('MUL', 'R18', 'R18', 'C3'),
            vec_op('MUL', 'R19', 'R18', 'R18'),
            vec_op('ADD', 'R19', 'R19', '-R18'),
            vec_op('MULADD', 'R18', 'R19', ('C3', 'w'), 'R18'),
            ['x: MUL R17.x, R18.x, %s' % flit(0.299)],
            ['x: MULADD R17.x, R18.y, %s, R17.x' % flit(0.587)],
            ['x: MULADD R17.x, R18.z, %s, R17.x' % flit(0.114)],
            ['x: ADD R19.x, R18.x, -R17.x',
             'y: ADD R19.y, R18.y, -R17.x',
             'z: ADD R19.z, R18.z, -R17.x'],
            ['x: MULADD R18.x, R19.x, C4.x, R17.x',
             'y: MULADD R18.y, R19.y, C4.y, R17.x',
             'z: MULADD R18.z, R19.z, C4.z, R17.x'],
            vec_op('ADD', 'R7', 'R7', 'R18'),
        ]

    # Scene fog toward C0
    alu3 += latte_fog.blend('R7', 'R17', 'R0.z')
    p.alu(alu3, header='ALU:')

    name = 'refract_b%d_e%d' % (blur, envmap)
    n_inputs = 5 if envmap else 3
    samplers = [
        ('sNormal', 'Sampler2D', 0),
        ('sRefract', 'Sampler2D', 1),
        ('sTintTex', 'Sampler2D', 2),
    ]
    if envmap:
        samplers.append(('sEnvMap', 'SamplerCube', 3))

    prologue = [
        '; %s.psh - GENERATED by tools/gen_refract_programs.py; do not edit.' % name,
        '; BLUR %d, CUBEMAP %d' % (blur, envmap),
        '',
        '; $MODE = "UniformRegister"',
        '',
        '; $NUM_SPI_PS_INPUT_CNTL = %d' % n_inputs,
    ]
    for idx in range(n_inputs):
        prologue += [
            '; $SPI_PS_INPUT_CNTL[%d].SEMANTIC = %d' % (idx, idx),
            '; $SPI_PS_INPUT_CNTL[%d].DEFAULT_VAL = 1' % idx,
        ]
    prologue.append('')
    for idx, (sname, stype, sloc) in enumerate(samplers):
        prologue += [
            '; $SAMPLER_VARS[%d].name = "%s"' % (idx, sname),
            '; $SAMPLER_VARS[%d].type = "%s"' % (idx, stype),
            '; $SAMPLER_VARS[%d].location = %d' % (idx, sloc),
        ]
    prologue.append('')
    return name + '.psh', p.text(prologue, ['EXP_DONE: PIX0, R7.xyzw'])


def main():
    names = []
    for kind, vname in (('unskinned', 'refract.vsh'),
                        ('skinned', 'refractskinned.vsh'),
                        ('weighted', 'refractweighted.vsh')):
        names.append(vname)
        with open(os.path.join(DIR, vname), 'w', newline='\n') as f:
            f.write(vertex_program(kind))

    for blur in (0, 1):
        for envmap in (0, 1):
            pname, text = pixel_program(blur, envmap)
            names.append(pname)
            with open(os.path.join(DIR, pname), 'w', newline='\n') as f:
                f.write(text)

    print('wrote %d refract programs' % len(names))
    sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
    import latte_readport_check
    latte_readport_check.fix_files([os.path.join(DIR, n) for n in names])
    print('legalised %d refract programs' % len(names))


if __name__ == '__main__':
    main()
