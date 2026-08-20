# Testing HL2U

How to build the port and verify what currently works. Read the
[What success looks like](#5-what-success-looks-like-right-now) section first —
the port is early, and knowing what it is *not* yet supposed to do saves time.

---

## 1. Prerequisites

| Need | Why | Install |
|---|---|---|
| devkitPro + devkitPPC + wut | cross-compiler and Wii U libs | [devkitPro installer](https://devkitpro.org/wiki/Getting_Started) |
| `ppc-freetype` | vgui font rasterisation | `pacman -S ppc-freetype` |
| MSYS2 `gcc` | only for the host shader tool | `pacman -S --needed gcc` |
| Cemu **or** a Wii U with Aroma | somewhere to run it | see step 4 |

Run everything below from the **devkitPro MSYS2 shell**. CMake path translation
and `make` are only correct there; `tools/build_wiiu.ps1` exists to shell into
it from PowerShell.

---

## 2. Build

```sh
cd /c/Users/jscha/Documents/HL2U
cmake -S . -B build -G "Unix Makefiles" \
      -DCMAKE_TOOLCHAIN_FILE=tools/wiiu_toolchain.cmake \
      -DCMAKE_BUILD_TYPE=Release
cmake --build build -j8
```

Or just `./tools/build_wiiu.sh`.

**Expected:** 21 targets, no errors, ~1–2 min on 8 cores.

```
[100%] Built target hl2u
[100%] Built target hl2u_wuhb
```

Artifacts in `build/engine_port/`:

| File | Size | Use |
|---|---|---|
| `hl2u.rpx` | ~2.9 MB | Cemu, or `sd:/wiiu/apps/hl2u/` |
| `hl2u.wuhb` | ~2.9 MB | Aroma / Wii U Menu bundle |
| `hl2u.elf` | ~51 MB | symbols for debugging; not deployed |

### Build-level checks worth running

```sh
# Every interface version string must be registered exactly once. Two
# registrations of the same string means the winner depends on static
# initialiser order.
powerpc-eabi-nm -C build/engine_port/hl2u.elf | grep '_reg$' | sort

# Should be empty apart from weak symbols.
powerpc-eabi-nm -C -u build/engine_port/hl2u.elf
```

25 registrations is current and correct. If `__g_CreateCCvarICvar_reg` is
missing, `nilusr_vstdlib` fell out of the whole-archive list and `g_pCVar` will
be NULL — a null deref during material system startup.

---

## 3. Prepare the SD card / Cemu mlc

`main.cpp` mounts the SD card and mounts its game dir at `wiiu/hl2u`, then
does a read/write round trip to prove the filesystem works. Create:

```
sd:/wiiu/hl2u/            <- must exist and be writable
sd:/wiiu/apps/hl2u/hl2u.rpx   (only for the .rpx deployment route)
```

The directory can be empty. The port writes `hl2u_fs_probe.txt` into it and
reads it back.

> No HL2 content is needed yet, and mounting it would not help — the renderer
> cannot draw geometry. See [section 5](#5-what-success-looks-like-right-now).

---

## 4. Run it

### Option A — Cemu (easiest, gives you a log window)

Cemu is **not currently installed on this machine**; get it from
<https://cemu.info>.

1. Cemu → *Options → General → Logging* → enable **`OSReport`** (this is the
   sink `WHBLogCafeInit()` writes to; without it you see nothing).
2. *File → Load* → `build/engine_port/hl2u.rpx`.
3. Watch the log window.

Cemu emulates GX2 well enough for this stage, but it is an emulator — a clean
Cemu run is evidence, not proof.

### Option B — Real hardware (Aroma)

1. Copy `hl2u.wuhb` to `sd:/wiiu/apps/`.
2. Boot the Wii U into Aroma, open the Wii U Menu, launch **HL2U**.
3. To see any output, start the UDP log server on a PC on the same network
   **before** launching:

   ```sh
   /opt/devkitpro/tools/bin/udplogserver.exe
   ```

   The platform layer calls `WHBLogUdpInit()`, which broadcasts on port 4405.
   On hardware this is the only way to see the diagnostics — `OSReport` goes
   nowhere without a debugger.

---

## 5. What success looks like right now

**On screen:** the TV should show a solid colour that animates smoothly —
it is driven by a `QAngle`/`VectorRotate` spin through the real compiled
mathlib, so a *changing* colour proves mathlib, the material system render
context, and the GX2 clear path all work end to end.

**The GamePad (DRC) will not show this.** The GX2 backend only owns the TV
render pass; the DRC is left alone. Expect it to be black or stale.

**You will not see:** any geometry, text, or menu. There is no draw
submission and no shader yet (`gx2_meshrender.cpp` still logs instead of
calling `GX2DrawIndexedEx`). VGUI initialises and traverses its panel tree,
but every draw it issues is discarded. That is expected, not a bug.

### Expected log, in order

```
HL2U: WiiU platform layer initialized (ProcUI + GX2 via WHBGfx).
HL2U: Nilusr vendor tree detected by CMake.
HL2U: tier0 spew online, cpu=... cores=...
HL2U: command line: ...
HL2U: tier0 allocator returned 0x... (size 4096)
HL2U: tier1 KeyValues parsed, platform=wiiu 1280x720
HL2U: tier1 CUtlVector count=8 last=49
HL2U: SD card mounted at /vol/external01
HL2U: filesystem search path -> /vol/external01/wiiu/hl2u
HL2U: filesystem round-trip ok, 22 bytes: "hl2u filesystem online"
HL2U: materialsystem connected on shaderapiwiiu (GX2 backend)
HL2U: GX2Framebuffer initialized (1280x720 format=0x0000001a)
HL2U: GX2TextureManager initialized (4096 slots)
HL2U: GX2ShaderManager initialized (1024 slots)
HL2U: GX2 device up at 1280x720
HL2U: FindMaterial -> ... (error material: yes)
HL2U: vgui up, root panel 1280x720
HL2U: LoadSchemeFromFile(resource/SourceScheme.res) -> FAILED (content not mounted?)
```

Each line is load-bearing:

| Line | Proves |
|---|---|
| `tier0 allocator returned` | Valve's allocator works on Espresso |
| `tier1 KeyValues parsed` | the parser every VMT/config depends on |
| `filesystem round-trip ok` | `CreateInterface` static registry + real SD I/O |
| `materialsystem connected` | all 6 shader interfaces resolved, incl. `IShaderShadow` |
| `GX2 device up` | `SetMode` ran; framebuffer/texture/shader managers allocated |
| `vgui up, root panel` | tier3 connect, `ISurface::Init`, panel tree alive |

The `SourceScheme.res` failure is **expected** — that file lives in HL2
content which is not mounted. It is reported rather than treated as fatal.

---

## 6. Failure modes and what they mean

| Symptom | Cause |
|---|---|
| `failed to mount SD card` | no SD inserted, or Cemu has no mlc path |
| `filesystem write open FAILED` | `sd:/wiiu/hl2u/` missing or read-only |
| `IMaterialSystem::Init FAILED` | an interface did not resolve — check the `_reg` list from step 2. Historically this was `IShaderShadow` |
| `IMaterialSystem::SetMode FAILED` | `WHBGfxInit()` did not run before the material system, or the TV buffers are missing |
| `VGUI interfaces missing` | `nilusr_vgui2`/`nilusr_vguimatsurface` dropped from the whole-archive list |
| `FATAL - pure virtual function called` | a generated stub base is out of sync with the vendored headers — regenerate: `python tools/gen_shaderapi_stubs/gen_shaderapi_stubs.py` |
| Crash at PC=0 with no message | should not happen now; `__cxa_pure_virtual` is defined in `platform_wiiu.cpp` to log first |
| Black screen, logs otherwise fine | the expected state if the TV render pass is not paired — check `CGX2Framebuffer::Begin/EndFrame` |
| Crash with **no HL2U output at all**, LR in `__do_global_ctors_aux` | a global constructor allocated before tier0's allocator was built. See below. |

### Global constructor ordering (a real trap on this toolchain)

devkitPPC emits global constructors into `.ctors`, and there is no
`__libc_init_array` in the image — only crtstuff's `__do_global_ctors_aux`,
which walks `.ctors` **backward**. wut.ld places prioritised constructors
*first* in the output section:

```
KEEP (*(SORT_BY_INIT_PRIORITY(.init_array.*) SORT_BY_INIT_PRIORITY(.ctors.*)))
KEEP (*(.init_array EXCLUDE_FILE (...) .ctors))
```

That is correct for `.init_array` (walked forward) and exactly backwards for
`.ctors`. The effect is that `__attribute__((init_priority))` — which Source
uses as `CONSTRUCT_EARLY` on its memory allocator — makes a constructor run
**last** instead of first.

Measured before the fix: the allocator ran 92nd of 93; an ordinary file-scope
`CUtlVector` in vgui ran 15th and crashed calling `g_pMemAlloc->Alloc()`
through a still-null vtable pointer.

`platform.h` therefore defines `CONSTRUCT_EARLY` as **empty** under
`__DEVKITPPC__`. Plain `.ctors` are concatenated in link order, and
`nilusr_tier0` is last on hl2u's link line, so its constructors sit at the
highest addresses and run first under the backward walk.

**This depends on `nilusr_tier0` staying last in `target_link_libraries(hl2u ...)`.**
If you reorder the link line, verify with:

```sh
powerpc-eabi-nm -C build/engine_port/hl2u.elf | grep CStdMemAlloc
```

then dump `__CTOR_LIST__`..`__CTOR_END__` and confirm `CStdMemAlloc::CStdMemAlloc()`
is among the first few to run (the list executes in reverse memory order).

---

## 7. Shader toolchain (independent of the port)

The GPU has no runtime compiler, so shaders are assembled offline.

```sh
sh tools/latte-assembler/build.sh          # once
tools/bin/latte-assembler.exe assemble --align \
    --vsh shader.vsh --psh shader.psh out.gsh
```

Self-check against wut's sample shader, which ships next to a reference
`.gsh`. The installed `wut` package does **not** include its samples, so clone
the repo for this:

```sh
git clone --depth 1 https://github.com/devkitPro/wut.git /tmp/wut
S=/tmp/wut/samples/cmake/content

tools/bin/latte-assembler.exe assemble --align \
    --vsh $S/pos_col_shader.vsh --psh $S/pos_col_shader.psh /tmp/out.gsh
```

The generated Latte microcode should be byte-identical to
`$S/pos_col_shader.gsh`. The files differ in total size only because the
reference zero-pads each program block out to 256 bytes — compare the
`VertexShaderProgram` / `PixelShaderProgram` block payloads, not the whole
file. See `tools/latte-assembler/README.md` for the verification that was
already done.

---

## 8. Regression checks before committing

```sh
# stub header still matches the vendored interfaces
python tools/gen_shaderapi_stubs/gen_shaderapi_stubs.py --check

# clean build from scratch
rm -rf build && cmake -S . -B build -G "Unix Makefiles" \
    -DCMAKE_TOOLCHAIN_FILE=tools/wiiu_toolchain.cmake -DCMAKE_BUILD_TYPE=Release
cmake --build build -j8

# no duplicate interface registrations, no undefined symbols
powerpc-eabi-nm -C build/engine_port/hl2u.elf | grep '_reg$' | sort
powerpc-eabi-nm -C -u build/engine_port/hl2u.elf
```
