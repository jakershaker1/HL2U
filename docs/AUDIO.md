# Audio on the Wii U

Two sound systems exist in this tree and exactly one runs at a time.

| Path | Sound system | Output |
|---|---|---|
| default (no `engine` word in `hl2u_map.txt`) | the port's own mixer, `engine_port/src/audio/snd_wiiu.{h,cpp}` | AX, two voices, 48 kHz |
| engine path (`engine` in `hl2u_map.txt`) | Valve's software mixer, `nilusr/engine/audio/` | AX, two voices, 44.1 kHz, through `CAudioDeviceWiiU` |

`main.cpp` returns into `HL2U_RunEngine` before it reaches `snd::Init`, so on
the engine path nothing else touches AX and the device initialises it itself.

## The engine device: `nilusr/engine/audio/snd_dev_wiiu.cpp`

An `IAudioDevice` modelled on `snd_dev_sdl.cpp` and derived from
`CAudioDeviceBase`. `IAudioDevice::AutoDetectInit` (`snd_win.cpp`) selects it
under `__WIIU__`, falling back to the null device if AX will not start.

- **Mixer side, unchanged from the SDL device.** 16-bit stereo, interleaved,
  44.1 kHz (`SOUND_DMA_SPEED`), a 64 KiB ring (16384 sample pairs, 371 ms)
  that `S_TransferStereo16` fills. `PaintBegin` is the SDL device's.
- **AX side.** An AX voice is mono, so there are two, one per output (left on
  output 0, right on output 1), each looping over its own 16384-sample ring.
  After each paint `TransferSamples` copies the pairs it just wrote out of the
  interleaved ring into the two mono rings and flushes them (`DCFlushRange`).
  The mixer's shorts go out as they are: the Wii U is big-endian and AX wants
  big-endian PCM16.
- **Sample rate.** Each voice has its source rate set (`AXSetVoiceSrcRatio`
  44100/48000, linear). AX's converter does the work; nothing resamples by hand.
- **`GetOutputPosition`.** A callback registered with
  `AXRegisterAppFrameCallback` counts AX frames. The voices read exactly
  `AXGetInputSamplesPerFrame` samples at the AX rate per frame, so
  `frames * 144 * 44100 / 48000` mod 16384 is the hardware read position. The
  AX rate and frame size are read once, in `Init`. Pause stops the count.
  Drift against the DSP is the rounding of AX's fixed-point ratio: about a
  tenth of a sample per second.
- **Cost.** `PaintBegin` to `PaintEnd`: 200 to 300 us a paint under Cemu in
  the scripted walk, with bursts to 5 ms when a dozen ADPCM or streamed
  channels are mixing. On the console the paint runs on the mixer thread
  (below), 0.15-0.84 ms per main-thread frame; the main thread keeps only the
  spatialisation (0.3-0.8 ms) and waits 0.00-0.03 ms for the mixer's lock
  (docs/HARDWARE_TEST.md 10.2).
- **Census.** One line five seconds after start, then every thirty:
  `HL2U: snd: 300 paints, 224772 pairs submitted (5096.9 ms of audio), mixer 229 us/frame, ...`
  Paints running at 1.00 times real time is the check that the clock is right.
  The stats are timed with the 64-bit `OSGetSystemTime` (the 32-bit system
  tick wraps every ~138 s and once printed a mixer time of 2^64; e09f37be).

### Debug tap

Building `snd_dev_wiiu.cpp` with `-DHL2U_AUDIO_TAP=<seconds>` records that
many seconds of what the mixer submitted and rewrites it as a WAV (16-bit
stereo, 44.1 kHz) to `wiiu/hl2u/r17a_tap.wav` on the card every 15 seconds.
It is off in a normal build.

### Threaded mixing (`snd_mix_async`, 2026-12-10)

The Wii U takes Valve's console path in `S_Update_` (`snd_dma.cpp`, the one
the 360 shipped with): `MIX_PaintChannels` runs on its own thread
(`S_Update_Thread`, a paint every 33 ms, `snd_mixahead` ahead) instead of in
the main thread's sound frame. The main thread keeps the spatialisation
(`S_Update` under `g_SndMutex`); the mixer takes the same lock around its
paint, as on the 360. The thread pins itself to `hl2u_snd_mix_core` (default
0; read when the thread starts). **Default 0 since 2026-12-13**: with the thread on, the real Wii U
freezes in game (core 1 stops taking interrupts, on either mixer core;
HARDWARE_TEST.md §8), so mixing is back on the main thread (0.6-0.9 ms per
frame). `snd_mix_async 1` starts the thread again; `0`
stops the thread and mixes on the main thread again, at once. The census line
then counts 33 ms paints instead of per-frame ones. The device side is
unchanged: only the mixer thread writes the rings (`TransferSamples` runs
inside the locked paint), and the AX frame callback only counts frames.

## Faults found getting here

Two of them are not audio faults and cost most of the time. **Cemu 2.6 hangs
on any PowerPC `tw`/`twi` instruction, including one that is not taken.** GCC
plants them where it can prove undefined behaviour on one path:

- `GetSoundTime()` divides `DeviceSampleCount()` by `DeviceChannels()`. The
  base class returned 0 for the latter, so GCC speculatively devirtualised the
  call, proved a divide by zero on the base-class path and emitted
  `tweq vtable_slot, &CAudioDeviceBase::DeviceChannels`. `snd_dev_common.h`
  now returns 2.
- `CAudioMixerWaveADPCM::DecodeBlock()` divides by `NumChannels()`, which is 0
  without a header. It now returns early when the count is not positive.

The null device never showed either, because it is not `IsActive()` and the
whole `S_Update` path is skipped. Found by running Cemu with `--enable-gdbstub`
and sampling the main thread with `powerpc-eabi-gdb` (the PC sat on one
instruction). Any remaining conditional trap in an image shows up with
`objdump -d | grep "	tw"`; `vgui::ListViewPanel::ScrollToItem` was the
last hand-found one (INT_MIN / -1, `tweqi r31,-1`).

That is now closed globally: the root `CMakeLists.txt` adds
`-fno-isolate-erroneous-paths-dereference` and `-fno-isolate-erroneous-paths-attribute`
for the Wii U build. The image at 4b9510a had 1600 `trap` and 3 conditional
traps; the clean rebuild at 891c33e has none in code this build compiles. Two
unconditional `trap`s remain, in the prebuilt FreeType (`TT_RunIns`,
`ft_glyphslot_preset_bitmap`), outside any flag we control.

Byte order, at the load point, each marked `// HL2U:`:

- **16-bit PCM samples** (`CAudioSourceWave::ConvertSamples`). PC waves are
  little-endian; the mixers read native shorts. `ConvertSamples` is already
  where 8-bit data is made signed and every load path goes through it
  (resident data, the startup snippet, each streaming buffer).
- **WAV `fmt ` chunk** in `GetStartupData` (`LittleWord` on the format tag and
  bit depth; unswapped, 16 read as 4096 and the wave was refused).
- **MS-ADPCM** (`snd_wave_mixer_adpcm.cpp`): the header, the coefficient table
  and each block's predictor/delta/two samples are read by byte position.
  The decoder's output is native shorts already.
- **Flex expressions** (`.vfe`, `c_baseflex.cpp`, `baseflex.cpp`): the swap was
  gated on `IsX360()`, so `numkeys` was read raw and `operator new` threw a
  `bad_alloc` the moment a speaking character's expression loaded. Gated on
  `IsByteswappedAssetPlatform()` now.
- RIFF chunk ids and sizes and the cue/sampler chunks were already swapped
  (`riff.cpp`, `snd_wave_source.cpp`).

Not faults: there is no PC `sound.cache` on the card, so the engine builds its
own through `CUtlCachedFileData`, written and read on this host. A PC-built
`.sound.cache` would not read back.

## What plays and what does not

- PCM 8- and 16-bit, mono and stereo, and MS-ADPCM: play.
- **MP3 plays** (R20-E). The decoder is Valve's own `vaudio_minimp3`
  (`engine/voice_codecs/minimp3/mp3codecs.cpp`, an `IVAudio` that wraps lieff's
  minimp3), now built into `nilusr_engine`; `snd_dma.cpp`'s `VAudioInit` finds it
  through the static `Sys_LoadModule`/`CreateInterface`. It was excluded because
  `minimp3_ex.h` was missing from `engine_port/nilusr/`; `minimp3.h`,
  `minimp3_ex.h` and `LICENSE` (CC0, public domain) now live in
  `engine_port/nilusr/thirdparty/minimp3/`, copied from the nilusr submodule's
  `thirdparty/` (`third_party/nilusr`). Verified under Cemu: the intro's
  `music/HL2_intro.mp3` opens as 44 100 Hz, 2 channels, 7 476 480 samples and
  decodes 16 KiB per call; the mixer's channel count rises with it. Not verified:
  how the music sounds (no device capture of it was analysed). Note the engine
  decodes a whole MP3 into memory (`Audio_CreateMemoryMP3`: the streamed path is
  marked "TOSUCK" in the vendored source), so a long track costs its PCM size in
  heap: `HL2_intro.mp3` (85 s) is about 15 MB decoded. The `Audio_Create*Wave` guard
  that returns NULL when `vaudio` is NULL stays, for a build without the module.
- Sentences, soundscripts, DSP, spatialisation: Valve's, untouched.

## Verification (Cemu 2.6, instance B, `d1_trainstation_01 engine padscript pad_train.txt`)

A 150 s capture of the device's ring, analysed on the host:

- Digital silence for the first 10 s (the engine is loading and the intro is
  black), then audio; no clipping (peak about 21 000 of 32 767); 44.1 kHz.
- The G-Man's `*vo/gman_misc/gman_riseshine.wav` (MS-ADPCM, 22 050 Hz) starts at
  game time 9.83 s. The decoded original (a Python MS-ADPCM decoder over the
  file pulled from the VPK) correlates with the capture at 10.36 s with a
  normalised cross-correlation of 0.970 (best elsewhere in the window: 0.109),
  gain 0.59, residual 6 % of the energy. That is the same audio, decoded on the
  console, through the mixer, byte-order intact.
- The later G-Man lines and the Breen broadcasts appear in the log and as
  speech-band energy in the capture (the broadcasts with a small left/right
  difference: they are positioned).
- Player footsteps start (`player/footsteps/concrete*.wav` on entity 1, volume
  0.20) while the scripted pad walks him; at that volume under the ambience the
  correlation with the source files is only just above chance (0.082 against a
  control maximum of 0.070), so this is the log's evidence more than the
  capture's.

On the console the engine path has run with sound in every hardware session
(docs/HARDWARE_TEST.md); `tools/tv_viewer.py` shows the TV's audio levels
from the capture card. Not measured: that the frame-counted clock holds
against the DSP over hours.
