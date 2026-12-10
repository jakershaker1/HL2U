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

    // Eight bits per enum (GX2's clamp and filter enums are all below 8),
    // and the mip flag. A value that does not fit gets a code no packed key
    // can equal, so it always takes the full compare below.
    uint32_t CGX2SamplerCache::PackKey(const SamplerKey_t& key)
    {
        const uint32_t u = (uint32_t)key.m_ClampU, v = (uint32_t)key.m_ClampV;
        const uint32_t mn = (uint32_t)key.m_MinFilter, mg = (uint32_t)key.m_MagFilter;
        if ((u | v | mn | mg) > 0x7Fu)
        {
            return 0xFFFFFFFFu;
        }
        return u | (v << 7) | (mn << 14) | (mg << 21) | ((key.m_bMipmapped ? 1u : 0u) << 28);
    }

    const GX2Sampler* CGX2SamplerCache::Get(const SamplerKey_t& key)
    {
        const uint32_t nPacked = PackKey(key);
        if (nPacked != 0xFFFFFFFFu)
        {
            if (m_nLastHit < m_nCount && m_PackedKeys[m_nLastHit] == nPacked)
            {
                return &m_Samplers[m_nLastHit];
            }
            for (int i = 0; i < m_nCount; ++i)
            {
                if (m_PackedKeys[i] == nPacked)
                {
                    m_nLastHit = i;
                    return &m_Samplers[i];
                }
            }
        }
        else
        {
            for (int i = 0; i < m_nCount; ++i)
            {
                if (KeysEqual(m_Keys[i], key))
                {
                    return &m_Samplers[i];
                }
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
        m_PackedKeys[m_nCount] = nPacked;
        return &m_Samplers[m_nCount++];
    }

    const GX2Sampler* CGX2SamplerCache::GetDefault()
    {
        return Get(DefaultSamplerKey());
    }

}  // namespace gx2
