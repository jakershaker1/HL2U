#!/usr/bin/env python3
"""Derive the $selfillum variants of the world and model Latte programs.

HL2U: Valve's SELFILLUM combo (lightmappedgeneric_ps2_3_x.h,
vertexlit_and_unlit_generic_ps2x.fxc, vertexlit_and_unlit_generic_bump_ps2x.fxc):

    diffuse = lerp( diffuse, g_SelfIllumTint * albedo, baseColor.a )

which is the same as lerping the light towards the tint before the albedo
multiplies it, and that is how it is spliced into each program here. Under
SELFILLUM the base alpha is the glow mask and not the surface's opacity, so it
leaves the output alpha, as in Valve's.

    <program>_si.psh     from <program>.psh
    lightmapped_si.vsh   from lightmapped.vsh, with $basetexturetransform rows
                         in C48, C49 (hazard_liquid scrolls)

Constants:
    lightmapped*   C3.xyz  tint / 2 in gamma space (the program doubles the light)
    vertexlit*     C4.yzw  tint: gamma space, or linear for the bump programs

Run it again after changing a source program. Splice points are matched by text,
so a source that no longer contains one is an error, not a silent skip.
"""

import os
import re
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import latte_readport_check  # noqa: E402

DIR = os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', 'shaders', 'latte')


def lerp_light(light, scratch, tint, base):
    """light.xyz = lerp(light.xyz, tint, base.w); base.w = 1"""
    return [
        ['%s: ADD %s.%s, %s, -%s.%s' % (c, scratch, c, t, light, c) for c, t in zip('xyz', tint)],
        ['%s: MULADD %s.%s, %s.%s, %s.w, %s.%s' % (c, light, c, scratch, c, base, light, c) for c in 'xyz'],
        ['w: MOV %s.w, 1.0f' % base],
    ]


def splice(name, out_name, before, groups, edits=()):
    text = open(os.path.join(DIR, name), newline='').read().replace('\r\n', '\n')
    lines = text.split('\n')
    pat = re.compile(r'^ {4}\d+\s+' + before)
    hits = [i for i, l in enumerate(lines) if pat.match(l)]
    if len(hits) != 1:
        sys.exit('%s: %d matches for splice point %r' % (name, len(hits), before))
    new = []
    for g in groups:
        new.append('    0  ' + g[0])
        new += ['       ' + s for s in g[1:]]
    lines[hits[0]:hits[0]] = new
    n = 0
    for i, l in enumerate(lines):
        m = re.match(r'^ {4}\d+\s+(.*)$', l)
        if m:
            lines[i] = '    %-2d %s' % (n, m.group(1))
            n += 1
    body = '\n'.join(lines)
    for old, repl in edits:
        if body.count(old) != 1:
            sys.exit('%s: edit %r does not match once' % (name, old))
        body = body.replace(old, repl)
    body = '; %s - GENERATED from %s by tools/gen_selfillum_programs.py; do not edit.\n;\n' \
           % (out_name, name) + body
    path = os.path.join(DIR, out_name)
    with open(path, 'w', newline='\n') as f:
        f.write(body)
    return path


def main():
    c3 = ['C3.x', 'C3.y', 'C3.z']
    c4 = ['C4.y', 'C4.z', 'C4.w']
    paths = [
        splice('lightmapped.psh', 'lightmapped_si.psh', r'x: MUL R3\.x, R3\.x, R4\.x',
               lerp_light('R4', 'R8', c3, 'R3')),
        splice('lightmapped_detail.psh', 'lightmapped_detail_si.psh', r'x: MUL R3\.x, R3\.x, R4\.x',
               lerp_light('R4', 'R8', c3, 'R3')),
        splice('vertexlit.psh', 'vertexlit_si.psh', r'x: MUL R2\.x, R2\.x, R1\.x',
               lerp_light('R1', 'R4', c4, 'R2')),
        splice('vertexlitenvmap.psh', 'vertexlitenvmap_si.psh', r'x: MUL R6\.x, R6\.x, R1\.x',
               lerp_light('R1', 'R14', c4, 'R6')),
        splice('vertexlitbump.psh', 'vertexlitbump_si.psh', r'x: MUL R7\.x, R7\.x, R1\.x',
               lerp_light('R12', 'R20', c4, 'R7')),
        splice('vertexlitbumpenvmap.psh', 'vertexlitbumpenvmap_si.psh', r'x: MUL R7\.x, R7\.x, R1\.x',
               lerp_light('R12', 'R20', c4, 'R7')),
        splice('lightmapped.vsh', 'lightmapped_si.vsh', r'x: ADD R6\.x, C16\.x, -R5\.w', [
            ['x: MUL R7.x, R2.x, C48.x', 'y: MUL R7.y, R2.x, C49.x'],
            ['x: MULADD R7.x, R2.y, C48.y, R7.x', 'y: MULADD R7.y, R2.y, C49.y, R7.y'],
            ['x: ADD R7.x, R7.x, C48.w', 'y: ADD R7.y, R7.y, C49.w', 'z: MOV R7.z, 0.0f', 'w: MOV R7.w, 1.0f'],
        ], [('EXP: PARAM0, R2.xyzw', 'EXP: PARAM0, R7.xyzw')]),
    ]
    latte_readport_check.fix_files(paths)
    print('wrote and legalised %d self-illumination programs' % len(paths))


if __name__ == '__main__':
    main()
