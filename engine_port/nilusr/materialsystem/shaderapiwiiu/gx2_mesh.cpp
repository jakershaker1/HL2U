//=============================================================================
// GX2 vertex and index buffer implementation.
//=============================================================================

#include "gx2_mesh.h"
#include "gx2_cpuflush.h"
#include "gx2_gpudebug.h"
#include "gx2_internal.h"
#include "gx2_trace.h"
#include "gx2_stats.h"   // HL2U: debug overlay counters
#include "gx2_frame.h"   // HL2U: PipeFree / PipeGuardWrite (hl2u_gpu_pipeline)
#include "gx2_stateshadow.h"   // HL2U (perf): attribute buffer filter
#include "materialsystem_global.h"      // ShaderUtil()
#include "shaderapi/ishaderutil.h"      // IShaderUtil::OnDrawMesh
#include "tier0/vprof.h"                // HL2U: hl2u_vprof scope in Draw
#include "tier1/convar.h"               // HL2U: hl2u_mesh_primlist_batch
#include <gx2/draw.h>
#include <gx2/enum.h>
#include <gx2/mem.h>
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

        // GX2 fetches these out of RAM directly, so they carry hardware
        // alignment requirements: GX2_VERTEX_BUFFER_ALIGNMENT (0x40) and
        // GX2_INDEX_BUFFER_ALIGNMENT (0x20). Plain malloc only guarantees 8.
        // Use the wut constants rather than a local number - an under-aligned
        // buffer does not fail, it just fetches wrong.
        // A sub-buffer handed to GX2SetAttribBuffer has to satisfy the same
        // pointer alignment as the buffer itself, so the bump allocator can
        // only stop on vertex counts whose byte offset is still aligned.
        // GX2_VERTEX_STRIDE is a multiple of 32 by construction, so four
        // vertices is always a multiple of the 64-byte requirement.
        const uint32_t kVertexBumpAlign = 4;

        // Likewise for indices: 32-byte alignment over 2-byte indices.
        const uint32_t kIndexBumpAlign = 16;

        uint32_t AlignUp(uint32_t n, uint32_t a)
        {
            return (n + a - 1) & ~(a - 1);
        }

        void* AllocAligned(size_t nSize, size_t nAlignment)
        {
            if (nSize == 0)
            {
                return NULL;
            }
            return memalign(nAlignment, (nSize + nAlignment - 1) & ~(nAlignment - 1));
        }
    }

    CGX2VertexBuffer::CGX2VertexBuffer(uint32_t nVertexCount, VertexFormat_t format)
        : m_nVertexCount(nVertexCount), m_Format(format), m_pData(NULL)
    {
        const size_t nSize = (size_t)nVertexCount * GX2_VERTEX_STRIDE;
        m_pData = AllocAligned(nSize, GX2_VERTEX_BUFFER_ALIGNMENT);
        if (m_pData)
        {
            // Written back now: a dirty zero line evicted later would land on
            // top of vertices a lock wrote and flushed in the meantime.
            memset(m_pData, 0, nSize);
            FlushCPUWrites(GX2_INVALIDATE_MODE_CPU_ATTRIBUTE_BUFFER, m_pData, (uint32_t)nSize);
        }
        else if (nSize != 0)    // an empty buffer is a static mesh before its first lock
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
            PipeFree(m_pData);   // HL2U: the GPU may still be reading it
            m_pData = NULL;
        }
    }

    CGX2IndexBuffer::CGX2IndexBuffer(uint32_t nIndexCount)
        : m_nIndexCount(nIndexCount), m_pData(NULL)
    {
        const size_t nSize = (size_t)nIndexCount * sizeof(uint16_t);
        m_pData = AllocAligned(nSize, GX2_INDEX_BUFFER_ALIGNMENT);
        if (m_pData)
        {
            memset(m_pData, 0, nSize);   // flushed for the same reason as above
            FlushCPUWrites(GX2_INVALIDATE_MODE_CPU_ATTRIBUTE_BUFFER, m_pData, (uint32_t)nSize);
        }
        else if (nSize != 0)    // as above
        {
            WHBLogPrintf("HL2U: index buffer allocation FAILED (%u indices)", nIndexCount);
            m_nIndexCount = 0;
        }
    }

    CGX2IndexBuffer::~CGX2IndexBuffer()
    {
        if (m_pData)
        {
            PipeFree(m_pData);   // HL2U: the GPU may still be reading it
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
          m_nLockedIndexCount(0),
          m_nWrittenVertexCount(0),
          m_nWrittenIndexCount(0),
          m_nDrawFirstIndex(0),
          m_nDrawIndexCount(0),
          m_nFrameVertexCapacity(nVertexCount),
          m_nFrameIndexCapacity(nIndexCount),
          m_pVertexChains(NULL),
          m_pIndexChains(NULL),
          m_nVertexPage(0),
          m_nIndexPage(0),
          m_nOverflowPages(0),
          m_pVertexOverride(NULL),
          m_pIndexOverride(NULL),
          m_nFrameSlice(0),
          m_nVertexBump(0),
          m_nIndexBump(0),
          m_pLockVertices(NULL),
          m_pLockIndices(NULL),
          m_nModifyVertexCount(0),
          m_nModifyIndexCount(0),
          m_pDrawVertices(NULL),
          m_pDrawIndices(NULL),
          m_nDrawVertexCount(0),
          m_nVertexUseSerial(0),
          m_nIndexUseSerial(0),
          m_pDrawVertexOwner(NULL),
          m_pDrawIndexOwner(NULL),
          m_pDrawPrimLists(NULL),
          m_nDrawPrimLists(0)
    {
        memset(m_SliceUseSerial, 0, sizeof(m_SliceUseSerial));
        // A dynamic mesh owns several frames' worth so slices can rotate; a
        // static one is written once and read until it is destroyed.
        const uint32_t nSlices = bIsDynamic ? (uint32_t)DYNAMIC_FRAME_SLICES : 1u;

        // A static mesh allocates nothing until its first lock, which grows it
        // to exactly the size asked for (Lock, below). It used to take the
        // default 4096 vertices x GX2_VERTEX_STRIDE plus 16384 indices - 544
        // KiB - up front, whatever it would hold. The port's own loaders made
        // tens of static meshes; the engine's studiorender makes one per strip
        // group per LOD of every model, and d1_trainstation_01 through the
        // engine ran out of memory (688 MiB to 0) loading the citizens
        // (docs/ENGINE_BRINGUP.md section 9.15).
        if (!bIsDynamic)
        {
            nVertexCount = 0;
            nIndexCount = 0;
            m_nFrameVertexCapacity = 0;
            m_nFrameIndexCapacity = 0;
        }

        (void)nSlices;
        if (!bIsDynamic)
        {
            m_pVertexBuffer = new CGX2VertexBuffer(0, VERTEX_POSITION);
            m_pIndexBuffer = new CGX2IndexBuffer(0);
            return;
        }

        // A dynamic mesh: one page per slice up front (what the single
        // buffer used to be), more on demand - see AcquireDynamic.
        m_pVertexChains = new DynamicChain_t[DYNAMIC_FRAME_SLICES];
        m_pIndexChains = new DynamicChain_t[DYNAMIC_FRAME_SLICES];
        memset(m_pVertexChains, 0, sizeof(DynamicChain_t) * DYNAMIC_FRAME_SLICES);
        memset(m_pIndexChains, 0, sizeof(DynamicChain_t) * DYNAMIC_FRAME_SLICES);
        for (int i = 0; i < DYNAMIC_FRAME_SLICES; ++i)
        {
            int nPage = 0;
            uint32_t nBump = 0;
            m_nFrameSlice = i;
            AcquireDynamic(m_pVertexChains[i], nPage, nBump, 1, m_nFrameVertexCapacity,
                           GX2_VERTEX_STRIDE, GX2_VERTEX_BUFFER_ALIGNMENT, "vertex");
            nPage = 0;
            nBump = 0;
            AcquireDynamic(m_pIndexChains[i], nPage, nBump, 1,
                           m_nFrameIndexCapacity * INDEX_PAGE_LOCKS,
                           sizeof(uint16_t), GX2_INDEX_BUFFER_ALIGNMENT, "index");
        }
        m_nFrameSlice = 0;
        m_nOverflowPages = 0;
    }

    CGX2Mesh::~CGX2Mesh()
    {
        delete m_pVertexBuffer;
        m_pVertexBuffer = NULL;
        delete m_pIndexBuffer;
        m_pIndexBuffer = NULL;

        for (int i = 0; i < DYNAMIC_FRAME_SLICES; ++i)
        {
            for (int j = 0; m_pVertexChains && j < m_pVertexChains[i].m_nPages; ++j)
            {
                PipeFree(m_pVertexChains[i].m_Pages[j].m_pData);   // HL2U
            }
            for (int j = 0; m_pIndexChains && j < m_pIndexChains[i].m_nPages; ++j)
            {
                PipeFree(m_pIndexChains[i].m_Pages[j].m_pData);    // HL2U
            }
        }
        delete[] m_pVertexChains;
        m_pVertexChains = NULL;
        delete[] m_pIndexChains;
        m_pIndexChains = NULL;
    }

    //--------------------------------------------------------------------------
    // Room for nCount elements in this slice: the current page if they fit,
    // otherwise the next page of the chain, allocated if the chain ends here.
    // Pages are kept for the life of the mesh, so only the first frame that
    // needs a page pays for it. A page skipped because the request did not fit
    // what was left of it is simply not filled further this frame.
    //--------------------------------------------------------------------------
    void* CGX2Mesh::AcquireDynamic(DynamicChain_t& chain, int& nPage, uint32_t& nBump,
                                   uint32_t nCount, uint32_t nPageCapacity,
                                   uint32_t nElementBytes, uint32_t nAlignment,
                                   const char* pszWhat)
    {
        for (;;)
        {
            if (nPage < chain.m_nPages)
            {
                DynamicPage_t& page = chain.m_Pages[nPage];
                if (nBump <= page.m_nCapacity && nCount <= page.m_nCapacity - nBump)
                {
                    return static_cast<unsigned char*>(page.m_pData) +
                           (size_t)nBump * nElementBytes;
                }
                ++nPage;
                nBump = 0;
                continue;
            }

            if (chain.m_nPages >= MAX_DYNAMIC_PAGES)
            {
                WHBLogPrintf("HL2U: dynamic %s lock of %u: all %d pages of this frame "
                             "are full - geometry dropped", pszWhat, nCount,
                             (int)MAX_DYNAMIC_PAGES);
                return NULL;
            }

            const uint32_t nCapacity = nCount > nPageCapacity ? nCount : nPageCapacity;
            const size_t nBytes = (size_t)nCapacity * nElementBytes;
            void* pData = AllocAligned(nBytes, nAlignment);
            if (!pData)
            {
                WHBLogPrintf("HL2U: dynamic %s lock of %u: out of memory for a %u-byte "
                             "page - geometry dropped", pszWhat, nCount, (uint32_t)nBytes);
                return NULL;
            }
            memset(pData, 0, nBytes);
            FlushCPUWrites(GX2_INVALIDATE_MODE_CPU_ATTRIBUTE_BUFFER, pData, (uint32_t)nBytes);

            nPage = chain.m_nPages;
            nBump = 0;
            chain.m_Pages[nPage].m_pData = pData;
            chain.m_Pages[nPage].m_nCapacity = nCapacity;
            chain.m_Pages[nPage].m_nHL2UWhiteEnd = 0;     // HL2U: zeroes, not white
            chain.m_Pages[nPage].m_nHL2UDirtyEnd = 0;
            ++chain.m_nPages;
            if (nPage > 0)
            {
                ++m_nOverflowPages;
                WHBLogPrintf("HL2U: dynamic %s buffer: page %d of slice %d allocated "
                             "(%u elements, %u bytes; %d overflow page(s) in all)",
                             pszWhat, nPage, m_nFrameSlice, nCapacity, (uint32_t)nBytes,
                             m_nOverflowPages);
            }
        }
    }

    int CGX2Mesh::VertexCount() const
    {
        if (m_pVertexOverride)
        {
            return m_pVertexOverride->VertexCount();
        }
        if (m_bIsDynamic)
        {
            return (int)m_nFrameVertexCapacity;
        }
        return m_pVertexBuffer ? (int)m_pVertexBuffer->VertexCount() : 0;
    }

    int CGX2Mesh::IndexCount() const
    {
        if (m_pIndexOverride)
        {
            return m_pIndexOverride->IndexCount();
        }
        if (m_bIsDynamic)
        {
            return (int)m_nFrameIndexCapacity;
        }
        return m_pIndexBuffer ? (int)m_pIndexBuffer->IndexCount() : 0;
    }

    int CGX2Mesh::GetRoomRemaining() const
    {
        return VertexCount();
    }

    unsigned CGX2Mesh::ComputeMemoryUsed()
    {
        unsigned nBytes = 0;
        for (int i = 0; m_bIsDynamic && i < DYNAMIC_FRAME_SLICES; ++i)
        {
            for (int j = 0; j < m_pVertexChains[i].m_nPages; ++j)
            {
                nBytes += m_pVertexChains[i].m_Pages[j].m_nCapacity * GX2_VERTEX_STRIDE;
            }
            for (int j = 0; j < m_pIndexChains[i].m_nPages; ++j)
            {
                nBytes += m_pIndexChains[i].m_Pages[j].m_nCapacity * (unsigned)sizeof(uint16_t);
            }
        }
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
        // The lock's region, not the start of the buffer: dynamic meshes hand
        // out a fresh range per lock.
        DescribeVertices(bValid ? m_pLockVertices : NULL, desc, m_Format);
    }

    void CGX2Mesh::DescribeVertices(unsigned char* pBase, VertexDesc_t& desc,
                                    VertexFormat_t vertexFormat)
    {
        memset(&desc, 0, sizeof(desc));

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
        // Say what the layout is, once. Deliberately NOT phrased as a warning
        // about discarded writes: this runs when the descriptor is built, not
        // when anything writes through it, so it cannot know whether a high
        // slot was ever touched. An earlier version claimed a discard here and
        // fired on the first lock of every run - a message that always appears
        // and means nothing is worse than no message, because it teaches you
        // to skip that line.
        static bool s_bLoggedLayout = false;
        if (!s_bLoggedLayout)
        {
            WHBLogPrintf("HL2U: vertex layout: stride %d, %d texcoord slot(s), "
                         "overlaid on fields the formats using them lack "
                         "(gx2_mesh.h)",
                         (int)GX2_VERTEX_STRIDE, (int)VTX_SUPPORTED_TEXCOORDS);
            s_bLoggedLayout = true;
        }

        // Only the slots the layout actually carries point at real memory.
        // The rest get a discard target: a real, writable address with a zero
        // stride, so a write lands somewhere harmless instead of running past
        // the end of the texcoord block and into TANGENT_S. Same trick the
        // out-of-range locks use.
        static float s_TexCoordScratch[4] = { 0.0f, 0.0f, 0.0f, 0.0f };

        static const int kTexCoordOffsets[VERTEX_MAX_TEXTURE_COORDINATES] =
        {
            VTX_OFFSET_TEXCOORD0, VTX_OFFSET_TEXCOORD1, VTX_OFFSET_TEXCOORD2,
            VTX_OFFSET_TEXCOORD3, VTX_OFFSET_TEXCOORD4, VTX_OFFSET_TEXCOORD5,
            VTX_OFFSET_TEXCOORD6, VTX_OFFSET_TEXCOORD7,
        };
        // HL2U: and so do the slots the format does not carry, with size 0
        // below (Valve's ComputeVertexDesc, shaderapidx9/meshbase.h). The
        // size is how a caller tells the format: with every slot sized,
        // the particle renderer took each SpriteCard material for a
        // $dualsequence one (TextureCoordinateSize( 5 )) and built its
        // vertices in RenderTwoSequenceSpriteCard, which skips the
        // "animation rate as FPS" scaling - so env_fire's sheet ran out to
        // its faint last frame almost at once - and writes slot 5 over slot
        // 4's bytes (gx2_mesh.h).
        bool bTexCoordUsed[VERTEX_MAX_TEXTURE_COORDINATES];
        for (int i = 0; i < VERTEX_MAX_TEXTURE_COORDINATES; ++i)
        {
            bTexCoordUsed[i] = (i < VTX_SUPPORTED_TEXCOORDS) &&
                               (vertexFormat == 0 || TexCoordSize(i, vertexFormat) != 0);
            if (bTexCoordUsed[i])
            {
                // HL2U: a float4 slot 3 does not fit over NORMAL (gx2_mesh.h).
                const int nOffset = (i == 3 && vertexFormat != 0 && TexCoordSize(3, vertexFormat) == 4)
                                        ? (int)VTX_OFFSET_TEXCOORD3_FLOAT4
                                        : kTexCoordOffsets[i];
                desc.m_pTexCoord[i] = (float*)(pBase + nOffset);
            }
            else
            {
                desc.m_pTexCoord[i] = s_TexCoordScratch;
            }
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
            desc.m_VertexSize_TexCoord[i] = bTexCoordUsed[i] ? nStride : 0;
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

        if (bValid && m_pLockIndices)
        {
            desc.m_pIndices = m_pLockIndices;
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

        // The vertices are a static mesh's (SetOverrides): nothing to lock,
        // and nothing the caller writes through this half may land anywhere.
        if (m_pVertexOverride)
        {
            BuildVertexDesc(desc, false);
            m_nLockedVertexCount = 0;
            return true;
        }

        // A static mesh sizes itself to its contents.
        //
        // CreateStaticMesh has no idea how big the mesh will be - the count
        // only arrives here, at the lock - so it allocates a default and this
        // grows it on demand. Safe precisely because the mesh is static: it is
        // filled once at load with no draw in flight, which is exactly the
        // condition the dynamic path cannot assume and why that one refuses
        // instead of reallocating.
        if (!m_bIsDynamic && nVertexCount > 0 &&
            (uint32_t)nVertexCount > m_nFrameVertexCapacity)
        {
            delete m_pVertexBuffer;
            m_pVertexBuffer = new CGX2VertexBuffer((uint32_t)nVertexCount, m_Format);
            m_nFrameVertexCapacity = (uint32_t)nVertexCount;
            m_nVertexBump = 0;
            m_nVertexUseSerial = 0;     // HL2U: new memory, never drawn
        }

        // A lock of nothing - a static mesh asked for zero vertices, before
        // or after it has any - succeeds and writes nowhere (the scratch
        // target), rather than tripping the "rejected" path below.
        if (nVertexCount == 0)
        {
            BuildVertexDesc(desc, false);
            m_nLockedVertexCount = 0;
            return true;
        }

        unsigned char* pBase = NULL;
        DynamicPage_t* pHL2UPage = NULL;    // HL2U: the dynamic page locked
        if (nVertexCount > 0)
        {
            if (m_bIsDynamic)
            {
                // Never wraps onto memory a submitted draw is still reading:
                // a full page is left alone and the lock moves to the next.
                pBase = static_cast<unsigned char*>(AcquireDynamic(
                    m_pVertexChains[m_nFrameSlice], m_nVertexPage, m_nVertexBump,
                    (uint32_t)nVertexCount, m_nFrameVertexCapacity,
                    GX2_VERTEX_STRIDE, GX2_VERTEX_BUFFER_ALIGNMENT, "vertex"));
                m_SliceUseSerial[m_nFrameSlice] = PipeSerial();   // HL2U
                if (pBase)
                {
                    pHL2UPage = &m_pVertexChains[m_nFrameSlice].m_Pages[m_nVertexPage];
                }
            }
            else if (m_pVertexBuffer && m_pVertexBuffer->IsValid() &&
                     (uint32_t)nVertexCount <= m_nFrameVertexCapacity)
            {
                // HL2U: rewriting a static buffer the previous frame drew.
                PipeGuardWrite(m_nVertexUseSerial);
                pBase = static_cast<unsigned char*>(m_pVertexBuffer->GetBuffer());
            }
        }

        if (!pBase)
        {
            WHBLogPrintf("HL2U: vertex lock of %d rejected - geometry dropped",
                         nVertexCount);
            BuildVertexDesc(desc, false);
            m_nLockedVertexCount = 0;
            return false;
        }

        m_pLockVertices = pBase;

        // Colour defaults to opaque white.
        //
        // Every program reads the colour attribute, whether or not the mesh's
        // format carries one - there is one vertex layout and one attribute
        // table per program (gx2_mesh.h) - and the shaders multiply by it.
        // A caller whose format has no colour never writes it: the engine's
        // world meshes (gl_rsurf) and studiorender's model meshes
        // (MATERIAL_VERTEX_FORMAT_MODEL & ~VERTEX_COLOR) are both like that,
        // and with the field left at the buffer's zeroes they drew black.
        // On DX9 a shader whose format lacks colour simply does not read it;
        // white is that, expressed in data. A caller that does write colour
        // overwrites this.
        //
        // HL2U (perf): hl2u_dynmesh_fill_once. A caller locks the most it may
        // write - decals and displacement decals 8192 vertices per batch
        // (R_DecalsGetMaxMesh), overlays, particles - and writes a few dozen,
        // and the bump moves on by what was written only, so the next lock
        // starts inside the span this one just filled. Filling every locked
        // vertex each time touched up to 1 MB per lock (128-byte stride): about
        // 0.1 ms per decal batch on the console, 1-2 ms a frame (docs/
        // HARDWARE_TEST.md 10.3). On a dynamic page, the vertices between the
        // last one any caller may have written (m_nHL2UDirtyEnd) and the end
        // of the last fill (m_nHL2UWhiteEnd) are still white, so only the rest
        // of the lock is filled. Same contents at every lock: every locked
        // vertex is white when the caller gets it. 0 = fill every lock.
        if (pHL2UPage)
        {
            const uint32_t nBegin = m_nVertexBump;
            const uint32_t nEnd = nBegin + (uint32_t)nVertexCount;
            uint32_t nWhiteLo = pHL2UPage->m_nHL2UDirtyEnd > nBegin ? pHL2UPage->m_nHL2UDirtyEnd : nBegin;
            uint32_t nWhiteHi = pHL2UPage->m_nHL2UWhiteEnd > nWhiteLo ? pHL2UPage->m_nHL2UWhiteEnd : nWhiteLo;
            if (!g_bHL2UDynFillOnce)
            {
                nWhiteLo = nWhiteHi = nEnd;     // fill it all, as before
            }
            // [nBegin, nWhiteLo) and [nWhiteHi, nEnd) - the rest is white.
            const uint32_t nFill1End = nWhiteLo < nEnd ? nWhiteLo : nEnd;
            unsigned char* p = pBase + VTX_OFFSET_COLOR;
            for (uint32_t i = nBegin; i < nFill1End; ++i, p += GX2_VERTEX_STRIDE)
            {
                *reinterpret_cast<uint32_t*>(p) = 0xFFFFFFFFu;
            }
            if (nWhiteHi < nEnd)
            {
                p = pBase + VTX_OFFSET_COLOR + (size_t)(nWhiteHi - nBegin) * GX2_VERTEX_STRIDE;
                for (uint32_t i = nWhiteHi; i < nEnd; ++i, p += GX2_VERTEX_STRIDE)
                {
                    *reinterpret_cast<uint32_t*>(p) = 0xFFFFFFFFu;
                }
            }
            if (nEnd > pHL2UPage->m_nHL2UWhiteEnd)
            {
                pHL2UPage->m_nHL2UWhiteEnd = nEnd;
            }
        }
        else
        {
            unsigned char* p = pBase + VTX_OFFSET_COLOR;
            for (int i = 0; i < nVertexCount; ++i, p += GX2_VERTEX_STRIDE)
            {
                *reinterpret_cast<uint32_t*>(p) = 0xFFFFFFFFu;
            }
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

        // Espresso's caches are not coherent with the GPU: CMeshBuilder just
        // wrote these vertices through the CPU cache, and the vertex fetcher
        // reads RAM. Without this the GPU draws whatever was in that memory
        // before, which presents as "the draw call does nothing" rather than
        // as corruption.
        //
        // Flush the whole written span, clamped to what was actually locked -
        // a caller overclaiming (logged above) must not turn into an
        // out-of-range flush.
        // HL2U: a dynamic mesh records the count even when it is zero. Its
        // Draw() draws the LAST lock - this lock's region with this count -
        // and "nothing written" has to mean "nothing drawn", as it does in
        // CDynamicMeshDX8::Draw (m_TotalVertices/m_TotalIndices of 0 draw
        // nothing). Keeping the previous lock's count instead drew this
        // lock's fresh region with it: whatever an earlier frame or an earlier
        // draw had left in that memory, under the current material. Callers
        // end with zero written all the time - every leaf of detail sprites
        // culled (RenderFastSprites), a particle batch that culled every
        // particle or ended on a batch boundary (DrawMaterialParticles), a
        // shadow with nothing to project - and each of those drew a stale
        // copy of something else (measured in d1_trainstation_01: 50 to 100
        // a second, under decals/simpleshadow, detail/detailsprites and the
        // smoke particles; docs/RENDERER.md 6.5).
        // A static mesh keeps its old count: it is written once and an empty
        // relock does not empty it.
        if (nVertexCount > 0 || m_bIsDynamic)
        {
            m_nWrittenVertexCount = nVertexCount > 0 ? nVertexCount : 0;
        }

        // HL2U (perf): hl2u_dynmesh_fill_once - what the caller may have
        // written (one vertex past the count, for a vertex begun and never
        // advanced) is no longer known to be white.
        if (m_bIsDynamic && m_pLockVertices && m_nLockedVertexCount > 0)
        {
            DynamicPage_t& page = m_pVertexChains[m_nFrameSlice].m_Pages[m_nVertexPage];
            const int nClaimed = nVertexCount > 0 ? nVertexCount : 0;
            uint32_t nDirty = m_nVertexBump + (uint32_t)(nClaimed < m_nLockedVertexCount ? nClaimed : m_nLockedVertexCount) + 1;
            if (nDirty > page.m_nCapacity)
            {
                nDirty = page.m_nCapacity;
            }
            if (nDirty > page.m_nHL2UDirtyEnd)
            {
                page.m_nHL2UDirtyEnd = nDirty;
            }
        }

        if (m_pLockVertices && m_nLockedVertexCount > 0 && nVertexCount > 0)
        {
            const int nFlush = nVertexCount < m_nLockedVertexCount
                                   ? nVertexCount : m_nLockedVertexCount;
            if (nFlush > 0)
            {
                FlushCPUWrites(GX2_INVALIDATE_MODE_CPU_ATTRIBUTE_BUFFER,
                               m_pLockVertices,
                               (uint32_t)nFlush * GX2_VERTEX_STRIDE);
            }

            if (m_bIsDynamic)
            {
                m_nVertexBump += AlignUp((uint32_t)nFlush, kVertexBumpAlign);
            }
        }

        m_nLockedVertexCount = 0;
    }

    bool CGX2Mesh::Lock(int nMaxIndexCount, bool bAppend, IndexDesc_t& desc)
    {
        (void)bAppend;

        // The indices are a static mesh's (SetOverrides).
        if (m_pIndexOverride)
        {
            BuildIndexDesc(desc, false);
            m_nLockedIndexCount = 0;
            return true;
        }

        // Grow on demand for a static mesh, for the same reason as the vertex
        // side: the size only becomes known at the lock, and a static mesh has
        // no draw in flight to alias against.
        if (!m_bIsDynamic && nMaxIndexCount > 0 &&
            (uint32_t)nMaxIndexCount > m_nFrameIndexCapacity)
        {
            delete m_pIndexBuffer;
            m_pIndexBuffer = new CGX2IndexBuffer((uint32_t)nMaxIndexCount);
            m_nFrameIndexCapacity = (uint32_t)nMaxIndexCount;
            m_nIndexBump = 0;
            m_nIndexUseSerial = 0;      // HL2U: new memory, never drawn
        }

        // As on the vertex side: a lock of nothing succeeds and writes nowhere.
        if (nMaxIndexCount == 0)
        {
            BuildIndexDesc(desc, false);
            m_nLockedIndexCount = 0;
            return true;
        }

        uint16_t* pBase = NULL;
        if (nMaxIndexCount > 0)
        {
            if (m_bIsDynamic)
            {
                pBase = static_cast<uint16_t*>(AcquireDynamic(
                    m_pIndexChains[m_nFrameSlice], m_nIndexPage, m_nIndexBump,
                    (uint32_t)nMaxIndexCount, m_nFrameIndexCapacity * INDEX_PAGE_LOCKS,
                    sizeof(uint16_t), GX2_INDEX_BUFFER_ALIGNMENT, "index"));
                m_SliceUseSerial[m_nFrameSlice] = PipeSerial();   // HL2U
            }
            else if (m_pIndexBuffer && m_pIndexBuffer->IsValid() &&
                     (uint32_t)nMaxIndexCount <= m_nFrameIndexCapacity)
            {
                // HL2U: rewriting a static buffer the previous frame drew.
                PipeGuardWrite(m_nIndexUseSerial);
                pBase = static_cast<uint16_t*>(m_pIndexBuffer->GetBuffer());
            }
        }

        if (!pBase)
        {
            WHBLogPrintf("HL2U: index lock of %d rejected - geometry dropped",
                         nMaxIndexCount);
            BuildIndexDesc(desc, false);
            m_nLockedIndexCount = 0;
            return false;
        }

        m_pLockIndices = pBase;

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

        // Same cache-coherency rule as the vertex path above.
        // HL2U: zero included on a dynamic mesh - see the vertex Unlock.
        if (nWrittenIndexCount > 0 || m_bIsDynamic)
        {
            m_nWrittenIndexCount = nWrittenIndexCount > 0 ? nWrittenIndexCount : 0;
        }

        if (m_pLockIndices && m_nLockedIndexCount > 0 && nWrittenIndexCount > 0)
        {
            const int nFlush = nWrittenIndexCount < m_nLockedIndexCount
                                   ? nWrittenIndexCount : m_nLockedIndexCount;
            if (nFlush > 0)
            {
                FlushCPUWrites(GX2_INVALIDATE_MODE_CPU_ATTRIBUTE_BUFFER,
                               m_pLockIndices,
                               (uint32_t)nFlush * sizeof(uint16_t));
            }

            if (m_bIsDynamic)
            {
                m_nIndexBump += AlignUp((uint32_t)nFlush, kIndexBumpAlign);
            }
        }

        m_nLockedIndexCount = 0;
    }

    void CGX2Mesh::ModifyBegin(bool bReadOnly, int nFirstIndex, int nIndexCount, IndexDesc_t& desc)
    {
        m_nModifyIndexCount = 0;
        if (!m_bIsDynamic)
        {
            // HL2U: the modified range starts at nFirstIndex, as in the DX8
            // mesh (its desc points at the first index modified, m_nFirstIndex
            // 0). Ignoring it wrote every caller's indices at the buffer's
            // start - see ModifyBeginEx.
            m_pLockIndices = static_cast<uint16_t*>(IndexData());
            if (m_pLockIndices && nFirstIndex > 0)
            {
                m_pLockIndices += nFirstIndex;
            }
        }
        const int nTotalIndices = IndexCount();
        const bool bValid = nIndexCount >= 0 && nFirstIndex >= 0 &&
                            nFirstIndex + nIndexCount <= nTotalIndices;
        if (!bReadOnly && !m_bIsDynamic && bValid && nIndexCount > 0)
        {
            m_nModifyIndexCount = nIndexCount;
            PipeGuardWrite(m_nIndexUseSerial);   // HL2U
        }
        BuildIndexDesc(desc, bValid);
    }

    void CGX2Mesh::ModifyEnd(IndexDesc_t& desc)
    {
        (void)desc;
        if (m_pLockIndices && m_nModifyIndexCount > 0)
        {
            FlushCPUWrites(GX2_INVALIDATE_MODE_CPU_ATTRIBUTE_BUFFER,
                           m_pLockIndices,
                           (uint32_t)m_nModifyIndexCount * sizeof(uint16_t));
        }
        m_nModifyIndexCount = 0;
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
        m_nModifyVertexCount = 0;
        m_nModifyIndexCount = 0;

        if (!m_bIsDynamic)
        {
            // HL2U: the descriptor must point at the first vertex/index being
            // modified, as meshdx8's ModifyBegin does (its desc.m_nFirstVertex
            // is 0). This ignored both offsets, so every displacement - all
            // the displacements of a lightmap group share one static mesh and
            // each writes its slice at m_iVertOffset/m_iIndexOffset
            // (disp_mapload.cpp, disp.cpp) - wrote over the first one's
            // vertices at the start of the buffer, leaving the rest of the
            // buffer unwritten: terrain that draws as nothing, the skybox
            // showing through the ground.
            m_pLockVertices = static_cast<unsigned char*>(VertexData());
            if (m_pLockVertices && nFirstVertex > 0)
            {
                m_pLockVertices += (size_t)nFirstVertex * GX2_VERTEX_STRIDE;
            }
            m_pLockIndices = static_cast<uint16_t*>(IndexData());
            if (m_pLockIndices && nFirstIndex > 0)
            {
                m_pLockIndices += nFirstIndex;
            }
        }

        const int nTotalVerts = VertexCount();
        const int nTotalIndices = IndexCount();
        const bool bValidVerts = nVertexCount >= 0 && nFirstVertex >= 0 &&
                                 nFirstVertex + nVertexCount <= nTotalVerts;
        const bool bValidIndices = nIndexCount >= 0 && nFirstIndex >= 0 &&
                                   nFirstIndex + nIndexCount <= nTotalIndices;

        if (!bReadOnly && !m_bIsDynamic)
        {
            if (bValidVerts && nVertexCount > 0)
            {
                m_nModifyVertexCount = nVertexCount;
                PipeGuardWrite(m_nVertexUseSerial);   // HL2U
            }
            if (bValidIndices && nIndexCount > 0)
            {
                m_nModifyIndexCount = nIndexCount;
                PipeGuardWrite(m_nIndexUseSerial);    // HL2U
            }
        }

        BuildVertexDesc((VertexDesc_t&)desc, bValidVerts);
        BuildIndexDesc((IndexDesc_t&)desc, bValidIndices);
    }

    void CGX2Mesh::ModifyEnd(MeshDesc_t& desc)
    {
        (void)desc;
        if (m_pLockVertices && m_nModifyVertexCount > 0)
        {
            FlushCPUWrites(GX2_INVALIDATE_MODE_CPU_ATTRIBUTE_BUFFER,
                           m_pLockVertices,
                           (uint32_t)m_nModifyVertexCount * GX2_VERTEX_STRIDE);
        }
        if (m_pLockIndices && m_nModifyIndexCount > 0)
        {
            FlushCPUWrites(GX2_INVALIDATE_MODE_CPU_ATTRIBUTE_BUFFER,
                           m_pLockIndices,
                           (uint32_t)m_nModifyIndexCount * sizeof(uint16_t));
        }
        m_nModifyVertexCount = 0;
        m_nModifyIndexCount = 0;
    }

    //------------------------------------------------------------------------
    // Note what this does NOT do: draw.
    //
    // A Source mesh hands itself to the material system, which runs the bound
    // material's shader once per pass and calls back into RenderPass() each
    // time. Submitting here instead would draw a two-pass material once, with
    // whichever pass's state happened to be set last. See docs/RENDERER.md
    // section 1.
    //------------------------------------------------------------------------
    void CGX2Mesh::Draw(int nFirstIndex, int nIndexCount)
    {
        // Gives the material system its chance to swallow the draw - queued
        // rendering and the null render context both refuse here.
        if (!ShaderUtil()->OnDrawMesh(this, nFirstIndex, nIndexCount))
        {
            MarkAsDrawn();
            return;
        }

        m_pDrawPrimLists = NULL;
        m_nDrawPrimLists = 0;
        if (!LatchDraw(nFirstIndex, nIndexCount))
        {
            return;
        }

        GX2_TRACE("HL2U: CGX2Mesh::Draw(first=%d count=%d prim=%d)",
                  m_nDrawFirstIndex, m_nDrawIndexCount, (int)m_PrimitiveType);

        // HL2U: hl2u_vprof - the material system's draw (the shader's
        // per-pass C++ and dynamic state); the backend's own part is
        // CWiiUShaderAPI::RenderPass's scope inside it.
        VPROF_BUDGET("CGX2Mesh::Draw", "Mesh_Draw_Shader");
        ShaderAPIDrawMesh(this);
    }

    bool CGX2Mesh::LatchDraw(int nFirstIndex, int nIndexCount)
    {
        // Latched now, not read at RenderPass time: the next lock moves the
        // bump allocator on, and a multipass material renders after that.
        //
        // An override's vertices or indices are the static mesh's whole
        // buffer, from its first element; the dynamic half is the last lock.
        // HL2U: whose buffers this draw reads, for the pipelining guard.
        m_pDrawVertexOwner = m_pVertexOverride ? m_pVertexOverride : this;
        m_pDrawIndexOwner = m_pIndexOverride ? m_pIndexOverride : this;

        if (m_pVertexOverride)
        {
            m_pDrawVertices = static_cast<unsigned char*>(m_pVertexOverride->VertexData());
            m_nDrawVertexCount = (uint32_t)m_pVertexOverride->VertexCount();
        }
        else if (m_bIsDynamic)
        {
            m_pDrawVertices = m_pLockVertices;
            m_nDrawVertexCount = m_nWrittenVertexCount > 0 ? (uint32_t)m_nWrittenVertexCount : 0u;
        }
        else
        {
            m_pDrawVertices = static_cast<unsigned char*>(VertexData());
            m_nDrawVertexCount = m_nWrittenVertexCount > 0
                                     ? (uint32_t)m_nWrittenVertexCount
                                     : (uint32_t)VertexCount();
        }

        int nAllIndices = m_nWrittenIndexCount;
        if (m_pIndexOverride)
        {
            m_pDrawIndices = static_cast<uint16_t*>(m_pIndexOverride->IndexData());
            nAllIndices = m_pIndexOverride->m_nWrittenIndexCount;
        }
        else if (m_bIsDynamic)
        {
            m_pDrawIndices = m_pLockIndices;
        }
        else
        {
            m_pDrawIndices = static_cast<uint16_t*>(IndexData());
        }

        if (nFirstIndex < 0 || nIndexCount <= 0)
        {
            // "All of it", which is what CMeshBuilder-driven callers pass.
            m_nDrawFirstIndex = 0;
            m_nDrawIndexCount = nAllIndices;
        }
        else
        {
            m_nDrawFirstIndex = nFirstIndex;
            m_nDrawIndexCount = nIndexCount;
        }

        return !(m_nDrawIndexCount <= 0 || !m_pDrawVertices || !m_pDrawIndices ||
                 m_nDrawVertexCount == 0);
    }

    void* CGX2Mesh::VertexData() const
    {
        return m_pVertexBuffer ? m_pVertexBuffer->GetBuffer() : NULL;
    }

    void* CGX2Mesh::IndexData() const
    {
        return m_pIndexBuffer ? m_pIndexBuffer->GetBuffer() : NULL;
    }

    namespace
    {
        GX2PrimitiveMode ToGX2Primitive(MaterialPrimitiveType_t type)
        {
            switch (type)
            {
            case MATERIAL_POINTS:         return GX2_PRIMITIVE_MODE_POINTS;
            case MATERIAL_LINES:          return GX2_PRIMITIVE_MODE_LINES;
            case MATERIAL_TRIANGLES:      return GX2_PRIMITIVE_MODE_TRIANGLES;
            case MATERIAL_TRIANGLE_STRIP: return GX2_PRIMITIVE_MODE_TRIANGLE_STRIP;
            case MATERIAL_LINE_STRIP:     return GX2_PRIMITIVE_MODE_LINE_STRIP;
            case MATERIAL_LINE_LOOP:      return GX2_PRIMITIVE_MODE_LINE_LOOP;
            // Latte has real quad primitives, so Source's quad lists do not
            // need splitting into triangles.
            case MATERIAL_QUADS:          return GX2_PRIMITIVE_MODE_QUADS;
            default:                      return GX2_PRIMITIVE_MODE_TRIANGLES;
            }
        }
    }

    void CGX2Mesh::BeginFrame()
    {
        if (!m_bIsDynamic)
        {
            return;
        }

        m_nFrameSlice = (m_nFrameSlice + 1) % DYNAMIC_FRAME_SLICES;

        // HL2U: the slice about to be refilled was last locked in frame
        // m_SliceUseSerial. With one BeginFrame per Present that is three
        // frames back and long retired; if BeginFrame ever runs more often,
        // PipeGuardWrite waits for a frame still on the GPU (pipelined
        // only). A slice reused inside the frame being built is the same
        // with or without pipelining - said once, not changed.
        PipeGuardWrite(m_SliceUseSerial[m_nFrameSlice]);
        if (m_SliceUseSerial[m_nFrameSlice] != 0 && m_SliceUseSerial[m_nFrameSlice] == PipeSerial())
        {
            static bool s_bLogged = false;
            if (!s_bLogged)
            {
                s_bLogged = true;
                WHBLogPrintf("HL2U: dynamic mesh: slice %d reused within one frame "
                             "(more than %d BeginFrames per Present)",
                             m_nFrameSlice, (int)DYNAMIC_FRAME_SLICES);
            }
        }

        m_nVertexPage = 0;
        m_nIndexPage = 0;
        m_nVertexBump = 0;
        m_nIndexBump = 0;

        // HL2U (perf): hl2u_dynmesh_fill_once - this slice's pages hold the
        // vertices of three frames ago: nothing in them is known white.
        DynamicChain_t& chain = m_pVertexChains[m_nFrameSlice];
        for (int i = 0; i < chain.m_nPages; ++i)
        {
            chain.m_Pages[i].m_nHL2UWhiteEnd = 0;
            chain.m_Pages[i].m_nHL2UDirtyEnd = 0;
        }
    }

    void CGX2Mesh::RenderPass()
    {
        if (!m_pDrawVertices || !m_pDrawIndices || m_nDrawIndexCount <= 0 ||
            m_nDrawVertexCount == 0)
        {
            return;
        }

        // The attribute buffer is this draw's region, so the indices
        // CMeshBuilder wrote - which count from zero within its own lock, or
        // from the first vertex of an override's static mesh - address it
        // directly.
        // HL2U: these buffers are on the GPU in this frame now.
        if (m_pDrawVertexOwner)
        {
            m_pDrawVertexOwner->m_nVertexUseSerial = PipeSerial();
        }
        if (m_pDrawIndexOwner)
        {
            m_pDrawIndexOwner->m_nIndexUseSerial = PipeSerial();
        }

        // HL2U (perf): not re-issued when buffer 0 already points at this
        // region (a static mesh drawn as several primitive lists, or several
        // passes of one draw). The register holds only address, size and
        // stride; the CPU-cache flush for the data is Unlock's, separate.
        {
            StateShadow_t& sh = g_StateShadow;
            const uint32_t nSize = m_nDrawVertexCount * GX2_VERTEX_STRIDE;
            if (!sh.m_bEnabled || sh.m_pAttribBuffer != m_pDrawVertices ||
                sh.m_nAttribSize != nSize || sh.m_nAttribStride != GX2_VERTEX_STRIDE)
            {
                GX2SetAttribBuffer(0, nSize, GX2_VERTEX_STRIDE, m_pDrawVertices);
                sh.m_pAttribBuffer = m_pDrawVertices;
                sh.m_nAttribSize = nSize;
                sh.m_nAttribStride = GX2_VERTEX_STRIDE;
                ++g_Stats.m_nAttribSets;
            }
        }

        // HL2U (perf): a primitive-list draw issues every list in this pass
        // (meshdx8's CMeshDX8::RenderPass loops s_pPrims the same way).
        if (m_pDrawPrimLists)
        {
            for (int i = 0; i < m_nDrawPrimLists; ++i)
            {
                if (m_pDrawPrimLists[i].m_NumIndices > 0)
                {
                    SubmitIndexed(m_pDrawPrimLists[i].m_FirstIndex, m_pDrawPrimLists[i].m_NumIndices);
                }
            }
            return;
        }

        SubmitIndexed(m_nDrawFirstIndex, m_nDrawIndexCount);
    }

    void CGX2Mesh::SubmitIndexed(int nFirstIndex, int nIndexCount)
    {
        const uint16_t* pIndices = m_pDrawIndices + nFirstIndex;

        // GX2_INDEX_TYPE_U16, not U16_LE: these were written by a big-endian
        // CPU and are read back in native order.
        CountDraw(ToGX2Primitive(m_PrimitiveType), (uint32_t)nIndexCount);
        GX2DrawIndexedEx(ToGX2Primitive(m_PrimitiveType),
                         (uint32_t)nIndexCount,
                         GX2_INDEX_TYPE_U16,
                         pIndices,
                         0,
                         1);
        GpuDebugAfterDraw("mesh", (uint32_t)ToGX2Primitive(m_PrimitiveType),
                          (uint32_t)nIndexCount);
    }

    // HL2U (perf): hl2u_mesh_primlist_batch (engine_port/src/engine/
    // debug_overlay.cpp, with the other backend switches). Read by name; 1
    // until the engine's ConVar exists.
    static bool PrimListBatchEnabled()
    {
        static ConVarRef s_Ref("hl2u_mesh_primlist_batch", true);
        static uint32_t s_nRetry = 0;
        if (!s_Ref.IsValid())
        {
            if ((s_nRetry++ & 63) != 0)
            {
                return true;
            }
            s_Ref.Init("hl2u_mesh_primlist_batch", true);
            if (!s_Ref.IsValid())
            {
                return true;
            }
        }
        return s_Ref.GetBool();
    }

    void CGX2Mesh::Draw(CPrimList* pLists, int nLists)
    {
        if (!pLists || nLists <= 0)
        {
            return;
        }

        if (nLists == 1 || !PrimListBatchEnabled())
        {
            for (int i = 0; i < nLists; ++i)
            {
                Draw(pLists[i].m_FirstIndex, pLists[i].m_NumIndices);
            }
            return;
        }

        // HL2U (perf): as meshdx8's CMeshDX8::Draw( CPrimList*, int ) - the
        // material system sees one draw (queued rendering records the lists:
        // CMatQueuedRenderContext::DeferredDrawPrimList), the shader runs its
        // passes once, and RenderPass issues each list per pass. The GX2
        // draws are the same ones in pass-major order, as on PC.
        if (!ShaderUtil()->OnDrawMesh(this, pLists, nLists))
        {
            MarkAsDrawn();
            return;
        }

        int nFirst = pLists[0].m_FirstIndex;
        int nLast = nFirst;
        for (int i = 0; i < nLists; ++i)
        {
            nFirst = MIN(nFirst, pLists[i].m_FirstIndex);
            nLast = MAX(nLast, pLists[i].m_FirstIndex + pLists[i].m_NumIndices);
        }
        if (nLast <= nFirst || !LatchDraw(nFirst, nLast - nFirst))
        {
            return;
        }
        m_pDrawPrimLists = pLists;
        m_nDrawPrimLists = nLists;

        VPROF_BUDGET("CGX2Mesh::Draw", "Mesh_Draw_Shader");
        ShaderAPIDrawMesh(this);
        m_pDrawPrimLists = NULL;
        m_nDrawPrimLists = 0;
    }

}  // namespace gx2
