#!/usr/bin/env python3
"""Generate the VortWarp Latte programs (vortwarp*.vsh, vortwarp.psh).

HL2U. Valve's VortWarp (vortwarp_vs20.fxc, vortwarp_vs20_helper.h,
vortwarp_ps2x.fxc) draws Episode One's purple Vortigaunts and the Alyx of its
opening. It is the bump-mapped VertexLitGeneric with two additions, so these
are gen_vertexlitbump_programs.py's programs with those two spliced in:

  vertex  WorldSpaceVertexProcess moves the skinned world position:
            m     = saturate( 1 - warpparam )^8
            t     = saturate( worldPos.z / 72 )
            delta = ( worldPos - origin ) * CubicBezier( A, B, C, D, t )
            delta.z += sin( worldPos.z ) * 5 + 5
            worldPos = lerp( worldPos, delta + origin, m )
          The Bezier's control points are 0, 1, 0, 0 in x and y and 1 in z,
          which is 3 t (1-t)^2 in x and y and 1 in z. So, in this form,
            worldPos.xy += m * ( worldPos - origin ).xy * ( 3 t (1-t)^2 - 1 )
            worldPos.z  += m * ( sin( worldPos.z ) * 5 + 5 )
          and warpparam 1 is the untouched model. The normals do not change.
          The base texture coordinate goes through $basetexturetransform.
  pixel   the glow: the flow map, read at the base coordinate, gives the
          coordinate (scrolled by ( 0.11, 0.124 ) * time) to read the
          self-illumination map at, and
            result += albedo * $selfillumtint * selfillum

Constants. Vertex: C48, C49 $basetexturetransform, C52 entity origin and
$warpparam in w (Valve's SHADER_SPECIFIC_CONST_4). Pixel: as vertexlitbump.psh,
plus C1.rgb $selfillumtint; C2.xy the scroll, C2.z / C2.w = 1 / 0 for $unlit
and 0 / 1 otherwise; C3.x / C3.y scale and offset of the output alpha; C11.rgb
the linear colour modulation, C11.w its alpha.
Samplers: 0 base, 2 flow map, 3 normal map, 6 self-illumination map.

Not here: CUBEMAP (no VortWarp material has an $envmap) and Valve's FLASHLIGHT
combo (the class uses VertexLitGeneric's flashlight programs).

warp_groups() is also spliced into the eyes and teeth programs, whose Valve
versions run the same function under $intro (tools/gen_eyes_programs.py).

Run:  python tools/gen_vortwarp_programs.py
"""
import os

import gen_vertexlitbump_programs as bump
from gen_vertexlitbump_programs import vec3, dot4


def warp_groups(P, K, T, D):
    """WorldSpaceVertexProcess on P.xyz. K = origin.xyz, warpparam; T, D scratch."""
    r = dict(P=P, K=K, T=T, D=D)
    g = [
        # m, t, and the sine's argument wrapped to -pi..pi as SIN wants it
        ['x: ADD {T}.x, 1.0f, -{K}.w', 'y: MUL {T}.y, {P}.z, (0x3C638E39, 0.013888889f)',
         'z: MULADD {T}.z, {P}.z, (0x3E22F983, 0.15915494f), (0x3F000000, 0.5f)'],
        ['x: MAX {T}.x, {T}.x, 0.0f', 'y: MAX {T}.y, {T}.y, 0.0f', 'z: FRACT {T}.z, {T}.z'],
        ['x: MIN {T}.x, {T}.x, 1.0f', 'y: MIN {T}.y, {T}.y, 1.0f',
         'z: MULADD {T}.z, {T}.z, (0x40C90FDB, 6.2831855f), (0xC0490FDB, -3.1415927f)'],
        ['x: MUL {T}.x, {T}.x, {T}.x', 'w: ADD {T}.w, 1.0f, -{T}.y'],
        ['t: SIN {D}.w, {T}.z'],
        ['x: MUL {T}.x, {T}.x, {T}.x', 'y: MUL {T}.y, {T}.y, (0x40400000, 3.0f)',
         'w: MUL {T}.w, {T}.w, {T}.w'],
        ['x: MUL {T}.x, {T}.x, {T}.x', 'y: MUL {T}.y, {T}.y, {T}.w'],
        ['x: ADD {D}.x, {P}.x, -{K}.x', 'y: ADD {D}.y, {P}.y, -{K}.y',
         'z: ADD {T}.z, {T}.y, -1.0f'],
        ['x: MUL {D}.x, {D}.x, {T}.z', 'y: MUL {D}.y, {D}.y, {T}.z',
         'z: MULADD {D}.z, {D}.w, (0x40A00000, 5.0f), (0x40A00000, 5.0f)'],
        ['%s: MULADD {P}.%s, {D}.%s, {T}.x, {P}.%s' % (c, c, c, c) for c in 'xyz'],
    ]
    return [[s.format(**r) for s in grp] for grp in g]


def glow(p):
    p.tex(['SAMPLE R23.xyzw, R0.xy0x, t2, s2'])
    p.alu([['x: ADD R23.x, R23.x, C2.x', 'y: ADD R23.y, R23.y, C2.y']])
    p.tex(['SAMPLE R24.xyzw, R23.xy0x, t6, s6'])
    p.alu([
        # $unlit: the diffuse sum becomes 1
        vec3('MUL', 'R12', 'R12', ('C2', 'w')),
        vec3('ADD', 'R12', 'R12', ('C2', 'z')),
        vec3('MUL', 'R12', 'R12', 'C11'),
        # albedo * diffuse + albedo * tint * selfillum
        vec3('MULADD', 'R12', 'R24', 'C1', 'R12'),
    ])


ALPHA = [
    ['w: MUL R7.w, R7.w, C11.w'],
    ['w: MUL R7.w, R7.w, C3.x'],
    ['w: ADD R7.w, R7.w, C3.y'],
]

BASE_TRANSFORM = [
    dot4('R16.x', 'R3', 'C48'),
    dot4('R16.y', 'R3', 'C49', slot='y'),
    ['x: MOV R3.x, R16.x', 'y: MOV R3.y, R16.y'],
]


def main():
    note = lambda t: (t.replace('tools/gen_vertexlitbump_programs.py', 'tools/gen_vortwarp_programs.py')
                      .replace('half of VertexLitGeneric with $bumpmap', 'half of VortWarp')
                      .replace('(vertexlit_and_unlit_generic_bump_vs20.fxc)', '(vortwarp_vs20.fxc)')
                      .replace('(vertexlit_and_unlit_generic_bump_ps2x.fxc)', '(vortwarp_ps2x.fxc)'))
    names = []
    for src, v in bump.VARIANTS.items():
        name = src.replace('vertexlitbump', 'vortwarp')
        extra = warp_groups('R11', 'C52', 'R18', 'R19') + BASE_TRANSFORM
        names.append(name + '.vsh')
        with open(os.path.join(bump.DIR, names[-1]), 'w', newline='\n') as f:
            f.write(note(bump.vertex_program(name, v, worldpos=extra)))
    names.append('vortwarp.psh')
    with open(os.path.join(bump.DIR, names[-1]), 'w', newline='\n') as f:
        f.write(note(bump.pixel_program('vortwarp', False, lighting=glow, alpha=ALPHA,
                                        samplers2=[('sFlow', 'Sampler2D', 2),
                                                   ('sSelfIllum', 'Sampler2D', 6)])))
    bump.legalise(names)
    print('wrote', ', '.join(names))


if __name__ == '__main__':
    main()
