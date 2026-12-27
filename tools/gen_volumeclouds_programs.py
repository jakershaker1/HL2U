#!/usr/bin/env python3
"""Generate the VolumeClouds Latte programs.

HL2U: Valve's VolumeClouds (volume_clouds_vs20.fxc / volume_clouds_ps2x.fxc),
the storm over the Citadel in Episode Two's sky (models/props_combine/
combine_citadelcloud*.vmt).

  volumeclouds.vsh          unskinned       (dynamic index 0)
  volumecloudsskinned.vsh   one rigid bone  (dynamic 1)
  volumecloudsweighted.vsh  2-3 bones       (dynamic 2, 3)
  volumeclouds.psh

Three textures (inner, middle, outer) turn about the centre of the uv square at
4x, 2x and 1x speed. The pixel program walks ten layers from the highest down,
moving each texture along the tangent-space view vector (turned the same way)
by 0.005 per layer, and composites them front over back.

Vertex constants:
  C2       cEyePos          C4..C7  cModelViewProj    C8..C11 cViewProj
  C48      cos, sin of the inner angle, cos, sin of the middle one
  C49      cos, sin of the outer angle
           (Valve passes the angles and takes sin/cos per vertex; the shader's
           C++ half does it here, once per draw)
  C58..C60 cModel           C64..   bone rows

Interpolators: PARAM0..2 = (view.xy, uv.xy) for inner, middle, outer.

Colour: Valve reads the textures as sRGB, sums in linear light and writes sRGB.
This port has neither, so the texels are squared before the sum and the result
square-rooted: gamma 2.0 for 2.2, at a fraction of the instructions 30 pow()s
would take.
"""

import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from gen_refract_programs import (  # noqa: E402
    DIR, Prog, dot4, flit, vec_op, vs_rows_rigid, vs_rows_unskinned,
    vs_rows_weighted)

LAYERS = 10
STEP = 0.005

VARIANTS = {
    'volumeclouds': (vs_rows_unskinned, 'R5', []),
    'volumecloudsskinned': (vs_rows_rigid, 'R6', ['aBoneIndex']),
    'volumecloudsweighted': (vs_rows_weighted, 'R7', ['aBoneIndex', 'aBoneWeight']),
}


def normalise(reg, scratch='R17'):
    return [
        dot4(scratch + '.x', reg, reg, slot='x'),
        ['x: MAX %s.x, %s.x, %s' % (scratch, scratch, flit(1e-8))],
        ['t: RECIPSQRT_IEEE %s.y, %s.x' % (scratch, scratch)],
        vec_op('MUL', reg, reg, (scratch, 'y')),
    ]


def rotate(dst, dst_c, src, src_c, cos, sin):
    """(dot(p, (cos, -sin)), dot(p, (sin, cos))) - the fxc's mRotate."""
    a, b = dst_c
    x, y = src_c
    return [
        ['%s: MUL %s.%s, %s.%s, %s' % (a, dst, a, src, x, cos),
         '%s: MUL %s.%s, %s.%s, %s' % (b, dst, b, src, x, sin)],
        ['%s: MULADD %s.%s, -%s.%s, %s, %s.%s' % (a, dst, a, src, y, sin, dst, a),
         '%s: MULADD %s.%s, %s.%s, %s, %s.%s' % (b, dst, b, src, y, cos, dst, b)],
    ]


def tangent_space(p, rows, tan, bone_attribs):
    """Clip position R10, world position R11, the normalised N, S, T in
    R12..R14 and the normalised eye-to-vertex vector in R15. Emits the
    clauses up to N and S and returns the groups of the next one for the caller
    to extend."""
    p.alu(rows(), header='ALU: USES_WATERFALL' if bone_attribs else 'ALU:')
    clip_src = 'R11' if bone_attribs else 'R1'
    clip_base = 8 if bone_attribs else 4

    p.alu([
        dot4('R11.x', 'R1', 'R20', slot='x'),
        dot4('R11.y', 'R1', 'R21', slot='y'),
        dot4('R11.z', 'R1', 'R22', slot='z'),
        ['w: MOV R11.w, 1.0f'],
        dot4('R10.x', clip_src, 'C%d' % clip_base, slot='x'),
        dot4('R10.y', clip_src, 'C%d' % (clip_base + 1), slot='y'),
        dot4('R10.z', clip_src, 'C%d' % (clip_base + 2), slot='z'),
        dot4('R10.w', clip_src, 'C%d' % (clip_base + 3), slot='w'),
        # The model matrix without its translation, for N and S.
        vec_op('MOV', 'R26', tan) + ['w: MOV R26.w, 0.0f'],
        ['w: MOV R12.w, 0.0f'],
        dot4('R12.x', 'R2', 'R20', slot='x'),
        dot4('R12.y', 'R2', 'R21', slot='y'),
        dot4('R12.z', 'R2', 'R22', slot='z'),
        ['w: MOV R13.w, 0.0f'],
        dot4('R13.x', 'R26', 'R20', slot='x'),
        dot4('R13.y', 'R26', 'R21', slot='y'),
        dot4('R13.z', 'R26', 'R22', slot='z'),
    ])
    return [
        # T = cross( N, S ) * tangent.w (SkinPositionNormalAndTangentSpace)
        ['x: MUL R14.x, R12.y, R13.z',
         'y: MUL R14.y, R12.z, R13.x',
         'z: MUL R14.z, R12.x, R13.y'],
        ['x: MULADD R14.x, -R12.z, R13.y, R14.x',
         'y: MULADD R14.y, -R12.x, R13.z, R14.y',
         'z: MULADD R14.z, -R12.y, R13.x, R14.z'],
        vec_op('MUL', 'R14', 'R14', (tan, 'w')) + ['w: MOV R14.w, 0.0f'],
    ] + normalise('R12') + normalise('R13') + normalise('R14') + [
        vec_op('ADD', 'R15', 'R11', '-C2') + ['w: MOV R15.w, 0.0f'],
    ] + normalise('R15')


def vertex_program(name):
    rows, tan, bone_attribs = VARIANTS[name]
    p = Prog()
    # R16 tangent-space view vector, R18 uv - 0.5
    p.alu(tangent_space(p, rows, tan, bone_attribs) + [
        # Vec3WorldToTangentNormalized
        dot4('R16.x', 'R15', 'R13', slot='x'),
        dot4('R16.y', 'R15', 'R14', slot='y'),
        dot4('R16.z', 'R15', 'R12', slot='z'),
        ['w: MOV R16.w, 0.0f'],
    ] + normalise('R16'))

    half = flit(0.5)
    spin = [['x: ADD R18.x, R3.x, -0.5f', 'y: ADD R18.y, R3.y, -0.5f']]
    for reg, cos, sin in (('R27', 'C48.x', 'C48.y'),
                          ('R28', 'C48.z', 'C48.w'),
                          ('R29', 'C49.x', 'C49.y')):
        spin += rotate(reg, 'xy', 'R16', 'xy', cos, sin)
        spin += rotate(reg, 'zw', 'R18', 'xy', cos, sin)
        spin += [['z: ADD %s.z, %s.z, %s' % (reg, reg, half),
                  'w: ADD %s.w, %s.w, %s' % (reg, reg, half)]]
    p.alu(spin)

    attribs = ['aPosition', 'aNormal', 'aTexCoord', 'aColour'] + bone_attribs + ['aTangent']
    prologue = ['; %s.vsh - GENERATED by tools/gen_volumeclouds_programs.py; do not edit.' % name,
                '', '; $MODE = "UniformRegister"', '']
    for k, a in enumerate(attribs):
        prologue += ['; $ATTRIB_VARS[%d].name = "%s"' % (k, a),
                     '; $ATTRIB_VARS[%d].type = "vec4"' % k,
                     '; $ATTRIB_VARS[%d].location = %d' % (k, k)]
    prologue += ['', '; $SPI_VS_OUT_CONFIG.VS_EXPORT_COUNT = 2', '; $NUM_SPI_VS_OUT_ID = 1']
    prologue += ['; $SPI_VS_OUT_ID[0].SEMANTIC_%d = %d' % (k, k) for k in range(3)]
    prologue += ['', '00 CALL_FS NO_BARRIER']
    return p.text(prologue, ['EXP_DONE: POS0, R10.xyzw',
                             'EXP: PARAM0, R27.xyzw',
                             'EXP: PARAM1, R28.xyzw',
                             'EXP_DONE: PARAM2, R29.xyzw NO_BARRIER'], start_cf=1)


def pixel_program():
    # R0..R2 the interpolators; R4 the running colour, R4.w the running
    # "1 - alpha"; R5..R7 scratch; five layers at a time in R10..R24.
    p = Prog()
    p.alu([['x: MOV R4.x, 0.0f', 'y: MOV R4.y, 0.0f', 'z: MOV R4.z, 0.0f',
            'w: MOV R4.w, 1.0f']])
    order = list(range(LAYERS - 1, -1, -1))
    for at in range(0, LAYERS, 5):
        batch = order[at:at + 5]
        coords, samples = [], []
        for n, j in enumerate(batch):
            k = flit(STEP * j)
            for t in range(3):
                r = 10 + 3 * n + t
                coords += [
                    ['x: MULADD R%d.x, R%d.x, %s, R%d.z' % (r, t, k, t),
                     'y: MULADD R%d.y, R%d.y, %s, R%d.w' % (r, t, k, t)],
                    ['x: MAX R%d.x, R%d.x, 0.0f' % (r, r), 'y: MAX R%d.y, R%d.y, 0.0f' % (r, r)],
                    ['x: MIN R%d.x, R%d.x, 1.0f' % (r, r), 'y: MIN R%d.y, R%d.y, 1.0f' % (r, r)],
                ]
                samples.append('SAMPLE R%d.xyzw, R%d.xy0x, t%d, s%d' % (r, r, t, t))
        for i in range(0, len(coords), 24):
            p.alu(coords[i:i + 24])
        p.tex(samples)
        for n, j in enumerate(batch):
            inner, middle, outer = ('R%d' % (10 + 3 * n + t) for t in range(3))
            blend = min(max(j / (LAYERS - 1.0), 0.0), 1.0)
            exponent = 5.0 + (0.8625 - 5.0) * blend
            p.alu([
                # sRGB -> linear, as squares
                vec_op('MUL', inner, inner, inner),
                vec_op('MUL', middle, middle, middle),
                vec_op('MUL', outer, outer, outer),
                # rgb = sum of texel.rgb * texel.a
                vec_op('MUL', 'R5', inner, (inner, 'w')),
                vec_op('MULADD', 'R5', middle, (middle, 'w'), 'R5'),
                vec_op('MULADD', 'R5', outer, (outer, 'w'), 'R5'),
                # a = 1 - (1 - outer.a)(1 - middle.a)(1 - inner.a)
                ['x: ADD R6.x, 1.0f, -%s.w' % inner,
                 'y: ADD R6.y, 1.0f, -%s.w' % middle,
                 'z: ADD R6.z, 1.0f, -%s.w' % outer],
                ['x: MUL R6.x, R6.x, R6.y'],
                ['x: MUL R6.x, R6.x, R6.z'],
                ['x: ADD R6.x, 1.0f, -R6.x'],
                # 1 - saturate( pow( a, exponent ) )
                ['x: MAX R6.x, R6.x, %s' % flit(1e-6)],
                ['t: LOG_CLAMPED R6.y, R6.x'],
                ['y: MUL R6.y, R6.y, %s' % flit(exponent)],
                ['t: EXP_IEEE R6.z, R6.y'],
                ['z: MIN R6.z, R6.z, 1.0f'],
                ['w: ADD R6.w, 1.0f, -R6.z'],
                vec_op('MULADD', 'R4', 'R4', ('R6', 'w'), 'R5')
                + ['w: MUL R4.w, R4.w, R6.w'],
            ])
    # linear -> gamma: x * 1/sqrt( x )
    final = []
    for c in 'xyz':
        final += [['%s: MAX R5.%s, R4.%s, %s' % (c, c, c, flit(1e-8))],
                  ['t: RECIPSQRT_IEEE R7.%s, R5.%s' % (c, c)]]
    final += [vec_op('MUL', 'R4', 'R5', 'R7') + ['w: ADD R4.w, 1.0f, -R4.w']]
    p.alu(final)

    prologue = ['; volumeclouds.psh - GENERATED by tools/gen_volumeclouds_programs.py; do not edit.',
                '', '; $MODE = "UniformRegister"', '', '; $NUM_SPI_PS_INPUT_CNTL = 3']
    for k in range(3):
        prologue += ['; $SPI_PS_INPUT_CNTL[%d].SEMANTIC = %d' % (k, k),
                     '; $SPI_PS_INPUT_CNTL[%d].DEFAULT_VAL = 1' % k]
    prologue.append('')
    for k, n in enumerate(('sInner', 'sMiddle', 'sOuter')):
        prologue += ['; $SAMPLER_VARS[%d].name = "%s"' % (k, n),
                     '; $SAMPLER_VARS[%d].type = "Sampler2D"' % k,
                     '; $SAMPLER_VARS[%d].location = %d' % (k, k)]
    prologue.append('')
    return p.text(prologue, ['EXP_DONE: PIX0, R4.xyzw'])


def main():
    names = []
    for name in VARIANTS:
        names.append(name + '.vsh')
        with open(os.path.join(DIR, names[-1]), 'w', newline='\n') as f:
            f.write(vertex_program(name))
    names.append('volumeclouds.psh')
    with open(os.path.join(DIR, names[-1]), 'w', newline='\n') as f:
        f.write(pixel_program())
    import latte_readport_check
    latte_readport_check.fix_files([os.path.join(DIR, n) for n in names])
    print('wrote %d VolumeClouds programs' % len(names))


if __name__ == '__main__':
    main()
