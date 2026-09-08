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
// All three are little-endian on every platform Valve shipped, so this is
// docs/WORLD.md section 2's problem again at a larger scale.
//
// See docs/WORLD.md section 8.5.
//=============================================================================

#ifndef HL2U_WORLD_MDL_LOAD_H
#define HL2U_WORLD_MDL_LOAD_H

#include "mathlib/vector.h"
#include "tier1/utlstring.h"
#include "tier1/utlvector.h"

class IFileSystem;
class IMaterial;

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
};

//-----------------------------------------------------------------------------
// A vertex, flattened to what the GX2 backend's superset layout wants. Bone
// weights are dropped: static props are rigid, and carrying four weights per
// vertex for geometry that never animates is wasted upload bandwidth.
//-----------------------------------------------------------------------------
struct ModelVertex_t
{
    Vector      m_vPos;
    Vector      m_vNormal;
    Vector2D    m_vTexCoord;
};

//-----------------------------------------------------------------------------
// One loaded model, at LOD 0.
//-----------------------------------------------------------------------------
class CStudioModel
{
public:
    CUtlString                  m_Name;
    CUtlVector< ModelVertex_t > m_Vertices;
    CUtlVector< unsigned short >m_Indices;
    CUtlVector< ModelMesh_t >   m_Meshes;
    CUtlVector< CUtlString >    m_MaterialNames;
    CUtlVector< IMaterial * >   m_Materials;

    Vector                      m_vMins;
    Vector                      m_vMaxs;
    bool                        m_bValid = false;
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
// Free every cached model.
//-----------------------------------------------------------------------------
void UnloadModels();

int                 ModelCacheCount();
const CStudioModel *CachedModel( int nIndex );

} // namespace world

#endif // HL2U_WORLD_MDL_LOAD_H
