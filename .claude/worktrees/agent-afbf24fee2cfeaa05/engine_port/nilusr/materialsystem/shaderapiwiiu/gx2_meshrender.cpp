//=============================================================================
// GX2 mesh rendering implementation.
//=============================================================================

#include "gx2_meshrender.h"
#include <gx2/draw.h>
#include <whb/log.h>
#include "gx2_trace.h"

namespace gx2
{
    CGX2MeshRenderer::CGX2MeshRenderer()
        : m_bInitialized(false), m_nDrawCalls(0)
    {
    }

    CGX2MeshRenderer::~CGX2MeshRenderer()
    {
        Shutdown();
    }

    bool CGX2MeshRenderer::Initialize()
    {
        WHBLogPrintf("HL2U: CGX2MeshRenderer initialized");
        m_bInitialized = true;
        return true;
    }

    void CGX2MeshRenderer::Shutdown()
    {
        if (m_bInitialized)
        {
            WHBLogPrintf("HL2U: CGX2MeshRenderer shutdown (issued %u draw calls)", m_nDrawCalls);
            m_bInitialized = false;
        }
    }

    void CGX2MeshRenderer::DrawMesh(const MeshDrawCmd& cmd)
    {
        if (!m_bInitialized)
        {
            return;
        }

        if (cmd.m_nIndexCount == 0)
        {
            return;
        }

        // In a real implementation, this would:
        // 1. Bind the vertex buffer as the active vertex data source
        // 2. Bind the index buffer for element indexing
        // 3. Set up vertex attributes (position, normal, texcoord, etc.)
        // 4. Bind compiled shaders (vertex + pixel)
        // 5. Set render state (blend, depth, etc.)
        // 6. Call GX2DrawIndexed with the proper primitive topology
        // 7. Restore previous state

        // For now, just track statistics
        m_nDrawCalls++;

        GX2_TRACE("HL2U: DrawMesh - %u vertices, %u indices, color(%.2f,%.2f,%.2f,%.2f)",
                  cmd.m_nVertexCount, cmd.m_nIndexCount,
                  cmd.m_Color[0], cmd.m_Color[1], cmd.m_Color[2], cmd.m_Color[3]);
    }

    void CGX2MeshRenderer::DrawTestTriangle(float r, float g, float b, float a)
    {
        if (!m_bInitialized)
        {
            return;
        }

        // In a real implementation, this would draw a hard-coded triangle
        // with three vertices. This is useful for testing the rendering
        // pipeline without requiring full mesh data.

        GX2_TRACE("HL2U: DrawTestTriangle - color(%.2f,%.2f,%.2f,%.2f)",
                  r, g, b, a);
    }

}  // namespace gx2
