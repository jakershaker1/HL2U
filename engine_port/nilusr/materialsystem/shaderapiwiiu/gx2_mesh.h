//=============================================================================
// GX2 vertex and index buffer management.
//
// Purpose:
//   Manages vertex and index buffers for the GX2 backend, providing the
//   IMesh interface expected by the material system.
//
// Vertex layout:
//   Lock() hands CMeshBuilder a pointer for every field it might touch. The
//   builder writes through m_pNormal, m_pColor, m_pTexCoord[], m_pTangentS,
//   and friends based on the *material's* vertex format, not the mesh's, so
//   leaving any of them uninitialised is an immediate wild write. This
//   implementation allocates a fixed superset layout covering every field and
//   points the whole VertexDesc_t at real memory. It trades memory for not
//   having to get format decoding exactly right during bring-up.
//=============================================================================

#pragma once

#include "materialsystem/imesh.h"
#include <stdint.h>

namespace gx2
{
    //------------------------------------------------------------------------
    // Byte offsets of each field within one vertex of the superset layout.
    //------------------------------------------------------------------------
    enum VertexLayout_t
    {
        VTX_OFFSET_POSITION         = 0,                                  // float3
        VTX_OFFSET_NORMAL           = VTX_OFFSET_POSITION + 12,           // float3
        VTX_OFFSET_COLOR            = VTX_OFFSET_NORMAL + 12,             // ubyte4
        VTX_OFFSET_SPECULAR         = VTX_OFFSET_COLOR + 4,               // ubyte4
        VTX_OFFSET_TEXCOORD         = VTX_OFFSET_SPECULAR + 4,            // 8 x float2
        // HL2U: the eight texcoord slots share the stride-128 vertex by
        // aliasing fields that the formats using them never carry.
        //
        // The superset once held eight float2 slots (64 bytes of a 160-byte
        // vertex) for two that were ever written; narrowing it to 128 bytes cut
        // every vertex buffer by 20%. Then the engine's own draws needed more:
        // StudioRender's glint writes a float3 in slot 2 (EyeGlint), and
        // SpriteCard's particle format is five float4/float2 slots - or eight
        // with $dualsequence - of which slot 0 alone is wider than the float2
        // the world and model shaders put there. Growing the stride for them
        // would tax every buffer in the game, so the slots are laid over what
        // those formats do not use instead:
        //
        //   slot 0   32  16 bytes   (the float2 world/model shaders read sits in the first 8)
        //   slot 1   48  16
        //   slot 2   64  16         overlays TANGENT_S
        //   slot 3   12   8         overlays NORMAL
        //   slot 4   80  16         overlays TANGENT_T
        //   slot 5   80  16         the same bytes as slot 4: SpriteCard
        //                           writes slot 4 only for $addbasetexture2 and
        //                           slot 5 only for $dualsequence, never both
        //   slot 6   96  16         overlays BONE_WEIGHT, BONE_INDEX
        //   slot 7  112  16         overlays WRINKLE, USER_DATA
        //
        // HL2U: a format that sizes slot 3 as a float4 (only SpriteCard's
        // $splinetype) gets it at slot 4's bytes instead: at NORMAL its last
        // float would land on COLOR. That format has no slot 4 or 5.
        //
        // The rule that makes it safe: no vertex format in the game has a
        // texcoord above slot 1 AND the field it overlays. Models carry
        // normal, bone data and one texcoord; the world carries two texcoords
        // and a normal; particles carry a position, a colour and texcoords;
        // EyeGlint a position and three texcoords. If a format ever breaks the
        // rule the overlap is a silent corruption, so keep this table and the
        // attribute tables in gx2_programcache.cpp in step.
        VTX_OFFSET_TEXCOORD0        = VTX_OFFSET_TEXCOORD,
        VTX_OFFSET_TEXCOORD1        = VTX_OFFSET_TEXCOORD + 16,
        VTX_OFFSET_TEXCOORD2        = VTX_OFFSET_TEXCOORD + 32,
        VTX_OFFSET_TEXCOORD3        = VTX_OFFSET_NORMAL,
        VTX_OFFSET_TEXCOORD4        = VTX_OFFSET_TEXCOORD + 48,
        VTX_OFFSET_TEXCOORD3_FLOAT4 = VTX_OFFSET_TEXCOORD4,
        VTX_OFFSET_TEXCOORD5        = VTX_OFFSET_TEXCOORD + 48,
        VTX_OFFSET_TEXCOORD6        = VTX_OFFSET_TEXCOORD + 64,
        VTX_OFFSET_TEXCOORD7        = VTX_OFFSET_TEXCOORD + 80,
        VTX_SUPPORTED_TEXCOORDS     = 8,

        VTX_OFFSET_TANGENT_S        = VTX_OFFSET_TEXCOORD + 32,           // float4
        VTX_OFFSET_TANGENT_T        = VTX_OFFSET_TANGENT_S + 16,          // float4
        VTX_OFFSET_BONE_WEIGHT      = VTX_OFFSET_TANGENT_T + 16,          // float2
        VTX_OFFSET_BONE_INDEX       = VTX_OFFSET_BONE_WEIGHT + 8,         // ubyte4
        VTX_OFFSET_WRINKLE          = VTX_OFFSET_BONE_INDEX + 4,          // float
        VTX_OFFSET_USER_DATA        = VTX_OFFSET_WRINKLE + 4,             // float4

        // GX2 wants vertex attribute streams 32-byte aligned.
        GX2_VERTEX_STRIDE           = ((VTX_OFFSET_USER_DATA + 16) + 31) & ~31,
    };

    //------------------------------------------------------------------------
    // Simple vertex buffer wrapper.
    //------------------------------------------------------------------------
    class CGX2VertexBuffer
    {
    public:
        CGX2VertexBuffer(uint32_t nVertexCount, VertexFormat_t format);
        ~CGX2VertexBuffer();

        uint32_t VertexCount() const { return m_nVertexCount; }
        VertexFormat_t Format() const { return m_Format; }
        void* GetBuffer() { return m_pData; }
        bool IsValid() const { return m_pData != NULL; }

    private:
        uint32_t m_nVertexCount;
        VertexFormat_t m_Format;
        void* m_pData;
    };

    //------------------------------------------------------------------------
    // Simple index buffer wrapper.
    //------------------------------------------------------------------------
    class CGX2IndexBuffer
    {
    public:
        explicit CGX2IndexBuffer(uint32_t nIndexCount);
        ~CGX2IndexBuffer();

        uint32_t IndexCount() const { return m_nIndexCount; }
        void* GetBuffer() { return m_pData; }
        bool IsValid() const { return m_pData != NULL; }

    private:
        uint32_t m_nIndexCount;
        void* m_pData;
    };

    //------------------------------------------------------------------------
    // Minimal IMesh implementation for GX2.
    //------------------------------------------------------------------------
    class CGX2Mesh : public IMesh
    {
    public:
        CGX2Mesh(bool bIsDynamic, uint32_t nVertexCount = 4096, uint32_t nIndexCount = 16384);
        virtual ~CGX2Mesh();

        // --- IVertexBuffer ---
        virtual int VertexCount() const override;
        virtual VertexFormat_t GetVertexFormat() const override
        {
            // With a vertex override the vertices ARE the static mesh's, so
            // the format is too (CMeshMgr::GetDynamicMesh).
            return m_pVertexOverride ? m_pVertexOverride->GetVertexFormat() : m_Format;
        }
        virtual bool IsDynamic() const override { return m_bIsDynamic; }
        virtual void BeginCastBuffer(VertexFormat_t format) override { m_Format = format; }
        virtual void EndCastBuffer() override {}
        virtual int GetRoomRemaining() const override;
        virtual bool Lock(int nVertexCount, bool bAppend, VertexDesc_t& desc) override;
        virtual void Unlock(int nVertexCount, VertexDesc_t& desc) override;
        virtual void Spew(int nVertexCount, const VertexDesc_t& desc) override {}
        virtual void ValidateData(int nVertexCount, const VertexDesc_t& desc) override {}

        // --- IIndexBuffer ---
        virtual int IndexCount() const override;
        virtual MaterialIndexFormat_t IndexFormat() const override { return MATERIAL_INDEX_FORMAT_16BIT; }
        virtual void BeginCastBuffer(MaterialIndexFormat_t format) override {}
        virtual bool Lock(int nMaxIndexCount, bool bAppend, IndexDesc_t& desc) override;
        virtual void Unlock(int nWrittenIndexCount, IndexDesc_t& desc) override;
        virtual void ModifyBegin(bool bReadOnly, int nFirstIndex, int nIndexCount, IndexDesc_t& desc) override;
        virtual void ModifyEnd(IndexDesc_t& desc) override;
        virtual void Spew(int nIndexCount, const IndexDesc_t& desc) override {}
        virtual void ValidateData(int nIndexCount, const IndexDesc_t& desc) override {}

        // --- IMesh ---
        virtual void SetPrimitiveType(MaterialPrimitiveType_t type) override { m_PrimitiveType = type; }
        virtual void Draw(int nFirstIndex = -1, int nIndexCount = 0) override;
        virtual void Draw(CPrimList* pLists, int nLists) override;
        virtual void SetColorMesh(IMesh* pColorMesh, int nVertexOffset) override {}
        virtual void CopyToMeshBuilder(int iStartVert, int nVerts, int iStartIndex, int nIndices, int indexOffset, CMeshBuilder& builder) override {}
        virtual void Spew(int nVertexCount, int nIndexCount, const MeshDesc_t& desc) override {}
        virtual void ValidateData(int nVertexCount, int nIndexCount, const MeshDesc_t& desc) override {}
        virtual void LockMesh(int nVertexCount, int nIndexCount, MeshDesc_t& desc) override;
        virtual void ModifyBegin(int nFirstVertex, int nVertexCount, int nFirstIndex, int nIndexCount, MeshDesc_t& desc) override;
        virtual void ModifyEnd(MeshDesc_t& desc) override;
        virtual void UnlockMesh(int nVertexCount, int nIndexCount, MeshDesc_t& desc) override;
        virtual void ModifyBeginEx(bool bReadOnly, int nFirstVertex, int nVertexCount, int nFirstIndex, int nIndexCount, MeshDesc_t& desc) override;
        virtual void SetFlexMesh(IMesh* pMesh, int nVertexOffset) override {}
        virtual void DisableFlexMesh() override {}
        virtual void MarkAsDrawn() override {}
        virtual unsigned ComputeMemoryUsed() override;

        // --- Backend-internal ---

        // Submits the geometry recorded by the most recent Draw() with
        // whatever state is currently bound. Called once per material pass
        // from IShaderAPI::RenderPass, never directly - a multipass material
        // needs this run once per pass, with different state each time.
        void RenderPass();

        // Rotates to the next per-frame slice and resets the bump allocator.
        // Dynamic meshes only; a no-op on a static one. Called once per frame
        // from IShaderAPI::BeginFrame.
        void BeginFrame();

        void* VertexData() const;
        void* IndexData() const;

        //--------------------------------------------------------------------
        // CMeshMgr::GetDynamicMesh's overrides (shaderapidx9/meshdx8.cpp:
        // CDynamicMeshDX8::OverrideVertexBuffer / OverrideIndexBuffer).
        //
        // A dynamic mesh may borrow a static mesh's vertices, its indices, or
        // both, for the draws made until the next GetDynamicMesh. The world
        // is drawn this way - gl_rsurf builds dynamic INDICES over the static
        // vertex buffer of each sort group - so with a vertex override the
        // vertex half of a lock hands out nothing, the indices the caller
        // writes address the static mesh's vertices from 0, and the draw
        // binds the static mesh's buffer. Set by IShaderAPI::GetDynamicMesh[Ex]
        // on every call; NULL means "my own".
        //--------------------------------------------------------------------
        void SetOverrides(CGX2Mesh* pVertexOverride, CGX2Mesh* pIndexOverride)
        {
            m_pVertexOverride = (pVertexOverride != this) ? pVertexOverride : NULL;
            m_pIndexOverride = (pIndexOverride != this) ? pIndexOverride : NULL;
        }

        // HL2U: CBaseMeshDX8::SetVertexFormat - the format CMeshMgr::
        // GetDynamicMesh[Ex] gives the dynamic mesh for each request (the
        // bound material's, or the caller's).
        void SetVertexFormat(VertexFormat_t format) { m_Format = format; }

        // The superset vertex layout at pBase, or the zero-stride scratch
        // layout when pBase is NULL. What a lock hands CMeshBuilder, and what
        // IShaderAPI::ComputeVertexDescription describes.
        //
        // HL2U: a texcoord slot that vertexFormat does not carry gets size 0
        // and the discard target, as Valve's ComputeVertexDesc does
        // (shaderapidx9/meshbase.h): callers read the size to learn the
        // format - the particle renderer picks SpriteCard's dual-sequence
        // vertex by TextureCoordinateSize( 5 ). vertexFormat 0 (unknown)
        // keeps every slot.
        static void DescribeVertices(unsigned char* pBase, VertexDesc_t& desc,
                                     VertexFormat_t vertexFormat = 0);

        // Dynamic meshes: overflow pages allocated since start-up, across
        // all slices, vertex and index. For the frame report.
        int OverflowPageCount() const { return m_nOverflowPages; }

    private:
        // Fills every pointer and stride in desc. Points at real buffer memory
        // when the request fits, and at the shared scratch vertex when it does
        // not, so an oversized lock degrades to discarded writes instead of
        // heap corruption.
        void BuildVertexDesc(VertexDesc_t& desc, bool bValid);
        void BuildIndexDesc(IndexDesc_t& desc, bool bValid);

        bool m_bIsDynamic;
        VertexFormat_t m_Format;
        MaterialPrimitiveType_t m_PrimitiveType;
        CGX2VertexBuffer* m_pVertexBuffer;
        CGX2IndexBuffer* m_pIndexBuffer;

        // Highwater marks from the most recent successful lock.
        int m_nLockedVertexCount;
        int m_nLockedIndexCount;
        int m_nModifyVertexCount;
        int m_nModifyIndexCount;

        // What Unlock actually committed, and what the pending Draw() asked
        // for. Kept apart from the lock counts because a pass renders after
        // the lock is long finished.
        int m_nWrittenVertexCount;
        int m_nWrittenIndexCount;
        int m_nDrawFirstIndex;
        int m_nDrawIndexCount;

        //--------------------------------------------------------------------
        // Dynamic allocation.
        //
        // One shared buffer per dynamic mesh is not enough once more than one
        // draw happens per frame: the GPU reads vertices out of RAM
        // asynchronously, so the next CMeshBuilder would overwrite geometry a
        // submitted-but-not-yet-executed draw still needs. VGUI issues dozens
        // of small draws a frame, so this is the normal case, not a corner.
        //
        // So a dynamic mesh owns SLICES frames' worth of buffer, bump
        // allocates within the current slice, and rotates slices each frame.
        // A region is therefore not reused until SLICES frames later, by which
        // time the GPU is long past it. Static meshes are written once and
        // always sit at offset 0.
        //
        // A slice is a CHAIN OF PAGES, not one buffer. D3D's dynamic buffers
        // answer "the buffer is full" with a DISCARD lock: the driver hands
        // out fresh memory and the old contents live on until the GPU is done
        // with them. The GX2 equivalent is to move on to another page of the
        // same slice - allocated the first time a frame needs it and kept, so
        // a steady state allocates nothing - which is why a lock is never
        // refused for lack of room any more: it used to be, and the geometry
        // was dropped (the engine's world path locks a full page of indices
        // per batch, so every batch after the first went missing). A lock
        // larger than a page gets a page of its own size.
        //--------------------------------------------------------------------
        static const int DYNAMIC_FRAME_SLICES = 3;
        static const int MAX_DYNAMIC_PAGES = 64;

        // An index page holds this many maximum-size locks. The engine's
        // world path locks GetMaxIndicesToRender() indices for every batch
        // and commits the few thousand it wrote; with a page no bigger than
        // one such lock, every batch after the first would open a new page.
        static const uint32_t INDEX_PAGE_LOCKS = 4;

        struct DynamicPage_t
        {
            void* m_pData;
            uint32_t m_nCapacity;      // vertices or indices
            // HL2U (perf): hl2u_dynmesh_fill_once (vertex pages; gx2_mesh.cpp
            // Lock). In the current slice cycle, vertices [m_nHL2UDirtyEnd,
            // m_nHL2UWhiteEnd) still hold the opaque-white colour a lock
            // filled in and no caller has written since.
            uint32_t m_nHL2UWhiteEnd;
            uint32_t m_nHL2UDirtyEnd;
        };

        struct DynamicChain_t
        {
            DynamicPage_t m_Pages[MAX_DYNAMIC_PAGES];
            int m_nPages;
        };

        // Finds room for nCount elements in the current slice's chain,
        // moving to (or allocating) the next page when the current one cannot
        // hold them. Returns NULL only when memory or the page table runs out.
        void* AcquireDynamic(DynamicChain_t& chain, int& nPage, uint32_t& nBump,
                             uint32_t nCount, uint32_t nPageCapacity,
                             uint32_t nElementBytes, uint32_t nAlignment,
                             const char* pszWhat);

        DynamicChain_t* m_pVertexChains;     // [DYNAMIC_FRAME_SLICES], dynamic only
        DynamicChain_t* m_pIndexChains;
        int m_nVertexPage;                   // page of the current slice in use
        int m_nIndexPage;
        int m_nOverflowPages;

        CGX2Mesh* m_pVertexOverride;
        CGX2Mesh* m_pIndexOverride;

        // Page capacity, which is what a caller may lock at once without
        // getting a page of its own. (For a static mesh: its size.)
        uint32_t m_nFrameVertexCapacity;
        uint32_t m_nFrameIndexCapacity;

    public:
        // What a single batch may hold, and what is left in the slice the
        // current frame is filling. The world renderer sizes its batches from
        // these before it starts building: it asks how much fits, fills that
        // much, draws, and repeats. A zero answer does not degrade the picture,
        // it stops the loop making progress.
        uint32_t FrameVertexCapacity() const { return m_nFrameVertexCapacity; }
        uint32_t FrameIndexCapacity() const { return m_nFrameIndexCapacity; }

        // What is left in the page being filled - "until flush" in D3D's
        // terms. Zero means the next lock starts a fresh page.
        uint32_t RemainingVertices() const
        {
            uint32_t nPageCap = m_nFrameVertexCapacity;
            if (m_bIsDynamic && m_pVertexChains &&
                m_nVertexPage < m_pVertexChains[m_nFrameSlice].m_nPages)
            {
                nPageCap = m_pVertexChains[m_nFrameSlice].m_Pages[m_nVertexPage].m_nCapacity;
            }
            const uint32_t nLeft = (m_nVertexBump < nPageCap) ? (nPageCap - m_nVertexBump) : 0u;
            return nLeft < m_nFrameVertexCapacity ? nLeft : m_nFrameVertexCapacity;
        }

        uint32_t RemainingIndices() const
        {
            uint32_t nPage = m_nFrameIndexCapacity * INDEX_PAGE_LOCKS;
            if (m_bIsDynamic && m_pIndexChains &&
                m_nIndexPage < m_pIndexChains[m_nFrameSlice].m_nPages)
            {
                nPage = m_pIndexChains[m_nFrameSlice].m_Pages[m_nIndexPage].m_nCapacity;
            }
            const uint32_t nLeft = (m_nIndexBump < nPage) ? (nPage - m_nIndexBump) : 0u;
            return nLeft < m_nFrameIndexCapacity ? nLeft : m_nFrameIndexCapacity;
        }

    private:

        int m_nFrameSlice;
        uint32_t m_nVertexBump;      // vertices consumed in the current page
        uint32_t m_nIndexBump;       // indices consumed in the current page

        // Where the lock in progress (or the last one) starts.
        unsigned char* m_pLockVertices;
        uint16_t* m_pLockIndices;

        // The geometry a pending Draw() refers to. Latched at Draw() time
        // because the next lock moves the bump on, and because an override
        // only lasts until the next GetDynamicMesh.
        unsigned char* m_pDrawVertices;
        uint16_t* m_pDrawIndices;
        uint32_t m_nDrawVertexCount;

        //--------------------------------------------------------------------
        // HL2U: CPU/GPU pipelining (gx2_frame.h, docs/RENDERER.md). The frame
        // serial each buffer was last drawn in, so a CPU write can wait for a
        // frame still on the GPU (hl2u_gpu_pipeline 1 only).
        //--------------------------------------------------------------------
        uint32_t m_nVertexUseSerial;     // static buffers
        uint32_t m_nIndexUseSerial;
        uint32_t m_SliceUseSerial[DYNAMIC_FRAME_SLICES];   // dynamic slices: last lock
        CGX2Mesh* m_pDrawVertexOwner;    // whose buffers the pending Draw() reads
        CGX2Mesh* m_pDrawIndexOwner;

        // HL2U (perf): Draw(CPrimList*) as meshdx8's CMeshDX8::DrawInternal
        // does it - one material draw (shader C++, state commit) whose passes
        // each issue every list, instead of one material draw per list.
        // NULL/0 for a plain Draw(first, count). hl2u_mesh_primlist_batch 0
        // restores the per-list draws.
        const CPrimList* m_pDrawPrimLists;
        int m_nDrawPrimLists;

        // Latches the buffers a draw reads (shared by both Draw overloads).
        // False when there is nothing to draw.
        bool LatchDraw(int nFirstIndex, int nIndexCount);
        void SubmitIndexed(int nFirstIndex, int nIndexCount);
    };

}  // namespace gx2
