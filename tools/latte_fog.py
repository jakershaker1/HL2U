"""The scene fog blend shared by the pixel programs.

HL2U: Valve's BlendPixelFog (common_ps_fxc.h). Fog is blended in linear light,
and range fog squares its factor:

  f   = 1 - v                 v is the vertex fog factor, 1 unfogged
  f'  = f * f                 range fog
  f'  = f                     height fog (C0.w = 0)
  out = lerp( colour, fog colour, f' )   in linear light

This port's colours are gamma, so they are squared before the blend and
square-rooted after it (gamma 2.0). C0 is the fog colour; CommitFog puts 1 in
C0.w for range fog and 0 for height fog.

Run as a script, this rewrites the fog blend at the end of the hand-written
pixel programs that still have the plain lerp.
"""

import os
import re
import sys

DIR = os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', 'shaders', 'latte')


def _factor(t, v):
    """t.w = f' ; uses t.x."""
    return [
        ['x: MULADD %s.x, -C0.w, %s, 1.0f' % (t, v), 'w: ADD %s.w, 1.0f, -%s' % (t, v)],
        ['w: MUL %s.w, %s.w, %s.x' % (t, t, t)],
    ]


def _sqrt(s, t):
    """s.xyz = sqrt( s.xyz ); the clamped reciprocal keeps 0 at 0."""
    return [
        ['t: RECIPSQRT_CLAMPED %s.x, %s.x' % (t, s)],
        ['x: MUL %s.x, %s.x, %s.x' % (s, s, t), 't: RECIPSQRT_CLAMPED %s.y, %s.y' % (t, s)],
        ['y: MUL %s.y, %s.y, %s.y' % (s, s, t), 't: RECIPSQRT_CLAMPED %s.z, %s.z' % (t, s)],
        ['z: MUL %s.z, %s.z, %s.z' % (s, s, t)],
    ]


def blend(s, t, v, squared=False):
    """ALU groups: fog the colour s.xyz by the factor v ('R0.z'). t is scratch,
    all four components. squared: s.xyz is in linear light already."""
    g = _factor(t, v)
    if not squared:
        g[1] = ['%s: MUL %s.%s, %s.%s, %s.%s' % (c, s, c, s, c, s, c) for c in 'xyz'] + g[1]
    return g + [
        ['%s: MULADD %s.%s, C0.%s, C0.%s, -%s.%s' % (c, t, c, c, c, s, c) for c in 'xyz'],
        ['%s: MULADD %s.%s, %s.%s, %s.w, %s.%s' % (c, s, c, t, c, t, s, c) for c in 'xyz'],
    ] + _sqrt(s, t)


def to_black(s, t, v):
    """blend() with a black fog colour, for the additive passes (FogToBlack):
    s * sqrt( 1 - f' )."""
    return _factor(t, v) + [
        ['x: ADD %s.x, 1.0f, -%s.w' % (t, t)],
        ['t: RECIPSQRT_CLAMPED %s.y, %s.x' % (t, t)],
        ['x: MUL %s.x, %s.x, %s.y' % (t, t, t)],
        ['%s: MUL %s.%s, %s.%s, %s.x' % (c, s, c, s, c, t) for c in 'xyz'],
    ]


def _rewrite(path):
    with open(path, encoding='utf-8', newline='') as f:
        raw = f.read()
    text = raw.replace('\r\n', '\n')
    m = re.search(
        r'    (\d+) +x: ADD (R\d+)\.x, (R\d+)\.x, -C0\.x\n'
        r'       y: ADD \2\.y, \3\.y, -C0\.y\n'
        r'       z: ADD \2\.z, \3\.z, -C0\.z\n'
        r'    \d+ +x: MULADD \3\.x, \2\.x, (R\d+\.[xyzw]), C0\.x\n'
        r'       y: MULADD \3\.y, \2\.y, \4, C0\.y\n'
        r'       z: MULADD \3\.z, \2\.z, \4, C0\.z\n'
        r'(?=\d\d EXP_DONE)', text)
    if not m:
        return False
    n, out = int(m.group(1)), []
    for g in blend(m.group(3), m.group(2), m.group(4)):
        out.append('    %-2d %s\n' % (n, g[0]) + ''.join('       %s\n' % x for x in g[1:]))
        n += 1
    text = text[:m.start()] + ''.join(out) + text[m.end():]
    with open(path, 'w', encoding='utf-8', newline='') as f:
        f.write(text.replace('\n', '\r\n') if '\r\n' in raw else text)
    return True


def main():
    done = []
    for name in sorted(os.listdir(DIR)):
        path = os.path.join(DIR, name)
        if name.endswith('.psh') and 'GENERATED' not in open(path, encoding='utf-8').read(400):
            if _rewrite(path):
                done.append(path)
    sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
    import latte_readport_check
    if done:
        latte_readport_check.fix_files(done)
    print('rewrote the fog blend of %d programs: %s'
          % (len(done), ' '.join(os.path.basename(p) for p in done)))


if __name__ == '__main__':
    main()
