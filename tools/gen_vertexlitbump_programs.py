#!/usr/bin/env python3
"""Generate the bump-mapped VertexLitGeneric Latte programs.

HL2U. Valve draws a VertexLitGeneric material with a $bumpmap through
vertexlit_and_unlit_generic_bump_vs20.fxc / _ps2x.fxc
(vertexlitgeneric_dx9_helper.cpp, the bHasBump branch). The vertex half
transforms the normal and tangent S to world space, normalises them, and
computes the per-vertex light attenuations; the pixel half rebuilds the
world-space normal from the normal map and lights it per pixel - the ambient
cube (PixelShaderAmbientLight) plus four lights (PixelShaderDoLighting) - and
reflects the eye through it for the cubemap. This script writes the Latte
transcription of both halves:

  vertexlitbump.vsh          unskinned       (wiiu_vertexlit_vs, dynamic 0)
  vertexlitbumpskinned.vsh   one rigid bone  (dynamic 1)
  vertexlitbumpweighted.vsh  2-3 bones       (dynamic 2, 3)
  vertexlitbump.psh          CUBEMAP 0       (static index 2)
  vertexlitbumpenvmap.psh    CUBEMAP 1       (static index 3)

The three vertex programs differ only in where the object-to-world rows come
from (C58..C60, the bone named by aBoneIndex, or the weighted blend of up to
three bones - the same prologues as vertexlit*.vsh) and in how the clip
position is formed; everything after that is one body, so it is generated
rather than copied three times.

Vertex half (vertexlit_and_unlit_generic_bump_vs20.fxc):

  worldPos      = mul4x3( pos, model )
  worldNormal   = normalize( mul3x3( normal, model ) )
  worldTangentS = normalize( mul3x3( tangentS.xyz, model ) ), w = tangentS.w
  vertToEye     = normalize( cEyePos - worldPos )
  lightAtten[i] = GetVertexAttenForLight( worldPos, i )   (VertexAttenInternal)

The tangent arrives as VERTEX_USERDATA_SIZE(4) - studiorender's
CompressedUserData / UserData of the .vvd tangent S, sign in w - read from
VTX_OFFSET_USER_DATA as four big-endian floats (gx2_programcache.cpp).

Pixel half (vertexlit_and_unlit_generic_bump_ps2x.fxc, ps_2_b form):

  binormal       = cross( N, T.xyz ) * T.w
  tangentNormal  = normalTexel * 2 - 1
  worldNormal    = normalize( Vec3TangentToWorld( tangentNormal, N, T, B ) )
  diffuse        = PixelShaderAmbientLight( worldNormal, cAmbientCube )
                 + sum_i color_i * atten_i * saturate( dot( worldNormal,
                                       normalize( pos_i - worldPos ) ) )
  result         = base * diffuse
  [CUBEMAP]
  reflect        = CalcReflectionVectorUnnormalized( worldNormal, vertToEye )
  spec           = texCUBE( reflect ) * specularFactor * tint
  spec           = lerp( spec, spec*spec, contrast )
  spec           = lerp( dot( spec, lum ), spec, saturation )
  result        += spec

specularFactor is the normal map's alpha under $normalmapalphaenvmapmask and 1
otherwise (Valve's bump path has no $envmapmask or $basealphaenvmapmask).

Two port conventions are kept from vertexlit*.vsh / vertexlitenvmap.psh so
the bumped and plain model shaders agree:
  - the summed linear lighting is raised to 1/2.2 before it modulates the base
    texture (this port has no sRGB framebuffer write; Valve's hardware does
    that encode);
  - the vertex colour (white from studiorender unless the model has one)
    multiplies the result, and its alpha is the output alpha with the base's.
All four light slots are evaluated unconditionally (Valve picks a NUM_LIGHTS
combo); a disabled slot is black (CommitPixelShaderLighting in
shaderapiwiiu.cpp), so it adds nothing.

Constants. Vertex: Valve's standard registers (C2 eye, C4..C11 matrices, C16
fog, C27..C46 cLightInfo, C58.. model / bones). Pixel: C0 fog colour (the
backend's), C1.rgb envmap tint and C1.w $envmapcontrast, C2.z
$normalmapalphaenvmapmask, C3.rgb $envmapsaturation - as vertexlitenvmap.psh -
and, at Valve's own registers, C5..C10 the ambient cube
(SetPixelShaderStateAmbientLightCube( 5 )) and C13..C18 the light colours and
positions packed as common_vertexlitgeneric_dx9.h's PixelShaderLightInfo
(CommitPixelShaderLighting( 13 )).

Interpolators: 0 texcoord.xy + fog factor .z, 1 vertex colour, 2 world normal,
3 world tangent S (w = binormal sign), 4 world position, 5 vertex-to-eye,
6 the four light attenuations.

Run:  python tools/gen_vertexlitbump_programs.py
"""
import os

DIR = os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', 'shaders', 'latte')

INV_GAMMA = '(0x3EE8BA2F, 0.45454545454545453f)'
GAMMA = '(0x400CCCCD, 2.2f)'


def pow3(reg, tmp, exponent):
    """reg.xyz = reg.xyz ^ exponent, as exp2( log2( x ) * e )."""
    g = []
    for c in 'xyz':
        g += [['t: LOG_CLAMPED %s.%s, %s.%s' % (tmp, c, reg, c)],
              ['%s: MUL %s.%s, %s.%s, %s' % (c, tmp, c, tmp, c, exponent)],
              ['t: EXP_IEEE %s.%s, %s.%s' % (reg, c, tmp, c)]]
    return g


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

    def text(self, exports):
        lines = []
        i = 0
        for kind, body in self.cf:
            lines.append('%02d %s:' % (i, kind))
            lines.extend(body)
            i += 1
        for e in exports:
            lines.append('%02d %s' % (i, e))
            i += 1
        lines.append('END_OF_PROGRAM')
        return '\n'.join(lines) + '\n'


def dot4(dst, a, b, slot='x', nega=False):
    """DOT4 of a.xyzw and b.xyzw; the result lands in dst from `slot`."""
    g = []
    for c in 'xyzw':
        d = dst if c == slot else '____'
        g.append('%s: DOT4 %s, %s%s.%s, %s.%s' % (c, d, '-' if nega else '', a, c, b, c))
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
# Vertex programs
#-----------------------------------------------------------------------------
# R1 position, R2 normal, R3 texcoord, R4 colour, then the variant's
# bone attributes, then the tangent. Scratch from R10 up:
#   R10 clip position     R11 world position    R12 world normal
#   R13 world tangent S   R14 vertex-to-eye     R15 light attenuations
#   R16 lengths           R17 fog               R20..R22 object-to-world rows
#   R23..R25 skinning scratch                   R26 tangent with w = 0
#   R27..R29 light scratch
VARIANTS = {
    'vertexlitbump': dict(tangent='R5', bones=None),
    'vertexlitbumpskinned': dict(tangent='R6', bones='rigid'),
    'vertexlitbumpweighted': dict(tangent='R7', bones='weighted'),
}


def rows_unskinned():
    # cModel[0]: the model matrix, which vertexlit.vsh also reads at C58..C60.
    return [vec3('MOV', 'R20', 'C58', comps='xyzw'),
            vec3('MOV', 'R21', 'C59', comps='xyzw'),
            vec3('MOV', 'R22', 'C60', comps='xyzw')]


def rows_rigid():
    # vertexlitskinned.vsh: the bone index byte * 255 selects the bone's three
    # row registers, C64 / C117 / C170 [ index ].
    g = [['x: MUL R25.x, R5.x, (0x437F0000, 255.0f)'],
         ['x: MOVA_FLOOR R25.x, R25.x']]
    for dst, base in (('R20', 64), ('R21', 117), ('R22', 170)):
        g.append(['%s: MOV %s.%s, C%d[AR.x].%s' % (c, dst, c, base, c) for c in 'xyzw'])
    return g


def rows_weighted():
    # vertexlitweighted.vsh: w2 = 1 - w0 - w1, indices clamped to the 53
    # matrices the constant file holds, rows blended by weight.
    g = [['x: MOV R23.x, R6.x', 'y: MOV R23.y, R6.y', 'z: ADD R23.z, 1.0f, -R6.x'],
         ['z: ADD R23.z, R23.z, -R6.y'],
         vec3('MUL', 'R24', 'R5', '(0x437F0000, 255.0f)'),
         vec3('MIN', 'R24', 'R24', '(0x42500000, 52.0f)')]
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


def light_atten(i, out):
    """VertexAttenInternal( worldPos, i ) into R15.<out> (common_vs_fxc.h)."""
    b = 27 + 5 * i
    col, d, pos, spot, att = ('C%d' % (b + k) for k in range(5))
    return [
        # lightDir = pos - worldPos; dist^2; 1/dist; normalise
        vec3('ADD', 'R27', pos, '-R11') + ['w: MOV R27.w, 0.0f'],
        dot4('R28.x', 'R27', 'R27'),
        ['t: RECIPSQRT_IEEE R28.y, R28.x'],
        ['z: MUL R28.z, R28.x, R28.y'],
        vec3('MUL', 'R27', 'R27', ('R28', 'y')),
        # 1 / dot( atten.xyz, dst( d^2, 1/d ) ) = 1 / ( a0 + a1 d + a2 d^2 )
        ['x: MULADD R29.x, %s.y, R28.z, %s.x' % (att, att)],
        ['x: MULADD R29.x, %s.z, R28.x, R29.x' % att],
        ['t: RECIP_IEEE R29.y, R29.x'],
        # spot: saturate( pow( max( 0.0001, (dot(dir,-L) - stopdot2) * oodot ), exponent ) )
        ['x: DOT4 ____, -R27.x, %s.x' % d, 'y: DOT4 ____, -R27.y, %s.y' % d,
         'z: DOT4 R29.z, -R27.z, %s.z' % d, 'w: DOT4 ____, -R27.w, %s.w' % d],
        ['z: ADD R29.z, R29.z, -%s.z' % spot],
        ['z: MUL R29.z, R29.z, %s.w' % spot],
        ['z: MAX R29.z, R29.z, (0x38D1B717, 0.0001f)'],
        ['t: LOG_CLAMPED R29.w, R29.z'],
        ['w: MUL R29.w, R29.w, %s.x' % spot],
        ['t: EXP_IEEE R29.z, R29.w'],
        ['z: MIN R29.z, R29.z, 1.0f'],
        # lerp( atten, atten * spot, dir.w )
        ['w: ADD R29.w, 1.0f, -%s.w' % d],
        ['z: MULADD R29.z, R29.z, %s.w, R29.w' % d],
        ['z: MUL R29.z, R29.z, R29.y'],
        # lerp( that, 1, color.w ): directional lights are unattenuated
        ['w: ADD R29.w, 1.0f, -R29.z'],
        ['z: MULADD R29.z, R29.w, %s.w, R29.z' % col],
        ['%s: MOV R15.%s, R29.z' % (out, out)],
    ]


def vertex_program(name, v, worldpos=None):
    """worldpos: extra groups run on the skinned world position R11 before
    anything reads it (tools/gen_vortwarp_programs.py)."""
    tg = v['tangent']
    p = Prog()
    pro = {None: rows_unskinned, 'rigid': rows_rigid, 'weighted': rows_weighted}[v['bones']]()
    p.alu(pro)

    body = [
        vec3('MOV', 'R26', tg) + ['w: MOV R26.w, 0.0f'],
        # worldPos = mul4x3( pos, model )
        dot4('R11.x', 'R1', 'R20'),
        dot4('R11.y', 'R1', 'R21'),
        dot4('R11.z', 'R1', 'R22'),
        ['w: MOV R11.w, 1.0f'],
    ] + (worldpos or []) + [
        # worldNormal, worldTangentS = mul3x3( ..., model ) (their w is 0)
        dot4('R12.x', 'R2', 'R20'),
        dot4('R12.y', 'R2', 'R21'),
        dot4('R12.z', 'R2', 'R22'),
        ['w: MOV R12.w, 0.0f'],
        dot4('R13.x', 'R26', 'R20'),
        dot4('R13.y', 'R26', 'R21'),
        dot4('R13.z', 'R26', 'R22'),
        ['w: MOV R13.w, 0.0f'],
        # "Always normalize since flex path is controlled by runtime constant"
        dot4('R16.x', 'R12', 'R12'),
        ['t: RECIPSQRT_IEEE R16.y, R16.x'],
        vec3('MUL', 'R12', 'R12', ('R16', 'y')),
        dot4('R16.z', 'R13', 'R13'),
        ['t: RECIPSQRT_IEEE R16.w, R16.z'],
        vec3('MUL', 'R13', 'R13', ('R16', 'w')),
        # o.vWorldTangent = float4( worldTangentS.xyz, vTangent.w )
        ['w: MOV R13.w, %s.w' % tg],
    ]
    p.alu(body)

    if v['bones'] is None and not worldpos:
        # vertexlit.vsh's clip transform, so the bumped draw lands on exactly
        # the depth the plain one (and the depth pass) would.
        clip = [dot4('R10.%s' % c, 'R1', 'C%d' % (4 + k), slot=c)
                for k, c in enumerate('xyzw')]
    else:
        clip = [dot4('R10.%s' % c, 'R11', 'C%d' % (8 + k), slot=c)
                for k, c in enumerate('xyzw')]
    tail = clip + [
        # fog factor, as vertexlit.vsh: saturate( ( end - w ) / ( end - start ) )
        ['x: ADD R17.x, C16.x, -R10.w'],
        ['x: MUL R17.x, R17.x, C16.y'],
        ['x: MAX R17.x, R17.x, 0.0f'],
        ['x: MIN R3.z, R17.x, 1.0f'],
        # worldVertToEyeVector = normalize( cEyePos - worldPos )
        vec3('ADD', 'R14', 'C2', '-R11') + ['w: MOV R14.w, 0.0f'],
        dot4('R16.x', 'R14', 'R14'),
        ['t: RECIPSQRT_IEEE R16.y, R16.x'],
        vec3('MUL', 'R14', 'R14', ('R16', 'y')),
    ]
    p.alu(tail)
    for i, c in enumerate('xyzw'):
        p.alu(light_atten(i, c))

    exports = [
        'EXP_DONE: POS0, R10.xyzw',
        'EXP: PARAM0, R3.xyzw',
        'EXP: PARAM1, R4.xyzw',
        'EXP: PARAM2, R12.xyzw',
        'EXP: PARAM3, R13.xyzw',
        'EXP: PARAM4, R11.xyzw',
        'EXP: PARAM5, R14.xyzw',
        'EXP_DONE: PARAM6, R15.xyzw NO_BARRIER',
    ]

    attribs = ['aPosition', 'aNormal', 'aTexCoord', 'aColour']
    if v['bones'] == 'rigid':
        attribs += ['aBoneIndex']
    elif v['bones'] == 'weighted':
        attribs += ['aBoneIndex', 'aBoneWeight']
    attribs += ['aTangent']

    hdr = ['; %s.vsh - GENERATED by tools/gen_vertexlitbump_programs.py; do not edit.' % name,
           ';',
           '; The vertex half of VertexLitGeneric with $bumpmap',
           '; (vertexlit_and_unlit_generic_bump_vs20.fxc). See the generator for the',
           '; maths and the register layout.',
           '',
           '; $MODE = "UniformRegister"',
           '']
    for k, a in enumerate(attribs):
        hdr += ['; $ATTRIB_VARS[%d].name = "%s"' % (k, a),
                '; $ATTRIB_VARS[%d].type = "vec4"' % k,
                '; $ATTRIB_VARS[%d].location = %d' % (k, k)]
    hdr += ['',
            '; Seven parameters: SPI_VS_OUT_ID[n] names the semantics of params 4n..4n+3.',
            '; $SPI_VS_OUT_CONFIG.VS_EXPORT_COUNT = 6',
            '; $NUM_SPI_VS_OUT_ID = 2']
    for k in range(7):
        hdr.append('; $SPI_VS_OUT_ID[%d].SEMANTIC_%d = %d' % (k // 4, k % 4, k))
    hdr.append('')
    return '\n'.join(hdr) + '\n' + text_with_callfs(p, exports)


def text_with_callfs(p, exports):
    lines = ['00 CALL_FS NO_BARRIER']
    i = 1
    for kind, body in p.cf:
        lines.append('%02d %s:' % (i, kind))
        lines.extend(body)
        i += 1
    for e in exports:
        lines.append('%02d %s' % (i, e))
        i += 1
    lines.append('END_OF_PROGRAM')
    return '\n'.join(lines) + '\n'


#-----------------------------------------------------------------------------
# Pixel programs
#-----------------------------------------------------------------------------
# R0 texcoord + fog, R1 vertex colour, R2 world normal, R3 world tangent,
# R4 world position, R5 vertex-to-eye, R6 light attenuations.
#   R7 base             R8 normal texel / tangent-space normal
#   R9 binormal         R10 world-space (bumped) normal
#   R11 scalars         R12 diffuse lighting   R13 light vector
#   R14 scratch         R15 reflection         R16..R18 cube addressing
#   R17..R19 ambient selects                   R19 cube sample
#   R20..R22 envmap contrast / saturation
LIGHTS = [  # (colour components, position components) - PixelShaderLightInfo
    (('C13', 'x'), ('C13', 'y'), ('C13', 'z')),
    (('C15', 'x'), ('C15', 'y'), ('C15', 'z')),
    (('C17', 'x'), ('C17', 'y'), ('C17', 'z')),
    (('C13', 'w'), ('C14', 'w'), ('C15', 'w')),
]
LIGHT_POS = [
    (('C14', 'x'), ('C14', 'y'), ('C14', 'z')),
    (('C16', 'x'), ('C16', 'y'), ('C16', 'z')),
    (('C18', 'x'), ('C18', 'y'), ('C18', 'z')),
    (('C16', 'w'), ('C17', 'w'), ('C18', 'w')),
]


def pixel_light(i, atten):
    col, pos = LIGHTS[i], LIGHT_POS[i]
    return [
        # normalize( pos - worldPos )
        ['%s: ADD R13.%s, %s.%s, -R4.%s' % (c, c, pos[k][0], pos[k][1], c)
         for k, c in enumerate('xyz')] + ['w: MOV R13.w, 0.0f'],
        dot4('R11.z', 'R13', 'R13'),
        ['t: RECIPSQRT_IEEE R11.w, R11.z'],
        vec3('MUL', 'R13', 'R13', ('R11', 'w')),
        # DiffuseTerm: lerp( saturate(N.L), saturate(N.L * 0.5 + 0.5)^2, C4.x ), times vertex attenuation
        dot4('R11.x', 'R10', 'R13'),
        ['y: MAX R11.y, R11.x, 0.0f',
         'z: MULADD R11.z, R11.x, (0x3F000000, 0.5f), (0x3F000000, 0.5f)'],
        ['y: MIN R11.y, R11.y, 1.0f',
         'z: MAX R11.z, R11.z, 0.0f'],
        ['z: MIN R11.z, R11.z, 1.0f'],
        ['z: MUL R11.z, R11.z, R11.z'],
        ['z: ADD R11.z, R11.z, -R11.y'],
        ['x: MULADD R11.x, R11.z, C4.x, R11.y'],
        ['x: MUL R11.x, R11.x, R6.%s' % atten],
        ['%s: MULADD R12.%s, %s.%s, R11.x, R12.%s' % (c, c, col[k][0], col[k][1], c)
         for k, c in enumerate('xyz')],
    ]


def pixel_program(name, envmap, lighting=None, alpha=None, samplers2=()):
    """lighting( p ): emitted between the lights and the albedo, to change the
    linear diffuse sum R12. alpha: groups run on the result's R7.w.
    samplers2: the extra samplers those use (tools/gen_vortwarp_programs.py)."""
    p = Prog()
    p.tex(['SAMPLE R7.xyzw, R0.xy0x, t0, s0',
           'SAMPLE R8.xyzw, R0.xy0x, t3, s3'])
    p.alu([
        # tangentSpaceNormal = normalTexel * 2 - 1 (alpha kept: the mask)
        vec3('MUL', 'R8', 'R8', '(0x40000000, 2.0f)'),
        vec3('ADD', 'R8', 'R8', '-1.0f'),
        # vWorldBinormal = cross( N, T ) * T.w
        ['x: MUL R9.x, R2.y, R3.z', 'y: MUL R9.y, R2.z, R3.x', 'z: MUL R9.z, R2.x, R3.y'],
        ['x: MULADD R9.x, -R2.z, R3.y, R9.x', 'y: MULADD R9.y, -R2.x, R3.z, R9.y',
         'z: MULADD R9.z, -R2.y, R3.x, R9.z'],
        vec3('MUL', 'R9', 'R9', ('R3', 'w')),
        # Vec3TangentToWorld, then normalize
        vec3('MUL', 'R10', 'R3', ('R8', 'x')),
        vec3('MULADD', 'R10', 'R9', ('R8', 'y'), 'R10'),
        vec3('MULADD', 'R10', 'R2', ('R8', 'z'), 'R10') + ['w: MOV R10.w, 0.0f'],
        dot4('R11.x', 'R10', 'R10'),
        ['t: RECIPSQRT_IEEE R11.y, R11.x'],
        vec3('MUL', 'R10', 'R10', ('R11', 'y')),
        # PixelShaderAmbientLight: n^2 weights, the sign picks the cube face
        vec3('MUL', 'R14', 'R10', 'R10'),
        vec3('CNDGE', 'R17', ('R10', 'x'), 'C5', 'C6'),
        vec3('CNDGE', 'R18', ('R10', 'y'), 'C7', 'C8'),
        vec3('CNDGE', 'R19', ('R10', 'z'), 'C9', 'C10'),
        vec3('MUL', 'R12', 'R17', ('R14', 'x')),
        vec3('MULADD', 'R12', 'R18', ('R14', 'y'), 'R12'),
        vec3('MULADD', 'R12', 'R19', ('R14', 'z'), 'R12'),
    ])
    for i, c in enumerate('xyzw'):
        p.alu(pixel_light(i, c))
    if lighting:
        lighting(p)

    # albedo: the base (times the vertex colour, the port's convention) taken
    # to linear - Valve samples it with sRGB read - so that the result can be
    # summed as Valve sums it: albedo * diffuse + specular, in linear, then
    # encoded once (Valve's sRGB write; this port has none). For the diffuse
    # term alone that is exactly base * diffuse^(1/2.2), the vertexlit*.vsh
    # convention; it differs only in where the reflection is added.
    final = [vec3('MUL', 'R7', 'R7', 'R1', comps='xyzw')]
    final += pow3('R7', 'R14', GAMMA)
    final += [vec3('MUL', 'R7', 'R7', 'R12')]
    if envmap:
        final += [
            ['w: MOV R5.w, 0.0f'],
            # CalcReflectionVectorUnnormalized: 2 (N.E) N - (N.N) E
            dot4('R11.x', 'R10', 'R5'),
            dot4('R11.y', 'R10', 'R10'),
            ['x: ADD R11.x, R11.x, R11.x'],
            vec3('MUL', 'R15', 'R5', ('R11', 'y')),
            vec3('MULADD', 'R15', 'R10', ('R11', 'x'), '-R15'),
            # cube face and coordinates, as vertexlitenvmap.psh
            ['x: CUBE R16.x, R15.z, R15.y', 'y: CUBE R16.y, R15.z, R15.x',
             'z: CUBE R16.z, R15.x, R15.z', 'w: CUBE R16.w, R15.y, R15.z'],
            ['t: RECIP_IEEE R17.x, |R16|.z'],
            ['x: MULADD R18.x, R16.y, R17.x, (0x3FC00000, 1.5f)',
             'y: MULADD R18.y, R16.x, R17.x, (0x3FC00000, 1.5f)',
             'z: MOV R18.z, R16.w'],
        ]
    p.alu(final)

    if envmap:
        p.tex(['SAMPLE R19.xyzw, R18.xyzx, t1, s1'])
        p.alu(pow3('R19', 'R20', GAMMA) + [   # sRGB read of the envmap (LDR)
            # specularFactor: normalTexel.a under $normalmapalphaenvmapmask (C2.z)
            ['w: ADD R14.w, R8.w, -1.0f'],
            ['w: MULADD R14.w, R14.w, C2.z, 1.0f'],
            vec3('MUL', 'R19', 'R19', ('R14', 'w')),
            vec3('MUL', 'R19', 'R19', 'C1'),
            # lerp( spec, spec * spec, contrast )
            vec3('MUL', 'R20', 'R19', 'R19'),
            vec3('ADD', 'R20', 'R20', '-R19'),
            vec3('MULADD', 'R19', 'R20', ('C1', 'w'), 'R19'),
            # lerp( dot( spec, lum ), spec, saturation )
            ['x: MUL R21.x, R19.x, (0x3E991687, 0.299f)'],
            ['x: MULADD R21.x, R19.y, (0x3F1645A2, 0.587f), R21.x'],
            ['x: MULADD R21.x, R19.z, (0x3DE978D5, 0.114f), R21.x'],
            ['%s: ADD R22.%s, R19.%s, -R21.x' % (c, c, c) for c in 'xyz'],
            ['%s: MULADD R19.%s, R22.%s, C3.%s, R21.x' % (c, c, c, c) for c in 'xyz'],
            vec3('ADD', 'R7', 'R7', 'R19'),
        ])

    # linear -> gamma, Valve's SRGBOutput / sRGB write
    p.alu(pow3('R7', 'R14', INV_GAMMA))

    p.alu([
        # fog toward C0 by the vertex shader's factor
        vec3('ADD', 'R20', 'R7', '-C0'),
        vec3('MULADD', 'R7', 'R20', ('R0', 'z'), 'C0'),
    ] + (alpha or []))

    hdr = ['; %s.psh - GENERATED by tools/gen_vertexlitbump_programs.py; do not edit.' % name,
           ';',
           '; The pixel half of VertexLitGeneric with $bumpmap%s' % (', CUBEMAP' if envmap else ''),
           '; (vertexlit_and_unlit_generic_bump_ps2x.fxc). See the generator for the',
           '; maths and the constant layout.',
           '',
           '; $MODE = "UniformRegister"',
           '',
           '; $NUM_SPI_PS_INPUT_CNTL = 7']
    for k in range(7):
        hdr += ['; $SPI_PS_INPUT_CNTL[%d].SEMANTIC = %d' % (k, k),
                '; $SPI_PS_INPUT_CNTL[%d].DEFAULT_VAL = 1' % k]
    hdr.append('')
    samplers = [('sBase', 'Sampler2D', 0)]
    if envmap:
        samplers.append(('sEnvMap', 'SamplerCube', 1))
    samplers.append(('sBump', 'Sampler2D', 3))
    samplers += samplers2
    for k, (n, t, loc) in enumerate(samplers):
        hdr += ['; $SAMPLER_VARS[%d].name = "%s"' % (k, n),
                '; $SAMPLER_VARS[%d].type = "%s"' % (k, t),
                '; $SAMPLER_VARS[%d].location = %d' % (k, loc)]
    hdr.append('')
    return '\n'.join(hdr) + '\n' + p.text(['EXP_DONE: PIX0, R7.xyzw'])


def main():
    for name, v in VARIANTS.items():
        with open(os.path.join(DIR, name + '.vsh'), 'w', newline='\n') as f:
            f.write(vertex_program(name, v))
    for name, env in (('vertexlitbump', False), ('vertexlitbumpenvmap', True)):
        with open(os.path.join(DIR, name + '.psh'), 'w', newline='\n') as f:
            f.write(pixel_program(name, env))
    print('wrote 3 vertex and 2 pixel programs to', os.path.normpath(DIR))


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
    legalise([n + '.vsh' for n in VARIANTS] + ['vertexlitbump.psh', 'vertexlitbumpenvmap.psh'])
