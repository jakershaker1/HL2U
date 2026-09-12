//=============================================================================
// GX2 mesh rendering - converts dynamic buffers to GPU draw calls.
//
// Purpose:
//   Bridges between the Source mesh data (vertex/index buffers) and
//   GX2 drawing infrastructure.
//=============================================================================

#pragma once

#include <stdint.h>

namespace gx2
{
    // Forward declarations
    class CGX2Mesh;
    class CGX2ShaderManager;
    class CGX2RenderState;

    //------------------------------------------------------------------------
    // Mesh drawing command.
    //------------------------------------------------------------------------
    struct MeshDrawCmd
    {
        uint32_t m_nVertexCount;
        uint32_t m_nIndexCount;
        uint32_t m_nStartIndex;
        void* m_pVertexBuffer;
        void* m_pIndexBuffer;
        float m_Color[4];  // RGBA
    };

    //------------------------------------------------------------------------
    // GX2 mesh renderer.
    //------------------------------------------------------------------------
    class CGX2MeshRenderer
    {
    public:
        CGX2MeshRenderer();
        ~CGX2MeshRenderer();

        // Initialize mesh rendering infrastructure
        bool Initialize();

        // Shut down mesh rendering
        void Shutdown();

        // Draw a mesh from the current vertex/index buffers
        void DrawMesh(const MeshDrawCmd& cmd);

        // Draw a simple colored triangle for testing
        void DrawTestTriangle(float r, float g, float b, float a);

    private:
        bool m_bInitialized;
        uint32_t m_nDrawCalls;  // Total draw calls issued
    };

}  // namespace gx2
