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
    // GFD ("Gfx2") file header - the real container GX2 shaders ship in, and
    // what tools/latte-assembler emits. All fields are big-endian on disk,
    // which is native order here, so the header can be read in place.
    //
    // This replaced an invented 'HL2G' header: there is now an actual offline
    // toolchain (see tools/latte-assembler/README.md), so the backend should
    // accept the format that toolchain produces rather than a private one.
    //------------------------------------------------------------------------
    struct GFDFileHeader
    {
        uint32_t m_nMagic;          // GFD_FILE_MAGIC
        uint32_t m_nHeaderSize;     // 0x20
        uint32_t m_nMajorVersion;   // 7
        uint32_t m_nMinorVersion;   // 1
        uint32_t m_nGpuVersion;     // 2
        uint32_t m_nAlignMode;
        uint32_t m_nUnk1;
        uint32_t m_nUnk2;
    };

    // 'Gfx2'. Written big-endian by the assembler; Espresso reads it natively.
    static const uint32_t GFD_FILE_MAGIC = 0x47667832u;
    static const uint32_t GFD_FILE_HEADER_SIZE = 0x20u;
    static const uint32_t GFD_FILE_MAJOR_VERSION = 7u;

    // 'BLK{' - each shader/texture payload is one of these.
    static const uint32_t GFD_BLOCK_MAGIC = 0x424C4B7Bu;

    struct GFDBlockHeader
    {
        uint32_t m_nMagic;          // GFD_BLOCK_MAGIC
        uint32_t m_nHeaderSize;     // 0x20
        uint32_t m_nMajorVersion;
        uint32_t m_nMinorVersion;
        uint32_t m_nType;           // GFDBlockType_t
        uint32_t m_nDataSize;
        uint32_t m_nID;
        uint32_t m_nIndex;
    };

    enum GFDBlockType_t
    {
        GFD_BLOCK_END_OF_FILE            = 1,
        GFD_BLOCK_PADDING                = 2,
        GFD_BLOCK_VERTEX_SHADER_HEADER   = 3,
        GFD_BLOCK_VERTEX_SHADER_PROGRAM  = 5,
        GFD_BLOCK_PIXEL_SHADER_HEADER    = 6,
        GFD_BLOCK_PIXEL_SHADER_PROGRAM   = 7,
        GFD_BLOCK_GEOMETRY_SHADER_HEADER = 8,
        GFD_BLOCK_GEOMETRY_SHADER_PROGRAM = 9,
    };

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

        // Take ownership of a GFD (.gsh) blob produced by
        // tools/latte-assembler. Named "Compile" to match the IShaderAPI
        // vocabulary, but no compilation happens here - the blob is validated
        // and copied.
        ShaderHandle CompileVertexShader(const void* pGFDData, uint32_t nDataSize);
        ShaderHandle CompilePixelShader(const void* pGFDData, uint32_t nDataSize);

        // NOTE: there is deliberately no "compile from source" entry point.
        // Latte has no runtime shader compiler; shaders are assembled offline
        // into GFD (.gsh) files by tools/latte-assembler and loaded as blobs.

        // Validate a raw GFD shader binary before it is accepted. Static so
        // callers outside the manager (CGX2Program) can screen a blob without
        // constructing one - the manager carries a 1024-slot table.
        static bool IsKnownShaderBinary(const void* pData, uint32_t nDataSize);

        // Walk a GFD file's block list looking for nBlockType. Returns the
        // payload and its size, or NULL. Bounds-checked against nDataSize.
        static const void* FindGFDBlock(const void* pData, uint32_t nDataSize,
                                        uint32_t nBlockType, uint32_t* pnBlockSizeOut);

        // Free a compiled shader.
        void FreeShader(ShaderHandle& handle);

        // Free a compiled shader by ID. Returns false if the ID is unknown.
        bool FreeShaderByID(uint32_t nID);

        // Look up a live shader by ID. Returns NULL if the ID is unknown.
        const ShaderHandle* FindShader(uint32_t nID) const
        {
            const int nSlot = SlotForID(nID);
            return nSlot >= 0 ? &m_Shaders[nSlot] : NULL;
        }

        // Allocate a placeholder shader if real compilation fails. Each call
        // takes its own slot and ID so handles stay unique and destroyable -
        // a single shared placeholder would map every failed shader in the
        // game onto one handle.
        ShaderHandle GetPlaceholderVertexShader();
        ShaderHandle GetPlaceholderPixelShader();

        // Number of slots currently in use, for diagnostics.
        int ShaderCount() const { return m_nShaderCount; }

    private:
        // Takes ownership of pOwnedBlob (may be NULL for a placeholder).
        // Returns an invalid handle and frees the blob if the pool is full.
        ShaderHandle AllocateSlot(ShaderType_t eType, void* pOwnedBlob, bool bPlaceholder);

        ShaderHandle CompileShader(ShaderType_t eType, const void* pGFDData, uint32_t nDataSize);

        // HL2 ships on the order of a thousand shader combos; this pool is
        // sized for bring-up only and AllocateSlot logs loudly when it fills.
        static const int MAX_SHADERS = 1024;
        ShaderHandle m_Shaders[MAX_SHADERS];

        //--------------------------------------------------------------------
        // ID -> slot, in constant time.
        //
        // Like CGX2TextureManager, a shader ID encodes its slot index in the
        // low bits and a generation counter above them so FindShader and
        // FreeShaderByID are O(1) instead of scanning all 1024 slots.
        //--------------------------------------------------------------------
        static const uint32_t SLOT_BITS = 10;   // 1024 slots
        static const uint32_t SLOT_MASK = (1u << SLOT_BITS) - 1u;

        int SlotForID(uint32_t nID) const
        {
            const uint32_t nSlot = nID & SLOT_MASK;
            if (nID == 0 || nSlot >= (uint32_t)MAX_SHADERS)
            {
                return -1;
            }
            return m_Shaders[nSlot].m_nID == nID ? (int)nSlot : -1;
        }

        uint32_t m_SlotGeneration[MAX_SHADERS];
        int m_NextFreeSlot[MAX_SHADERS];
        int m_nFirstFreeSlot;
        int m_nShaderCount;
    };

}  // namespace gx2
