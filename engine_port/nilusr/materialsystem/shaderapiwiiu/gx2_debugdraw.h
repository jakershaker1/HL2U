//=============================================================================
// Bring-up draw path (milestone M1) - the first real GX2 geometry in the port.
//
// Purpose:
//   Draws one hardcoded triangle straight to the current render target,
//   bypassing the material system entirely. That is the point: it isolates the
//   GPU pipeline (GFD load, fetch shader, attribute streams, cache
//   invalidation, GX2DrawEx) from Source's shader/snapshot machinery, so a
//   black screen means exactly one of those two halves.
//
//   It is also the port's endianness check on real hardware. The triangle's
//   positions are big-endian floats and its colours are packed byte-for-byte
//   the way CVertexBuilder::Color4ub packs them, so the vertex colours coming
//   out red/green/blue is evidence that both the attribute endian swap and the
//   ARGB component select are right - see docs/RENDERER.md section 6.3.
//
//   Deliberately dependency-free at the header level so main.cpp can call it
//   without pulling in GX2 headers.
//=============================================================================

#pragma once

namespace gx2
{
    // Loads the built-in shader and builds the vertex buffer. Safe to call
    // more than once; GX2 (WHBGfxInit) must already be up. Returns false and
    // logs if the port was built without the shader toolchain.
    bool DebugDrawInit();

    void DebugDrawShutdown();

    // True once Init has succeeded and there is something to draw.
    bool DebugDrawIsAvailable();

    // Draws the triangle into whatever render pass is currently open. Must be
    // called between the render-target pass begin and end - for the material
    // system path that means between IShaderAPI::BeginFrame and EndFrame.
    //
    // flRotationRadians spins it about Z through a matrix uploaded to the
    // vertex uniform registers. Motion is the test: it proves constants reach
    // the GPU every frame. Ignored if the port fell back to the pass-through
    // shader, which has no matrix.
    void DebugDrawTriangle(float flRotationRadians);

    // Draws a quad sampling a procedurally generated checkerboard, to the
    // right of the triangle. Same contract as DebugDrawTriangle.
    //
    // This is the texture path's equivalent of the bring-up triangle: it
    // proves surface allocation, upload and cache flush, sampler creation,
    // texture/sampler binding and the shader's TEX clause, with no content
    // mounted and without going through the material system. A checkerboard
    // rather than a flat colour because it makes wrong tiling, wrong pitch and
    // wrong UV interpolation all visible at a glance.
    void DebugDrawTexturedQuad(float flRotationRadians);

    // Displays a self-contained diagnostic screen on both TV and GamePad using
    // the console's system font (no game fonts or assets required), waiting
    // until the user presses A, B, +, or exits via HOME. Body lines with tabs
    // are drawn as list rows of up to three columns.
    void DebugShowErrorScreen(const char* pszTitle, const char* pszBody);

}  // namespace gx2
