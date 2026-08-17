//=============================================================================
// GX2 shader compilation and management.
//
// Purpose:
//   Manages shader compilation for Wii U's Latte GPU. Since Latte has no
//   runtime compiler, this layer handles offline shader compilation and
//   caching.
//=============================================================================

#pragma once

#include <stdint.h>
#include <gx2/shaders.h>

namespace gx2
{
    //------------------------------------------------------------------------
    // Shader type enumeration.
    //------------------------------------------------------------------------
    enum ShaderType_t
    {
        SHADER_TYPE_VERTEX = 0,
        SHADER_TYPE_PIXEL = 1,
        SHADER_TYPE_GEOMETRY = 2,
    };

    //------------------------------------------------------------------------
    // Minimal header for an offline Wii U shader binary.
    //
    // This is intentionally a small "GFD-like" structure that lets the backend
    // validate and carry shader bytecode without depending on Nintendo's closed
    // toolchain. The eventual real path will swap in the actual encoded binary
    // produced by the Wii U offline shader compiler.
    //------------------------------------------------------------------------
    struct ShaderBinaryHeader
    {
        uint32_t m_nMagic;        // GX2_SHADER_MAGIC
        uint16_t m_nVersion;      // 1
        uint16_t m_nStage;        // ShaderType_t
        uint32_t m_nCodeSize;     // size of the binary payload
        uint32_t m_nMetaSize;     // metadata size, if any
    };

    // Espresso is big-endian, so a uint32 written as 0x484C3247 reads back as
    // the bytes 'H','L','2','G' in file order. Keep this in sync with whatever
    // the offline shader compiler emits - getting the byte order wrong here
    // makes every shader fail validation and silently fall back to a
    // placeholder, which looks like "shaders do nothing" rather than an error.
    static const uint32_t GX2_SHADER_MAGIC = 0x484C3247u; // 'HL2G' big-endian

    //------------------------------------------------------------------------
    // Compiled shader handle.
    //------------------------------------------------------------------------
    struct ShaderHandle
    {
        uint32_t m_nID;
        ShaderType_t m_Type;

        // Owned copy of the validated shader blob, or NULL for a placeholder.
        // Never points at caller memory: the material system releases the
        // IShaderBuffer as soon as CreateVertexShader/CreatePixelShader
        // returns, so anything we keep has to be our own allocation.
        void* m_pGX2Shader;
        bool m_bPlaceholder;

        ShaderHandle()
            : m_nID(0), m_Type(SHADER_TYPE_VERTEX), m_pGX2Shader(NULL),
              m_bPlaceholder(false)
        {
        }

        bool IsValid() const { return m_nID != 0; }
    };

    //------------------------------------------------------------------------
    // GX2 shader manager.
    //------------------------------------------------------------------------
    class CGX2ShaderManager
    {
    public:
        CGX2ShaderManager();
        ~CGX2ShaderManager();

        // Initialize the shader manager.
        bool Initialize();

        // Shut down and free all shaders.
        void Shutdown();

        // Compile a vertex shader from GFD-like binary data.
        ShaderHandle CompileVertexShader(const void* pGFDData, uint32_t nDataSize);

        // Compile a pixel shader from GFD-like binary data.
        ShaderHandle CompilePixelShader(const void* pGFDData, uint32_t nDataSize);

        // Convenience entry-points used by the rest of the backend to build a
        // shader blob from source text before the real offline compiler is added.
        ShaderHandle CompileVertexShaderFromSource(const char* pSource, uint32_t nSourceLen, const char* pDebugName = NULL);
        ShaderHandle CompilePixelShaderFromSource(const char* pSource, uint32_t nSourceLen, const char* pDebugName = NULL);

        // Validate a raw shader binary before it is accepted.
        bool IsKnownShaderBinary(const void* pData, uint32_t nDataSize) const;

        // Free a compiled shader.
        void FreeShader(ShaderHandle& handle);

        // Free a compiled shader by ID. Returns false if the ID is unknown.
        bool FreeShaderByID(uint32_t nID);

        // Look up a live shader by ID. Returns NULL if the ID is unknown.
        const ShaderHandle* FindShader(uint32_t nID) const;

        // Allocate a placeholder shader if real compilation fails. Each call
        // takes its own slot and ID so handles stay unique and destroyable -
        // a single shared placeholder would map every failed shader in the
        // game onto one handle.
        ShaderHandle GetPlaceholderVertexShader();
        ShaderHandle GetPlaceholderPixelShader();

        // Number of slots currently in use, for diagnostics.
        int ShaderCount() const;

    private:
        // Takes ownership of pOwnedBlob (may be NULL for a placeholder).
        // Returns an invalid handle and frees the blob if the pool is full.
        ShaderHandle AllocateSlot(ShaderType_t eType, void* pOwnedBlob, bool bPlaceholder);

        ShaderHandle CompileShader(ShaderType_t eType, const void* pGFDData, uint32_t nDataSize);

        uint32_t m_nNextShaderID;

        // HL2 ships on the order of a thousand shader combos; this pool is
        // sized for bring-up only and AllocateSlot logs loudly when it fills.
        static const int MAX_SHADERS = 1024;
        ShaderHandle m_Shaders[MAX_SHADERS];
    };

}  // namespace gx2
