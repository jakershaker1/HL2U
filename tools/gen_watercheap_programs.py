#!/usr/bin/env python3
"""Generate the cheap Water Latte programs.

HL2U. Valve draws water through Water_DX90 (stdshaders/water.cpp). Its cheap
path, DrawCheapWater, is watercheap_vs20.fxc / watercheap_ps2x.fxc: the
surface's normal map perturbs a world-space normal, the eye is reflected
through it into $envmap, and the reflection is either alpha-blended over the
scene by fresnel and distance (BLEND) or, with $forcecheap, lerped against
$fogcolor by fresnel and drawn opaque. This port takes the $forcecheap form
(wiiu_water.cpp explains why), so this script writes the BLEND 0 programs:

  watercheap.vsh       the vertex half (BLEND 0)
  watercheap.psh       FRESNEL 0, MULTITEXTURE 0      (static index 0)
  watercheapf.psh      FRESNEL 1, MULTITEXTURE 0      (static index 1)
  watercheapm.psh      FRESNEL 0, MULTITEXTURE 1      (static index 2)
  watercheapfm.psh     FRESNEL 1, MULTITEXTURE 1      (static index 3)

Vertex half (watercheap_vs20.fxc, BLEND 0):

  projPos              = mul( pos, cModelViewProj )
  worldPos             = mul( pos, cModel[0] )
  tangentSpaceTranspose = { mul3x3( tangentS, cModel[0] ),
                            mul3x3( tangentT, cModel[0] ),
                            mul3x3( normal,   cModel[0] ) }
  worldVertToEyeVector = cEyePos - worldPos          (VSHADER_VECT_SCALE is 1)
  normalMapTexCoord    = texcoord0                    (Valve's FIXME: no
                                                       $bumptransform here)
  vExtraBumpTexCoord   = ( (u+v)*0.1 + TexOffsets.x, (v-u)*0.1 + TexOffsets.y,
                           v*0.45 + TexOffsets.z,    u*0.45 + TexOffsets.w )
  fog                  = CalcFog( FOGTYPE_RANGE )

Pixel half (watercheap_ps2x.fxc, BLEND 0, HDRTYPE 0, NORMAL_DECODE_NONE):

  [MULTITEXTURE] n = 0.33 * ( tex( uv ) + tex( extra.xy ) + tex( extra.zw ) )
  [else]         n = tex( uv )
  n                = n * 2 - 1
  worldSpaceNormal = mul( n, tangentSpaceTranspose )   (not normalised)
  worldSpaceEye    = NormalizeWithCubemap( eyeVect )
  reflectVect      = CalcReflectionVectorUnnormalized( N, E ) = 2 (N.E) N - (N.N) E
  spec             = ENV_MAP_SCALE * texCUBE( envmap, reflectVect ) * g_ReflectTint
  [FRESNEL]        d = 1 - max( 0, E.N ); fresnel = d^5
  [else]           fresnel = g_ReflectTint.a
  spec             = lerp( g_WaterFogColor, spec, fresnel ); alpha 1
  FinalOutput( PIXELFOGTYPE 0 ): no pixel fog, so the fixed-function fog
  (FogToFogColor) takes it toward the scene fog colour by the vertex factor.

Differences from Valve, all HL2U:
  - NormalizeWithCubemap (the TEXTURE_NORMALIZATION_CUBEMAP_SIGNED lookup on
    s6) is an ALU normalise: the backend has no normalisation cubemap, and the
    cube only approximates this.
  - g_WaterFogColor is read from C4, not c0: the backend writes the scene fog
    colour to C0 on every draw (CommitFog), which is what the fixed-function
    fog this program emulates blends toward.
  - ENV_MAP_SCALE (cLightScale.z) is 1, its LDR value; the backend does not
    upload c30.
  - The fog factor is the port's convention for every program here:
    saturate( ( C16.x - projPos.w ) * C16.y ), from CommitFog's
    ( end, 1/(end-start) ) - Valve's RangeFog with w for z.

Constants. Vertex: C2 cEyePos, C4..C7 cModelViewProj, C16 fog, C51
TexOffsets (SHADER_SPECIFIC_CONST_3), C58..C60 cModel[0]. Pixel: C0 scene fog
colour (backend), C1 g_CheapWaterParams (BLEND only, unread here), C2
g_ReflectTint (.a = $reflectblendfactor), C4 g_WaterFogColor.
Samplers: s0 $envmap (cube), s1 $normalmap.

Interpolators: 0 normal-map texcoord .xy + fog factor .z, 1 vertex-to-eye,
2 world tangent S, 3 world tangent T, 4 world normal, 5 vExtraBumpTexCoord.

Run:  python tools/gen_watercheap_programs.py
"""
import os

DIR = os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', 'shaders', 'latte')


class Prog:
    """Collects CF clauses and numbers ALU groups / TEX instructions."""

    def __init__(self):
        self.cf = []     # (kind, payload)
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
    """DOT4 of a.xyzw and b.xyzw; the result lands in dst from `slot`."""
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
            if isinstance(s, tuple):        # (register, fixed component)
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
# R1 position, R2 normal, R3 texcoord, R4 tangent S, R5 tangent T.
#   R10 clip position     R11 world position    R12 world tangent S
#   R13 world tangent T   R14 world normal      R15 vertex-to-eye
#   R16 vExtraBumpTexCoord                      R17 fog / scratch
def vertex_program():
    p = Prog()
    p.alu([
        # mul( v.vPos, cModelViewProj )
        dot4('R10.x', 'R1', 'C4', slot='x'),
        dot4('R10.y', 'R1', 'C5', slot='y'),
        dot4('R10.z', 'R1', 'C6', slot='z'),
        dot4('R10.w', 'R1', 'C7', slot='w'),
        # worldPos = mul( v.vPos, cModel[0] )
        dot4('R11.x', 'R1', 'C58'),
        dot4('R11.y', 'R1', 'C59'),
        dot4('R11.z', 'R1', 'C60'),
        ['w: MOV R11.w, 1.0f'],
        # mul( v, (float3x3)cModel[0] ): the attributes' w is 0 (fetch select)
        dot4('R12.x', 'R4', 'C58'),
        dot4('R12.y', 'R4', 'C59'),
        dot4('R12.z', 'R4', 'C60'),
        ['w: MOV R12.w, 0.0f'],
        dot4('R13.x', 'R5', 'C58'),
        dot4('R13.y', 'R5', 'C59'),
        dot4('R13.z', 'R5', 'C60'),
        ['w: MOV R13.w, 0.0f'],
        dot4('R14.x', 'R2', 'C58'),
        dot4('R14.y', 'R2', 'C59'),
        dot4('R14.z', 'R2', 'C60'),
        ['w: MOV R14.w, 0.0f'],
        # worldVertToEyeVector = VSHADER_VECT_SCALE * ( cEyePos - worldPos )
        vec3('ADD', 'R15', 'C2', '-R11') + ['w: MOV R15.w, 0.0f'],
        # vExtraBumpTexCoord
        ['x: ADD R17.x, R3.x, R3.y', 'y: ADD R17.y, R3.y, -R3.x'],
        ['x: MULADD R16.x, R17.x, (0x3DCCCCCD, 0.1f), C51.x',
         'y: MULADD R16.y, R17.y, (0x3DCCCCCD, 0.1f), C51.y'],
        ['z: MULADD R16.z, R3.y, (0x3EE66666, 0.45f), C51.z',
         'w: MULADD R16.w, R3.x, (0x3EE66666, 0.45f), C51.w'],
        # fog factor: saturate( ( end - w ) / ( end - start ) )
        ['x: ADD R17.x, C16.x, -R10.w'],
        ['x: MUL R17.x, R17.x, C16.y'],
        ['x: MAX R17.x, R17.x, 0.0f'],
        ['x: MIN R3.z, R17.x, 1.0f'],
        ['w: MOV R3.w, 1.0f'],
    ])

    exports = [
        'EXP_DONE: POS0, R10.xyzw',
        'EXP: PARAM0, R3.xyzw',
        'EXP: PARAM1, R15.xyzw',
        'EXP: PARAM2, R12.xyzw',
        'EXP: PARAM3, R13.xyzw',
        'EXP: PARAM4, R14.xyzw',
        'EXP_DONE: PARAM5, R16.xyzw NO_BARRIER',
    ]
    attribs = ['aPosition', 'aNormal', 'aTexCoord', 'aTangentS', 'aTangentT']

    hdr = ['; watercheap.vsh - GENERATED by tools/gen_watercheap_programs.py; do not edit.',
           ';',
           '; The vertex half of cheap Water (watercheap_vs20.fxc, BLEND 0). See the',
           '; generator for the maths and the register layout.',
           '',
           '; $MODE = "UniformRegister"',
           '']
    for k, a in enumerate(attribs):
        hdr += ['; $ATTRIB_VARS[%d].name = "%s"' % (k, a),
                '; $ATTRIB_VARS[%d].type = "vec4"' % k,
                '; $ATTRIB_VARS[%d].location = %d' % (k, k)]
    hdr += ['',
            '; Six parameters: SPI_VS_OUT_ID[n] names the semantics of params 4n..4n+3.',
            '; $SPI_VS_OUT_CONFIG.VS_EXPORT_COUNT = 5',
            '; $NUM_SPI_VS_OUT_ID = 2']
    for k in range(6):
        hdr.append('; $SPI_VS_OUT_ID[%d].SEMANTIC_%d = %d' % (k // 4, k % 4, k))
    hdr.append('')
    return '\n'.join(hdr) + '\n' + p.text(exports, first=1,
                                          prologue=['00 CALL_FS NO_BARRIER'])


#-----------------------------------------------------------------------------
# Pixel programs
#-----------------------------------------------------------------------------
# R0 texcoord + fog, R1 vertex-to-eye, R2 tangent S, R3 tangent T, R4 normal,
# R5 vExtraBumpTexCoord.
#   R6 normal texel (then n)   R7, R8 extra normal texels
#   R9 world-space normal      R10 scalars        R11 world-space eye
#   R12 reflection vector      R13 cube face      R14 cube coordinates
#   R15 fresnel                R16 envmap sample  R17 scratch
def pixel_program(name, fresnel, multitexture):
    p = Prog()
    tex = ['SAMPLE R6.xyzw, R0.xy0x, t1, s1']
    if multitexture:
        tex += ['SAMPLE R7.xyzw, R5.xy0x, t1, s1',
                'SAMPLE R8.xyzw, R5.zw0x, t1, s1']
    p.tex(tex)

    alu = []
    if multitexture:
        # vNormal = 0.33 * ( vNormal + vNormal1 + vNormal2 )
        alu += [vec3('ADD', 'R6', 'R6', 'R7'),
                vec3('ADD', 'R6', 'R6', 'R8'),
                vec3('MUL', 'R6', 'R6', '(0x3EA8F5C3, 0.33f)')]
    alu += [
        # vNormal = 2 * vNormal - 1
        vec3('MUL', 'R6', 'R6', '(0x40000000, 2.0f)'),
        vec3('ADD', 'R6', 'R6', '-1.0f'),
        # worldSpaceNormal = mul( vNormal, tangentSpaceTranspose )
        vec3('MUL', 'R9', 'R2', ('R6', 'x')),
        vec3('MULADD', 'R9', 'R3', ('R6', 'y'), 'R9'),
        vec3('MULADD', 'R9', 'R4', ('R6', 'z'), 'R9') + ['w: MOV R9.w, 0.0f'],
        # worldSpaceEye = NormalizeWithCubemap( worldSpaceEyeVect )
        ['w: MOV R1.w, 0.0f'],
        dot4('R10.x', 'R1', 'R1'),
        ['t: RECIPSQRT_IEEE R10.y, R10.x'],
        vec3('MUL', 'R11', 'R1', ('R10', 'y')) + ['w: MOV R11.w, 0.0f'],
        # CalcReflectionVectorUnnormalized: 2 (N.E) N - (N.N) E
        dot4('R10.z', 'R9', 'R11'),
        dot4('R10.w', 'R9', 'R9'),
        ['x: ADD R10.x, R10.z, R10.z'],
        vec3('MUL', 'R12', 'R11', ('R10', 'w')),
        vec3('MULADD', 'R12', 'R9', ('R10', 'x'), '-R12'),
        # cube face and coordinates, as vertexlitenvmap.psh
        ['x: CUBE R13.x, R12.z, R12.y', 'y: CUBE R13.y, R12.z, R12.x',
         'z: CUBE R13.z, R12.x, R12.z', 'w: CUBE R13.w, R12.y, R12.z'],
        ['t: RECIP_IEEE R17.x, |R13|.z'],
        ['x: MULADD R14.x, R13.y, R17.x, (0x3FC00000, 1.5f)',
         'y: MULADD R14.y, R13.x, R17.x, (0x3FC00000, 1.5f)',
         'z: MOV R14.z, R13.w'],
    ]
    if fresnel:
        alu += [
            # flDotResult = 1 - max( 0, dot( worldSpaceEye, worldSpaceNormal ) )
            ['x: MAX R15.x, R10.z, 0.0f'],
            ['x: ADD R15.x, 1.0f, -R15.x'],
            # fresnel = d^2, squared, times d: d^5
            ['y: MUL R15.y, R15.x, R15.x'],
            ['y: MUL R15.y, R15.y, R15.y'],
            ['y: MUL R15.y, R15.y, R15.x'],
        ]
    else:
        # flFresnelFactor = g_ReflectTint.a
        alu += [['y: MOV R15.y, C2.w']]
    p.alu(alu)

    p.tex(['SAMPLE R16.xyzw, R14.xyzx, t0, s0'])

    p.alu([
        # specularLighting = ENV_MAP_SCALE * texCUBE(...) * g_ReflectTint
        vec3('MUL', 'R16', 'R16', 'C2'),
        # lerp( g_WaterFogColor, specularLighting, flFresnelFactor )
        vec3('ADD', 'R17', 'R16', '-C4'),
        vec3('MULADD', 'R16', 'R17', ('R15', 'y'), 'C4'),
        # fixed-function fog toward the scene fog colour (C0) by the vertex factor
        vec3('ADD', 'R17', 'R16', '-C0'),
        vec3('MULADD', 'R16', 'R17', ('R0', 'z'), 'C0') + ['w: MOV R16.w, 1.0f'],
    ])

    combo = 'FRESNEL %d, MULTITEXTURE %d' % (int(fresnel), int(multitexture))
    hdr = ['; %s.psh - GENERATED by tools/gen_watercheap_programs.py; do not edit.' % name,
           ';',
           '; The pixel half of cheap Water (watercheap_ps2x.fxc, BLEND 0, %s).' % combo,
           '; See the generator for the maths and the constant layout.',
           '',
           '; $MODE = "UniformRegister"',
           '',
           '; $NUM_SPI_PS_INPUT_CNTL = 6']
    for k in range(6):
        hdr += ['; $SPI_PS_INPUT_CNTL[%d].SEMANTIC = %d' % (k, k),
                '; $SPI_PS_INPUT_CNTL[%d].DEFAULT_VAL = 1' % k]
    hdr.append('')
    samplers = [('sEnvMap', 'SamplerCube', 0), ('sNormalMap', 'Sampler2D', 1)]
    for k, (n, t, loc) in enumerate(samplers):
        hdr += ['; $SAMPLER_VARS[%d].name = "%s"' % (k, n),
                '; $SAMPLER_VARS[%d].type = "%s"' % (k, t),
                '; $SAMPLER_VARS[%d].location = %d' % (k, loc)]
    hdr.append('')
    return '\n'.join(hdr) + '\n' + p.text(['EXP_DONE: PIX0, R16.xyzw'])


PIXEL = [  # (name, FRESNEL, MULTITEXTURE), in static-index order
    ('watercheap', False, False),
    ('watercheapf', True, False),
    ('watercheapm', False, True),
    ('watercheapfm', True, True),
]


def main():
    with open(os.path.join(DIR, 'watercheap.vsh'), 'w', newline='\n') as f:
        f.write(vertex_program())
    for name, fr, mt in PIXEL:
        with open(os.path.join(DIR, name + '.psh'), 'w', newline='\n') as f:
            f.write(pixel_program(name, fr, mt))
    print('wrote 1 vertex and %d pixel programs to' % len(PIXEL), os.path.normpath(DIR))


def legalise(names):
    """Real hardware's ALU read-port rules, which Cemu does not enforce
    (tools/latte_readport_check.py): bank swizzles, split groups, and
    USES_WATERFALL on AR-indexed clauses."""
    import sys as _sys
    _sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
    import latte_readport_check
    latte_readport_check.fix_files([os.path.join(DIR, n) for n in names])


if __name__ == '__main__':
    main()
    legalise(['watercheap.vsh'] + [p[0] + '.psh' for p in PIXEL])
