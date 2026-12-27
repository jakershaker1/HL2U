//=============================================================================
// Shadow (static) render state, and the snapshot table it lives in.
//
// Purpose:
//   Source describes a pass's static state through IShaderShadow, then calls
//   TakeSnapshot() and refers to the whole thing by an integer afterwards.
//   That maps almost exactly onto GX2's register-object API: GX2Init*Reg
//   builds a register once, GX2Set*Reg replays it cheaply. So a snapshot here
//   is a bag of precomputed GX2 registers.
//
//   This is deliberately not a port of shaderapidx9's CTransitionTable. That
//   machinery exists because D3D9 state changes were expensive and had to be
//   diffed pairwise between snapshots; GX2 setters just append PM4 packets to
//   a command buffer, so replaying a snapshot wholesale is fine. See
//   docs/RENDERER.md section 4.
//
// Two structs, on purpose:
//   CShadowStateBuilder holds the *logical* state while IShaderShadow methods
//   are being called. ShadowState_t is what gets stored, and holds the built
//   registers. Keeping them apart means the stored form is a flat POD that
//   dedups with memcmp, and there is no way to store half-updated state.
//=============================================================================

#pragma once

#include <stdint.h>
#include <string.h>

#include <gx2/enum.h>
#include <gx2/registers.h>

#include "materialsystem/imaterial.h"
#include "materialsystem/imaterialsystem.h"
#include "shaderapi/ishadershadow.h"

namespace gx2
{
    //------------------------------------------------------------------------
    // Which program a pass wants. The dynamic index is not part of this: it is
    // set per draw through SetVertexShaderIndex, after the snapshot is chosen.
    //------------------------------------------------------------------------
    struct ShaderKey_t
    {
        uint32_t m_nNameHash;
        int32_t  m_nStaticIndex;
    };

    uint32_t HashShaderName(const char* pszName);

    // As above, but remembers the name so a hash can be turned back into
    // one. The snapshot carries only the hash - it has to stay POD and
    // memcmp-comparable - but a diagnostic that says which shader was
    // wanted is worth far more than one quoting a 32-bit number.
    uint32_t InternShaderName(const char* pszName);

    // The name last interned for this hash, or NULL if it was never seen.
    const char* ShaderNameFromHash(uint32_t nHash);

    //------------------------------------------------------------------------
    // A finished snapshot: GX2 registers plus the few things the material
    // system asks about later.
    //
    // POD, fully written by CShadowStateBuilder::Build, so memcmp is a valid
    // equality test - which is what lets the table dedup snapshots. Do not add
    // padding-prone members without keeping Build's memset.
    //------------------------------------------------------------------------
    struct ShadowState_t
    {
        GX2DepthStencilControlReg m_DepthStencil;
        GX2BlendControlReg        m_Blend;
        GX2ColorControlReg        m_ColorControl;
        GX2PolygonControlReg      m_PolyControl;
        GX2PolygonOffsetReg       m_PolyOffset;
        GX2TargetChannelMaskReg   m_ChannelMask;
        GX2AlphaTestReg           m_AlphaTest;

        ShaderKey_t m_VertexShader;
        ShaderKey_t m_PixelShader;

        // The vertex layout the pass's shader declared through
        // VertexShaderVertexFormat, VERTEX_FORMAT_VERTEX_SHADER included - the
        // DX9 backend's ShadowShaderState_t::m_VertexUsage. What
        // IShaderAPI::ComputeVertexUsage/ComputeVertexFormat aggregate over a
        // material's passes. It does NOT size or lay out a CGX2Mesh: that is
        // one fat vertex whatever the format says (gx2_mesh.h).
        VertexFormat_t m_VertexUsage;

        // Bit per sampler that the pass enabled.
        uint32_t m_nSamplerEnableMask;

        // Queried through IShaderAPI::IsDepthWriteEnabled( snapshot ).
        uint32_t m_bDepthWrite;

        // HL2U: the depth half of m_DepthStencil in logical form.
        // Stencil is dynamic state in Source (IShaderAPI::SetStencil*; the
        // IShaderShadow stencil methods are no-ops in shaderapidx9 too), so
        // when it is on the shader API rebuilds the register from these plus
        // its own stencil state.
        uint32_t m_bDepthTest;
        uint32_t m_nDepthFunc;          // GX2CompareFunction

        // HL2U: queried through IShaderAPI::IsTranslucent and
        // IsAlphaTested( snapshot ), which is where CMaterial learns that a
        // material blends - see the note in shaderapiwiiu.cpp.
        uint32_t m_bBlend;
        uint32_t m_bAlphaTest;

        // HL2U: ShaderFogMode_t, what this pass fogs towards (or that it does
        // not fog). The scene's fog is dynamic state; CommitFog combines them.
        uint32_t m_nFogMode;

        // Applies every register in this snapshot to the current context.
        void Apply() const;
    };

    //------------------------------------------------------------------------
    // CMeshMgr::ComputeVertexFormat, transcribed from shaderapidx9/meshdx8.cpp.
    //------------------------------------------------------------------------
    VertexFormat_t ComputeVertexFormat(unsigned int flags, int nTexCoordArraySize,
                                       int* pTexCoordDimensions, int numBoneWeights,
                                       int userDataSize);

    //------------------------------------------------------------------------
    // Scratch state that IShaderShadow writes into.
    //------------------------------------------------------------------------
    class CShadowStateBuilder
    {
    public:
        CShadowStateBuilder() { Reset(); }

        // Back to Source's documented defaults for a pass.
        void Reset();

        void EnableDepthTest(bool bEnable)   { m_bDepthTest = bEnable; }
        void EnableDepthWrites(bool bEnable) { m_bDepthWrite = bEnable; }
        void DepthFunc(ShaderDepthFunc_t func) { m_DepthFunc = func; }

        void EnableBlending(bool bEnable) { m_bBlend = bEnable; }
        void BlendFunc(ShaderBlendFactor_t src, ShaderBlendFactor_t dst)
        {
            m_SrcBlend = src;
            m_DstBlend = dst;
        }

        void EnableColorWrites(bool bEnable) { m_bColorWrite = bEnable; }
        void EnableAlphaWrites(bool bEnable) { m_bAlphaWrite = bEnable; }

        void EnableAlphaTest(bool bEnable) { m_bAlphaTest = bEnable; }
        void AlphaFunc(ShaderAlphaFunc_t func, float flRef)
        {
            m_AlphaFunc = func;
            m_flAlphaRef = flRef;
        }

        void EnableCulling(bool bEnable) { m_bCull = bEnable; }

        // A decal is coplanar with the surface it sits on, so it z-fights
        // without a depth bias - which does not look like a missing feature,
        // it looks like the decal is flickering or half-buried. Source asks
        // for the bias by intent (decal, shadow) rather than by magnitude and
        // leaves the size to the backend.
        void EnablePolyOffset(PolygonOffsetMode_t mode) { m_PolyOffsetMode = mode; }
        void PolyMode(ShaderPolyMode_t mode) { m_PolyMode = mode; }
        void FogMode(ShaderFogMode_t mode) { m_FogMode = mode; }

        void SetVertexShader(const char* pszName, int nStaticIndex);
        void SetPixelShader(const char* pszName, int nStaticIndex);
        void VertexShaderVertexFormat(unsigned int nFlags, int nTexCoordCount,
                                      int* pTexCoordDimensions, int nUserDataSize);

        void EnableTexture(int nSampler, bool bEnable);

        // Turns the logical state into registers.
        void Build(ShadowState_t& out) const;

        // Prints the logical state, and which shader set it. The built
        // registers say what the GPU will do but not what was asked for, and
        // the difference between those two is where the bugs live.
        void LogState(const char* pszWhy) const;

        // Diagnostics: lets a caller log only the shader it is chasing.
        bool IsVertexShader(const char* pszName) const;

    private:
        bool m_bDepthTest;
        bool m_bDepthWrite;
        ShaderDepthFunc_t m_DepthFunc;

        bool m_bBlend;
        ShaderBlendFactor_t m_SrcBlend;
        ShaderBlendFactor_t m_DstBlend;

        bool m_bColorWrite;
        bool m_bAlphaWrite;

        bool m_bAlphaTest;
        ShaderAlphaFunc_t m_AlphaFunc;
        float m_flAlphaRef;

        bool m_bCull;
        PolygonOffsetMode_t m_PolyOffsetMode;
        ShaderPolyMode_t m_PolyMode;
        ShaderFogMode_t m_FogMode;

        ShaderKey_t m_VertexShader;
        ShaderKey_t m_PixelShader;
        VertexFormat_t m_VertexUsage;
        uint32_t m_nSamplerEnableMask;

        // Diagnostics only: the hash cannot be turned back into a name.
        char m_szVertexShaderName[32];
    };

    //------------------------------------------------------------------------
    // The snapshot table. Snapshots are never freed - Source treats a
    // StateSnapshot_t as valid for the life of the material - and the count is
    // bounded by the number of distinct pass states in the game, not by frames.
    //------------------------------------------------------------------------
    class CGX2SnapshotTable
    {
    public:
        CGX2SnapshotTable() : m_nCount(0) {}

        // Returns the index of a snapshot equal to state, adding it if new.
        int Add(const ShadowState_t& state);

        const ShadowState_t* Get(int nIndex) const
        {
            if (nIndex < 0 || nIndex >= m_nCount)
            {
                return NULL;
            }
            return &m_Snapshots[nIndex];
        }

        int Count() const { return m_nCount; }

    private:
        // Bring-up sizing. HL2 will need more; Add logs when it fills rather
        // than overwriting, because a silently reused snapshot would render
        // one material with another's state.
        static const int MAX_SNAPSHOTS = 512;

        ShadowState_t m_Snapshots[MAX_SNAPSHOTS];
        int m_nCount;
    };

}  // namespace gx2
