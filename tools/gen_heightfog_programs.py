#!/usr/bin/env python3
"""Derive the height-fog variants of the world and model Latte programs.

HL2U: Valve's PIXEL_FOG_TYPE_HEIGHT with WRITEWATERFOGTODESTALPHA
(CalcWaterFogAlpha in common_ps_fxc.h, FinalOutput in the shaders). The engine
sets MATERIAL_FOG_LINEAR_BELOW_FOG_Z while it draws what lies under the water
into _rt_WaterRefraction. Fog then covers only the part of the view ray that is
under water, and goes to the target's alpha, where the water shader reads it as
the water depth:

    D   = waterZ - worldZ
    f   = saturate( D / ( eyeZ - worldZ ) )
    fog = saturate( f * distance / ( fogend - fogstart ) )

    <program>_hf.vsh   exports D and the distance where <program>.vsh exports
                       the fog factor (the .w beside it is unused)
    <program>_hf.psh   works out fog per pixel, blends it linearly, and writes
                       it to alpha when C0.w is 1

Constants (CommitFog, CommitCameraPosition in shaderapiwiiu.cpp):
    vertex C2.w   the water's height
    pixel  C0     fog colour; .w 1 = write the fog to alpha
    pixel  C31    eyeZ - waterZ, 1 / ( fogend - fogstart )

The backend picks these programs itself (gx2_programcache.cpp), so the shaders
in shaderwiiu do not name them.

Run it again after changing a source program, and after gen_selfillum_programs.py.
Splice points are matched by text, so a source that no longer contains one is an
error, not a silent skip.
"""

import os
import re
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import latte_readport_check  # noqa: E402

DIR = os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', 'shaders', 'latte')

# Vertex programs and the register whose .z is the world height; None where the
# program has no world position, and the model matrix gives it from aPosition.
VSH = {
    'lightmapped': None,
    'lightmapped_si': None,
    'vertexlit': None,
    'vertexlitenvmap': None,
    'vertexlitskinned': 'R6',
    'vertexlitweighted': 'R10',
    'vertexlitbump': 'R11',
    'vertexlitbumpskinned': 'R11',
    'vertexlitbumpweighted': 'R11',
}

PSH = [
    'lightmapped', 'lightmapped_si', 'lightmapped_detail', 'lightmapped_detail_si',
    'worldvertextransition',
    'vertexlit', 'vertexlit_si', 'vertexlitenvmap', 'vertexlitenvmap_si',
    'vertexlitbump', 'vertexlitbump_si', 'vertexlitbumpenvmap', 'vertexlitbumpenvmap_si',
]


def groups_text(groups):
    out = []
    for g in groups:
        out.append('    0  ' + g[0])
        out += ['       ' + s for s in g[1:]]
    return '\n'.join(out) + '\n'


def sub_once(name, pat, repl, text):
    text, n = re.subn(pat, repl, text)
    if n != 1:
        sys.exit('%s: %d matches for %r' % (name, n, pat))
    return text


def load(name):
    with open(os.path.join(DIR, name), encoding='utf-8', newline='') as f:
        return f.read().replace('\r\n', '\n')


def store(name, src, text):
    n, lines = 0, text.split('\n')
    for i, l in enumerate(lines):
        m = re.match(r'^ {4}\d+\s+(.*)$', l)
        if m:
            lines[i] = '    %-2d %s' % (n, m.group(1))
            n += 1
    path = os.path.join(DIR, name)
    with open(path, 'w', encoding='utf-8', newline='\n') as f:
        f.write('; %s - GENERATED from %s by tools/gen_heightfog_programs.py; do not edit.\n;\n'
                % (name, src) + '\n'.join(lines))
    return path


def vertex(base, world):
    src = base + '.vsh'
    text = load(src)
    code = '\n'.join(l for l in text.split('\n') if not l.startswith(';'))
    if world is None:
        scratch = 'R%d' % (max(int(r) for r in re.findall(r'\bR(\d+)', code)) + 1)
        if re.search(r'^ *(\d+ +)?[xyzwt]: \S+ R1\.', code, re.M):
            sys.exit('%s: R1 (aPosition) is overwritten' % src)
        height = [['x: DOT4 %s.x, R1.x, C60.x' % scratch, 'y: DOT4 ____, R1.y, C60.y',
                   'z: DOT4 ____, R1.z, C60.z', 'w: DOT4 ____, R1.w, C60.w']]
        z = scratch + '.x'
    else:
        if len(re.findall(r': \S+ %s\.z,' % world, code)) != 1:
            sys.exit('%s: %s.z is not written exactly once' % (src, world))
        height, z = [], world + '.z'

    def repl(m):
        dist, out = m.group(1), m.group(2)
        return groups_text(height + [['z: ADD %s.z, C2.w, -%s' % (out, z),
                                      'w: MOV %s.w, %s' % (out, dist)]])
    text = sub_once(src,
                    r'    \d+ +x: ADD R\d+\.x, C16\.x, -(R\d+\.w)[^\n]*\n'
                    r'    \d+ +x: MUL R\d+\.x, R\d+\.x, C16\.y[^\n]*\n'
                    r'    \d+ +x: MAX R\d+\.x, R\d+\.x, C16\.z[^\n]*\n'
                    r'    \d+ +z: MIN (R\d+)\.z, R\d+\.x, 1\.0f[^\n]*\n', repl, text)
    return store(base + '_hf.vsh', src, text)


def pixel(base):
    src = base + '.psh'
    text = load(src)
    m = re.search(r'    \d+ +x: MULADD (R\d+)\.x, -C0\.w, (R\d+)\.z, 1\.0f[^\n]*\n'
                  r'       w: ADD \1\.w, 1\.0f, -\2\.z[^\n]*\n', text)
    out = re.search(r'EXP_DONE: PIX0, (R\d+)\.xyzw', text)
    if not m or not out:
        sys.exit('%s: no fog blend' % src)
    t, i, o = m.group(1), m.group(2), out.group(1)
    text = text[:m.start()] + groups_text([
        ['x: ADD %s.x, %s.z, C31.x' % (t, i)],
        ['x: MAX %s.x, %s.x, (0x3C23D70A, 0.01f)' % (t, t)],
        ['t: RECIP_IEEE %s.x, %s.x' % (t, t)],
        ['x: MUL %s.x, %s.w, C31.y' % (t, i), 'w: MUL %s.w, %s.z, %s.x' % (t, i, t)],
        ['w: MAX %s.w, %s.w, 0.0f' % (t, t)],
        ['w: MIN %s.w, %s.w, 1.0f' % (t, t)],
        ['w: MUL %s.w, %s.w, %s.x' % (t, t, t)],
        ['w: MAX %s.w, %s.w, 0.0f' % (t, t)],
        ['w: MIN %s.w, %s.w, 1.0f' % (t, t)],
    ]) + text[m.end():]
    # Height fog is not squared.
    text = sub_once(src, r'       w: MUL %s\.w, %s\.w, %s\.x[^\n]*\n' % (t, t, t), '', text)
    text = sub_once(src, r'(?=\d\d EXP_DONE: PIX0)', groups_text([
        ['x: ADD %s.x, %s.w, -%s.w' % (t, t, o)],
        ['w: MULADD %s.w, %s.x, C0.w, %s.w' % (o, t, o)],
    ]), text)
    return store(base + '_hf.psh', src, text)


def main():
    paths = [vertex(b, w) for b, w in VSH.items()] + [pixel(b) for b in PSH]
    latte_readport_check.fix_files(paths)
    print('wrote and legalised %d height-fog programs' % len(paths))


if __name__ == '__main__':
    main()
