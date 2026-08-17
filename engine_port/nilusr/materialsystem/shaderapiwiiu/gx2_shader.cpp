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
        struct CompiledShaderBlob
        {
            ShaderBinaryHeader m_Header;
            uint8_t m_Data[1];
        };

        // Wraps raw source/bytecode in a ShaderBinaryHeader. Caller owns the
        // result and frees it with free().
        void* AllocateShaderBlob(ShaderType_t eType, const void* pSourceData, size_t nSourceLen,
                                 size_t* pnBlobSizeOut)
        {
            if (!pSourceData || nSourceLen == 0)
            {
                return NULL;
            }

            const size_t nBlobSize = sizeof(CompiledShaderBlob) + nSourceLen;
            void* pBlob = malloc(nBlobSize);
            if (!pBlob)
            {
                return NULL;
            }

            memset(pBlob, 0, nBlobSize);
            CompiledShaderBlob* pCompiled = static_cast<CompiledShaderBlob*>(pBlob);
            pCompiled->m_Header.m_nMagic = GX2_SHADER_MAGIC;
            pCompiled->m_Header.m_nVersion = 1;
            pCompiled->m_Header.m_nStage = static_cast<uint16_t>(eType);
            pCompiled->m_Header.m_nCodeSize = static_cast<uint32_t>(nSourceLen);
            pCompiled->m_Header.m_nMetaSize = 0;
            memcpy(pCompiled->m_Data, pSourceData, nSourceLen);

            if (pnBlobSizeOut)
            {
                *pnBlobSizeOut = nBlobSize;
            }
            return pBlob;
        }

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
        : m_nNextShaderID(1)
    {
        // ShaderHandle's default ctor already zeroes each slot; the array is
        // default-constructed, so no memset (which would be wrong the moment
        // ShaderHandle grows a non-trivial member).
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

    bool CGX2ShaderManager::IsKnownShaderBinary(const void* pData, uint32_t nDataSize) const
    {
        if (!pData || nDataSize < sizeof(ShaderBinaryHeader))
        {
            return false;
        }

        const ShaderBinaryHeader* pHeader = static_cast<const ShaderBinaryHeader*>(pData);
        if (pHeader->m_nMagic != GX2_SHADER_MAGIC || pHeader->m_nVersion != 1)
        {
            return false;
        }

        // Bound the payload against the buffer without ever adding two
        // attacker/corruption-controlled uint32s together - codeSize +
        // metaSize can wrap and sail past a naive <= check.
        const uint32_t nAvailable = nDataSize - (uint32_t)sizeof(ShaderBinaryHeader);
        if (pHeader->m_nCodeSize > nAvailable)
        {
            return false;
        }
        if (pHeader->m_nMetaSize > nAvailable - pHeader->m_nCodeSize)
        {
            return false;
        }

        return true;
    }

    void CGX2ShaderManager::Shutdown()
    {
        for (int i = 0; i < MAX_SHADERS; ++i)
        {
            if (m_Shaders[i].IsValid())
            {
                FreeShader(m_Shaders[i]);
            }
        }
    }

    int CGX2ShaderManager::ShaderCount() const
    {
        int nCount = 0;
        for (int i = 0; i < MAX_SHADERS; ++i)
        {
            if (m_Shaders[i].IsValid())
            {
                ++nCount;
            }
        }
        return nCount;
    }

    ShaderHandle CGX2ShaderManager::AllocateSlot(ShaderType_t eType, void* pOwnedBlob, bool bPlaceholder)
    {
        for (int i = 0; i < MAX_SHADERS; ++i)
        {
            if (!m_Shaders[i].IsValid())
            {
                ShaderHandle result;
                result.m_nID = m_nNextShaderID++;
                result.m_Type = eType;
                result.m_pGX2Shader = pOwnedBlob;
                result.m_bPlaceholder = bPlaceholder;

                m_Shaders[i] = result;
                return result;
            }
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

    ShaderHandle CGX2ShaderManager::CompileVertexShaderFromSource(const char* pSource, uint32_t nSourceLen, const char* pDebugName)
    {
        (void)pDebugName;
        if (!pSource || nSourceLen == 0)
        {
            WHBLogPrintf("HL2U: CompileVertexShaderFromSource called with null/empty source");
            return AllocateSlot(SHADER_TYPE_VERTEX, NULL, true);
        }

        size_t nBlobSize = 0;
        void* pBlob = AllocateShaderBlob(SHADER_TYPE_VERTEX, pSource, nSourceLen, &nBlobSize);
        if (!pBlob)
        {
            WHBLogPrintf("HL2U: Failed to allocate vertex shader blob");
            return AllocateSlot(SHADER_TYPE_VERTEX, NULL, true);
        }

        // CompileShader copies, so this temporary is always ours to free -
        // including on the pool-exhausted path, where the returned handle is
        // invalid rather than a shared placeholder.
        ShaderHandle result = CompileShader(SHADER_TYPE_VERTEX, pBlob, (uint32_t)nBlobSize);
        free(pBlob);
        return result;
    }

    ShaderHandle CGX2ShaderManager::CompilePixelShaderFromSource(const char* pSource, uint32_t nSourceLen, const char* pDebugName)
    {
        (void)pDebugName;
        if (!pSource || nSourceLen == 0)
        {
            WHBLogPrintf("HL2U: CompilePixelShaderFromSource called with null/empty source");
            return AllocateSlot(SHADER_TYPE_PIXEL, NULL, true);
        }

        size_t nBlobSize = 0;
        void* pBlob = AllocateShaderBlob(SHADER_TYPE_PIXEL, pSource, nSourceLen, &nBlobSize);
        if (!pBlob)
        {
            WHBLogPrintf("HL2U: Failed to allocate pixel shader blob");
            return AllocateSlot(SHADER_TYPE_PIXEL, NULL, true);
        }

        ShaderHandle result = CompileShader(SHADER_TYPE_PIXEL, pBlob, (uint32_t)nBlobSize);
        free(pBlob);
        return result;
    }

    const ShaderHandle* CGX2ShaderManager::FindShader(uint32_t nID) const
    {
        if (nID == 0)
        {
            return NULL;
        }

        for (int i = 0; i < MAX_SHADERS; ++i)
        {
            if (m_Shaders[i].m_nID == nID)
            {
                return &m_Shaders[i];
            }
        }
        return NULL;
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
        if (nID == 0)
        {
            return false;
        }

        for (int i = 0; i < MAX_SHADERS; ++i)
        {
            if (m_Shaders[i].m_nID != nID)
            {
                continue;
            }

            if (m_Shaders[i].m_pGX2Shader)
            {
                free(m_Shaders[i].m_pGX2Shader);
            }
            m_Shaders[i] = ShaderHandle();
            return true;
        }

        return false;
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
