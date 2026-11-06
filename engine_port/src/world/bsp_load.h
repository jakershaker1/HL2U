//=============================================================================
// bsp_load.h - BSP file -> worldbrushdata_t.
//
// This builds *Valve's* in-memory world structure, not a port-owned one. That
// is the whole design decision of docs/WORLD.md section 1: every MSurf_*
// accessor, every SURFDRAW_* flag and every piece of surface math in
// gl_rsurf.cpp / matsys_interface.cpp / gl_matsysiface.cpp operates on
// worldbrushdata_t, so producing one keeps the eventual handoff to the real
// engine a link-time question rather than a rewrite.
//
// It is deliberately not modelloader.cpp. That file reaches host_state, cl,
// g_ClientDLL, EngineVGui(), g_pQueuedLoader, g_pMDLCache and OverlayMgr() and
// takes its lumps through CMapLoadHelper, which needs the engine's filesystem
// and Host_Error. This reads the same lumps in the same order and produces the
// same structures, following modelloader.cpp function by function - the order
// is load-bearing and the comments here say where.
//
// Two things modelloader.cpp gets from the collision BSP rather than the file
// (Mod_LoadPlanes and Mod_LoadTexdata are one-liners that alias
// GetCollisionBSPData()) are loaded here directly, following
// CollisionBSPData_LoadPlanes and CollisionBSPData_LoadTextures instead.
//
// See docs/WORLD.md section 3.
//=============================================================================

#ifndef HL2U_WORLD_BSP_LOAD_H
#define HL2U_WORLD_BSP_LOAD_H

#include "mathlib/vector.h"
#include "tier1/utlstring.h"

// For dworldlight_t, which WorldLight() hands back as the lump stores it.
#include "bspfile.h"
#include "tier1/utlvector.h"

class IFileSystem;
struct worldbrushdata_t;

// From public/bspfile.h. Forward-declared rather than including it: this
// header is included by main.cpp and the render path, and bspfile.h drags
// the whole lump zoo along with it.
class ddispinfo_t;
class CDispVert;

namespace world
{

//-----------------------------------------------------------------------------
// One placed static prop.
//
// Geometry only - a model, a placement, and the leaves it touches. Deliberately
// the port's own struct rather than StaticPropLumpV4_t/V5_t: those differ by
// version and carry fields (fade scale, DX level) that mean nothing here, and
// unlike worldbrushdata_t there is no engine code waiting to consume them.
//-----------------------------------------------------------------------------
struct StaticProp_t
{
    Vector          m_vOrigin;
    QAngle          m_angAngles;
    unsigned short  m_nModelIndex;      // into StaticPropModelName()
    unsigned short  m_nFirstLeaf;
    unsigned short  m_nLeafCount;
    int             m_nSkin;
    unsigned char   m_nFlags;

    // StaticPropLumpV4/V5_t::m_LightingOrigin, meaningful only when m_nFlags
    // has STATIC_PROP_USE_LIGHTING_ORIGIN. Where Valve lights the prop from
    // instead of the model's $illumposition (CStaticProp::Init,
    // engine/staticpropmgr.cpp:558).
    Vector          m_vLightingOrigin;
    float           m_flFadeMinDist;
    float           m_flFadeMaxDist;
};

//-----------------------------------------------------------------------------
// Load maps/<pszMapName>.bsp into a worldbrushdata_t and publish it as
// host_state.worldbrush, which is where every MSurf_* accessor looks by
// default.
//
// Mounts the map's own pak lump at the head of the GAME search path first, the
// way sv_main.cpp:2581 does, so map-specific content resolves.
//
// Returns false and leaves nothing loaded if the file is missing, is not a
// readable BSP, or fails one of the structural checks. Loading a second map
// unloads the first.
//-----------------------------------------------------------------------------
bool LoadBsp( IFileSystem *pFileSystem, const char *pszMapName );

//-----------------------------------------------------------------------------
// Resolve every texinfo's material and report what happened.
//
// Split out from LoadBsp on purpose. Loading needs only the filesystem, so it
// runs before the material system comes up and a fault in it is unambiguously
// a BSP fault. This needs a live material system and is where content problems
// surface instead.
//
// Follows GL_LoadMaterial (gl_draw.cpp:65): FindMaterial *and*
// IncrementReferenceCount. The increment is not optional - FindMaterial hands
// back a material at refcount zero and CMatRenderContext::Bind silently
// substitutes the error material for anything at zero, so skipping it looks
// exactly like a broken shader.
//
// Returns false only if there is no loaded world or no material system;
// unresolved individual materials are reported, not fatal.
//-----------------------------------------------------------------------------
bool ResolveMaterials();

//-----------------------------------------------------------------------------
// Register every surface's lightmap with the material system.
//
// Mirrors MaterialSystem_RegisterLightmapSurfaces (gl_matsysiface.cpp:304).
// Sorts the whole world first - that order is part of the packing algorithm,
// not tidiness, because AllocateLightmap hands back sort ids in call order and
// surfaces sharing a material must land in a contiguous run of them or the
// world cannot be batched by material at all.
//
// Fills materialSortInfoArray, which is the sort-id -> lightmap-page mapping
// every later phase reads.
//
// Requires ResolveMaterials to have run: the sort is by material enumeration
// id, and whether a surface needs bumped lightmaps is a property of its
// material.
//-----------------------------------------------------------------------------
bool AllocateLightmaps();

//-----------------------------------------------------------------------------
// Convert each lit surface's samples into its lightmap page rectangle.
//
// bFullbright writes flat white instead of reading the samples, which is the
// two-step docs/WORLD.md section 5.4 asks for: "the level is there but unlit"
// is a far better place to debug from than "the level is not there".
//
// Requires AllocateLightmaps.
//-----------------------------------------------------------------------------
bool UploadLightmaps( bool bFullbright );

//-----------------------------------------------------------------------------
// Free everything and clear host_state.worldbrush.
//-----------------------------------------------------------------------------
void UnloadBsp();

//-----------------------------------------------------------------------------
// The loaded world, or NULL. Same pointer as host_state.worldbrush.
//-----------------------------------------------------------------------------
worldbrushdata_t *WorldBrush();

//-----------------------------------------------------------------------------
// The bare name of the loaded map ("credits"), or "".
//-----------------------------------------------------------------------------
const char *LoadedMapName();

//-----------------------------------------------------------------------------
// Which texdata a texinfo names, and that texdata's material name.
//
// mtexinfo_t has nowhere to keep the texdata index - the engine consumes it
// during load to resolve the material and then discards it - but Phase 2 needs
// it to do the same job separately, and a census needs it to say which
// materials a map actually references. So the loader keeps its own array.
//
// Returns -1 / NULL for an out-of-range index.
//-----------------------------------------------------------------------------
int         TexdataForTexinfo( int nTexinfo );
const char *TexdataName( int nTexdata );

//-----------------------------------------------------------------------------
// The entity lump as a NUL-terminated string, or NULL.
//
// Nothing here spawns entities. It is loaded so the camera can start at the
// map's own info_player_start rather than the middle of the world bounding
// box, which on a real map is usually inside solid geometry.
//-----------------------------------------------------------------------------
const char *EntityText();

//-----------------------------------------------------------------------------
// The displacement lumps, raw.
//
// A displacement is a base face quad plus a grid of per-vertex offsets, giving
// terrain, cliffs and most outdoor geometry. These are the arrays as read;
// tessellating them into drawable geometry needs a material system and happens
// separately (disp_build).
//
// Grid size is (2^power + 1) per side, so a displacement owns
// (2^power + 1)^2 consecutive entries starting at its m_iDispVertStart.
//-----------------------------------------------------------------------------
int                 DispInfoCount();
const ddispinfo_t  *DispInfo( int nIndex );
const CDispVert    *DispVert( int nIndex );

//-----------------------------------------------------------------------------
// Static props: the model dictionary and the placed instances.
//-----------------------------------------------------------------------------
int                 StaticPropModelCount();
const char         *StaticPropModelName( int nIndex );
int                 StaticPropCount();
const StaticProp_t *StaticProp( int nIndex );

//-----------------------------------------------------------------------------
// Brush models (submodels).
//
// Index 0 is the world itself, which is what the BSP tree walk draws. Indices
// 1..n are the brush entities the mapper made out of world geometry: doors,
// lifts, breakable windows, func_brush detail, the platform a train stops at.
// Each is a run of faces in the same LUMP_FACES array the world uses, named by
// firstface/numfaces - "submodels just draw faces without walking the bsp
// tree", as bspfile.h puts it - and positioned by the entity that references
// it as "*N".
//
// They are not reachable from the world tree: no leaf's marksurfaces point at
// them, so a renderer that only recurses from node 0 draws none of them and
// has no way to notice. See docs/WORLD.md section 8.8.
//-----------------------------------------------------------------------------
struct Submodel_t
{
    Vector m_vMins;
    Vector m_vMaxs;
    Vector m_vOrigin;
    int    m_nFirstFace;
    int    m_nFaceCount;
};

//-----------------------------------------------------------------------------
// The map's light sources, as vrad recorded them.
//
// These are what lit the lightmaps. A world surface therefore needs nothing
// from them at draw time - its light is baked - but a MODEL does: a prop has
// no lightmap and is shaded from an ambient cube plus whatever local lights
// reach it, and without these the ambient cube is the only term there is,
// which is the difference between a crate standing in sunlight and one
// standing in shade.
//
// The lump is kept raw. Turning one into a LightDesc_t is a renderer question
// (which lights are near this model, how many fit in the shader) and belongs
// with the renderer.
//-----------------------------------------------------------------------------
int                  WorldLightCount();
const dworldlight_t *WorldLight( int nIndex );

int                SubmodelCount();
const Submodel_t  *Submodel( int nIndex );

//-----------------------------------------------------------------------------
// Visibility.
//
// NumClusters() is 0 when the map has no vis, in which case DecompressVis
// writes all-visible. Kept module-side rather than on worldbrushdata_t because
// upstream it lives on the collision BSP, which this port does not build.
//
// pOut must hold at least (NumClusters() + 7) / 8 bytes; one bit per cluster,
// set if that cluster is potentially visible from nCluster.
//-----------------------------------------------------------------------------
int  NumClusters();
void DecompressVis( int nCluster, unsigned char *pOut, int nOutBytes );

//-----------------------------------------------------------------------------
// Bytes currently held by the loaded world, for reporting.
//-----------------------------------------------------------------------------
int WorldBytesAllocated();

//-----------------------------------------------------------------------------
// Size of LUMP_LIGHTING in bytes.
//
// Every byte of it should be accounted for by the surfaces: each lit surface
// owns (smax * tmax) samples per lightstyle, preceded by one average light
// colour per lightstyle. If that sum does not equal this, either the lightmap
// extents are wrong or a surface's samples were not found - and Phase 3 packs
// pages straight from those extents, so it is worth knowing before then.
//-----------------------------------------------------------------------------
int LightDataBytes();

//-----------------------------------------------------------------------------
// Read the map's LUMP_PHYSCOLLIDE into buf, headers swapped to native order
// and the IVP data behind them left in disk order (world::SwapBspLump's
// SwapPhysCollide), ready for IPhysicsCollision::VCollideLoad( ..., true ).
//
// Not part of LoadBsp: the renderer has no use for collision, and the lump is
// a megabyte on d1_trainstation_01. src/physics reads it on demand, the way
// CM_LoadMap would. Returns the byte count, 0 if the map has none, -1 on
// failure.
//-----------------------------------------------------------------------------
int ReadPhysCollideLump( IFileSystem *pFileSystem, const char *pszMapName,
                         CUtlVector< unsigned char > &buf );

} // namespace world

#endif // HL2U_WORLD_BSP_LOAD_H
