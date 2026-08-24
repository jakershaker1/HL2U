//=============================================================================
// GX2 sampler cache implementation.
//=============================================================================

#include "gx2_sampler.h"

#include <whb/log.h>
#include <string.h>

namespace gx2
{
    namespace
    {
        bool KeysEqual(const SamplerKey_t& a, const SamplerKey_t& b)
        {
            return a.m_ClampU == b.m_ClampU &&
                   a.m_ClampV == b.m_ClampV &&
                   a.m_MinFilter == b.m_MinFilter &&
                   a.m_MagFilter == b.m_MagFilter &&
                   a.m_bMipmapped == b.m_bMipmapped;
        }
    }

    const GX2Sampler* CGX2SamplerCache::Get(const SamplerKey_t& key)
    {
        for (int i = 0; i < m_nCount; ++i)
        {
            if (KeysEqual(m_Keys[i], key))
            {
                return &m_Samplers[i];
            }
        }

        if (m_nCount >= MAX_SAMPLERS)
        {
            WHBLogPrintf("HL2U: sampler cache full (%d) - reusing entry 0",
                         MAX_SAMPLERS);
            return &m_Samplers[0];
        }

        GX2Sampler* pSampler = &m_Samplers[m_nCount];

        // GX2InitSampler writes the whole block; the finer setters below only
        // adjust fields within it, so it has to come first.
        GX2InitSampler(pSampler, key.m_ClampU, key.m_MagFilter);
        GX2InitSamplerClamping(pSampler, key.m_ClampU, key.m_ClampV,
                               key.m_ClampU);
        GX2InitSamplerXYFilter(pSampler, key.m_MagFilter, key.m_MinFilter,
                               GX2_TEX_ANISO_RATIO_NONE);

        // Sampling a texture with no mip chain through a mip filter reads a
        // level that was never allocated.
        GX2InitSamplerZMFilter(pSampler, GX2_TEX_Z_FILTER_MODE_NONE,
                               key.m_bMipmapped ? GX2_TEX_MIP_FILTER_MODE_LINEAR
                                                : GX2_TEX_MIP_FILTER_MODE_NONE);

        m_Keys[m_nCount] = key;
        return &m_Samplers[m_nCount++];
    }

    const GX2Sampler* CGX2SamplerCache::GetDefault()
    {
        SamplerKey_t key;
        key.m_ClampU = GX2_TEX_CLAMP_MODE_WRAP;
        key.m_ClampV = GX2_TEX_CLAMP_MODE_WRAP;
        key.m_MinFilter = GX2_TEX_XY_FILTER_MODE_LINEAR;
        key.m_MagFilter = GX2_TEX_XY_FILTER_MODE_LINEAR;
        key.m_bMipmapped = false;
        return Get(key);
    }

}  // namespace gx2
