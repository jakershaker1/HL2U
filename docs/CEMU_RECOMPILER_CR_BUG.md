# Cemu recompiler: a CR field read by `mfcr` in a later basic block is stale

This is a draft bug report for the Cemu project. It has **not** been filed
anywhere. It is also the reference for the workaround this port builds with
(`-fno-gcse -fno-cse-follow-jumps`, root `CMakeLists.txt`) and for
`tools/cemu_cr_audit.py`.

The workaround is for Cemu only: the console runs the same code correctly,
and the hardware profile (`-DHL2U_HW_RELEASE=ON`) builds without it
(`HL2U_CEMU_WORKAROUNDS OFF`; docs/BUILD.md).

## Summary

In Cemu's PowerPC recompiler, a condition-register field that is set by a
compare in one basic block and read with `mfcr` in a later block can come back
with stale LT/GT/EQ bits. The interpreter runs the same code correctly.

- **Affected:** Cemu 2.6 (measured with the probes below). Cemu 2.5 shows the
  same engine-level faults (measured by another run of this project, not with
  these probes). Both the single-core and multi-core recompiler modes.
- **Not affected:** `--force-interpreter`.
- **Who meets it:** code built with GCC (devkitPPC, here 16.1.0, `-mcpu=750
  -O2`). GCC keeps a compare result alive across a function call by saving the
  CR to a GPR (`mfcr rN` ... `bl` ... `mtcrf 128,rN`), and materialises a
  comparison as a value with `mfcr` + `rlwinm` after an earlier branch on the
  same compare. Commercial titles were not built with GCC, which is the likely
  reason this has not been reported.

## The two minimal probes

Both are plain functions. Each was called 30,000 times in a loop, twice, from
a homebrew RPX (wut). Results are counts of the return value.

| probe | expected | recompiler, first 30,000 | recompiler, second 30,000 | interpreter, 2 x 30,000 |
|---|---|---|---|---|
| `p_mfcr_call(0, &x, 1)` | 1 | 1: 20,318, 2: 9,682 | **2: 30,000** | 1: 60,000 |
| `p_mfcr_ret(5, 0)` | 2 | 2: 20,339, 8: 9,661 | **8: 30,000** | 2: 60,000 |

The first pass is mixed because the code runs interpreted until the recompiler
has compiled it. From then on every call is wrong.

Each probe first leaves a known value in cr0 (LT) and reads it with `mfcr`, so
that the stale value is predictable.

### Probe 1: compare, `mfcr`, call, `mtcrf`

This is the prologue GCC generated for a real function
(`if (!count) return 0; if (!p) return 0; Builder b; for (i = 0; i < count; ...)`).

```asm
p_nop:
    blr

# int p_mfcr_call(int unused, void *p, int count)   expected: 1 for count > 0
p_mfcr_call:
    li    0,-1
    cmpwi 0,0,0          # cr0 = LT
    mfcr  0              # read it, so it is really stored
    b     9f
9:  stwu  1,-32(1)
    stw   29,20(1)
    mr.   29,5           # cr0 = count compared with 0   <-- these bits are lost
    stw   31,28(1)
    beq   4f
    mfcr  31             # save CR: reads cr0 set in the previous block
    cmpwi 4,0            # cr0 reused for the next test
    stw   30,24(1)
    mr    30,4
    beq   3f
    mflr  0
    stw   0,36(1)
    bl    p_nop
    mtcrf 128,31         # restore cr0
    ble   2f             # count <= 0 ?
    li    3,1            # correct for count = 1
    b     5f
2:  li    3,2            # what the recompiler returns: stale LT
5:  lwz   0,36(1)
    mtlr  0
    lwz   30,24(1)
    lwz   29,20(1)
    lwz   31,28(1)
    addi  1,1,32
    blr
3:  li    3,3
    lwz   30,24(1)
    lwz   29,20(1)
    lwz   31,28(1)
    addi  1,1,32
    blr
4:  li    3,4
    lwz   29,20(1)
    lwz   31,28(1)
    addi  1,1,32
    blr
```

The saved value has the right EQ bit and stale LT/GT. With `count = -1` the
answer is right only because the stale value is also LT.

It matters that the two early exits (`3:` and `4:`) end in their own `blr`. A
version in which they branched to a shared epilogue returned the right answer
30,000 times out of 30,000.

### Probe 2: compare, branch on another field, `mfcr`, return

```asm
# int p_mfcr_ret(int x, int y)   expected: cr0 of (x compared with 5); x = 5 -> 2 (EQ)
p_mfcr_ret:
    li    0,-1
    cmpwi 0,0,0          # cr0 = LT
    mfcr  0
    b     9f
9:  cmpwi 7,4,0
    cmpwi 0,3,5          # cr0 = x compared with 5     <-- these bits are lost
    bne   7,1f
    mfcr  3              # reads cr0 in the next block
    srwi  3,3,28
    blr
1:  cmpwi 7,4,1
    bne   7,2f
    li    3,0
    blr
2:  li    3,-1
    blr
```

The recompiler returns 8 (the stale LT) instead of 2.

## Where the defect appears to be

**This part is second-hand.** The source was read through a web fetch tool
that returns quotes and summaries of a file, not from a checkout, at tag
`v2.6`. The identifiers below are as quoted to us. Someone with the source
open can confirm or refute each point in a minute.

File `src/Cafe/HW/Espresso/Recompiler/PPCRecompilerImlOptimizer.cpp`.

1. **`PPCRecompiler_removeRedundantCRUpdates`**, the first loop, which fills
   each segment's `crBitsInput`, `crBitsRead` and `crBitsWritten`. The branch
   for `PPCREC_IML_OP_MFCR` does `imlSegment->crBitsRead |= 0xFFFFFFFF` and
   does not add anything to `crBitsInput`. The branches for conditional jumps
   set both.

   `_PPCRecompiler_getCROverwriteMask` computes a segment's own contribution
   as `crBitsWritten & ~crBitsInput`. A segment that does `mfcr` and then
   writes cr0 (probe 1's second block: `mfcr 31 ; cmpwi 4,0`) therefore counts
   as overwriting cr0 without reading it.

   Expected fix: in the MFCR branch, also
   `crBitsInput |= (0xFFFFFFFF & ~crBitsWritten)`.

2. **`_PPCRecompiler_getCROverwriteMask`**, the branch for a segment with
   `nextSegmentIsUncertain` when `segmentListCount >= 5`: it does `return 7`
   (cr0 LT/GT/EQ treated as dead on leaving the function) without removing the
   bits that segment itself reads. Probe 2's second block (`mfcr 3 ; srwi ;
   blr`) reads cr0 and then returns.

   Expected fix: `return 7 & ~imlSegment->crBitsInput` (after fix 1 makes
   `crBitsInput` complete).

In both cases the result is a non-zero `crIgnoreMask` on the earlier compare.
The x64 backend then skips the `setcc` into `hCPU->cr` for those bits
(`PPCRecompilerX64Gen_updateCRLogical` and the compare paths test
`crIgnoreMask` per bit), and the later `mfcr` reads whatever was stored
before.

What would confirm it: dump `crIgnoreMask` for the `mr.` / `cmpwi 0,3,5`
instruction when compiling the probes; it should be 0 for the LT and GT bits
and is expected to be non-zero.

## A separate fault, not explained by this

newlib's `_realloc_r` is also mis-run by the recompiler: its unrolled copy of
a 36-byte block copies 7 words instead of 9, because a `beq cr0` is not taken
although the `cmplwi r5,36` two compare-and-branch pairs earlier set EQ. There
is no `mfcr` in that code, and by the algorithm as quoted above cr0.EQ should
be kept. It reproduces only inside the real function: probes with the same
branch shape (with the reader 0, 64, 512 and 2,000 instructions away, with
loads and stores in between, and with a compare on cr0 in the block laid out
just before the reader) all return the right answer.

Measurement: a loop of 3,000 moving `realloc`s of 32- and 36-byte blocks
loses the eighth word of every moved block once the code is compiled, in 6
runs of 6; 0 of 36,000 under the interpreter. The port wraps `realloc` to
avoid that copy (`platform/wiiu/libc_compat_wiiu.cpp`,
`docs/ENGINE_BRINGUP.md` section 9.12). It is unpinned and may be a third
defect.
