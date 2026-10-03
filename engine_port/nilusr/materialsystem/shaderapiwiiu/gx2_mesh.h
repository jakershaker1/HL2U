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
        // HL2U: 2 texcoord slots, not VERTEX_MAX_TEXTURE_COORDINATES (8).
        //
        // The superset used to carry all eight, which at 8 bytes each was 64
        // bytes - 40% of a 160-byte vertex - to serve two that are ever
        // written: 0 (base texture) and 1 (lightmap). Narrowing takes the
        // stride to 128 and cuts every vertex buffer in the port by 20%, both
        // the static model meshes and the per-frame dynamic pool, and cuts the
        // upload bandwidth by the same fraction.
        //
        // Nothing compiled here writes past slot 1. Things in the vendored
        // tree DO - engine/disp.cpp, studiorender, the matsys asset browsers -
        // and none of those are built. engine/disp.cpp is the one to watch:
        // displacements are still to come, and they write texcoord 2.
        //
        // Which is why BuildVertexDesc points the unsupported slots at a
        // discard scratch and says so once, rather than letting a future
        // writer run off the end of a texcoord and into TANGENT_S. Raise this
        // number when something needs the slot; the log will say when.
        //
        // HL2U (R15-S): three slots now, for EyeGlint. studiorender's glint
        // build (r_studioflex.cpp RenderGlintTexture) writes TexCoord2f(0),
        // TexCoord2fv(1) and TexCoord3fv(2) - the third is the glint colour, a
        // float3 - and EyeGlint's vertex shader reads all three. Slot 2 is
        // therefore 12 bytes wide, which an 8-byte slot cannot hold, so the
        // block is padded by one more slot's worth (8 bytes) before TANGENT_S.
        // That keeps every later field exactly as 8- and 16-byte aligned as it
        // was (BONE_WEIGHT at 96, USER_DATA at 112) and the stride at 128: the
        // pad takes up what the stride rounding was already wasting.
        VTX_SUPPORTED_TEXCOORDS     = 3,

        VTX_OFFSET_TANGENT_S        = VTX_OFFSET_TEXCOORD + (VTX_SUPPORTED_TEXCOORDS * 8) + 8, // float4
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
        virtual VertexFormat_t GetVertexFormat() const override { return m_Format; }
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
        virtual void ModifyEnd(IndexDesc_t& desc) override {}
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
        virtual void ModifyEnd(MeshDesc_t& desc) override {}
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
        //--------------------------------------------------------------------
        static const int DYNAMIC_FRAME_SLICES = 3;

        // Per-slice capacity, which is what a caller may lock at once.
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

        uint32_t RemainingVertices() const
        {
            return (m_nVertexBump < m_nFrameVertexCapacity)
                       ? (m_nFrameVertexCapacity - m_nVertexBump) : 0u;
        }

        uint32_t RemainingIndices() const
        {
            return (m_nIndexBump < m_nFrameIndexCapacity)
                       ? (m_nFrameIndexCapacity - m_nIndexBump) : 0u;
        }

    private:

        int m_nFrameSlice;
        uint32_t m_nVertexBump;      // vertices consumed in the current slice
        uint32_t m_nIndexBump;       // indices consumed in the current slice

        // Where the lock in progress starts, absolute within the whole buffer.
        uint32_t m_nLockVertexBase;
        uint32_t m_nLockIndexBase;

        // Where the geometry a pending Draw() refers to starts. Latched at
        // Draw() time because the next lock moves the bump on.
        uint32_t m_nDrawVertexBase;
        uint32_t m_nDrawIndexBase;
    };

}  // namespace gx2
