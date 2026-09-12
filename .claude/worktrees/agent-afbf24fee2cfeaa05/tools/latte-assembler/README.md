# latte-assembler (host tool)

Turns Latte GPU assembly (`.vsh` / `.psh`) into GX2 shader binaries (`.gsh`,
the GFD container format). The Wii U GPU has no runtime shader compiler, so
this is how shaders get into the port.

## Why it is vendored here

`latte-assembler` used to ship in devkitPro's `wut-tools` package. It no
longer does — the current package installs only `elf2rpl`, `readrpl`,
`rplexportgen`, `rplimportgen`, `udplogserver` and `wuhbtool`. It was never
part of the `wut` repo. The upstream source is
[decaf-emu](https://github.com/decaf-emu/decaf-emu), whose own CMake builds
the whole emulator; this directory is a minimal standalone build of just the
tool.

## Building

```sh
sh tools/latte-assembler/build.sh
```

Needs `git`, `cmake`, `make` and a host C++17 compiler. Inside devkitPro's
MSYS2 shell the compiler is not installed by default:

```sh
pacman -S --needed gcc
```

The script clones decaf-emu into `build_tools/`, fetches only the four
submodules the tool needs (`excmd`, `fmt`, `cpp-peglib`, `cnl` — not the
emulator's SDL/Qt/Vulkan/glslang dependencies), builds, and installs to
`tools/bin/`.

## Usage

```sh
tools/bin/latte-assembler assemble --align \
    --vsh shader.vsh --psh shader.psh out.gsh
```

Load the result on device with `WHBGfxLoadGFDShaderGroup`.

**Run it from the devkitPro MSYS2 shell.** It is a Cygwin executable and needs
`msys-2.0.dll` on PATH; from plain PowerShell or Git Bash it fails with
`error while loading shared libraries`. That matches how the rest of this
project builds — `tools/build_wiiu.ps1` already shells into MSYS2. libstdc++
and libgcc are statically linked, so `msys-2.0.dll` is the only non-system
dependency.

## Deviations from upstream

**Only the `assemble` command is built.** decaf's `compile` command turns GLSL
into Latte assembly by shelling out to AMD's proprietary Shader Analyzer
executable, and links glslang to do it. Neither is available, and neither is
needed to assemble Latte assembly. `main_assemble_only.cpp` is decaf's
`main.cpp` with that path removed.

**`assert_stub.cpp`** replaces decaf's `src/common/src/assert.cpp`, which
routes assertions through spdlog and a platform stack-trace backend. For a
command-line tool, printing the failure and aborting is the whole useful
behaviour, and it avoids dragging in spdlog plus the entire
`platform_{win,posix}_*` layer.

## Two fixes needed to build under Cygwin/MSYS2

Both are handled by the CMakeLists; recorded here because they are non-obvious
and would otherwise be rediscovered the hard way.

**1. `PLATFORM_LINUX` must be defined explicitly.** decaf's
`common/platform.h` recognises only `WIN32`/`_WIN32`/`_MSC_VER`, `__APPLE__`
and `__linux__`. Cygwin is none of those, so every `PLATFORM_*` macro ends up
undefined. That is not cosmetic: `common/byte_swap.h` implements each swap as

```c
#ifdef PLATFORM_WINDOWS ... #elif PLATFORM_APPLE ... #elif PLATFORM_LINUX ...
#endif        /* <-- no #else */
```

With no branch selected the function body is *empty*, and falling off the end
of a non-void function lets GCC emit `ud2`. The tool then dies with SIGILL the
instant it byte-swaps its first GFD field. Cygwin does provide `<byteswap.h>`
with `bswap_16/32/64`, so selecting the `PLATFORM_LINUX` branch is correct.

**2. `undef_ctype_bits.h` is force-included.** Cygwin's `<ctype.h>` defines the
character-class bits as bare single-letter macros (`_U _L _N _S _P _C _X _B`).
decaf's bitfield macros build member names by pasting an underscore onto a
field name, so `BITFIELD_ENTRY(0, 32, float, X)` in
`libgpu/latte/latte_registers_sq.h` produces the identifier `_X`, which the
preprocessor rewrites to `0100`. The header pulls in the standard headers that
*consume* those macros first (libstdc++'s `<bits/ctype_base.h>` needs them),
then undefines the classification macros and the bits.

## Verification

Built against wut's own sample shader
(`wut/samples/cmake/content/pos_col_shader.{vsh,psh}`), which ships alongside a
reference `pos_col_shader.gsh`. The generated Latte microcode is **byte
identical** to the reference for both the vertex and pixel shader programs.

The files differ in total size only because the reference zero-pads each
program block out to 256 bytes, whereas this build emits the exact program
length (24 and 8 bytes for that sample). GX2 requires shader program *memory*
to be 256-byte aligned at load time, but `WHBGfxLoadGFDShaderGroup` allocates
aligned memory and copies into it, so the on-disk padding is not what provides
that guarantee.
