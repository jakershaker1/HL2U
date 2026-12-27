//=============================================================================
// Shadow state implementation.
//=============================================================================

#include "gx2_shadowstate.h"
#include "gx2_stateshadow.h"   // HL2U (perf): register shadow
#include "gx2_stats.h"

#include "materialsystem/imesh.h"
#include "materialsystem/imaterial.h"

#include <whb/log.h>

namespace gx2
{
    //------------------------------------------------------------------------
    // CMeshMgr::ComputeVertexFormat (shaderapidx9/meshdx8.cpp), transcribed.
    //
    // Kept line for line so a diff against the DX9 original is short. The one
    // difference is the compression test: DX9 asks
    // g_pHardwareConfig->SupportsCompressedVertices(), which is
    // VERTEX_COMPRESSION_NONE on this backend (shaderapiwiiu_stubs.h), so the
    // COMPRESSED bit is always stripped - which is also what CGX2Mesh needs,
    // because its fat vertex has no compressed layout (gx2_mesh.cpp reports
    // VERTEX_COMPRESSION_NONE for every lock).
    //------------------------------------------------------------------------
    VertexFormat_t ComputeVertexFormat(unsigned int flags, int nTexCoordArraySize,
                                       int* pTexCoordDimensions, int numBoneWeights,
                                       int userDataSize)
    {
        // Construct a bitfield that makes sense and is unique from the standard FVF formats
        VertexFormat_t fmt = flags & ~VERTEX_FORMAT_USE_EXACT_FORMAT;

        // Vertex compression is disabled - make sure all materials
        // say "No!" to compressed verts ( tested in IsValidVertexFormat() )
        fmt &= ~VERTEX_FORMAT_COMPRESSED;

        // This'll take 3 bits at most
        Assert(numBoneWeights <= 4);

        if (numBoneWeights > 0)
        {
            fmt |= VERTEX_BONEWEIGHT(2); // Always exactly two weights
        }

        // Size is measured in # of floats
        Assert(userDataSize <= 4);
        fmt |= VERTEX_USERDATA_SIZE(userDataSize);

        // NOTE: If pTexCoordDimensions isn't specified, then nTexCoordArraySize
        // is interpreted as meaning that we have n 2D texcoords in the first N texcoord slots
        nTexCoordArraySize = MIN(nTexCoordArraySize, (int)VERTEX_MAX_TEXTURE_COORDINATES);
        for (int i = 0; i < nTexCoordArraySize; ++i)
        {
            if (pTexCoordDimensions)
            {
                Assert(pTexCoordDimensions[i] >= 0 && pTexCoordDimensions[i] <= 4);
                fmt |= VERTEX_TEXCOORD_SIZE((TextureStage_t)i, pTexCoordDimensions[i]);
            }
            else
            {
                fmt |= VERTEX_TEXCOORD_SIZE((TextureStage_t)i, 2);
            }
        }

        return fmt;
    }

    namespace
    {
        //--------------------------------------------------------------------
        // Source's depth and alpha comparison enums happen to share GX2's
        // numbering, but they are written out anyway: the day one of the two
        // gains a value the coincidence breaks, and the symptom would be
        // geometry failing the wrong test rather than a compile error.
        //--------------------------------------------------------------------
        GX2CompareFunction ToGX2DepthFunc(ShaderDepthFunc_t func)
        {
            switch (func)
            {
            case SHADER_DEPTHFUNC_NEVER:           return GX2_COMPARE_FUNC_NEVER;
            case SHADER_DEPTHFUNC_NEARER:          return GX2_COMPARE_FUNC_LESS;
            case SHADER_DEPTHFUNC_EQUAL:           return GX2_COMPARE_FUNC_EQUAL;
            case SHADER_DEPTHFUNC_NEAREROREQUAL:   return GX2_COMPARE_FUNC_LEQUAL;
            case SHADER_DEPTHFUNC_FARTHER:         return GX2_COMPARE_FUNC_GREATER;
            case SHADER_DEPTHFUNC_NOTEQUAL:        return GX2_COMPARE_FUNC_NOT_EQUAL;
            case SHADER_DEPTHFUNC_FARTHEROREQUAL:  return GX2_COMPARE_FUNC_GEQUAL;
            case SHADER_DEPTHFUNC_ALWAYS:          return GX2_COMPARE_FUNC_ALWAYS;
            default:                               return GX2_COMPARE_FUNC_LEQUAL;
            }
        }

        GX2CompareFunction ToGX2AlphaFunc(ShaderAlphaFunc_t func)
        {
            switch (func)
            {
            case SHADER_ALPHAFUNC_NEVER:    return GX2_COMPARE_FUNC_NEVER;
            case SHADER_ALPHAFUNC_LESS:     return GX2_COMPARE_FUNC_LESS;
            case SHADER_ALPHAFUNC_EQUAL:    return GX2_COMPARE_FUNC_EQUAL;
            case SHADER_ALPHAFUNC_LEQUAL:   return GX2_COMPARE_FUNC_LEQUAL;
            case SHADER_ALPHAFUNC_GREATER:  return GX2_COMPARE_FUNC_GREATER;
            case SHADER_ALPHAFUNC_NOTEQUAL: return GX2_COMPARE_FUNC_NOT_EQUAL;
            case SHADER_ALPHAFUNC_GEQUAL:   return GX2_COMPARE_FUNC_GEQUAL;
            case SHADER_ALPHAFUNC_ALWAYS:   return GX2_COMPARE_FUNC_ALWAYS;
            default:                        return GX2_COMPARE_FUNC_ALWAYS;
            }
        }

        // These two do NOT share a numbering - Source orders DST_COLOR before
        // SRC_ALPHA, GX2 the other way round.
        GX2BlendMode ToGX2BlendMode(ShaderBlendFactor_t factor)
        {
            switch (factor)
            {
            case SHADER_BLEND_ZERO:                     return GX2_BLEND_MODE_ZERO;
            case SHADER_BLEND_ONE:                      return GX2_BLEND_MODE_ONE;
            case SHADER_BLEND_DST_COLOR:                return GX2_BLEND_MODE_DST_COLOR;
            case SHADER_BLEND_ONE_MINUS_DST_COLOR:      return GX2_BLEND_MODE_INV_DST_COLOR;
            case SHADER_BLEND_SRC_ALPHA:                return GX2_BLEND_MODE_SRC_ALPHA;
            case SHADER_BLEND_ONE_MINUS_SRC_ALPHA:      return GX2_BLEND_MODE_INV_SRC_ALPHA;
            case SHADER_BLEND_DST_ALPHA:                return GX2_BLEND_MODE_DST_ALPHA;
            case SHADER_BLEND_ONE_MINUS_DST_ALPHA:      return GX2_BLEND_MODE_INV_DST_ALPHA;
            case SHADER_BLEND_SRC_ALPHA_SATURATE:       return GX2_BLEND_MODE_SRC_ALPHA_SAT;
            case SHADER_BLEND_SRC_COLOR:                return GX2_BLEND_MODE_SRC_COLOR;
            case SHADER_BLEND_ONE_MINUS_SRC_COLOR:      return GX2_BLEND_MODE_INV_SRC_COLOR;
            default:                                    return GX2_BLEND_MODE_ONE;
            }
        }

        GX2PolygonMode ToGX2PolyMode(ShaderPolyMode_t mode)
        {
            switch (mode)
            {
            case SHADER_POLYMODE_POINT: return GX2_POLYGON_MODE_POINT;
            case SHADER_POLYMODE_LINE:  return GX2_POLYGON_MODE_LINE;
            default:                    return GX2_POLYGON_MODE_TRIANGLE;
            }
        }
    }

    uint32_t HashShaderName(const char* pszName)
    {
        // FNV-1a. Shader names are compared by identity only - the hash never
        // has to be reversed - and collisions across the ~50 names a Source
        // game uses are not a practical concern.
        uint32_t nHash = 2166136261u;
        if (pszName)
        {
            for (const char* p = pszName; *p; ++p)
            {
                nHash ^= (uint32_t)(unsigned char)(*p);
                nHash *= 16777619u;
            }
        }
        return nHash;
    }

    namespace
    {
        // A Source game names a few dozen shaders. This is deliberately a
        // flat array with a linear scan: it is written once per distinct
        // name at snapshot time and read only when something has already
        // gone wrong, so nothing here is on a hot path.
        const int kMaxInternedNames = 128;
        const int kMaxNameLength = 32;

        char     s_InternedNames[kMaxInternedNames][kMaxNameLength];
        uint32_t s_InternedHashes[kMaxInternedNames];
        int      s_nInternedNames = 0;
    }

    uint32_t InternShaderName(const char* pszName)
    {
        const uint32_t nHash = HashShaderName(pszName);
        if (!pszName || !pszName[0])
        {
            return nHash;
        }

        for (int i = 0; i < s_nInternedNames; ++i)
        {
            if (s_InternedHashes[i] == nHash)
            {
                return nHash;
            }
        }

        if (s_nInternedNames < kMaxInternedNames)
        {
            char* pDst = s_InternedNames[s_nInternedNames];
            int i = 0;
            for (; pszName[i] && i + 1 < kMaxNameLength; ++i)
            {
                pDst[i] = pszName[i];
            }
            pDst[i] = '\0';
            s_InternedHashes[s_nInternedNames] = nHash;
            ++s_nInternedNames;
        }

        return nHash;
    }

    const char* ShaderNameFromHash(uint32_t nHash)
    {
        for (int i = 0; i < s_nInternedNames; ++i)
        {
            if (s_InternedHashes[i] == nHash)
            {
                return s_InternedNames[i];
            }
        }
        return NULL;
    }

    //------------------------------------------------------------------------
    // ShadowState_t
    //------------------------------------------------------------------------
    // HL2U (perf): each register is issued only when it differs from what
    // was last issued (gx2_stateshadow.h, which lists every place that must
    // invalidate the shadow). hl2u_state_filter 0 issues all seven, as before.
    StateShadow_t g_StateShadow = { true, 0 };

    void StateShadowSetEnabled(bool bEnabled)
    {
        if (g_StateShadow.m_bEnabled != bEnabled)
        {
            g_StateShadow.m_bEnabled = bEnabled;
            StateShadowInvalidate();
        }
    }

#define HL2U_FILTERED_SET(bit, field, setter, value)                             \
        if (!sh.m_bEnabled || !(sh.m_nValidRegs & (bit)) ||                     \
            !StateRegEqual(sh.field, (value)))                                  \
        {                                                                       \
            setter(&(value));                                                   \
            sh.field = (value);                                                 \
            sh.m_nValidRegs |= (bit);                                           \
            ++nIssued;                                                          \
        }

    void SetDepthStencilControlRegFiltered(const GX2DepthStencilControlReg* pReg)
    {
        StateShadow_t& sh = g_StateShadow;
        uint32_t nIssued = 0;
        HL2U_FILTERED_SET(StateShadow_t::REG_DEPTH_STENCIL, m_DepthStencil,
                          GX2SetDepthStencilControlReg, *pReg)
        g_Stats.m_nStateRegs += nIssued;
    }

    void SetTargetChannelMasksRegFiltered(const GX2TargetChannelMaskReg* pReg)
    {
        StateShadow_t& sh = g_StateShadow;
        uint32_t nIssued = 0;
        HL2U_FILTERED_SET(StateShadow_t::REG_CHANNEL_MASK, m_ChannelMask,
                          GX2SetTargetChannelMasksReg, *pReg)
        g_Stats.m_nStateRegs += nIssued;
    }

    void ShadowState_t::Apply() const
    {
        StateShadow_t& sh = g_StateShadow;
        uint32_t nIssued = 0;
        HL2U_FILTERED_SET(StateShadow_t::REG_DEPTH_STENCIL, m_DepthStencil,
                          GX2SetDepthStencilControlReg, m_DepthStencil)
        HL2U_FILTERED_SET(StateShadow_t::REG_BLEND, m_Blend,
                          GX2SetBlendControlReg, m_Blend)
        HL2U_FILTERED_SET(StateShadow_t::REG_COLOR_CONTROL, m_ColorControl,
                          GX2SetColorControlReg, m_ColorControl)
        HL2U_FILTERED_SET(StateShadow_t::REG_POLY_CONTROL, m_PolyControl,
                          GX2SetPolygonControlReg, m_PolyControl)
        HL2U_FILTERED_SET(StateShadow_t::REG_POLY_OFFSET, m_PolyOffset,
                          GX2SetPolygonOffsetReg, m_PolyOffset)
        HL2U_FILTERED_SET(StateShadow_t::REG_CHANNEL_MASK, m_ChannelMask,
                          GX2SetTargetChannelMasksReg, m_ChannelMask)
        HL2U_FILTERED_SET(StateShadow_t::REG_ALPHA_TEST, m_AlphaTest,
                          GX2SetAlphaTestReg, m_AlphaTest)
        ++g_Stats.m_nSnapApplies;
        g_Stats.m_nStateRegs += nIssued;
    }
#undef HL2U_FILTERED_SET

    //------------------------------------------------------------------------
    // CShadowStateBuilder
    //------------------------------------------------------------------------
    void CShadowStateBuilder::Reset()
    {
        // Mirrors CBaseShader::SetInitialShadowState: depth testing and
        // writing on, no blending, no alpha test, backface culling on.
        m_bDepthTest  = true;
        m_bDepthWrite = true;
        m_DepthFunc   = SHADER_DEPTHFUNC_NEAREROREQUAL;

        m_bBlend   = false;
        m_SrcBlend = SHADER_BLEND_ONE;
        m_DstBlend = SHADER_BLEND_ZERO;

        m_bColorWrite = true;
        m_bAlphaWrite = true;

        m_bAlphaTest = false;
        m_AlphaFunc  = SHADER_ALPHAFUNC_GEQUAL;
        m_flAlphaRef = 0.0f;

        m_bCull     = true;
        m_PolyOffsetMode = SHADER_POLYOFFSET_DISABLE;
        m_PolyMode  = SHADER_POLYMODE_FILL;
        // HL2U: not Valve's default (disabled): most of this port's shaders
        // never state a fog mode and mean the scene's fog. $nofog reaches them
        // through CBaseShader::SetInitialShadowState.
        m_FogMode   = SHADER_FOGMODE_FOGCOLOR;

        m_VertexShader.m_nNameHash = 0;
        m_VertexShader.m_nStaticIndex = 0;
        m_PixelShader.m_nNameHash = 0;
        m_PixelShader.m_nStaticIndex = 0;

        // 0, as CShaderShadowDX8::SetDefaultState has it: a pass that never
        // calls VertexShaderVertexFormat declares no vertex usage.
        m_VertexUsage = 0;
        m_nSamplerEnableMask = 0;
        m_szVertexShaderName[0] = '\0';
    }

    void CShadowStateBuilder::SetVertexShader(const char* pszName, int nStaticIndex)
    {
        m_VertexShader.m_nNameHash = InternShaderName(pszName);
        m_VertexShader.m_nStaticIndex = nStaticIndex;

        m_szVertexShaderName[0] = '\0';
        if (pszName)
        {
            size_t i = 0;
            for (; pszName[i] && i + 1 < sizeof(m_szVertexShaderName); ++i)
            {
                m_szVertexShaderName[i] = pszName[i];
            }
            m_szVertexShaderName[i] = '\0';
        }
    }

    bool CShadowStateBuilder::IsVertexShader(const char* pszName) const
    {
        return pszName && strcmp(m_szVertexShaderName, pszName) == 0;
    }

    void CShadowStateBuilder::LogState(const char* pszWhy) const
    {
        WHBLogPrintf("HL2U: [shadow %s] vs='%s' depthTest=%d depthWrite=%d "
                     "cull=%d blend=%d samplers=0x%x",
                     pszWhy ? pszWhy : "",
                     m_szVertexShaderName[0] ? m_szVertexShaderName : "(none)",
                     m_bDepthTest ? 1 : 0, m_bDepthWrite ? 1 : 0,
                     m_bCull ? 1 : 0, m_bBlend ? 1 : 0,
                     m_nSamplerEnableMask);
    }

    void CShadowStateBuilder::SetPixelShader(const char* pszName, int nStaticIndex)
    {
        m_PixelShader.m_nNameHash = InternShaderName(pszName);
        m_PixelShader.m_nStaticIndex = nStaticIndex;
    }

    void CShadowStateBuilder::VertexShaderVertexFormat(unsigned int nFlags,
                                                       int nTexCoordCount,
                                                       int* pTexCoordDimensions,
                                                       int nUserDataSize)
    {
        // CShaderShadowDX8::VertexShaderVertexFormat (shadershadowdx8.cpp),
        // minus its D3D-only half: DX9 pads a format of 16 bytes or less with
        // a texcoord because it binds stream 0 to the flex stream as well.
        // CGX2Mesh has one fat vertex and no second stream, so there is
        // nothing to pad for.

        // Code that creates a Mesh should specify whether it contains bone weights+indices, *not* the shader.
        Assert((nFlags & VERTEX_BONE_INDEX) == 0);
        nFlags &= ~VERTEX_BONE_INDEX;

        // This indicates we're using a vertex shader
        nFlags |= VERTEX_FORMAT_VERTEX_SHADER;
        m_VertexUsage = ComputeVertexFormat(nFlags, nTexCoordCount,
                                            pTexCoordDimensions, 0, nUserDataSize);
    }

    void CShadowStateBuilder::EnableTexture(int nSampler, bool bEnable)
    {
        if (nSampler < 0 || nSampler >= 32)
        {
            return;
        }

        if (bEnable)
        {
            m_nSamplerEnableMask |= (1u << nSampler);
        }
        else
        {
            m_nSamplerEnableMask &= ~(1u << nSampler);
        }
    }

    void CShadowStateBuilder::Build(ShadowState_t& out) const
    {
        // Zero first: ShadowState_t is compared with memcmp, so any padding
        // has to be deterministic or equal snapshots would fail to dedup.
        memset(&out, 0, sizeof(out));

        GX2InitDepthStencilControlReg(
            &out.m_DepthStencil,
            m_bDepthTest ? TRUE : FALSE,
            m_bDepthWrite ? TRUE : FALSE,
            ToGX2DepthFunc(m_DepthFunc),
            FALSE,                          // stencil test
            FALSE,                          // backface stencil
            GX2_COMPARE_FUNC_ALWAYS,
            GX2_STENCIL_FUNCTION_KEEP, GX2_STENCIL_FUNCTION_KEEP,
            GX2_STENCIL_FUNCTION_KEEP,
            GX2_COMPARE_FUNC_ALWAYS,
            GX2_STENCIL_FUNCTION_KEEP, GX2_STENCIL_FUNCTION_KEEP,
            GX2_STENCIL_FUNCTION_KEEP);

        // Colour and alpha blend the same way. Source can separate them
        // (BlendFuncSeparateAlpha); nothing at this stage of the port does.
        const GX2BlendMode srcBlend = ToGX2BlendMode(m_SrcBlend);
        const GX2BlendMode dstBlend = ToGX2BlendMode(m_DstBlend);

        GX2InitBlendControlReg(
            &out.m_Blend,
            GX2_RENDER_TARGET_0,
            srcBlend, dstBlend, GX2_BLEND_COMBINE_MODE_ADD,
            TRUE,                           // use separate alpha blend
            srcBlend, dstBlend, GX2_BLEND_COMBINE_MODE_ADD);

        // targetBlendEnable is a bit per render target.
        GX2InitColorControlReg(
            &out.m_ColorControl,
            GX2_LOGIC_OP_COPY,
            m_bBlend ? 0x01 : 0x00,
            FALSE,                          // multi-write
            // HL2U: on when either colour or alpha is written, not
            // colour alone. This bit disables the whole colour buffer write;
            // the per-channel masks below already separate rgb from a. A pass
            // that writes alpha only (BufferClearObeyStencil's alpha clear)
            // would otherwise write nothing. Unchanged for every pass that
            // writes colour, which is all that existed before.
            (m_bColorWrite || m_bAlphaWrite) ? TRUE : FALSE);

        // Front faces are CLOCKWISE, matching Source.
        //
        // MaterialCullMode_t spells it out - MATERIAL_CULLMODE_CCW "culls
        // polygons with counterclockwise winding" - and shaderapidx9 sets
        // D3DCULL_CCW as its default, which in D3D means cull the
        // counter-clockwise ones. So the front face is the clockwise one, and
        // GX2 has to be told that explicitly because its own default is the
        // opposite.
        //
        // Getting this backwards does not make geometry disappear, which is
        // what makes it nasty: the near faces get culled and the far ones
        // drawn, so a solid object renders as its own interior. On a cube that
        // reads as seeing four faces at once, which is impossible from
        // outside; on a level it would look like the world inside out.
        const bool bPolyOffset = (m_PolyOffsetMode != SHADER_POLYOFFSET_DISABLE);

        GX2InitPolygonControlReg(
            &out.m_PolyControl,
            GX2_FRONT_FACE_CW,
            FALSE,                          // cull front
            m_bCull ? TRUE : FALSE,         // cull back
            // HL2U: dual polygon mode only for point/line fill. It used to be
            // on for every pass, solid fill included - not what GX2 titles
            // do (they enable it for wireframe only) and a PA path Cemu
            // ignores, so its cost or hazards on the console were never seen.
            ToGX2PolyMode(m_PolyMode) != GX2_POLYGON_MODE_TRIANGLE ? TRUE : FALSE,
            ToGX2PolyMode(m_PolyMode),
            ToGX2PolyMode(m_PolyMode),
            bPolyOffset ? TRUE : FALSE,     // offset front-facing
            bPolyOffset ? TRUE : FALSE,     // offset back-facing
            FALSE);                         // offset para (points/lines)

        // Source names the intent and leaves the magnitude to the backend, so
        // these are this depth buffer's numbers rather than ported constants.
        //
        // The scale term is in units of the depth slope, which is what makes a
        // bias work on a surface viewed at a glancing angle - a flat offset
        // alone is either too small head-on or too large edge-on. The offset
        // term is in depth units and covers the coplanar case where the slope
        // is zero.
        float flOffset = 0.0f;
        float flScale = 0.0f;
        if (m_PolyOffsetMode == SHADER_POLYOFFSET_DECAL)
        {
            flOffset = -1.0f;
            flScale = -1.0f;
        }
        else if (m_PolyOffsetMode == SHADER_POLYOFFSET_SHADOW_BIAS)
        {
            // Pushed away from the viewer instead of towards it: a shadow
            // volume wants to lose the depth comparison against the surface
            // casting it, where a decal wants to win it.
            flOffset = 1.0f;
            flScale = 1.0f;
        }

        GX2InitPolygonOffsetReg(&out.m_PolyOffset,
                                flOffset, flScale,   // front
                                flOffset, flScale,   // back
                                0.0f);               // no clamp

        // Channel mask is per render target; only target 0 exists here.
        GX2ChannelMask mask = static_cast<GX2ChannelMask>(0);
        if (m_bColorWrite)
        {
            mask = static_cast<GX2ChannelMask>(mask | GX2_CHANNEL_MASK_RGB);
        }
        if (m_bAlphaWrite)
        {
            mask = static_cast<GX2ChannelMask>(mask | GX2_CHANNEL_MASK_A);
        }

        const GX2ChannelMask kNone = static_cast<GX2ChannelMask>(0);
        GX2InitTargetChannelMasksReg(&out.m_ChannelMask, mask,
                                     kNone, kNone, kNone,
                                     kNone, kNone, kNone, kNone);

        GX2InitAlphaTestReg(&out.m_AlphaTest,
                            m_bAlphaTest ? TRUE : FALSE,
                            ToGX2AlphaFunc(m_AlphaFunc),
                            m_flAlphaRef);

        out.m_VertexShader = m_VertexShader;
        out.m_PixelShader = m_PixelShader;
        out.m_VertexUsage = m_VertexUsage;
        out.m_nSamplerEnableMask = m_nSamplerEnableMask;
        out.m_bDepthWrite = m_bDepthWrite ? 1u : 0u;
        out.m_bDepthTest = m_bDepthTest ? 1u : 0u;
        out.m_bBlend = m_bBlend ? 1u : 0u;
        out.m_bAlphaTest = m_bAlphaTest ? 1u : 0u;
        out.m_nFogMode = (uint32_t)m_FogMode;
        out.m_nDepthFunc = (uint32_t)ToGX2DepthFunc(m_DepthFunc);
    }

    //------------------------------------------------------------------------
    // CGX2SnapshotTable
    //------------------------------------------------------------------------
    int CGX2SnapshotTable::Add(const ShadowState_t& state)
    {
        for (int i = 0; i < m_nCount; ++i)
        {
            if (memcmp(&m_Snapshots[i], &state, sizeof(ShadowState_t)) == 0)
            {
                return i;
            }
        }

        if (m_nCount >= MAX_SNAPSHOTS)
        {
            // Handing back an existing snapshot would draw this material with
            // some other material's state, which is far harder to diagnose
            // than a loud refusal.
            WHBLogPrintf("HL2U: snapshot table full (%d) - new pass states are "
                         "being dropped", MAX_SNAPSHOTS);
            return m_nCount - 1;
        }

        m_Snapshots[m_nCount] = state;
        return m_nCount++;
    }

}  // namespace gx2
