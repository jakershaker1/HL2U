//=============================================================================
// GX2 vertex and index buffer implementation.
//=============================================================================

#include "gx2_mesh.h"
#include "gx2_trace.h"
#include <whb/log.h>
#include <malloc.h>   // memalign - newlib puts it here, not in stdlib.h
#include <stdlib.h>
#include <string.h>

namespace gx2
{
    namespace
    {
        //--------------------------------------------------------------------
        // Scratch vertex used for every field the caller must not actually
        // write into. Paired with a stride of 0, CMeshBuilder happily writes
        // the same 64 bytes over and over instead of walking off a buffer.
        // This is the same trick shaderapidx8 uses for absent fields.
        //--------------------------------------------------------------------
        static float s_ScratchVertex[16];

        // GX2 vertex/index buffers must be 32-byte aligned for the GPU to
        // fetch them; plain malloc only guarantees 8.
        const size_t kGX2BufferAlignment = 32;

        void* AllocAligned(size_t nSize)
        {
            if (nSize == 0)
            {
                return NULL;
            }
            return memalign(kGX2BufferAlignment, (nSize + kGX2BufferAlignment - 1) & ~(kGX2BufferAlignment - 1));
        }
    }

    CGX2VertexBuffer::CGX2VertexBuffer(uint32_t nVertexCount, VertexFormat_t format)
        : m_nVertexCount(nVertexCount), m_Format(format), m_pData(NULL)
    {
        const size_t nSize = (size_t)nVertexCount * GX2_VERTEX_STRIDE;
        m_pData = AllocAligned(nSize);
        if (m_pData)
        {
            memset(m_pData, 0, nSize);
        }
        else
        {
            WHBLogPrintf("HL2U: vertex buffer allocation FAILED (%u verts, %u bytes)",
                         nVertexCount, (uint32_t)nSize);
            m_nVertexCount = 0;
        }
    }

    CGX2VertexBuffer::~CGX2VertexBuffer()
    {
        if (m_pData)
        {
            free(m_pData);
            m_pData = NULL;
        }
    }

    CGX2IndexBuffer::CGX2IndexBuffer(uint32_t nIndexCount)
        : m_nIndexCount(nIndexCount), m_pData(NULL)
    {
        const size_t nSize = (size_t)nIndexCount * sizeof(uint16_t);
        m_pData = AllocAligned(nSize);
        if (m_pData)
        {
            memset(m_pData, 0, nSize);
        }
        else
        {
            WHBLogPrintf("HL2U: index buffer allocation FAILED (%u indices)", nIndexCount);
            m_nIndexCount = 0;
        }
    }

    CGX2IndexBuffer::~CGX2IndexBuffer()
    {
        if (m_pData)
        {
            free(m_pData);
            m_pData = NULL;
        }
    }

    CGX2Mesh::CGX2Mesh(bool bIsDynamic, uint32_t nVertexCount, uint32_t nIndexCount)
        : m_bIsDynamic(bIsDynamic),
          m_Format(VERTEX_POSITION),
          m_PrimitiveType(MATERIAL_TRIANGLES),
          m_pVertexBuffer(NULL),
          m_pIndexBuffer(NULL),
          m_nLockedVertexCount(0),
          m_nLockedIndexCount(0)
    {
        m_pVertexBuffer = new CGX2VertexBuffer(nVertexCount, VERTEX_POSITION);
        m_pIndexBuffer = new CGX2IndexBuffer(nIndexCount);
    }

    CGX2Mesh::~CGX2Mesh()
    {
        delete m_pVertexBuffer;
        m_pVertexBuffer = NULL;
        delete m_pIndexBuffer;
        m_pIndexBuffer = NULL;
    }

    int CGX2Mesh::VertexCount() const
    {
        return m_pVertexBuffer ? (int)m_pVertexBuffer->VertexCount() : 0;
    }

    int CGX2Mesh::IndexCount() const
    {
        return m_pIndexBuffer ? (int)m_pIndexBuffer->IndexCount() : 0;
    }

    int CGX2Mesh::GetRoomRemaining() const
    {
        return VertexCount();
    }

    unsigned CGX2Mesh::ComputeMemoryUsed()
    {
        unsigned nBytes = 0;
        if (m_pVertexBuffer)
        {
            nBytes += m_pVertexBuffer->VertexCount() * GX2_VERTEX_STRIDE;
        }
        if (m_pIndexBuffer)
        {
            nBytes += m_pIndexBuffer->IndexCount() * (unsigned)sizeof(uint16_t);
        }
        return nBytes;
    }

    //--------------------------------------------------------------------------
    // Point every VertexDesc_t field at real memory (bValid) or at the shared
    // scratch vertex with stride 0 (!bValid). Never leave a pointer unset:
    // CMeshBuilder dereferences all of them based on the material's format.
    //--------------------------------------------------------------------------
    void CGX2Mesh::BuildVertexDesc(VertexDesc_t& desc, bool bValid)
    {
        memset(&desc, 0, sizeof(desc));

        unsigned char* pBase = bValid && m_pVertexBuffer
                                   ? (unsigned char*)m_pVertexBuffer->GetBuffer()
                                   : NULL;

        if (!pBase)
        {
            // Degenerate lock: every field aims at scratch, every stride is 0.
            unsigned char* pScratch = (unsigned char*)s_ScratchVertex;

            desc.m_pPosition = (float*)pScratch;
            desc.m_pNormal = (float*)pScratch;
            desc.m_pColor = pScratch;
            desc.m_pSpecular = pScratch;
            desc.m_pTangentS = (float*)pScratch;
            desc.m_pTangentT = (float*)pScratch;
            desc.m_pWrinkle = (float*)pScratch;
            desc.m_pUserData = (float*)pScratch;
            desc.m_pBoneWeight = (float*)pScratch;
            desc.m_pBoneMatrixIndex = pScratch;
            for (int i = 0; i < VERTEX_MAX_TEXTURE_COORDINATES; ++i)
            {
                desc.m_pTexCoord[i] = (float*)pScratch;
            }

            desc.m_ActualVertexSize = 0;
            desc.m_CompressionType = VERTEX_COMPRESSION_NONE;
            desc.m_NumBoneWeights = 0;
            desc.m_nFirstVertex = 0;
            desc.m_nOffset = 0;
            return;
        }

        const int nStride = GX2_VERTEX_STRIDE;

        desc.m_pPosition = (float*)(pBase + VTX_OFFSET_POSITION);
        desc.m_pNormal = (float*)(pBase + VTX_OFFSET_NORMAL);
        desc.m_pColor = pBase + VTX_OFFSET_COLOR;
        desc.m_pSpecular = pBase + VTX_OFFSET_SPECULAR;
        desc.m_pTangentS = (float*)(pBase + VTX_OFFSET_TANGENT_S);
        desc.m_pTangentT = (float*)(pBase + VTX_OFFSET_TANGENT_T);
        desc.m_pBoneWeight = (float*)(pBase + VTX_OFFSET_BONE_WEIGHT);
        desc.m_pBoneMatrixIndex = pBase + VTX_OFFSET_BONE_INDEX;
        desc.m_pWrinkle = (float*)(pBase + VTX_OFFSET_WRINKLE);
        desc.m_pUserData = (float*)(pBase + VTX_OFFSET_USER_DATA);
        for (int i = 0; i < VERTEX_MAX_TEXTURE_COORDINATES; ++i)
        {
            desc.m_pTexCoord[i] = (float*)(pBase + VTX_OFFSET_TEXCOORD + (i * 8));
        }

        desc.m_VertexSize_Position = nStride;
        desc.m_VertexSize_Normal = nStride;
        desc.m_VertexSize_Color = nStride;
        desc.m_VertexSize_Specular = nStride;
        desc.m_VertexSize_TangentS = nStride;
        desc.m_VertexSize_TangentT = nStride;
        desc.m_VertexSize_BoneWeight = nStride;
        desc.m_VertexSize_BoneMatrixIndex = nStride;
        desc.m_VertexSize_Wrinkle = nStride;
        desc.m_VertexSize_UserData = nStride;
        for (int i = 0; i < VERTEX_MAX_TEXTURE_COORDINATES; ++i)
        {
            desc.m_VertexSize_TexCoord[i] = nStride;
        }

        desc.m_ActualVertexSize = nStride;
        desc.m_CompressionType = VERTEX_COMPRESSION_NONE;
        desc.m_NumBoneWeights = 2;
        desc.m_nFirstVertex = 0;
        desc.m_nOffset = 0;
    }

    void CGX2Mesh::BuildIndexDesc(IndexDesc_t& desc, bool bValid)
    {
        memset(&desc, 0, sizeof(desc));

        if (bValid && m_pIndexBuffer && m_pIndexBuffer->GetBuffer())
        {
            desc.m_pIndices = (unsigned short*)m_pIndexBuffer->GetBuffer();
            desc.m_nIndexSize = 1;   // in units of unsigned short, per Source
        }
        else
        {
            // Same trick as the vertex scratch: a real, writable target with a
            // zero stride so out-of-range locks discard instead of corrupting.
            static unsigned short s_ScratchIndex[1] = { 0 };
            desc.m_pIndices = s_ScratchIndex;
            desc.m_nIndexSize = 0;
        }

        desc.m_nFirstIndex = 0;
        desc.m_nOffset = 0;
    }

    bool CGX2Mesh::Lock(int nVertexCount, bool bAppend, VertexDesc_t& desc)
    {
        (void)bAppend;

        const int nCapacity = VertexCount();
        const bool bFits = (nVertexCount >= 0) && (nVertexCount <= nCapacity) &&
                           m_pVertexBuffer && m_pVertexBuffer->IsValid();

        if (!bFits)
        {
            WHBLogPrintf("HL2U: vertex lock of %d rejected (capacity %d) - "
                         "returning scratch desc",
                         nVertexCount, nCapacity);
            BuildVertexDesc(desc, false);
            m_nLockedVertexCount = 0;
            return false;
        }

        BuildVertexDesc(desc, true);
        m_nLockedVertexCount = nVertexCount;
        return true;
    }

    void CGX2Mesh::Unlock(int nVertexCount, VertexDesc_t& desc)
    {
        (void)desc;
        if (nVertexCount > m_nLockedVertexCount)
        {
            WHBLogPrintf("HL2U: vertex unlock claims %d written, only %d locked",
                         nVertexCount, m_nLockedVertexCount);
        }
        m_nLockedVertexCount = 0;
    }

    bool CGX2Mesh::Lock(int nMaxIndexCount, bool bAppend, IndexDesc_t& desc)
    {
        (void)bAppend;

        const int nCapacity = IndexCount();
        const bool bFits = (nMaxIndexCount >= 0) && (nMaxIndexCount <= nCapacity) &&
                           m_pIndexBuffer && m_pIndexBuffer->IsValid();

        if (!bFits)
        {
            WHBLogPrintf("HL2U: index lock of %d rejected (capacity %d) - "
                         "returning scratch desc",
                         nMaxIndexCount, nCapacity);
            BuildIndexDesc(desc, false);
            m_nLockedIndexCount = 0;
            return false;
        }

        BuildIndexDesc(desc, true);
        m_nLockedIndexCount = nMaxIndexCount;
        return true;
    }

    void CGX2Mesh::Unlock(int nWrittenIndexCount, IndexDesc_t& desc)
    {
        (void)desc;
        if (nWrittenIndexCount > m_nLockedIndexCount)
        {
            WHBLogPrintf("HL2U: index unlock claims %d written, only %d locked",
                         nWrittenIndexCount, m_nLockedIndexCount);
        }
        m_nLockedIndexCount = 0;
    }

    void CGX2Mesh::ModifyBegin(bool bReadOnly, int nFirstIndex, int nIndexCount, IndexDesc_t& desc)
    {
        (void)bReadOnly;
        (void)nFirstIndex;
        BuildIndexDesc(desc, nIndexCount >= 0 && nIndexCount <= IndexCount());
    }

    void CGX2Mesh::LockMesh(int nVertexCount, int nIndexCount, MeshDesc_t& desc)
    {
        // MeshDesc_t derives from both descs; fill each half through the same
        // bounds-checked path the individual locks use.
        Lock(nVertexCount, false, (VertexDesc_t&)desc);
        if (nIndexCount >= 0)
        {
            Lock(nIndexCount, false, (IndexDesc_t&)desc);
        }
        else
        {
            BuildIndexDesc((IndexDesc_t&)desc, false);
        }
    }

    void CGX2Mesh::UnlockMesh(int nVertexCount, int nIndexCount, MeshDesc_t& desc)
    {
        Unlock(nVertexCount, (VertexDesc_t&)desc);
        Unlock(nIndexCount, (IndexDesc_t&)desc);
    }

    void CGX2Mesh::ModifyBegin(int nFirstVertex, int nVertexCount, int nFirstIndex, int nIndexCount, MeshDesc_t& desc)
    {
        ModifyBeginEx(false, nFirstVertex, nVertexCount, nFirstIndex, nIndexCount, desc);
    }

    void CGX2Mesh::ModifyBeginEx(bool bReadOnly, int nFirstVertex, int nVertexCount, int nFirstIndex, int nIndexCount, MeshDesc_t& desc)
    {
        (void)bReadOnly;
        (void)nFirstVertex;
        (void)nFirstIndex;

        BuildVertexDesc((VertexDesc_t&)desc,
                        nVertexCount >= 0 && nVertexCount <= VertexCount());
        BuildIndexDesc((IndexDesc_t&)desc,
                       nIndexCount >= 0 && nIndexCount <= IndexCount());
    }

    void CGX2Mesh::Draw(int nFirstIndex, int nIndexCount)
    {
        // The GX2 submit path lands in gx2_meshrender; until the fetch shader
        // and attribute streams are wired up there is nothing to submit.
        GX2_TRACE("HL2U: CGX2Mesh::Draw(first=%d count=%d prim=%d)",
                  nFirstIndex, nIndexCount, (int)m_PrimitiveType);
    }

    void CGX2Mesh::Draw(CPrimList* pLists, int nLists)
    {
        if (!pLists || nLists <= 0)
        {
            return;
        }

        for (int i = 0; i < nLists; ++i)
        {
            Draw(pLists[i].m_FirstIndex, pLists[i].m_NumIndices);
        }
    }

}  // namespace gx2
