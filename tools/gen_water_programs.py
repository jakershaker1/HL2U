#!/usr/bin/env python3
"""Generate the full Water (Reflection + Refraction) Latte programs.

HL2U: Valve's Water_DX90 (water_vs20.fxc / water_ps2x.fxc / water_ps2x_helper.h).
DrawReflectionRefraction pass:
  Samples _rt_WaterReflection (s1) and _rt_WaterRefraction (s0).
  Normal map on s2.

Vertex programs:
  water.vsh   MULTITEXTURE 0 (static index 0)
  waterm.vsh  MULTITEXTURE 1 (static index 1)

Pixel programs:
  Static index = (refract ? 1 : 0) | (reflect ? 2 : 0) | (multitexture ? 4 : 0) | (abovewater ? 8 : 0)
  water_r{refract}_m{reflect}_t{multitexture}_a{abovewater}.psh
"""

import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import latte_fog  # noqa: E402

DIR = os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', 'shaders', 'latte')


class Prog:
    def __init__(self):
        self.cf = []
        self.n = 0

    def alu(self, groups):
        out = []
        for g in groups:
            lines = ['    %-2d %s' % (self.n, g[0])] + ['       ' + x for x in g[1:]]
            self.n += 1
            out.append('\n'.join(lines))
        self.cf.append(('ALU', out))

    def tex(self, insts):
        out = []
        for s in insts:
            out.append('    %-2d %s' % (self.n, s))
            self.n += 1
        self.cf.append(('TEX', out))

    def text(self, exports, first=0, prologue=()):
        lines = list(prologue)
        i = first
        for kind, body in self.cf:
            lines.append('%02d %s:' % (i, kind))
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


def vec3(op, dst, *srcs, comps='xyz'):
    g = []
    for c in comps:
        args = []
        for s in srcs:
            if isinstance(s, tuple):
                args.append('%s.%s' % s)
            elif s.startswith('(') or s.endswith('f'):
                args.append(s)
            elif s.startswith('-'):
                args.append('-%s.%s' % (s[1:], c))
            else:
                args.append('%s.%s' % (s, c))
        g.append('%s: %s %s.%s, %s' % (c, op, dst, c, ', '.join(args)))
    return g


#-----------------------------------------------------------------------------
# Vertex program
#-----------------------------------------------------------------------------
def vertex_program(multitexture):
    p = Prog()
    alu = [
        # vProjPos = mul( v.vPos, cModelViewProj )
        dot4('R10.x', 'R1', 'C4', slot='x'),
        dot4('R10.y', 'R1', 'C5', slot='y'),
        dot4('R10.z', 'R1', 'C6', slot='z'),
        dot4('R10.w', 'R1', 'C7', slot='w'),
        # vWorldPos = mul( v.vPos, cModel[0] )
        dot4('R11.x', 'R1', 'C58'),
        dot4('R11.y', 'R1', 'C59'),
        dot4('R11.z', 'R1', 'C60'),
        ['w: MOV R11.w, 1.0f'],
        # vWorldEyeVect = cEyePos - vWorldPos
        vec3('ADD', 'R12', 'C2', '-R11') + ['w: MOV R12.w, 0.0f'],
        # Tangent eye vector:
        # dot( vWorldEyeVect, v.vTangentS ), dot( ..., v.vTangentT ), dot( ..., vObjNormal )
        dot4('R13.x', 'R12', 'R4'),
        dot4('R13.y', 'R12', 'R5'),
        dot4('R13.z', 'R12', 'R2'),
        ['w: MOV R13.w, 0.0f'],
        # Bump texcoord:
        # dot( v.vBaseTexCoord, cBumpTexCoordTransform[0] / [1] )
        dot4('R14.x', 'R3', 'C48'),
        dot4('R14.y', 'R3', 'C49'),
        # Fog factor: saturate( ( C16.x - vProjPos.w ) * C16.y )
        ['x: ADD R17.x, C16.x, -R10.w'],
        ['x: MUL R17.x, R17.x, C16.y'],
        ['x: MAX R17.x, R17.x, C16.z'],
        ['z: MIN R14.z, R17.x, 1.0f', 'w: MOV R14.w, R10.w'],
        # Reflection & refraction projected coordinates:
        # R15.x = (R10.x + R10.w) * 0.5f  (reflect X / refract X)
        # R15.y = (R10.y + R10.w) * 0.5f  (reflect Y)
        # R15.z = (-R10.y + R10.w) * 0.5f (refract Y, inverted)
        # R15.w = R10.w                   (W)
        ['x: ADD R17.x, R10.x, R10.w',
         'y: ADD R17.y, R10.y, R10.w',
         'z: ADD R17.z, -R10.y, R10.w'],
        ['x: MUL R15.x, R17.x, (0x3F000000, 0.5f)',
         'y: MUL R15.y, R17.y, (0x3F000000, 0.5f)',
         'z: MUL R15.z, R17.z, (0x3F000000, 0.5f)',
         'w: MOV R15.w, R10.w'],
    ]
    if multitexture:
        alu += [
            ['x: ADD R17.x, R3.x, R3.y', 'y: ADD R17.y, R3.y, -R3.x'],
            ['x: MULADD R16.x, R17.x, (0x3DCCCCCD, 0.1f), C51.x',
             'y: MULADD R16.y, R17.y, (0x3DCCCCCD, 0.1f), C51.y'],
            ['z: MULADD R16.z, R3.y, (0x3EE66666, 0.45f), C51.z',
             'w: MULADD R16.w, R3.x, (0x3EE66666, 0.45f), C51.w'],
        ]
    else:
        alu += [['x: MOV R16.x, 0.0f', 'y: MOV R16.y, 0.0f',
                 'z: MOV R16.z, 0.0f', 'w: MOV R16.w, 0.0f']]
    p.alu(alu)

    exports = [
        'EXP_DONE: POS0, R10.xyzw',
        'EXP: PARAM0, R14.xyzw',
        'EXP: PARAM1, R13.xyzw',
        'EXP: PARAM2, R15.xyzw',
        'EXP_DONE: PARAM3, R16.xyzw NO_BARRIER',
    ]

    attribs = ['aPosition', 'aNormal', 'aTexCoord', 'aTangentS', 'aTangentT']
    hdr = ['; %s - GENERATED by tools/gen_water_programs.py; do not edit.' %
           ('waterm.vsh' if multitexture else 'water.vsh'),
           '; Full water vertex shader (MULTITEXTURE %d)' % int(multitexture),
           '',
           '; $MODE = "UniformRegister"',
           '']
    for k, a in enumerate(attribs):
        hdr += ['; $ATTRIB_VARS[%d].name = "%s"' % (k, a),
                '; $ATTRIB_VARS[%d].type = "vec4"' % k,
                '; $ATTRIB_VARS[%d].location = %d' % (k, k)]
    hdr += ['',
            '; $SPI_VS_OUT_CONFIG.VS_EXPORT_COUNT = 3',
            '; $NUM_SPI_VS_OUT_ID = 1']
    for k in range(4):
        hdr.append('; $SPI_VS_OUT_ID[0].SEMANTIC_%d = %d' % (k, k))
    hdr.append('')
    return '\n'.join(hdr) + '\n' + p.text(exports, first=1,
                                          prologue=['00 CALL_FS NO_BARRIER'])


#-----------------------------------------------------------------------------
# Pixel program
#-----------------------------------------------------------------------------
def pixel_program(bRefract, bReflect, bMultiTexture, bAboveWater):
    p = Prog()

    # Clause 00: compute unwarped screen coordinates
    p.alu([
        ['t: RECIP_IEEE R4.w, R2.w'],
        ['x: MUL R5.x, R2.x, R4.w',
         'y: MUL R5.y, R2.z, R4.w',
         'z: MUL R5.z, R2.y, R4.w'],
    ])

    # Clause 01: sample normal and unwarped refraction
    tex1 = ['SAMPLE R6.xyzw, R0.xy0x, t2, s2']
    if bMultiTexture:
        tex1 += ['SAMPLE R7.xyzw, R3.xy0x, t2, s2',
                 'SAMPLE R8.xyzw, R3.zw0x, t2, s2']
    if bRefract:
        tex1 += ['SAMPLE R9.xyzw, R5.xy0x, t0, s0']
    p.tex(tex1)

    # Clause 02: unpack normal, depth scale, and compute perturbed UVs
    alu2 = []
    if bMultiTexture:
        alu2 += [vec3('ADD', 'R6', 'R6', 'R7', comps='xyzw'),
                 vec3('ADD', 'R6', 'R6', 'R8', comps='xyzw'),
                 vec3('MUL', 'R6', 'R6', '(0x3EA8F5C3, 0.33f)', comps='xyzw')]
    alu2 += [
        vec3('MUL', 'R6', 'R6', '(0x40000000, 2.0f)'),
        vec3('ADD', 'R6', 'R6', '-1.0f'),
    ]
    if bRefract and bAboveWater:
        # Depth value from R9.w
        alu2 += [
            ['x: MOV R4.x, R9.w'],
            ['x: MUL R4.y, C5.x, R4.x',
             'y: MUL R4.z, C5.y, R4.x',
             'z: MUL R4.w, C5.z, R4.x',
             'w: MUL R17.w, C5.w, R4.x'],
        ]
    else:
        # Depth scale is 1.0
        alu2 += [
            ['x: MOV R4.x, 1.0f',
             'y: MOV R4.y, C5.x',
             'z: MOV R4.z, C5.y',
             'w: MOV R4.w, C5.z'],
            ['w: MOV R17.w, C5.w'],
        ]

    # Perturbed coordinates:
    # reflectUV.x = R5.x + R6.x * R4.y * R6.w
    # reflectUV.y = R5.z + R6.y * R4.z * R6.w
    # refractUV.x = R5.x + R6.x * R4.w * R6.w
    # refractUV.y = R5.y + R6.y * R17.w * R6.w
    alu2 += [
        ['x: MUL R17.x, R6.x, R6.w', 'y: MUL R17.y, R6.y, R6.w'],
        ['x: MULADD R12.x, R17.x, R4.y, R5.x',
         'y: MULADD R12.y, R17.y, R4.z, R5.z',
         'z: MULADD R12.z, R17.x, R4.w, R5.x',
         'w: MULADD R12.w, R17.y, R17.w, R5.y'],
    ]
    p.alu(alu2)

    # Clause 03: sample perturbed reflection & refraction
    tex3 = []
    if bRefract:
        tex3 += ['SAMPLE R10.xyzw, R12.zw0x, t0, s0']
    if bReflect:
        tex3 += ['SAMPLE R11.xyzw, R12.xy0x, t1, s1']
    if not tex3:
        # Fallback dummy sample
        tex3 += ['SAMPLE R10.xyzw, R0.xy0x, t2, s2']
    p.tex(tex3)

    # Clause 04: Fresnel, water fog, combine, scene fog
    alu4 = [
        # Normalize eye vector R1
        ['w: MOV R1.w, 0.0f'],
        dot4('R17.x', 'R1', 'R1'),
        ['t: RECIPSQRT_IEEE R17.y, R17.x'],
        vec3('MUL', 'R13', 'R1', ('R17', 'y')) + ['w: MOV R13.w, 0.0f'],
        # fNdotV = saturate(dot(vEye, vNormal))
        dot4('R17.z', 'R13', 'R6'),
        ['x: MAX R17.z, R17.z, 0.0f'],
        ['x: MIN R17.z, R17.z, 1.0f'],
        ['x: ADD R17.w, 1.0f, -R17.z'],
        # fFresnel = d^5
        ['x: MUL R14.x, R17.w, R17.w'],
        ['x: MUL R14.x, R14.x, R14.x'],
        ['x: MUL R14.x, R14.x, R17.w'],
    ]

    # Shoreline Fresnel scale: saturate( ( waterFogDepthValue - 0.05 ) * 20.0 ),
    # the depth from the perturbed refraction sample's alpha.
    if bRefract and bAboveWater:
        alu4 += [
            ['x: ADD R17.x, R10.w, -(0x3D4CCCCD, 0.05f)'],
            ['x: MUL R17.x, R17.x, (0x41A00000, 20.0f)'],
            ['x: MAX R17.x, R17.x, 0.0f'],
            ['x: MIN R17.x, R17.x, 1.0f'],
            ['x: MUL R14.x, R14.x, R17.x'],
        ]

    # Tint & water fog for refraction. From here the colours are in linear
    # light (gamma 2.0), as latte_fog's: the blends are Valve's linear ones.
    if bRefract:
        alu4 += [
            vec3('MUL', 'R10', 'R10', 'C1'),
            vec3('MUL', 'R10', 'R10', 'R10'),
        ]
        # The factor is in R17.w: the colour difference takes R17.xyz.
        if bAboveWater:
            # saturate( waterFogDepthValue - 0.05 ); the height-fog programs
            # (gen_heightfog_programs.py) write the depth to the target's alpha
            alu4 += [['w: ADD R17.w, R10.w, -(0x3D4CCCCD, 0.05f)']]
        else:
            # Underwater fog factor
            alu4 += [
                ['w: ADD R17.w, R0.w, -C7.x'],
                ['t: RECIP_IEEE R17.z, C7.y'],
                ['w: MUL R17.w, R17.w, R17.z'],
            ]
        alu4 += [
            ['w: MAX R17.w, R17.w, 0.0f'],
            ['w: MIN R17.w, R17.w, 1.0f'],
            vec3('MULADD', 'R17', 'C4', 'C4', '-R10'),
            vec3('MULADD', 'R10', 'R17', ('R17', 'w'), 'R10'),
        ]

    # Tint for reflection
    if bReflect:
        alu4 += [
            vec3('MUL', 'R11', 'R11', 'C2'),
            vec3('MUL', 'R11', 'R11', 'R11'),
        ]

    # Combine reflection and refraction
    if bReflect and bRefract:
        # result = lerp( vRefractColor, vReflectColor, fFresnel )
        alu4 += [
            vec3('ADD', 'R17', 'R11', '-R10'),
            vec3('MULADD', 'R16', 'R17', ('R14', 'x'), 'R10'),
        ]
    elif bReflect:
        alu4 += [vec3('MOV', 'R16', 'R11')]
    elif bRefract:
        alu4 += [vec3('MOV', 'R16', 'R10')]
    else:
        alu4 += [['x: MOV R16.x, 0.0f', 'y: MOV R16.y, 0.0f',
                  'z: MOV R16.z, 0.0f', 'w: MOV R16.w, 1.0f']]

    # Scene fog toward C0
    alu4 += latte_fog.blend('R16', 'R17', 'R0.z', squared=True) + [['w: MOV R16.w, 1.0f']]
    p.alu(alu4)

    combo_name = 'water_r%d_m%d_t%d_a%d' % (
        int(bRefract), int(bReflect), int(bMultiTexture), int(bAboveWater))

    hdr = ['; %s.psh - GENERATED by tools/gen_water_programs.py; do not edit.' % combo_name,
           '; Full water pixel shader (REFRACT %d, REFLECT %d, MULTITEXTURE %d, ABOVEWATER %d)' %
           (int(bRefract), int(bReflect), int(bMultiTexture), int(bAboveWater)),
           '',
           '; $MODE = "UniformRegister"',
           '',
           '; $NUM_SPI_PS_INPUT_CNTL = 4']
    for k in range(4):
        hdr += ['; $SPI_PS_INPUT_CNTL[%d].SEMANTIC = %d' % (k, k),
                '; $SPI_PS_INPUT_CNTL[%d].DEFAULT_VAL = 1' % k]
    hdr.append('')
    samplers = [('sRefract', 'Sampler2D', 0), ('sReflect', 'Sampler2D', 1), ('sNormal', 'Sampler2D', 2)]
    for k, (n, t, loc) in enumerate(samplers):
        hdr += ['; $SAMPLER_VARS[%d].name = "%s"' % (k, n),
                '; $SAMPLER_VARS[%d].type = "%s"' % (k, t),
                '; $SAMPLER_VARS[%d].location = %d' % (k, loc)]
    hdr.append('')
    return combo_name, '\n'.join(hdr) + '\n' + p.text(['EXP_DONE: PIX0, R16.xyzw'])


def main():
    names = ['water.vsh', 'waterm.vsh']
    with open(os.path.join(DIR, 'water.vsh'), 'w', newline='\n') as f:
        f.write(vertex_program(False))
    with open(os.path.join(DIR, 'waterm.vsh'), 'w', newline='\n') as f:
        f.write(vertex_program(True))

    for a in (0, 1):
        for t in (0, 1):
            for m in (0, 1):
                for r in (0, 1):
                    cname, text = pixel_program(r, m, t, a)
                    pname = cname + '.psh'
                    names.append(pname)
                    with open(os.path.join(DIR, pname), 'w', newline='\n') as f:
                        f.write(text)

    print('wrote %d water programs' % len(names))
    legalise(names)


def legalise(names):
    sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
    import latte_readport_check
    latte_readport_check.fix_files([os.path.join(DIR, n) for n in names])


if __name__ == '__main__':
    main()
