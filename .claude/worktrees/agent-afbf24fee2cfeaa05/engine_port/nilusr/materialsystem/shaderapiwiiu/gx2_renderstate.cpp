//=============================================================================
// GX2 render state implementation.
//=============================================================================

#include "gx2_renderstate.h"
#include <gx2/context.h>
#include <whb/log.h>
#include <string.h>
#include "gx2_trace.h"

namespace gx2
{
    CGX2RenderState::CGX2RenderState()
        : m_nNextStateID(1)
    {
        // RenderStateObject's default ctor already clears each slot; a memset
        // over it would be wrong the moment the struct grows a real member.
    }

    CGX2RenderState::~CGX2RenderState()
    {
    }

    RenderStateObject CGX2RenderState::CreateRenderState(bool bDepthWrite, bool bDepthTest,
                                                         bool bBlend, uint32_t nBlendSrc, 
                                                         uint32_t nBlendDst)
    {
        RenderStateObject result;

        // Find a free slot
        for (int i = 0; i < MAX_RENDER_STATES; ++i)
        {
            if (!m_RenderStates[i].IsValid())
            {
                result.m_nID = m_nNextStateID++;
                result.m_bDepthWrite = bDepthWrite;
                result.m_bDepthTest = bDepthTest;
                result.m_bBlend = bBlend;
                result.m_nBlendFactorSrc = nBlendSrc;
                result.m_nBlendFactorDst = nBlendDst;
                
                m_RenderStates[i] = result;
                
                GX2_TRACE("HL2U: Created render state ID %u (depth_write=%d depth_test=%d blend=%d)",
                          result.m_nID, bDepthWrite, bDepthTest, bBlend);
                return result;
            }
        }

        WHBLogPrintf("HL2U: Render state pool exhausted");
        return result;
    }

    void CGX2RenderState::FreeRenderState(RenderStateObject& state)
    {
        if (!state.IsValid())
        {
            return;
        }

        for (int i = 0; i < MAX_RENDER_STATES; ++i)
        {
            if (m_RenderStates[i].m_nID == state.m_nID)
            {
                m_RenderStates[i] = RenderStateObject();
                state.m_nID = 0;
                return;
            }
        }
    }

    void CGX2RenderState::ApplyRenderState(const RenderStateObject& state)
    {
        if (!state.IsValid())
        {
            return;
        }

        // Convert Source render state to GX2 commands
        // In a real implementation, this would call:
        // - GX2SetDepthOnlyControl
        // - GX2SetColorControl
        // - GX2SetBlendControl
        // etc.

        GX2_TRACE("HL2U: Applied render state ID %u", state.m_nID);
    }

    RenderStateObject CGX2RenderState::GetDefaultRenderState()
    {
        return CreateRenderState(true, true, false, 0, 0);
    }

}  // namespace gx2
