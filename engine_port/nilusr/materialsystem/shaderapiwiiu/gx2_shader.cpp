//=============================================================================
// GX2 shader compilation implementation.
//=============================================================================

#include "gx2_shader.h"
#include <whb/log.h>
#include <string.h>
#include <stdlib.h>

namespace gx2
{
    namespace
    {
        const char* ShaderTypeName(ShaderType_t eType)
        {
            switch (eType)
            {
            case SHADER_TYPE_VERTEX:   return "vertex";
            case SHADER_TYPE_PIXEL:    return "pixel";
            case SHADER_TYPE_GEOMETRY: return "geometry";
            default:                   return "unknown";
            }
        }
    }

    CGX2ShaderManager::CGX2ShaderManager()
        : m_nFirstFreeSlot(0),
          m_nShaderCount(0)
    {
        // ShaderHandle's default ctor already zeroes each slot; the array is
        // default-constructed, so no memset (which would be wrong the moment
        // ShaderHandle grows a non-trivial member).
        for (int i = 0; i < MAX_SHADERS; ++i)
        {
            // From 1, so the low bits can never make an ID of 0.
            m_SlotGeneration[i] = 1;
            m_NextFreeSlot[i] = (i + 1 < MAX_SHADERS) ? (i + 1) : -1;
        }
    }

    CGX2ShaderManager::~CGX2ShaderManager()
    {
        Shutdown();
    }

    bool CGX2ShaderManager::Initialize()
    {
        WHBLogPrintf("HL2U: GX2ShaderManager initialized (%d slots)", MAX_SHADERS);
        return true;
    }

    bool CGX2ShaderManager::IsKnownShaderBinary(const void* pData, uint32_t nDataSize)
    {
        if (!pData || nDataSize < sizeof(GFDFileHeader))
        {
            return false;
        }

        const GFDFileHeader* pHeader = static_cast<const GFDFileHeader*>(pData);
        return pHeader->m_nMagic == GFD_FILE_MAGIC &&
               pHeader->m_nHeaderSize == GFD_FILE_HEADER_SIZE &&
               pHeader->m_nMajorVersion == GFD_FILE_MAJOR_VERSION;
    }

    const void* CGX2ShaderManager::FindGFDBlock(const void* pData, uint32_t nDataSize,
                                                uint32_t nBlockType, uint32_t* pnBlockSizeOut)
    {
        if (pnBlockSizeOut)
        {
            *pnBlockSizeOut = 0;
        }

        if (!pData || nDataSize < sizeof(GFDFileHeader))
        {
            return NULL;
        }

        const uint8_t* pBytes = static_cast<const uint8_t*>(pData);
        const GFDFileHeader* pFile = reinterpret_cast<const GFDFileHeader*>(pBytes);
        uint32_t nOffset = pFile->m_nHeaderSize;

        while (nOffset + sizeof(GFDBlockHeader) <= nDataSize)
        {
            const GFDBlockHeader* pBlock =
                reinterpret_cast<const GFDBlockHeader*>(pBytes + nOffset);

            if (pBlock->m_nMagic != GFD_BLOCK_MAGIC)
            {
                return NULL;   // corrupt chain; stop rather than guess
            }

            // Every arithmetic step is bounds-checked against nDataSize, and
            // never by adding two file-controlled values together - a crafted
            // headerSize+dataSize pair could wrap and appear to fit.
            if (pBlock->m_nHeaderSize > nDataSize - nOffset)
            {
                return NULL;
            }
            const uint32_t nPayload = nOffset + pBlock->m_nHeaderSize;
            if (pBlock->m_nDataSize > nDataSize - nPayload)
            {
                return NULL;
            }

            if (pBlock->m_nType == nBlockType && pBlock->m_nDataSize > 0)
            {
                if (pnBlockSizeOut)
                {
                    *pnBlockSizeOut = pBlock->m_nDataSize;
                }
                return pBytes + nPayload;
            }

            if (pBlock->m_nType == GFD_BLOCK_END_OF_FILE)
            {
                return NULL;
            }

            const uint32_t nNext = nPayload + pBlock->m_nDataSize;
            if (nNext <= nOffset)
            {
                return NULL;   // no forward progress; refuse to spin
            }
            nOffset = nNext;
        }

        return NULL;
    }

    void CGX2ShaderManager::Shutdown()
    {
        for (int i = 0; i < MAX_SHADERS; ++i)
        {
            if (m_Shaders[i].IsValid())
            {
                if (m_Shaders[i].m_pGX2Shader)
                {
                    free(m_Shaders[i].m_pGX2Shader);
                }
                m_Shaders[i] = ShaderHandle();
                ++m_SlotGeneration[i];
                if ((m_SlotGeneration[i] << SLOT_BITS) == 0)
                {
                    m_SlotGeneration[i] = 1;
                }
            }
            m_NextFreeSlot[i] = (i + 1 < MAX_SHADERS) ? (i + 1) : -1;
        }
        m_nFirstFreeSlot = 0;
        m_nShaderCount = 0;
    }

    ShaderHandle CGX2ShaderManager::AllocateSlot(ShaderType_t eType, void* pOwnedBlob, bool bPlaceholder)
    {
        const int nSlot = m_nFirstFreeSlot;
        if (nSlot >= 0 && nSlot < MAX_SHADERS)
        {
            m_nFirstFreeSlot = m_NextFreeSlot[nSlot];
            m_NextFreeSlot[nSlot] = -1;
            ++m_nShaderCount;

            ShaderHandle result;
            result.m_nID = (m_SlotGeneration[nSlot] << SLOT_BITS) | (uint32_t)nSlot;
            result.m_Type = eType;
            result.m_pGX2Shader = pOwnedBlob;
            result.m_bPlaceholder = bPlaceholder;

            m_Shaders[nSlot] = result;
            return result;
        }

        WHBLogPrintf("HL2U: shader pool exhausted (%d slots) - cannot create %s shader",
                     MAX_SHADERS, ShaderTypeName(eType));

        // We took ownership; do not leak it on the failure path.
        if (pOwnedBlob)
        {
            free(pOwnedBlob);
        }
        return ShaderHandle();
    }

    ShaderHandle CGX2ShaderManager::CompileShader(ShaderType_t eType, const void* pGFDData, uint32_t nDataSize)
    {
        if (!pGFDData || nDataSize == 0)
        {
            WHBLogPrintf("HL2U: Compile%sShader called with null/empty data",
                         ShaderTypeName(eType));
            return AllocateSlot(eType, NULL, true);
        }

        if (!IsKnownShaderBinary(pGFDData, nDataSize))
        {
            WHBLogPrintf("HL2U: Compile%sShader got an unrecognised blob (%u bytes) - using placeholder",
                         ShaderTypeName(eType), nDataSize);
            return AllocateSlot(eType, NULL, true);
        }

        // Copy the blob. The caller's IShaderBuffer is released the moment
        // CreateVertexShader/CreatePixelShader returns, so holding its pointer
        // would leave us with a dangling reference and a double free at
        // teardown.
        void* pOwned = malloc(nDataSize);
        if (!pOwned)
        {
            WHBLogPrintf("HL2U: out of memory copying %s shader blob (%u bytes)",
                         ShaderTypeName(eType), nDataSize);
            return AllocateSlot(eType, NULL, true);
        }
        memcpy(pOwned, pGFDData, nDataSize);

        ShaderHandle result = AllocateSlot(eType, pOwned, false);
        if (result.IsValid())
        {
            WHBLogPrintf("HL2U: compiled %s shader ID %u (%u bytes)",
                         ShaderTypeName(eType), result.m_nID, nDataSize);
        }
        return result;
    }

    ShaderHandle CGX2ShaderManager::CompileVertexShader(const void* pGFDData, uint32_t nDataSize)
    {
        return CompileShader(SHADER_TYPE_VERTEX, pGFDData, nDataSize);
    }

    ShaderHandle CGX2ShaderManager::CompilePixelShader(const void* pGFDData, uint32_t nDataSize)
    {
        return CompileShader(SHADER_TYPE_PIXEL, pGFDData, nDataSize);
    }

    void CGX2ShaderManager::FreeShader(ShaderHandle& handle)
    {
        if (!handle.IsValid())
        {
            return;
        }

        FreeShaderByID(handle.m_nID);
        handle.m_nID = 0;
        handle.m_pGX2Shader = NULL;
        handle.m_bPlaceholder = false;
    }

    bool CGX2ShaderManager::FreeShaderByID(uint32_t nID)
    {
        const int nSlot = SlotForID(nID);
        if (nSlot < 0)
        {
            return false;
        }

        if (m_Shaders[nSlot].m_pGX2Shader)
        {
            free(m_Shaders[nSlot].m_pGX2Shader);
        }
        m_Shaders[nSlot] = ShaderHandle();

        // Any ID still referring to this slot is now stale, and will fail
        // SlotForID rather than addressing whatever is allocated here next.
        ++m_SlotGeneration[nSlot];
        if ((m_SlotGeneration[nSlot] << SLOT_BITS) == 0)
        {
            m_SlotGeneration[nSlot] = 1;
        }

        m_NextFreeSlot[nSlot] = m_nFirstFreeSlot;
        m_nFirstFreeSlot = nSlot;
        --m_nShaderCount;
        return true;
    }

    ShaderHandle CGX2ShaderManager::GetPlaceholderVertexShader()
    {
        return AllocateSlot(SHADER_TYPE_VERTEX, NULL, true);
    }

    ShaderHandle CGX2ShaderManager::GetPlaceholderPixelShader()
    {
        return AllocateSlot(SHADER_TYPE_PIXEL, NULL, true);
    }

}  // namespace gx2
