#!/usr/bin/env python3
"""Generate engine_port/nilusr/materialsystem/shaderapiwiiu/shaderapiwiiu_stubs.h.

The Wii U shader backend has to satisfy IShaderAPI (~260 methods),
IShaderDevice, IHardwareConfigInternal, IDebugTextureInfo, IShaderShadow and
IShaderDeviceMgr. Miss one pure virtual and the class stays abstract and will
not instantiate. This script emits inert defaults for the whole surface;
shaderapiwiiu.cpp derives from those bases and overrides only what it really
implements.

Why it works off the preprocessor rather than the raw headers:
    Large parts of these interfaces sit behind _X360 / DX_TO_GL_ABSTRACTION
    conditionals. Parsing raw header text produces methods that do not exist in
    this build configuration, and every one becomes an `override` that
    overrides nothing. So we run the real cross-compiler with the real build
    flags over a TU that includes the interfaces, and parse that.

Usage (from the repo root, inside the devkitPro MSYS2 shell or any shell where
the devkitPPC compiler is reachable):

    python tools/gen_shaderapi_stubs/gen_shaderapi_stubs.py

Re-run whenever the vendored shaderapi/materialsystem headers change, and
build afterwards - a signature that drifts turns an override into an overload
and the class silently goes abstract again.
"""

import argparse
import io
import os
import re
import subprocess
import sys
import tempfile

REPO = os.path.abspath(os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', '..'))
ENGINE_PORT = os.path.join(REPO, 'engine_port')
NILUSR = os.path.join(ENGINE_PORT, 'nilusr')
OUT = os.path.join(NILUSR, 'materialsystem', 'shaderapiwiiu', 'shaderapiwiiu_stubs.h')

# Kept in sync with engine_port/CMakeLists.txt (nilusr_build_settings) and
# tools/wiiu_toolchain.cmake.
DEFINES = [
    'GNUC', 'LINUX=1', 'NO_HOOK_MALLOC', 'NO_MEMOVERRIDE_NEW_DELETE',
    'PLATFORM_POSIX=1', 'POSIX=1', 'TIER1_STATIC_LIB=1', 'VALVE_BIG_ENDIAN=1',
    '_LINUX=1', '_POSIX=1', 'ESPRESSO', '__WIIU__', '__WUT__',
]

INCLUDES = [
    'nilusr/materialsystem', 'nilusr', 'nilusr/public/tier2', 'nilusr/public',
    'nilusr/public/tier0', 'nilusr/public/tier1', 'nilusr/common',
    'platform/wiiu/compat', 'nilusr/public/vstdlib', 'nilusr/public/mathlib',
]

INTERFACE_HEADERS = [
    'appframework/IAppSystem.h',
    'materialsystem/IHardwareConfigInternal.h',
    'materialsystem/idebugtextureinfo.h',
    'materialsystem/imaterialsystem.h',
    'materialsystem/imaterialsystemhardwareconfig.h',
    'materialsystem/imesh.h',
    'shaderapi/ishaderapi.h',
    'shaderapi/IShaderDevice.h',
    'shaderapi/ishaderdynamic.h',
    'shaderapi/ishadershadow.h',
]

BASES = [
    ('CShaderAPIWiiUStubs', 'IShaderAPI', ['IShaderDynamicAPI', 'IShaderAPI'],
     'Every IShaderAPI / IShaderDynamicAPI method, defaulted to a no-op.'),

    ('CShaderDeviceWiiUStubs', 'IShaderDevice', ['IShaderDevice'],
     'IShaderDevice: mode setting, shader/mesh object lifetime, presentation.'),

    ('CHardwareConfigWiiUStubs', 'IHardwareConfigInternal',
     ['IMaterialSystemHardwareConfig', 'IHardwareConfigInternal'],
     'IHardwareConfigInternal - NOT IMaterialSystemHardwareConfig.\n'
     '// cmaterialsystem.cpp casts the interface registered under\n'
     '// MATERIALSYSTEM_HARDWARECONFIG_INTERFACE_VERSION straight to\n'
     '// IHardwareConfigInternal*, so an object lacking that base hands it a vtable\n'
     '// one slot short and GetHWSpecificShaderDLLName() jumps into nothing.'),

    ('CDebugTextureInfoWiiUStubs', 'IDebugTextureInfo', ['IDebugTextureInfo'],
     'IDebugTextureInfo: texture list introspection for the debug overlays.'),

    ('CShaderShadowWiiU', 'IShaderShadow', ['IShaderShadow'],
     'IShaderShadow: the material system hard-requires this interface to resolve,\n'
     '// or CMaterialSystem::Connect() bails before the device is ever created.\n'
     '// Snapshot state is not tracked yet, so these are present but inert.'),

    ('CShaderDeviceMgrWiiUStubs', 'IShaderDeviceMgr', ['IAppSystem', 'IShaderDeviceMgr'],
     'IShaderDeviceMgr (+ its IAppSystem base): adapter and mode enumeration.'),
]

FILE_HEADER = '''//=============================================================================
// No-op stub bases for the Wii U shader backend.
//
// GENERATED FILE - do not edit by hand.
//   Regenerate with: python tools/gen_shaderapi_stubs/gen_shaderapi_stubs.py
//
// Why this file exists:
//   IShaderAPI alone is a ~260-method interface, and the backend also has to
//   satisfy IShaderDevice, IHardwareConfigInternal, IDebugTextureInfo,
//   IShaderShadow and IShaderDeviceMgr. Miss a single pure virtual and the
//   class stays abstract and cannot be instantiated at all.
//
//   These bases provide inert defaults across the whole surface. The real
//   classes in shaderapiwiiu.cpp derive from them and override only what they
//   genuinely implement, so the list of actual GX2 work stays readable instead
//   of being buried in hundreds of empty bodies. If a method is overridden
//   there, it does something.
//
//   Generated from the *preprocessed* headers using the real build flags:
//   large parts of these interfaces sit behind _X360 / DX_TO_GL_ABSTRACTION
//   conditionals, so parsing raw header text yields methods that do not exist
//   in this configuration.
//=============================================================================

#pragma once

'''


# ---------------------------------------------------------------------------
# Parsing
# ---------------------------------------------------------------------------
def extract_class(src, classname):
    m = re.search(r'(?:abstract_class|class)\s+' + classname + r'\b[^{;]*\{', src)
    if not m:
        raise SystemExit('class %s not found in preprocessed output' % classname)
    i, depth = m.end(), 1
    start = i
    while depth:
        c = src[i]
        if c == '{':
            depth += 1
        elif c == '}':
            depth -= 1
        i += 1
    return src[start:i - 1]


def parse_pures(body):
    body = re.sub(r'\s+', ' ', body)
    out = []
    for m in re.finditer(r'virtual\s+(.+?)\s*=\s*0\s*;', body):
        decl = m.group(1).strip()
        # A non-pure declaration with an inline body sits between us and the
        # "= 0;" we matched, so the capture swallowed both. Keep only the text
        # after that body - dropping the whole match would silently lose the
        # real pure virtual that follows it.
        if '}' in decl:
            decl = decl[decl.rfind('}') + 1:].strip()
            decl = re.sub(r'^virtual\s+', '', decl)
        if not decl or '{' in decl:
            continue

        p = decl.rfind(')')
        if p < 0:
            continue
        trailing = decl[p + 1:].strip()
        depth = 0
        for j in range(p, -1, -1):
            if decl[j] == ')':
                depth += 1
            elif decl[j] == '(':
                depth -= 1
                if depth == 0:
                    break
        args = decl[j + 1:p].strip()
        head = decl[:j].strip()
        nm = re.search(r'([A-Za-z_~][A-Za-z0-9_]*)$', head)
        if not nm:
            continue
        out.append((head[:nm.start()].strip(), nm.group(1), args, trailing))
    return out


SCALAR_ZERO = {
    'int', 'unsigned', 'unsigned int', 'uint32', 'uint32_t', 'short',
    'unsigned short', 'long', 'size_t', 'char', 'unsigned char', 'uint64',
    'StateSnapshot_t', 'ShaderAPITextureHandle_t', 'ShaderAPIOcclusionQuery_t',
    'VertexFormat_t', 'MorphFormat_t',
}


def default_body(ret):
    r = ret.replace('virtual', '').strip()
    if r in ('void', ''):
        return ''
    if '&' in r:
        # Cannot value-initialize a reference; hand back a shared default.
        # Explicit "= T()" rather than a bare definition: types like Vector
        # have a defaulted (not user-provided) constructor, so a plain
        # "static const Vector v;" would be left uninitialized.
        base = r.replace('&', '').replace('const', '').strip()
        return ' static const %s s_default = %s(); return s_default;' % (base, base)
    if '*' in r:
        return ' return NULL;'
    if r == 'bool':
        return ' return false;'
    if r in ('float', 'double'):
        return ' return 0.0f;'
    if r in SCALAR_ZERO:
        return ' return 0;'
    return ' return %s();' % r


def strip_defaults(args):
    """Drop default arguments - repeating them in an override is redundant."""
    parts, depth, cur = [], 0, ''
    for ch in args:
        if ch in '(<[':
            depth += 1
        elif ch in ')>]':
            depth -= 1
        if ch == ',' and depth == 0:
            parts.append(cur)
            cur = ''
        else:
            cur += ch
    if cur.strip():
        parts.append(cur)

    cleaned = []
    for a in parts:
        d, cut = 0, None
        for k, ch in enumerate(a):
            if ch in '(<[':
                d += 1
            elif ch in ')>]':
                d -= 1
            elif ch == '=' and d == 0:
                cut = k
                break
        cleaned.append((a[:cut] if cut is not None else a).strip())
    return ', '.join(cleaned)


def dedupe(lines):
    seen, out = set(), []
    for l in lines:
        m = re.match(r'    virtual .*? ([A-Za-z_][A-Za-z0-9_]*)\((.*)\)( const)? override', l)
        if not m:
            print('UNPARSED: ' + l, file=sys.stderr)
            continue
        key = (m.group(1), m.group(2), m.group(3) or '')
        if key in seen:
            continue
        seen.add(key)
        out.append(l)
    return out


# ---------------------------------------------------------------------------
# Driver
# ---------------------------------------------------------------------------
def preprocess(compiler, wut_include):
    tu = ''.join('#include "%s"\n' % h for h in INTERFACE_HEADERS)
    with tempfile.TemporaryDirectory() as td:
        src = os.path.join(td, 'pp.cpp')
        io.open(src, 'w', encoding='utf8').write(tu)
        cmd = [compiler, '-E', '-P', '-std=c++11', '-fpermissive', '-fsigned-char',
               '-mcpu=750', '-meabi', '-mhard-float']
        cmd += ['-D' + d for d in DEFINES]
        cmd += ['-I' + os.path.join(ENGINE_PORT, i) for i in INCLUDES]
        cmd += ['-isystem', wut_include, src]
        r = subprocess.run(cmd, capture_output=True, text=True)
        if r.returncode:
            print(r.stderr, file=sys.stderr)
            raise SystemExit('preprocessing failed')
        return r.stdout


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

    src = preprocess(args.compiler, args.wut_include)

    parts = [FILE_HEADER]
    parts += ['#include "%s"\n' % h for h in INTERFACE_HEADERS]
    parts.append('\n')

    for cls, iface, sources, doc in BASES:
        lines = []
        for name in sources:
            for ret, mname, margs, trailing in parse_pures(extract_class(src, name)):
                cst = ' const' if 'const' in trailing else ''
                lines.append('    virtual %s %s(%s)%s override {%s }' %
                             (ret, mname, strip_defaults(margs), cst, default_body(ret)))
        lines = dedupe(lines)
        parts.append('//' + '-' * 77 + '\n// ' + doc + '\n' + '//' + '-' * 77 + '\n')
        parts.append('class %s : public %s\n{\npublic:\n    virtual ~%s() {}\n\n'
                     % (cls, iface, cls))
        parts.append('\n'.join(lines))
        parts.append('\n};\n\n')
        print('%-28s -> %3d methods' % (cls, len(lines)), file=sys.stderr)

    text = ''.join(parts)

    if args.check:
        current = io.open(OUT, encoding='utf8', newline='').read() if os.path.exists(OUT) else ''
        if current.replace('\r\n', '\n') != text:
            raise SystemExit('shaderapiwiiu_stubs.h is stale - regenerate it')
        print('up to date', file=sys.stderr)
        return

    io.open(OUT, 'w', encoding='utf8', newline='\n').write(text)
    print('wrote ' + OUT, file=sys.stderr)


if __name__ == '__main__':
    main()
