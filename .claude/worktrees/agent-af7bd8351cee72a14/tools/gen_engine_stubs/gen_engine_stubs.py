#!/usr/bin/env python3
"""Generate engine_port/src/engine/engine_stubs.h.

gameui talks to the engine through a handful of interfaces the port has to
supply. Most are small, but IVEngineClient is ~227 pure virtuals and gameui
only calls about 38 of them. Hand-writing the other 190 is busywork that goes
stale the moment a vendored header changes, and getting one signature subtly
wrong turns an `override` into an overload - which leaves the class abstract
and fails to instantiate, or worse, silently dispatches to the wrong slot.

So the whole surface is generated as inert bases. The real classes in
engine_port/src/engine/ derive from these and override only what they actually
implement, which keeps the list of real engine behaviour readable instead of
buried in hundreds of empty bodies. If a method is overridden there, it does
something.

This reuses the parser from tools/gen_shaderapi_stubs, which already solved the
same problem for IShaderAPI - including the important part: it parses the
*preprocessed* headers using the real cross-compiler and the real build flags,
because large parts of these interfaces sit behind _X360 / POSIX conditionals
and parsing raw header text yields methods that do not exist in this build.

Usage (from the repo root):

    python tools/gen_engine_stubs/gen_engine_stubs.py

Re-run whenever the vendored engine headers change, and build afterwards.
"""

import argparse
import io
import os
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.abspath(os.path.join(HERE, '..', '..'))
ENGINE_PORT = os.path.join(REPO, 'engine_port')
NILUSR = os.path.join(ENGINE_PORT, 'nilusr')

# Reuse the shaderapi generator's parser rather than copying it. Its main() is
# guarded by __name__, so importing it runs nothing.
sys.path.insert(0, os.path.join(REPO, 'tools', 'gen_shaderapi_stubs'))
import gen_shaderapi_stubs as sg  # noqa: E402

OUT = os.path.join(ENGINE_PORT, 'src', 'engine', 'engine_stubs.h')

# Kept in sync with engine_port/CMakeLists.txt (nilusr_build_settings) and the
# gameui target's own definitions.
DEFINES = [
    'GNUC', 'LINUX=1', 'NO_HOOK_MALLOC', 'NO_MEMOVERRIDE_NEW_DELETE',
    'PLATFORM_POSIX=1', 'POSIX=1', 'TIER1_STATIC_LIB=1', 'VALVE_BIG_ENDIAN=1',
    '_LINUX=1', '_POSIX=1', 'ESPRESSO', '__WIIU__', '__WUT__',
    'GAMEUI_EXPORTS', 'VERSION_SAFE_STEAM_API_INTERFACES',
]

INCLUDES = [
    'nilusr/gameui', 'nilusr/common/GameUI', 'nilusr/vgui2/src', 'nilusr/vgui2',
    'nilusr/public/tier3', 'nilusr/public/tier2', 'nilusr',
    'nilusr/public', 'nilusr/public/tier0', 'nilusr/public/tier1',
    'nilusr/common', 'platform/wiiu/compat', 'nilusr/public/vstdlib',
    'nilusr/public/mathlib',
]

# Types that appear by value or by reference in the generated signatures but
# that the interface headers only forward-declare. A stub returning
# `const VMatrix &` has to construct one, so the definition has to be in scope.
PRELUDE_INCLUDES = [
    'mathlib/vmatrix.h',
]

INTERFACE_HEADERS = [
    'cdll_int.h',
    'ixboxsystem.h',
    'engine/IEngineSound.h',
    'engine/imatchmaking.h',
    'iachievementmgr.h',
]

BASES = [
    # IVEngineClient is declared as `IVEngineClient : public IVEngineClient013`,
    # and 220 of its 227 methods live in that base. Listing only the derived
    # class yields 7 stubs and a still-abstract class, which is a confusing
    # failure - the compiler complains about methods that appear nowhere in the
    # file it is pointing at.
    ('CEngineClientStubs', 'IVEngineClient', ['IVEngineClient013', 'IVEngineClient'],
     'IVEngineClient (and its IVEngineClient013 base) - the big one, and the\n'
     '// only interface gameui leans on heavily. About 38 of these are actually\n'
     '// called from gameui; the rest exist so the vtable has the right shape.\n'
     '// CEngineClientWiiU overrides the ones with real answers.'),

    ('CXboxSystemStubs', 'IXboxSystem', ['IXboxSystem'],
     'IXboxSystem. CGameUI::Initialize() hard-Errors if this does not resolve,\n'
     '// even off console, so it has to exist - but nothing on this platform\n'
     '// wants a 360 storage device, so every method here stays inert.'),

    ('CEngineSoundStubs', 'IEngineSound', ['IEngineSound'],
     'IEngineSound. gameui only calls PrecacheSound (X360) and the menu\n'
     '// start-up music path; there is no sound system in the port yet, so\n'
     '// these are present and silent rather than absent and fatal.'),

    ('CMatchmakingStubs', 'IMatchmaking', ['IMatchmaking'],
     'IMatchmaking. Only required non-NULL on X360, but cheap to supply and it\n'
     '// keeps the session code paths from needing a null check they do not have.'),

    ('CAchievementMgrStubs', 'IAchievementMgr', ['IAchievementMgr'],
     'IAchievementMgr, reached through IVEngineClient::GetAchievementMgr().\n'
     '// Returning NULL there is legal, so this is only here for when the\n'
     '// achievements dialog is eventually wanted.'),
]

FILE_HEADER = '''//=============================================================================
// No-op stub bases for the engine interfaces gameui talks to.
//
// GENERATED FILE - do not edit by hand.
//   Regenerate with: python tools/gen_engine_stubs/gen_engine_stubs.py
//
// Why this file exists:
//   Valve's gameui expects to be hosted by the engine, and reaches it through
//   IVEngineClient (~227 pure virtuals), IEngineVGui, IGameUIFuncs,
//   IXboxSystem, IEngineSound and friends. This port has no engine, so it has
//   to supply them. Miss a single pure virtual and the class stays abstract
//   and cannot be instantiated at all; get one signature subtly wrong and the
//   `override` silently becomes an overload.
//
//   These bases provide inert defaults across the whole surface. The real
//   classes in engine_port/src/engine/ derive from them and override only what
//   they genuinely implement, so what the port actually answers stays readable.
//   If a method is overridden there, it does something.
//
//   Generated from the *preprocessed* headers using the real build flags:
//   parts of these interfaces sit behind _X360 / POSIX conditionals, so parsing
//   raw header text yields methods that do not exist in this configuration.
//
//   IEngineVGui (2 methods) and IGameUIFuncs (7) are small enough to be worth
//   reading in full, so they are hand-written next to their implementations
//   rather than generated here.
//=============================================================================

#pragma once

'''


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--compiler',
                    default=os.environ.get('DEVKITPPC_GXX',
                                           r'C:\devkitPro\devkitPPC\bin\powerpc-eabi-g++.exe'))
    ap.add_argument('--wut-include',
                    default=os.environ.get('WUT_INCLUDE', 'C:/devkitPro/wut/include'))
    ap.add_argument('--check', action='store_true',
                    help='fail if the generated file differs from what is on disk')
    args = ap.parse_args()

    # Point the borrowed preprocessor at our headers and include paths.
    sg.INTERFACE_HEADERS = PRELUDE_INCLUDES + INTERFACE_HEADERS
    sg.INCLUDES = INCLUDES
    sg.DEFINES = DEFINES
    sg.ENGINE_PORT = ENGINE_PORT

    src = sg.preprocess(args.compiler, args.wut_include)

    parts = [FILE_HEADER]
    parts += ['#include "%s"\n' % h for h in PRELUDE_INCLUDES]
    parts += ['#include "%s"\n' % h for h in INTERFACE_HEADERS]
    parts.append('\n')

    for cls, iface, sources, doc in BASES:
        lines = []
        for name in sources:
            for ret, mname, margs, trailing in sg.parse_pures(sg.extract_class(src, name)):
                cst = ' const' if 'const' in trailing else ''
                lines.append('    virtual %s %s(%s)%s override {%s }' %
                             (ret, mname, sg.strip_defaults(margs), cst,
                              sg.default_body(ret)))
        lines = sg.dedupe(lines)
        parts.append('//' + '-' * 77 + '\n// ' + doc + '\n' + '//' + '-' * 77 + '\n')
        parts.append('class %s : public %s\n{\npublic:\n    virtual ~%s() {}\n\n'
                     % (cls, iface, cls))
        parts.append('\n'.join(lines))
        parts.append('\n};\n\n')
        print('%-24s -> %3d methods' % (cls, len(lines)), file=sys.stderr)

    text = ''.join(parts)

    if args.check:
        current = io.open(OUT, encoding='utf8', newline='').read() if os.path.exists(OUT) else ''
        if current.replace('\r\n', '\n') != text:
            raise SystemExit('engine_stubs.h is stale - regenerate it')
        print('up to date', file=sys.stderr)
        return

    os.makedirs(os.path.dirname(OUT), exist_ok=True)
    io.open(OUT, 'w', encoding='utf8', newline='\n').write(text)
    print('wrote ' + OUT, file=sys.stderr)


if __name__ == '__main__':
    main()
