//=============================================================================
// Per-draw tracing gate for the GX2 backend.
//
// WHBLogPrintf goes to Cemu's log window and, on hardware, out over UDP. At
// HL2's draw-call counts that costs orders of magnitude more than the draw
// itself and floods the log past the point of being readable. Everything on a
// per-draw or per-state-change path logs through GX2_TRACE so it can be
// compiled out, and it is off by default.
//
// Turn it on for bring-up with:
//   target_compile_definitions(nilusr_shaderapiwiiu PRIVATE HL2U_GX2_TRACE_DRAWS=1)
//=============================================================================

#pragma once

#include <whb/log.h>

#ifndef HL2U_GX2_TRACE_DRAWS
#define HL2U_GX2_TRACE_DRAWS 0
#endif

#if HL2U_GX2_TRACE_DRAWS
#define GX2_TRACE(...) WHBLogPrintf(__VA_ARGS__)
#else
#define GX2_TRACE(...) ((void)0)
#endif
