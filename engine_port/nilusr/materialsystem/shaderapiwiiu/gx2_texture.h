//=============================================================================
// GX2 texture management.
//
// Purpose:
//   Manages GPU texture allocation, upload, and binding for the Wii U GX2
//   backend. Bridges VTF (Valve Texture Format) from the material system to
//   GX2 native surfaces.
//
// Allocation notes:
//   A GX2 texture is a GX2Texture (surface + register block), and its image
//   memory has to be allocated at the alignment GX2CalcSurfaceSizeAndAlignment
//   reports and flushed out of the CPU cache before the GPU reads it. Plain
//   new/malloc gives neither, which is why this went through memalign and
//   GX2Invalidate rather than operator new.
//=============================================================================

#pragma once

#include <stdint.h>
#include <gx2/surface.h>
#include <gx2/texture.h>

namespace gx2
{
    //------------------------------------------------------------------------
    // Texture handle wrapper.
    //------------------------------------------------------------------------
    struct TextureHandle
    {
        uint32_t m_nID;
        GX2Texture* m_pTexture;

        TextureHandle() : m_nID(0), m_pTexture(NULL) {}
        bool IsValid() const { return m_nID != 0 && m_pTexture != NULL; }
    };

    // Bytes of untiled source data one mip of this surface expects. Upload
    // paths must size their copy from this, never from width*height*4.
    uint32_t SurfaceLevelSize(const GX2Texture* pTexture);

    //------------------------------------------------------------------------
    // GX2 texture manager.
    //------------------------------------------------------------------------
    class CGX2TextureManager
    {
    public:
        CGX2TextureManager();
        ~CGX2TextureManager();

        // Initialize the texture manager.
        bool Initialize();

        // Shut down and free all textures.
        void Shutdown();

        // Allocate a new texture. format is a GX2SurfaceFormat; nCompMap is a
        // GX2Texture::compMap value (see gx2_format.h). A cubemap allocates
        // six slices and a cube surface dim - binding a 2D surface where the
        // shader expects a cube makes the texture unit read past the end of
        // the allocation.
        TextureHandle AllocateTexture(uint32_t width, uint32_t height, uint32_t format,
                                      uint32_t nMipLevels = 1,
                                      uint32_t nCompMap = 0x00010203u,
                                      bool bCubemap = false);

        // Free a texture.
        void FreeTexture(TextureHandle& handle);

        // Free a texture by ID. Returns false if the ID is unknown.
        bool FreeTextureByID(uint32_t nID);

        // Look up a live texture by ID. Returns NULL if the ID is unknown.
        const TextureHandle* FindTexture(uint32_t nID) const;

        // Upload pixel data to a texture and flush it to the GPU.
        void UploadTextureData(uint32_t nID, const void* pData, uint32_t nDataSize);

        // Bind a texture to a pixel sampler unit.
        void BindTexture(uint32_t nID, uint32_t nSamplerUnit);

        // Create a simple white placeholder texture (for material initialization).
        TextureHandle CreatePlaceholderWhiteTexture();

        // Number of live textures, for diagnostics.
        int TextureCount() const;

    private:
        uint32_t m_nNextTextureID;

        // HL2 maps reference textures in the thousands. This is still a fixed
        // pool rather than a growable one, but it is sized so that a normal
        // map does not silently run out and hand back invalid handles.
        static const int MAX_TEXTURES = 4096;
        TextureHandle m_Textures[MAX_TEXTURES];
    };

}  // namespace gx2
