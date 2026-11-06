//=============================================================================
// mdl_load.h - studiomodel loading for static props.
//
// A Source model is three files, and all three are needed to draw anything:
//
//   .mdl        studiohdr_t: the material list, and the bodypart -> model ->
//               mesh tree that says which material each mesh uses.
//   .vvd        the actual vertices - position, normal, texcoord, bone
//               weights - in one flat array per LOD.
//   .dx90.vtx   the optimised index data: strip groups referencing VVD
//               vertices, which is the only thing that says how to build
//               triangles.
//
// None of the three is sufficient alone. The MDL knows materials but has no
// vertices; the VVD has vertices but no indices; the VTX has indices but
// addresses vertices through a per-mesh indirection that only makes sense
// alongside the other two.
//
// All three are little-endian on every platform Valve shipped. That is handled
// once, up front, by StudioByteSwap rather than field by field on read - which
// is what lets Valve's own studio.cpp / bone_setup.cpp read the same headers
// afterwards. The .mdl and .vvd come through the engine's model cache
// (g_pMDLCache), which does that swap on read; the .vtx is read and swapped by
// the loader itself. docs/WORLD.md sections 9.10.8 and 9.19.
//
// See docs/WORLD.md section 8.5.
//=============================================================================

#ifndef HL2U_WORLD_MDL_LOAD_H
#define HL2U_WORLD_MDL_LOAD_H

#include "mathlib/mathlib.h"
#include "mathlib/vector.h"
#include "tier1/utlstring.h"
#include "tier1/utlvector.h"
#include "datacache/imdlcache.h"

class IFileSystem;
class IMaterial;
class IMesh;
class IMatRenderContext;

namespace world
{

//-----------------------------------------------------------------------------
// One drawable batch: a run of indices sharing a material.
//-----------------------------------------------------------------------------
struct ModelMesh_t
{
    int         m_nMaterial;        // index into CStudioModel::m_Materials
    int         m_nFirstIndex;      // into m_Indices
    int         m_nIndexCount;

    // The mesh's own run of vertices inside m_Vertices. Indices are stored
    // RELATIVE to m_nFirstVertex, so a draw uploads only this range rather
    // than the whole model - a model is several meshes and uploading all of it
    // per mesh multiplies the vertex cost by the mesh count for no reason.
    int         m_nFirstVertex;
    int         m_nVertexCount;

    // The bones this batch uses, as a run inside CStudioModel::m_BoneTable.
    // Zero for a rigid batch, which is every static prop.
    //
    // A batch is one VTX strip for a skinned model, because the bone table is
    // a per-strip thing: studiomdl guarantees at most 53 bones per strip,
    // which is exactly what the constant file holds. Vertices carry a SLOT
    // into this table, not a real bone index.
    int         m_nFirstBone;
    int         m_nBoneCount;

    // The most bones any one vertex in this batch blends, 1..3. This picks the
    // shader combo: 1 is the rigid skinned path (one matrix per vertex), 2 and
    // 3 are the weighted one. A batch whose vertices are all single-bone is
    // still drawn rigid even on a model that deforms elsewhere.
    int         m_nMaxBoneWeights;
};

//-----------------------------------------------------------------------------
// One bone of the skeleton, as the MDL stores it.
//
// A bone is two separate things and conflating them is the classic way to get
// skinning subtly wrong:
//
//   m_vPos / m_Quat is the bone's transform RELATIVE TO ITS PARENT. Walking
//   the hierarchy with these builds the bind pose in model space.
//
//   m_PoseToBone is the INVERSE of that model-space bind transform. A vertex
//   is authored in model space, so it has to be carried back into the bone's
//   own space before the bone's animated transform can carry it out again.
//
// Which gives the identity this loader checks at load time:
//
//     boneToWorld(bind) * poseToBone == identity
//
// It holds only if the quaternion convention, the multiplication order and the
// hierarchy walk are all right, so one number in the log covers all three.
//-----------------------------------------------------------------------------
struct ModelBone_t
{
    CUtlString  m_Name;         // "ValveBiped.Bip01_Head1"
    int         m_nParent;      // -1 for a root
    Vector      m_vPos;         // relative to parent
    Quaternion  m_Quat;         // relative to parent
    matrix3x4_t m_PoseToBone;   // inverse of the model-space bind transform
    matrix3x4_t m_BindToModel;  // the model-space bind transform, computed

    // Where the bone actually is once a pose has been applied. Equal to
    // m_BindToModel until ApplyIdlePose replaces it, so the skinned draw is
    // correct - and identical to the rigid draw - before any animation exists.
    matrix3x4_t m_PosedToModel;

    // Only used while decoding animation. An RLE-compressed channel stores
    // scaled integers, and the scale is a property of the BONE, not of the
    // animation - so decoding needs the bone list of the model the animation
    // came from, which is not necessarily this one.
    Vector      m_vRot;         // Euler, added to a non-delta rotation channel
    Vector      m_vPosScale;
    Vector      m_vRotScale;
};

//-----------------------------------------------------------------------------
// A vertex, flattened to what the GX2 backend's superset layout wants.
//
// Only the DOMINANT bone is kept, not all three weights. The GX2 skinned
// shader is rigid - one bone per vertex - so a second and third weight would
// be uploaded and ignored. That is a real quality loss at joints, where a
// vertex genuinely belongs to two bones and will now snap to one of them; it
// is recorded rather than hidden, and is what the weighted shader combo is
// for once it earns its place. See docs/WORLD.md section 9.10.
//-----------------------------------------------------------------------------
struct ModelVertex_t
{
    Vector        m_vPos;
    Vector        m_vNormal;
    Vector2D      m_vTexCoord;
    // Up to three bones, ordered by descending weight.
    //
    // For a rigid model only slot 0 is meaningful. For a skinned one these are
    // SLOTS into the owning batch's bone table, which is what the shader
    // indexes the constant file with; they hold real bone indices only between
    // the VVD read and the VTX walk that rewrites them.
    unsigned char m_nBone[3];

    // w0 and w1. The third is not stored: w0 + w1 + w2 == 1 by definition, so
    // the shader derives it (vertexlitweighted.vsh) and the vertex spends no
    // bandwidth on it. A one-bone vertex has w0 == 1.
    float         m_flWeight[2];

    // How many of the three are real, 1..3. Kept per vertex so a mesh can
    // report the largest its vertices need, which is what picks the shader
    // combo - a mesh of entirely rigid vertices should not pay for the
    // weighted one.
    unsigned char m_nBoneCount;
};

//-----------------------------------------------------------------------------
// One loaded model, at LOD 0.
//-----------------------------------------------------------------------------
class CStudioModel
{
public:
    CUtlString                  m_Name;

    // This model in the engine's model cache. One reference, taken by
    // LoadModel's FindMDL and dropped by UnloadModels; the resident
    // studiohdr_t the pose code reads is g_pMDLCache->GetStudioHdr( m_hMDL ).
    MDLHandle_t                 m_hMDL = MDLHANDLE_INVALID;
    CUtlVector< ModelVertex_t > m_Vertices;
    CUtlVector< unsigned short >m_Indices;
    CUtlVector< ModelMesh_t >   m_Meshes;
    // The skeleton. A single bone means a rigid model - every static prop -
    // and there is nothing to skin, so the model matrix is used instead.
    CUtlVector< ModelBone_t >   m_Bones;

    // Every batch's bone table, end to end. ModelMesh_t names its own run.
    CUtlVector< unsigned char > m_BoneTable;

    // Largest deviation from identity found by the bind-pose check at load.
    // Anything meaningfully above zero means the bone math is wrong and every
    // skinned vertex would be placed by it.
    float                       m_flBindError = 0.0f;

    // One entry per texture: the name the winning search directory produced,
    // or the first candidate if none won. For logging and diagnosis.
    // $includemodel: where this model's animations actually live.
    //
    // A Half-Life 2 character MDL carries one local animation and it is
    // "@ragdoll". Everything it can actually do - every idle, gesture and
    // posture - is in separate models named here, and those in turn keep the
    // frame data in an external .ani file. Captured at load because the MDL
    // buffer is gone by the time posing happens.
    CUtlVector< CUtlString >    m_IncludeModels;

    // Which sequence ApplyIdlePose settled on, for the log. Empty if none.
    CUtlString                  m_PoseName;

    CUtlVector< CUtlString >    m_MaterialNames;

    // What the MDL actually stores, kept apart because the material name is
    // not in the file - it is the cross product of these two.
    //
    // A model carries bare texture names ("fmouth") and a SEPARATE list of
    // directories to look in, and the engine tries each directory in turn.
    // Taking only the first is why every female citizen lost her face: the
    // MDL's first directory is models/humans/female/group01/, which holds the
    // face maps, and the eyes, mouth and glint live one level up in
    // models/humans/female/. See docs/WORLD.md section 9.9.
    CUtlVector< CUtlString >    m_TextureNames;
    CUtlVector< CUtlString >    m_TextureDirs;

    CUtlVector< IMaterial * >   m_Materials;

    // The bind pose's bounds, straight from the VVD. These describe the
    // geometry as authored and are what the load-time checks measure against.
    Vector                      m_vMins;
    Vector                      m_vMaxs;

    // The bounds to CULL against.
    //
    // The same as the bind bounds for anything rigid, and wider for anything
    // that animates: an idle moves a character outside the box its vertices
    // were authored in - the posed-bounds check measures 24% on a citizen and
    // more on some props - and culling a moving model against a still model's
    // box pops it out at the edge of the screen while part of it is still
    // visible. studiomdl records per-sequence bounds for exactly this, and
    // ApplyIdlePose copies them here once the sequence is chosen.
    Vector                      m_vCullMins;
    Vector                      m_vCullMaxs;

    bool                        m_bValid = false;

    // The model's geometry, uploaded once and kept on the GPU.
    //
    // A prop's vertices are identical every frame and identical across every
    // instance of it, so pushing them through the per-frame dynamic buffer is
    // pure waste: it burns the frame vertex budget, costs an upload and a
    // cache flush per instance, and is the reason a real level exhausted a
    // 65536-vertex pool (docs/WORLD.md section 7.3, 8.9).
    //
    // NULL when the model could not be uploaded - a model with more than
    // 65535 vertices cannot be indexed with the 16-bit indices this path uses,
    // and falls back to the dynamic mesh rather than being drawn wrong.
    IMesh                      *m_pStaticMesh = NULL;
};

//-----------------------------------------------------------------------------
// Load a model by its MDL path ("models/props_c17/Awning002a.mdl").
//
// Returns NULL if any of the three files is missing or fails a structural
// check. Models are cached by name; loading the same one twice returns the
// same object, which matters because a map places the same prop hundreds of
// times.
//-----------------------------------------------------------------------------
const CStudioModel *LoadModel( IFileSystem *pFileSystem, const char *pszPath );

//-----------------------------------------------------------------------------
// Resolve every loaded model's materials. Needs a live material system, so it
// is separate from loading for the same reason ResolveMaterials is.
//-----------------------------------------------------------------------------
void ResolveModelMaterials();

//-----------------------------------------------------------------------------
// Upload every loaded model's geometry to a static mesh, once.
//
// Needs a live render context. Models too large for 16-bit indices are left
// without one and keep using the dynamic path; the count of each is logged.
//-----------------------------------------------------------------------------
void BuildStaticMeshes( IMatRenderContext *pRenderContext );

// Diagnostic: give every vertex bone slot 0 at full weight, so the skinned
// shader blends three copies of one matrix. `flatskin` in hl2u_map.txt.
void SetFlatSkin( bool bBones, bool bWeights );

//-----------------------------------------------------------------------------
// Diagnostic: give every vertex the SAME bone slot, chosen here rather than
// pinned at 0 the way `flatbones` does.
//
// This is the test `flatbones` cannot do. With `nopose` every one of the 53
// slots holds the identical instance matrix, so a correct read of ANY slot has
// to produce the rigid picture. Forcing slot k and looking therefore asks one
// question with a yes/no answer - "does a read of slot k work?" - for each k in
// turn, which is what separates "no slot but 0 works" from "slots above some
// number do not".
//
// Negative disables. See docs/WORLD.md section 9.17.
//-----------------------------------------------------------------------------
void SetForceSlot( int nSlot );
int  ForcedSlot();

// Per-batch skin census at load: how many slots each strip declares, how many
// weights its worst vertex needs, and the range of slots its vertices index.
// Loud, so it rides on `dumpskin` rather than printing by default.
void SetSkinCensus( bool bVerbose );

//-----------------------------------------------------------------------------
// How many tristrips were assembled and how many triangles were rejected as
// out of range, across every model loaded so far.
//
// Both were silent corruption before: a tristrip read as a triangle list, and
// a partially-dropped triangle shifting every one after it. Neither made a
// model disappear, so neither was visible except as geometry that looked
// wrong. Non-zero rejects mean a model is still being read incorrectly.
//-----------------------------------------------------------------------------
void ReportModelGeometry();

//-----------------------------------------------------------------------------
// Free every cached model.
//-----------------------------------------------------------------------------
void UnloadModels();

int                 ModelCacheCount();
const CStudioModel *CachedModel( int nIndex );

//-----------------------------------------------------------------------------
// The same, writable. Only the pose baker needs this - it replaces the bone
// transforms of an already-loaded model - and it is named so that using it
// anywhere else looks like what it is.
//-----------------------------------------------------------------------------
CStudioModel       *MutableCachedModel( int nIndex );

} // namespace world

#endif // HL2U_WORLD_MDL_LOAD_H
