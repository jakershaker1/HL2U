//=============================================================================
// GX2 program implementation.
//=============================================================================

#include "gx2_program.h"
#include "gx2_frame.h"   // HL2U: PipeFree (hl2u_gpu_pipeline)
#include "gx2_cpuflush.h"
#include "gx2_shader.h"
#include "gx2_stateshadow.h"   // HL2U (perf): per-stage shader filter
#include "gx2_stats.h"

#include <gx2/mem.h>
#include <gx2/registers.h>
#include <whb/gfx.h>
#include <whb/log.h>

#include <malloc.h>   // memalign - newlib puts it here, not in stdlib.h
#include <stdlib.h>
#include <string.h>

namespace gx2
{
    CGX2Program::CGX2Program()
        : m_pVertexShader(NULL), m_pPixelShader(NULL), m_pFetchShaderProgram(NULL)
    {
        memset(&m_FetchShader, 0, sizeof(m_FetchShader));
    }

    CGX2Program::~CGX2Program()
    {
        Destroy();
    }

    bool CGX2Program::ResolveAttribLocation(const char* pszName, uint32_t* pnLocationOut) const
    {
        if (!m_pVertexShader || !pszName || !pnLocationOut)
        {
            return false;
        }

        for (uint32_t i = 0; i < m_pVertexShader->attribVarCount; ++i)
        {
            const GX2AttribVar& var = m_pVertexShader->attribVars[i];
            if (var.name && strcmp(var.name, pszName) == 0)
            {
                *pnLocationOut = var.location;
                return true;
            }
        }

        return false;
    }

    bool CGX2Program::Load(const void* pGFDData, uint32_t nDataSize,
                           const ProgramAttrib_t* pAttribs, int nAttribCount)
    {
        Destroy();

        if (!pGFDData || nDataSize == 0)
        {
            WHBLogPrintf("HL2U: CGX2Program::Load got no shader data");
            return false;
        }

        if (nAttribCount <= 0 || nAttribCount > MAX_PROGRAM_ATTRIBS || !pAttribs)
        {
            WHBLogPrintf("HL2U: CGX2Program::Load with %d attributes (max %d)",
                         nAttribCount, MAX_PROGRAM_ATTRIBS);
            return false;
        }

        // Check the container before handing it to WHBGfx. WHBGfxLoadGFD*
        // walks the block chain assuming the header is sound; a truncated or
        // non-GFD blob would be read past its end rather than rejected.
        if (!CGX2ShaderManager::IsKnownShaderBinary(pGFDData, nDataSize))
        {
            WHBLogPrintf("HL2U: CGX2Program::Load rejected a %u-byte blob "
                         "that is not a GFD file",
                         nDataSize);
            return false;
        }

        m_pVertexShader = WHBGfxLoadGFDVertexShader(0, pGFDData);
        if (!m_pVertexShader)
        {
            WHBLogPrintf("HL2U: no vertex shader in GFD blob");
            Destroy();
            return false;
        }

        m_pPixelShader = WHBGfxLoadGFDPixelShader(0, pGFDData);
        if (!m_pPixelShader)
        {
            WHBLogPrintf("HL2U: no pixel shader in GFD blob");
            Destroy();
            return false;
        }

        // A shader with no attribute metadata at all is its own failure, and
        // worth naming: it means the .gsh was built without its $ATTRIB_VARS
        // reaching the file. Such a shader also has an empty SQ_VTX_SEMANTIC
        // table, so even bound by hand it would fetch nothing and draw
        // nothing. Say so here rather than letting it look like a typo in one
        // attribute name.
        if (m_pVertexShader->attribVarCount == 0)
        {
            WHBLogPrintf("HL2U: vertex shader carries NO attribute metadata. "
                         "The .gsh was assembled without its $ATTRIB_VARS - "
                         "check it with tools/gsh_dump.py");
            Destroy();
            return false;
        }

        // Build the attribute streams, resolving each location from the
        // shader's own table.
        GX2AttribStream streams[MAX_PROGRAM_ATTRIBS];
        memset(streams, 0, sizeof(streams));

        for (int i = 0; i < nAttribCount; ++i)
        {
            uint32_t nLocation = 0;
            if (!ResolveAttribLocation(pAttribs[i].m_pszName, &nLocation))
            {
                WHBLogPrintf("HL2U: shader has no attribute named '%s' - "
                             "check the $ATTRIB_VARS block in the .vsh. "
                             "It declares %u:",
                             pAttribs[i].m_pszName ? pAttribs[i].m_pszName : "(null)",
                             m_pVertexShader->attribVarCount);
                for (uint32_t j = 0; j < m_pVertexShader->attribVarCount; ++j)
                {
                    const GX2AttribVar& var = m_pVertexShader->attribVars[j];
                    WHBLogPrintf("HL2U:   [%u] '%s' location %u",
                                 j, var.name ? var.name : "(null)", var.location);
                }
                Destroy();
                return false;
            }

            streams[i].location   = nLocation;
            streams[i].buffer     = pAttribs[i].m_nBuffer;
            streams[i].offset     = pAttribs[i].m_nOffset;
            streams[i].format     = pAttribs[i].m_Format;
            streams[i].type       = GX2_ATTRIB_INDEX_PER_VERTEX;
            streams[i].aluDivisor = 0;
            streams[i].mask       = pAttribs[i].m_nMask;
            streams[i].endianSwap = pAttribs[i].m_EndianSwap;
        }

        const uint32_t nFetchSize = GX2CalcFetchShaderSizeEx(
            (uint32_t)nAttribCount, GX2_FETCH_SHADER_TESSELLATION_NONE,
            GX2_TESSELLATION_MODE_DISCRETE);

        m_pFetchShaderProgram = memalign(GX2_SHADER_PROGRAM_ALIGNMENT, nFetchSize);
        if (!m_pFetchShaderProgram)
        {
            WHBLogPrintf("HL2U: out of memory for a %u-byte fetch shader", nFetchSize);
            Destroy();
            return false;
        }

        GX2InitFetchShaderEx(&m_FetchShader,
                             static_cast<uint8_t*>(m_pFetchShaderProgram),
                             (uint32_t)nAttribCount, streams,
                             GX2_FETCH_SHADER_TESSELLATION_NONE,
                             GX2_TESSELLATION_MODE_DISCRETE);

        // The fetch shader was generated by the CPU into cached memory; the
        // GPU fetches it from RAM. Without this the GPU runs whatever was
        // there before.
        FlushCPUWrites(GX2_INVALIDATE_MODE_CPU_SHADER, m_pFetchShaderProgram, nFetchSize);

        WHBLogPrintf("HL2U: program loaded (%d attributes, %u-byte fetch shader)",
                     nAttribCount, nFetchSize);
        return true;
    }

    namespace
    {
        void FreeVertexShader(void* p) { WHBGfxFreeVertexShader(static_cast<GX2VertexShader*>(p)); }
        void FreePixelShader(void* p) { WHBGfxFreePixelShader(static_cast<GX2PixelShader*>(p)); }
    }

    void CGX2Program::Destroy()
    {
        // HL2U (perf): a shader whose memory is going must not match the
        // shadow if something new is later allocated at the same address.
        if (g_StateShadow.m_pFetchShader == &m_FetchShader ||
            (m_pVertexShader && g_StateShadow.m_pVertexShader == m_pVertexShader) ||
            (m_pPixelShader && g_StateShadow.m_pPixelShader == m_pPixelShader))
        {
            StateShadowInvalidate();
        }
        // HL2U: the GPU fetches shader programs from this memory, and a
        // pipelined previous frame may still be running them (gx2_frame.h).
        if (m_pVertexShader)
        {
            PipeFreeWith(&FreeVertexShader, m_pVertexShader);
            m_pVertexShader = NULL;
        }
        if (m_pPixelShader)
        {
            PipeFreeWith(&FreePixelShader, m_pPixelShader);
            m_pPixelShader = NULL;
        }
        if (m_pFetchShaderProgram)
        {
            PipeFree(m_pFetchShaderProgram);
            m_pFetchShaderProgram = NULL;
        }
        memset(&m_FetchShader, 0, sizeof(m_FetchShader));
    }

    void CGX2Program::Apply() const
    {
        if (!IsValid())
        {
            return;
        }

        // HL2U (perf): each stage only when it differs from the one last
        // set (gx2_stateshadow.h). Programs the cache dedupes share all
        // three; hl2u_state_filter 0 sets all three, as before.
        StateShadow_t& sh = g_StateShadow;
        const bool bFilter = sh.m_bEnabled;
        if (!bFilter || sh.m_pFetchShader != &m_FetchShader)
        {
            GX2SetFetchShader(&m_FetchShader);
            sh.m_pFetchShader = &m_FetchShader;
            ++g_Stats.m_nShaderSets;
        }
        if (!bFilter || sh.m_pVertexShader != m_pVertexShader)
        {
            GX2SetVertexShader(m_pVertexShader);
            sh.m_pVertexShader = m_pVertexShader;
            ++g_Stats.m_nShaderSets;
        }
        if (!bFilter || sh.m_pPixelShader != m_pPixelShader)
        {
            GX2SetPixelShader(m_pPixelShader);
            sh.m_pPixelShader = m_pPixelShader;
            ++g_Stats.m_nShaderSets;
        }
    }

}  // namespace gx2
