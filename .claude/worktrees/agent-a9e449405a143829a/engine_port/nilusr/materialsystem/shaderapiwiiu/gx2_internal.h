//=============================================================================
// Internal hooks between the GX2 backend's pieces.
//
// Purpose:
//   A Source draw bounces between the mesh and the shader API twice: the mesh
//   hands the draw to the shader API, which runs the material's passes, and
//   each pass calls back into the mesh to actually submit. Neither object owns
//   the other, and the shader API's class is file-local to shaderapiwiiu.cpp,
//   so the two directions meet here.
//
//   See docs/RENDERER.md section 1 for the full call chain.
//=============================================================================

#pragma once

namespace gx2
{
    class CGX2Mesh;

    //------------------------------------------------------------------------
    // Implemented in shaderapiwiiu.cpp.
    //
    // Called from CGX2Mesh::Draw. Records the mesh as the one being drawn and
    // hands control to the bound material, which runs its shader once per
    // pass; each pass ends up back in CGX2Mesh::RenderPass. Does nothing if no
    // material is bound - that is a caller error, not a state to recover from,
    // and it is logged.
    //------------------------------------------------------------------------
    void ShaderAPIDrawMesh(CGX2Mesh* pMesh);

}  // namespace gx2
