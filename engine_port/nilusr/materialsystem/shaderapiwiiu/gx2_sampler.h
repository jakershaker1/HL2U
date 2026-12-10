//=============================================================================
// GX2 sampler cache.
//
// Purpose:
//   A GX2Sampler is a small register block describing filtering and address
//   wrapping. Source sets those per texture and per material, but the number
//   of *distinct* combinations a game uses is tiny - a handful of
//   filter/clamp pairs - so they are built once and reused rather than
//   rebuilt per draw.
//
//   Kept separate from the texture manager on purpose: in GX2, as in D3D10 and
//   later, the sampler is not a property of the texture. The same texture is
//   sampled clamped in one material and wrapped in another, and binding is two
//   independent calls (GX2SetPixelTexture / GX2SetPixelSampler).
//
// See docs/RENDERER.md section 7.3.
//=============================================================================

#pragma once

#include <stdint.h>
#include <gx2/enum.h>
#include <gx2/sampler.h>

namespace gx2
{
    //------------------------------------------------------------------------
    // The state a sampler is keyed on. Deliberately small: everything here
    // costs a cache entry, and Source's per-sampler state that GX2 expresses
    // on the *texture* instead (sRGB, in particular) does not belong.
    //------------------------------------------------------------------------
    struct SamplerKey_t
    {
        GX2TexClampMode m_ClampU;
        GX2TexClampMode m_ClampV;
        GX2TexXYFilterMode m_MinFilter;
        GX2TexXYFilterMode m_MagFilter;
        bool m_bMipmapped;
    };

    // Bilinear, wrapping, no mips. What a texture Source never set filter or
    // wrap state on should sample as, and the starting point a partial
    // TexMinFilter/TexWrap sequence builds on.
    inline SamplerKey_t DefaultSamplerKey()
    {
        SamplerKey_t key;
        key.m_ClampU = GX2_TEX_CLAMP_MODE_WRAP;
        key.m_ClampV = GX2_TEX_CLAMP_MODE_WRAP;
        key.m_MinFilter = GX2_TEX_XY_FILTER_MODE_LINEAR;
        key.m_MagFilter = GX2_TEX_XY_FILTER_MODE_LINEAR;
        key.m_bMipmapped = false;
        return key;
    }

    class CGX2SamplerCache
    {
    public:
        CGX2SamplerCache() : m_nCount(0) {}

        // Returns a sampler matching key, building it on first request.
        // Never returns NULL: an exhausted cache falls back to entry 0, which
        // is a visibly wrong filter rather than a crash.
        const GX2Sampler* Get(const SamplerKey_t& key);

        // Bilinear, wrapping, no mips - what an untextured bring-up path and
        // most UI want.
        const GX2Sampler* GetDefault();

        int Count() const { return m_nCount; }

    private:
        // Source's whole shader set uses well under this many distinct
        // combinations; the cap exists so a bug cannot grow it without bound.
        static const int MAX_SAMPLERS = 32;

        // HL2U (perf): each key packed into one word (PackKey), so a lookup
        // is one compare per entry, most recent hit first.
        static uint32_t PackKey(const SamplerKey_t& key);

        SamplerKey_t m_Keys[MAX_SAMPLERS];
        uint32_t m_PackedKeys[MAX_SAMPLERS];
        int m_nLastHit = 0;
        GX2Sampler m_Samplers[MAX_SAMPLERS];
        int m_nCount;
    };

}  // namespace gx2
