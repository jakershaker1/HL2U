#!/usr/bin/env python3
"""Generate the Eyes and Teeth vertex programs from the model shader's.

HL2U. Valve's eyes_vs20.fxc / teeth_vs20.fxc are the model shader's
skin-and-light vertex program with two changes, so the Latte programs are the
three vertexlit*.vsh (unskinned, rigid, weighted) with the same two changes
spliced in by this script rather than three more hand-copied 400-line files:

  eyes   the lighting normal is not the vertex normal: Valve builds it from
         the eyeball's centre ( worldNormal = worldPos - cEyeOrigin, then
         "Normal -= 0.5 (Normal . EyeUp) EyeUp", normalised ), and the iris and
         glint texture coordinates are planar projections of the world
         position: irisTC = ( dot( cIrisProjectionU, (pos,1) ),
         dot( cIrisProjectionV, (pos,1) ) ), likewise the glint. They leave as
         a third interpolator (PARAM2: xy iris, zw glint).
         C48 eye origin, C49 half eyeball up, C50 iris U, C51 iris V,
         C52 glint U, C53 glint V (SHADER_SPECIFIC_CONST_0..5).
  teeth  the vertex lighting is scaled by fIllumFactor * saturate( dot( N,
         forward ) ) (C48 = forward.xyz, illumfactor) - before the
         linear -> gamma step, where Valve's multiplication is also linear.

And a warped copy of each for Episode One's opening ($intro 1, Valve's INTRO
combo): the world position goes through WorldSpaceVertexProcess
(gen_vortwarp_programs.py) before anything reads it, so Alyx's eyes and teeth
follow her face. C54 (eyes) / C49 (teeth) = entity origin, $warpparam. The
unskinned form then takes its clip position from the world position too.

Run:  python tools/gen_eyes_programs.py
"""
import re, os

from gen_vortwarp_programs import warp_groups

DIR = os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', 'shaders', 'latte')

# source -> world position reg, world normal reg, lighting accumulator,
#           groups to drop (the vertex-normal transform), group after which to
#           splice, whether the world position still has to be computed there.
VARIANTS = {
    'vertexlit':         dict(pos='R14', nrm='R13', lit='R10', drop=(4, 6),   after=3,  needpos=True),
    'vertexlitskinned':  dict(pos='R6',  nrm='R7',  lit='R13', drop=(6, 8),   after=5,  needpos=False),
    'vertexlitweighted': dict(pos='R10', nrm='R11', lit='R19', drop=(20, 22), after=19, needpos=False),
}

GRP = re.compile(r'^    (\d+)\s+([xyztw]):')
CONT = re.compile(r'^       ([xyztw]):')
CF = re.compile(r'^(\d\d) (\S.*)$')


def parse(text):
    items = []
    cur = None
    for ln in text.split('\n'):
        if GRP.match(ln):
            cur = [ln]
            items.append(['grp', cur])
            continue
        if CONT.match(ln) and cur is not None:
            cur.append(ln)
            continue
        cur = None
        m = CF.match(ln)
        if m and not ln.startswith(';'):
            items.append(['cf', m.group(2)])
        else:
            items.append(['line', ln])
    return items


def grp_no(item):
    return int(GRP.match(item[1][0]).group(1))


def g(*lanes):
    out = []
    for i, (lane, op) in enumerate(lanes):
        out.append(('    0  ' if i == 0 else '       ') + lane + ': ' + op)
    return ['grp', out]


def dot4(dst, a, b, dstlane):
    lanes = []
    for c in 'xyzw':
        d = ('%s.%s' % (dst, dstlane)) if c == dstlane else '____'
        lanes.append((c, 'DOT4 %s, %s.%s, %s.%s' % (d, a, c, b, c)))
    return g(*lanes)


def eyes_clause(v):
    P, N = v['pos'], v['nrm']
    its = []
    if v['needpos']:
        its += [dot4(P, 'R1', 'C58', 'x'), dot4(P, 'R1', 'C59', 'y'),
                dot4(P, 'R1', 'C60', 'z'), g(('w', 'MOV %s.w, 1.0f' % P))]
    its.append(g(('x', 'ADD R30.x, %s.x, -C48.x' % P), ('y', 'ADD R30.y, %s.y, -C48.y' % P),
                 ('z', 'ADD R30.z, %s.z, -C48.z' % P), ('w', 'MOV R30.w, 0.0f')))
    # (P - eyeorigin, 1): the projections are taken relative to the eyeball's
    # centre, with the constant term folded on the CPU (wiiu_eyes.cpp), because
    # a world position near 15000 against a projection offset of 30000 leaves
    # float32 nothing to resolve a texture coordinate with.
    its.append(g(('x', 'MOV R33.x, R30.x'), ('y', 'MOV R33.y, R30.y'), ('z', 'MOV R33.z, R30.z'),
                 ('w', 'MOV R33.w, 1.0f')))
    its.append(dot4('R31', 'R30', 'C49', 'x'))
    its.append(g(('y', 'MUL R31.y, R31.x, (0xBF000000, -0.5f)')))
    its.append(g(('x', 'MULADD R30.x, C49.x, R31.y, R30.x'), ('y', 'MULADD R30.y, C49.y, R31.y, R30.y'),
                 ('z', 'MULADD R30.z, C49.z, R31.y, R30.z')))
    its.append(dot4('R31', 'R30', 'R30', 'x'))
    its.append(g(('t', 'RECIPSQRT_IEEE R31.y, R31.x')))
    its.append(g(('x', 'MUL %s.x, R30.x, R31.y' % N), ('y', 'MUL %s.y, R30.y, R31.y' % N),
                 ('z', 'MUL %s.z, R30.z, R31.y' % N), ('w', 'MOV %s.w, 0.0f' % N)))
    for c, lane in (('C50', 'x'), ('C51', 'y'), ('C52', 'z'), ('C53', 'w')):
        its.append(dot4('R32', 'R33', c, lane))
    return its


def teeth_clause(v):
    N, L = v['nrm'], v['lit']
    return [
        g(('x', 'MOV R30.x, %s.x' % N), ('y', 'MOV R30.y, %s.y' % N), ('z', 'MOV R30.z, %s.z' % N),
          ('w', 'MOV R30.w, 0.0f')),
        dot4('R31', 'R30', 'C48', 'x'),
        g(('x', 'MAX R31.x, R31.x, 0.0f')),
        g(('x', 'MIN R31.x, R31.x, 1.0f')),
        g(('x', 'MUL R31.x, R31.x, C48.w')),
        g(('x', 'MUL %s.x, %s.x, R31.x' % (L, L)), ('y', 'MUL %s.y, %s.y, R31.x' % (L, L)),
          ('z', 'MUL %s.z, %s.z, R31.x' % (L, L))),
    ]


def plain_lambert(items):
    """vertexlit*.vsh's lights blend in half-Lambert by C48.x. Eyes and teeth
    use C48 for something else and do not have that term: put back
    max( N.L, 0 ) for each light."""
    out, i, n = [], 0, 0
    while i < len(items):
        k, val = items[i]
        m = re.search(r'x: MAX (R\d+)\.x, \1\.w, 0\.0f', val[0]) if k == 'grp' else None
        if not m:
            out.append(items[i])
            i += 1
            continue
        r = m.group(1)
        end = next(j for j in range(i, i + 8) if items[j][0] == 'grp' and
                   re.search(r'MULADD %s\.w, %s\.y, C48\.x, %s\.x' % (r, r, r), items[j][1][0]))
        out.append(g(('w', 'MAX %s.w, %s.w, 0.0f' % (r, r))))
        i, n = end + 1, n + 1
    assert n == 4, 'expected four lights, found %d' % n
    return out


def warp_clause(v, const):
    return [g(*[tuple(s.split(': ', 1)) for s in grp])
            for grp in warp_groups(v['pos'], const, 'R30', 'R31')]


def render(items):
    out, cf, gi = [], 0, 0
    for kind, val in items:
        if kind == 'line':
            out.append(val)
        elif kind == 'cf':
            out.append('%02d %s' % (cf, val))
            cf += 1
        else:
            lines = list(val)
            m = re.match(r'^    \d+\s+(.*)$', lines[0])
            lines[0] = '    %-2d %s' % (gi, m.group(1))
            gi += 1
            out.extend(lines)
    return '\n'.join(out)


def build(src, kind, warp=False):
    v = dict(VARIANTS[src])
    text = open(os.path.join(DIR, src + '.vsh')).read().replace('\r\n', '\n')
    items = plain_lambert(parse(text))
    if warp and v['needpos']:
        # vertexlit.vsh takes the clip position straight from R1 and works the
        # world position out late: do the world position first instead.
        P = v['pos']
        world = re.compile(r'DOT4 %s\.[xyz], R1|MOV %s\.w, 1\.0f' % (P, P))
        clip = [it for it in items if it[0] == 'grp'][:4]
        assert all('DOT4 R5.' in '\n'.join(it[1]) for it in clip)
        late = [it for it in items if it[0] == 'grp' and world.search('\n'.join(it[1]))]
        assert len(late) == 4
        first = items.index(clip[0])
        early = [['grp', list(it[1])] for it in late]
        for it in clip:
            it[1] = [re.sub(r'R1\.([xyzw]), C(\d)\.', lambda m: '%s.%s, C%d.' % (
                P, m.group(1), int(m.group(2)) + 4), ln) for ln in it[1]]
        items = [it for it in items if not any(it is x for x in late)]
        items[first:first] = early
        v['needpos'] = False
    if kind == 'eyes':
        for it in items:
            k, val = it
            if k != 'line':
                continue
            if val.startswith('; $SPI_VS_OUT_CONFIG.VS_EXPORT_COUNT'):
                it[1] = '; $SPI_VS_OUT_CONFIG.VS_EXPORT_COUNT = 2'
            elif val.startswith('; $NUM_SPI_VS_OUT_ID'):
                it[1] = '; $NUM_SPI_VS_OUT_ID = 1'
            elif val.startswith('; $SPI_VS_OUT_ID[0].SEMANTIC_1'):
                it[1] = val + '\n; $SPI_VS_OUT_ID[0].SEMANTIC_2 = 2'
        lo, hi = v['drop']
        new = []
        for it in items:
            k, val = it
            if k == 'grp' and lo <= grp_no(it) <= hi:
                continue
            new.append(it)
            if k == 'grp' and grp_no(it) == v['after']:
                new.append(['cf', 'ALU:'])
                new.extend(eyes_clause(v))
                new.append(['cf', 'ALU:'])
        items = new
        for i in range(len(items) - 1, -1, -1):
            k, val = items[i]
            if k == 'cf' and val.startswith('EXP_DONE: PARAM1'):
                items[i] = ['cf', val.replace('EXP_DONE:', 'EXP:').replace(' NO_BARRIER', '')]
                items.insert(i + 1, ['cf', 'EXP_DONE: PARAM2, R32.xyzw NO_BARRIER'])
                break
        else:
            raise SystemExit('no PARAM1 export in ' + src)
    else:
        pat = re.compile(r'LOG_CLAMPED R\d+\.x, %s\.x' % v['lit'])
        for idx, it in enumerate(items):
            if it[0] == 'grp' and pat.search(it[1][0]):
                assert items[idx - 1][0] == 'cf', 'gamma group not first in clause'
                items[idx - 1:idx - 1] = [['cf', 'ALU:']] + teeth_clause(v)
                break
        else:
            raise SystemExit('gamma clause not found in ' + src)
    if warp:
        at = next(i for i, it in enumerate(items)
                  if it[0] == 'grp' and re.search(r'MOV %s\.w, 1\.0f' % v['pos'], '\n'.join(it[1])))
        items[at + 1:at + 1] = ([['cf', 'ALU:']] +
                                warp_clause(v, 'C54' if kind == 'eyes' else 'C49') + [['cf', 'ALU:']])
        # an ALU clause may not be empty
        items = [it for i, it in enumerate(items)
                 if not (it == ['cf', 'ALU:'] and next(
                     x for x in items[i + 1:] if x[0] != 'line')[0] == 'cf')]
    return render(items)


def main():
    names = {'vertexlit': '', 'vertexlitskinned': 'skinned', 'vertexlitweighted': 'weighted'}
    for kind in ('eyes', 'teeth'):
        for src, suf, warp in ([(s, n, False) for s, n in names.items()] +
                               [(s, 'warp' + n, True) for s, n in names.items()]):
            body = build(src, kind, warp)
            hdr = ('; %s%s.vsh - GENERATED by tools/gen_eyes_programs.py from %s.vsh. Do not edit;\n'
                   '; the changes it makes are described at the top of that script.\n' % (kind, suf, src))
            path = os.path.join(DIR, kind + suf + '.vsh')
            with open(path, 'w', newline='\n') as f:
                f.write(hdr + body)
            print('wrote', path)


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
    legalise([k + s + '.vsh' for k in ('eyes', 'teeth') for s in ('', 'skinned', 'weighted', 'warp', 'warpskinned', 'warpweighted')])
