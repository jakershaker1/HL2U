//=============================================================================
// bsp_render.cpp - drawing the loaded world.
//
// The surface math here is lifted from matsys_interface.cpp rather than
// reinvented: SurfSetupSurfaceContext, SurfComputeTextureCoordinate and
// SurfComputeLightmapCoordinate touch nothing but worldbrushdata_t and
// MSurf_*, so they transplant exactly, and they are the part where a
// paraphrase would produce something that looks right and samples wrong.
//
// See docs/WORLD.md section 6.
//=============================================================================

#include "bsp_render.h"
#include "bsp_load.h"
#include "mdl_load.h"
#include "mdl_anim.h"
#include "ent_load.h"

#include "inputsystem/iinputsystem.h"
#include "tier2/tier2.h"

#include "gl_model_private.h"
#include "gl_matsysiface.h"
#include "r_local.h"
#include "debugoverlay.h"
#include "worldsize.h"
#include "istudiorender.h"
#include "collisionutils.h"
#include "gamebspfile.h"
#include "datacache/imdlcache.h"
#include "tier3/tier3.h"
#include "mathlib/anorms.h"

#include "materialsystem/imaterial.h"
#include "materialsystem/imaterialsystem.h"
#include "materialsystem/imesh.h"
#include "mathlib/mathlib.h"
#include "mathlib/vmatrix.h"
#include "tier0/dbg.h"
#include "tier1/strtools.h"
#include "tier1/utlmap.h"

#include <string.h>

//-----------------------------------------------------------------------------
// HL2U: the five symbols the vendored engine/gl_rlight.cpp needs from the
// rest of the engine, which hl2u does not link.
//
// gl_rlight.cpp is compiled unmodified as hl2u_rlight (engine_port/
// CMakeLists.txt, beside hl2u_glwarp) for R_LightVec - Valve's own ray against
// the render BSP - which the model-light visibility test below uses. Linked
// against hl2u, it needs exactly these five and collides with nothing
// (measured with powerpc-eabi-nm -u on the object hl2u_rlight builds, and on
// the link; docs/WORLD.md 9.14.6). Each is a duplicate definition the moment the full
// engine joins the link, the same way sky_draw.cpp's g_CurrentView* are for
// gl_warp.cpp: delete them then, together with this module's model lighting,
// which engine/lightcache.cpp replaces.
//-----------------------------------------------------------------------------

// HL2U: real definition engine/gl_rsurf.cpp:138. R_LightVec pre-increments it
// once per trace; AddDisplacementsInLeafToTestList compares a displacement's
// parent-surface visframe against it so each displacement is tested once per
// trace. That is its only use in gl_rlight.cpp, and nothing in hl2u reads it
// (the port's own per-pass surface marks are g_SurfaceVisFrame, a separate
// array), so a plain counter starting at 0 is the whole of its semantics.
int r_surfacevisframe = 0;

// HL2U: real definition engine/matsys_interface.cpp:65. R_ResetLightStyles
// (engine/gl_rmisc.cpp:131) sets all 256 entries to 264 at level load - style
// 'm', "normal", which LightStyleValue (r_local.h) divides by 264 to give 1.0.
// (256 is what R_AnimateLight writes for a style whose string is EMPTY; the
// level-load value is 264.) The port ticks no lightstyle table - R_AnimateLight
// needs the client's string table - so the level-load value holds throughout.
// ResetModelLightCache writes it before any trace. R_LightVec reads it only on
// its colour path (LightStyleValue in ComputeLightmapColor[FromAverage]); the
// visibility test uses the hit surface, not the colour.
int d_lightstylevalue[256];

// Not defined here: r_avglight (engine/lightcache.cpp:262). gl_rlight.cpp
// reads it only under #ifdef USE_CONVARS, which hl2u_rlight's flags do not
// define, so FindIntersectionAtSurface compiles to its "if ( 1 )" branch - the
// averaged-lightmap path, which is also what r_avglight's default of 1
// selects. The object does not reference the symbol, so defining it would
// only add a future duplicate against lightcache.cpp.

// HL2U: real definition engine/debugoverlay.cpp:739. Reached only while
// r_visualizelighttraces is set; hl2u has no debug overlay to draw into.
namespace CDebugOverlay
{
void AddLineOverlay( const Vector &, const Vector &, int, int, int, int, bool, float )
{
}
}

// HL2U: real definition engine/gl_matsysiface.cpp:554, copied verbatim. Only
// ComputeLightmapColor calls it - the r_avglight 0 path, which this build of
// gl_rlight.cpp never takes (see above) - but the call is still in the
// object, so the symbol must exist.
bool SurfHasBumpedLightmaps( SurfaceHandle_t surfID )
{
	ASSERT_SURF_VALID( surfID );
	bool hasBumpmap = false;
	if( ( MSurf_TexInfo( surfID )->flags & SURF_BUMPLIGHT ) &&
		( !( MSurf_TexInfo( surfID )->flags & SURF_NOLIGHT ) ) &&
		( host_state.worldbrush->lightdata ) &&
		( MSurf_Samples( surfID ) ) )
	{
		hasBumpmap = true;
	}
	return hasBumpmap;
}

// HL2U: real definition engine/disp_interface.cpp:1287. gl_rlight.cpp reaches
// it through exactly one path: AddDisplacementsInLeafToTestList ->
// MLeaf_Disaplcement (gl_model_private.h:408), inside a loop that runs
// pLeaf->dispCount times for each leaf the ray passes through. The port's
// LoadLeafs writes dispCount = 0 for every leaf of every map (bsp_load.cpp,
// "out[i].dispCount = 0") because the port draws displacements itself and
// never builds IDispInfo objects - so this is unreachable on every map,
// including maps that DO have displacements. The consequence is that the
// trace does not see displacement terrain at all (docs/WORLD.md 9.14.6). If a
// loader change ever fills dispCount, this has to stop the game loudly rather
// than hand R_LightVec a NULL to dereference.
IDispInfo *DispInfo_IndexArray( HDISPINFOARRAY, int iElement )
{
    Error( "HL2U: DispInfo_IndexArray( %d ) reached from R_LightVec - a leaf has "
           "a non-zero dispCount and hl2u has no IDispInfo (bsp_render.cpp)\n",
           iElement );
    return NULL;
}

namespace
{

Vector  g_vecCameraOrigin( 0.0f, 0.0f, 0.0f );
QAngle  g_angCameraAngles( 0.0f, 0.0f, 0.0f );
bool    g_bCameraPlaced = false;
bool    g_bCameraFrozen = false;
bool    g_bPadEverUsed = false;

//-----------------------------------------------------------------------------
// The dynamic vertex budget, tracked on this side of the fence.
//
// Every mesh in the frame - world batches, props, entity models - is built
// through the dynamic mesh, which has a fixed per-frame slice (65536 vertices,
// see shaderapiwiiu.cpp). When it runs out the backend refuses the lock and
// logs "geometry dropped", and the object simply is not there.
//
// Left to itself that produces FLASHING, not missing objects: the budget runs
// out at a different point every frame as the camera moves and the sort order
// changes, so a different set of things vanishes each frame. 25,057 refusals
// in one run of d1_trainstation_01, with the buffer down to its last 24
// vertices.
//
// So the budget is spent deliberately instead: nearest first, and stop when it
// is nearly gone. What gets dropped is then the farthest geometry, the same
// geometry every frame, which is stable and reads as draw distance rather than
// as a fault. The headroom is for vgui, which draws after this and must not be
// the thing that gets refused.
//
// The real fix is static meshes (section 7.3) - world and prop geometry has no
// business in a per-frame dynamic buffer at all.
//-----------------------------------------------------------------------------
// Must stay BELOW the dynamic mesh's real per-slice capacity, which is
// 16384 vertices (shaderapiwiiu.cpp). A guard set above the real pool never
// fires and the backend refuses instead - which is the flashing this exists to
// prevent. The two numbers have to move together; this one is the smaller.
const int kFrameVertexBudget = 15000;
int g_nFrameVertsUsed = 0;
int g_nModelsSkippedBudget = 0;
int g_nStaticMeshDraws = 0;

// Last frame's counters.
int g_nSurfacesDrawn = 0;
int g_nSurfacesSkippedDisp = 0;
int g_nSurfacesSkippedSky = 0;
int g_nSurfacesSkippedNoMaterial = 0;
int g_nSurfacesSkippedTooBig = 0;
int g_nSurfacesSkippedNoDraw = 0;
int g_nTrianglesDrawn = 0;
int g_nBatches = 0;
int g_nLeavesVisited = 0;
int g_nPropsDrawn = 0;
int g_nEntitiesDrawn = 0;

// Brush entities: doors, lifts, glass, func_brush detail. Counted apart
// from the world because they are not in the world's tree, and apart from
// entity models because they are surfaces rather than a studio model.
int g_nBrushEntitiesDrawn = 0;
int g_nBrushEntitiesCulled = 0;
int g_nBrushEntitiesVolume = 0;
int g_nBrushSurfacesDrawn = 0;

// One brush entity's faces, reused between entities so a level full of
// doors does not allocate once per door per frame.
CUtlVector< int > g_BrushSurfaces;
int g_nModelsSkippedPvs = 0;
int g_nSky3DSurfaces = 0;
int g_nSky3DModels = 0;
int g_nSkinnedBatches = 0;

// Of those, the ones blending more than one bone per vertex. The difference
// between the two is the difference between a character that creases at its
// joints and one that tears apart there.
int g_nWeightedBatches = 0;

// The spread of ambient light across this frame's model instances. One number
// cannot say whether a cube is right, but a spread of exactly zero says every
// prop is getting the same light - which is what the flat stand-in did, and
// what a lookup that silently fails would do again.
float g_flAmbientMin = 0.0f;
float g_flAmbientMax = 0.0f;
int   g_nAmbientSampled = 0;

// SampleAmbientCube's two failure paths, split out because they mean
// different things: a neighbour fallback is real vrad data, just not this
// leaf's own (see the redirect there); a grey fallback is no usable data at
// all, the same flat stand-in the loader writes when a leaf has no cube.
int   g_nAmbientNeighborFallback = 0;
int   g_nAmbientGreyFallback = 0;
int   g_nModelLightsSet = 0;

// Why world lights did NOT reach this frame's models (ComputeModelLighting), and
// what the per-instance cache did. Summed over the instances gathered, like
// the ambient counters above; the traces and resolves are non-zero only on
// frames that meet an instance for the first time.
int   g_nModelLightsPvsCulled = 0;   // light's cluster not in the model's PVS,
                                     // or (sun) the model's leaf sees no sky
int   g_nModelLightsOccluded = 0;    // R_LightVec trace blocked
int   g_nModelLightsInCube = 0;      // DWL_FLAGS_INAMBIENTCUBE, already baked
int   g_nModelLightsFolded = 0;      // into the ambient cube, not a slot
int   g_nModelsSpherical = 0;        // ambient from 162 world samples
int   g_nModelsSunlit = 0;
int   g_nModelsSunNoSkyLeaf = 0;
int   g_nModelsSunOccluded = 0;
int   g_nModelLightTraces = 0;
int   g_nModelLightsResolved = 0;
int   g_nStaticPropResolves = 0;     // full static-prop resolves this frame
int   g_nModelLightsDeferred = 0;    // static props drawn on provisional lighting
double g_flModelLightResolveMs = 0.0;       // this frame
double g_flModelLightResolveWorstMs = 0.0;  // worst frame since the map loaded
double g_flModelLightResolveTotalMs = 0.0;  // all frames since the map loaded
int g_nDispDrawn = 0;
int g_nDispSkippedPvs = 0;
int g_nPropTriangles = 0;
// One per mesh submitted, which is one dynamic-mesh build + draw each.
// Triangle count alone does not explain frame cost when every mesh is its
// own upload and its own material bind.
int g_nPropDrawCalls = 0;
int g_nPropMaterialBinds = 0;

// Split by pass, so translucent geometry is visible in the log rather than
// only on screen. Ordering bugs in blended surfaces are the kind that look
// like a texture or a lighting fault, and knowing whether the frame even
// contained translucent meshes is the first thing worth knowing.
int g_nPropOpaqueMeshes = 0;
int g_nPropTranslucentMeshes = 0;
int g_nPropTranslucentProps = 0;

// Wall-clock for each half of the world frame.
//
// Added because counting stopped explaining anything: on
// d1_trainstation_01 the frame submits fewer world batches, fewer prop
// draw calls and fewer material binds than background01, and runs six
// times slower. When the counters and the frame time disagree, the
// counters are measuring the wrong thing.
double g_flWorldDrawMs = 0.0;
double g_flPropDrawMs  = 0.0;

//-----------------------------------------------------------------------------
// Mirrors SortInfoToLightmapPage (gl_matsysiface.cpp).
//-----------------------------------------------------------------------------
inline int SortIDToLightmapPage( int nSortID )
{
    if ( !materialSortInfoArray || nSortID < 0 )
        return -1;
    return materialSortInfoArray[nSortID].lightmapPageID;
}

//-----------------------------------------------------------------------------
// Mirrors SurfSetupSurfaceContext (matsys_interface.cpp).
//-----------------------------------------------------------------------------
void SetupSurfaceContext( SurfaceCtx_t &ctx, SurfaceHandle_t surfID,
                          worldbrushdata_t *pWorld )
{
    const int nPage = SortIDToLightmapPage( MSurf_MaterialSortID( surfID, pWorld ) );

    ctx.m_LightmapPageSize[0] = 0;
    ctx.m_LightmapPageSize[1] = 0;
    if ( nPage >= 0 )
    {
        materials->GetLightmapPageSize( nPage, &ctx.m_LightmapPageSize[0],
                                        &ctx.m_LightmapPageSize[1] );
    }

    ctx.m_LightmapSize[0] = MSurf_LightmapExtents( surfID, pWorld )[0] + 1;
    ctx.m_LightmapSize[1] = MSurf_LightmapExtents( surfID, pWorld )[1] + 1;

    // A white lightmap has no page dimensions, so guard the reciprocal. The
    // engine does not, because it only ever builds a context for a surface it
    // is about to draw with a real page.
    ctx.m_Scale.x = ctx.m_LightmapPageSize[0]
                        ? ( 1.0f / (float)ctx.m_LightmapPageSize[0] ) : 0.0f;
    ctx.m_Scale.y = ctx.m_LightmapPageSize[1]
                        ? ( 1.0f / (float)ctx.m_LightmapPageSize[1] ) : 0.0f;

    ctx.m_Offset.x = (float)MSurf_OffsetIntoLightmapPage( surfID, pWorld )[0] * ctx.m_Scale.x;
    ctx.m_Offset.y = (float)MSurf_OffsetIntoLightmapPage( surfID, pWorld )[1] * ctx.m_Scale.y;

    ctx.m_BumpSTexCoordOffset =
        ctx.m_LightmapPageSize[0]
            ? ( (float)ctx.m_LightmapSize[0] / (float)ctx.m_LightmapPageSize[0] )
            : 0.0f;
}

//-----------------------------------------------------------------------------
// Mirrors SurfComputeTextureCoordinate (matsys_interface.cpp).
//
// The divide by the material's mapping size is the part that is easy to miss:
// textureVecsTexelsPerWorldUnits is in texels, and the sampler wants 0..1 per
// tile. Drop it and every surface tiles by its texture's pixel count.
//-----------------------------------------------------------------------------
void ComputeTextureCoordinate( SurfaceHandle_t surfID, worldbrushdata_t *pWorld,
                               const Vector &vec, Vector2D &uv )
{
    mtexinfo_t *pTexInfo = MSurf_TexInfo( surfID, pWorld );

    uv.x = DotProduct( vec, pTexInfo->textureVecsTexelsPerWorldUnits[0].AsVector3D() ) +
           pTexInfo->textureVecsTexelsPerWorldUnits[0][3];
    uv.y = DotProduct( vec, pTexInfo->textureVecsTexelsPerWorldUnits[1].AsVector3D() ) +
           pTexInfo->textureVecsTexelsPerWorldUnits[1][3];

    const int nW = pTexInfo->material ? pTexInfo->material->GetMappingWidth() : 1;
    const int nH = pTexInfo->material ? pTexInfo->material->GetMappingHeight() : 1;
    uv.x /= ( nW > 0 ) ? nW : 1;
    uv.y /= ( nH > 0 ) ? nH : 1;
}

//-----------------------------------------------------------------------------
// Mirrors SurfComputeLightmapCoordinate (matsys_interface.cpp).
//
// This is the whole reason a second texcoord set exists: it addresses the
// surface's rectangle inside a shared page, and nothing derives it from the
// base UVs.
//-----------------------------------------------------------------------------
void ComputeLightmapCoordinate( const SurfaceCtx_t &ctx, SurfaceHandle_t surfID,
                                worldbrushdata_t *pWorld, const Vector &vec,
                                Vector2D &uv )
{
    if ( MSurf_Flags( surfID ) & SURFDRAW_NOLIGHT )
    {
        uv.x = uv.y = 0.5f;
    }
    else if ( MSurf_LightmapExtents( surfID, pWorld )[0] == 0 )
    {
        uv = ( 0.5f * ctx.m_Scale + ctx.m_Offset );
    }
    else
    {
        mtexinfo_t *pTexInfo = MSurf_TexInfo( surfID, pWorld );

        uv.x = DotProduct( vec, pTexInfo->lightmapVecsLuxelsPerWorldUnits[0].AsVector3D() ) +
               pTexInfo->lightmapVecsLuxelsPerWorldUnits[0][3];
        uv.x -= MSurf_LightmapMins( surfID, pWorld )[0];
        uv.x += 0.5f;

        uv.y = DotProduct( vec, pTexInfo->lightmapVecsLuxelsPerWorldUnits[1].AsVector3D() ) +
               pTexInfo->lightmapVecsLuxelsPerWorldUnits[1][3];
        uv.y -= MSurf_LightmapMins( surfID, pWorld )[1];
        uv.y += 0.5f;

        uv *= ctx.m_Scale;
        uv += ctx.m_Offset;
    }

    uv.x = clamp( uv.x, 0.0f, 1.0f );
    uv.y = clamp( uv.y, 0.0f, 1.0f );
}

//-----------------------------------------------------------------------------
// Mirrors ComputeViewMatrix (gl_rmain.cpp:1080), verbatim.
//
// The baseRotation is the basis change from Source's world convention
// (x forward, y left, z up) to the renderer's camera space (x right, y up,
// view down -z). main.cpp's test geometry never needed it because it built
// its geometry directly in camera space; a real world does.
//-----------------------------------------------------------------------------
void ComputeViewMatrix( VMatrix *pViewMatrix, const Vector &origin,
                        const QAngle &angles )
{
    static VMatrix baseRotation;
    static bool bDidInit = false;

    if ( !bDidInit )
    {
        MatrixBuildRotationAboutAxis( baseRotation, Vector( 1, 0, 0 ), -90 );
        MatrixRotate( baseRotation, Vector( 0, 0, 1 ), 90 );
        bDidInit = true;
    }

    *pViewMatrix = baseRotation;
    MatrixRotate( *pViewMatrix, Vector( 1, 0, 0 ), -angles[2] );
    MatrixRotate( *pViewMatrix, Vector( 0, 1, 0 ), -angles[0] );
    MatrixRotate( *pViewMatrix, Vector( 0, 0, 1 ), -angles[1] );

    MatrixTranslate( *pViewMatrix, -origin );
}

//-----------------------------------------------------------------------------
// Pull one key's value out of an entity block in the lump text.
//-----------------------------------------------------------------------------
bool EntityKeyValue( const char *pszBlock, const char *pszBlockEnd,
                     const char *pszKey, char *pszOut, int nOutLen )
{
    char szQuotedKey[64];
    V_snprintf( szQuotedKey, sizeof( szQuotedKey ), "\"%s\"", pszKey );
    const int nKeyLen = V_strlen( szQuotedKey );

    for ( const char *p = pszBlock; p && p < pszBlockEnd; ++p )
    {
        if ( *p != '"' )
            continue;
        if ( V_strncmp( p, szQuotedKey, nKeyLen ) != 0 )
            continue;

        // Skip past the key, then find the opening quote of the value.
        const char *v = p + nKeyLen;
        while ( v < pszBlockEnd && *v != '"' )
            ++v;
        if ( v >= pszBlockEnd )
            return false;
        ++v;

        const char *e = v;
        while ( e < pszBlockEnd && *e != '"' )
            ++e;

        int nLen = (int)( e - v );
        if ( nLen >= nOutLen )
            nLen = nOutLen - 1;
        memcpy( pszOut, v, nLen );
        pszOut[nLen] = '\0';
        return true;
    }
    return false;
}

//=============================================================================
// Visibility.
//=============================================================================

// One entry per surface, holding the frame number it was last gathered on.
// A surface appears in every leaf it touches, so without this a wall between
// two visible rooms is drawn twice - which is not visibly wrong, just wasted,
// and the waste is invisible without a counter.
CUtlVector< int > g_SurfaceVisFrame;
int               g_nVisFrame = 0;

CUtlVector< unsigned char > g_ClusterVis;
CUtlVector< int >           g_VisibleSurfaces;

// Two independent toggles, because they are not the same kind of thing.
//
// The frustum only rejects geometry that is off-screen, so turning it off must
// change no pixel - that is a true invariant and the thing worth testing.
//
// The PVS rejects geometry that is *elsewhere in the map*, and on any map with
// a 3D skybox "draw everything" is not a valid reference for it: the skybox is
// a separate miniature region (background01 has a sky_camera at scale 16) that
// Source renders in its own pass, and drawing it unculled puts a 1:16 building
// into the middle of the main view at full size. See docs/WORLD.md section 7.
bool g_bFrustumEnabled = true;
bool g_bPvsEnabled = true;

// Third toggle, for the same reason as the other two: the 3D skybox pass adds
// geometry at the horizon that is easy to mistake for world geometry, and the
// only way to say which is which is to turn it off and diff.
bool g_bSky3DEnabled = true;

// Fourth toggle, and the one with the strictest test attached. In the bind
// pose every skinning matrix is the identity, so a correctly skinned draw must
// be PIXEL-IDENTICAL to the rigid draw it replaces. Turning this off is the
// reference half of that diff.
bool g_bSkinningEnabled = true;
bool g_bDumpSkin = false;
int  g_nDumpedSkinBatches = 0;

// Bone probe: offsets the matrix in table slot 0 by this many units in z.
//
// The one test the bind pose cannot do on its own. With every skinning matrix
// the identity, a vertex that reads the WRONG bone slot still lands in exactly
// the right place, so neither the frame diff nor the load-time check can see a
// broken bone index. Displacing one slot separates the two outcomes cleanly:
//
//   only some of the model moves  -> per-vertex slots are reaching the shader
//   the whole model moves         -> every vertex is reading slot 0, so the
//                                    bone index attribute never arrived
//
// Set by "boneprobe <units>" in hl2u_map.txt, which is "slotprobe 0 <units>".
//
// `slotprobe <slot> <units>` generalises it to any slot, which is the half the
// original could not do: slot 0 is the one value a broken relative constant
// read still gets right, so probing it proves the least. The displacement is
// applied whether or not the batch's own bone table reaches that far, so a
// slot in the filled tail can be probed too.
float g_flBoneProbe = 0.0f;
int   g_nProbeSlot = 0;

//-----------------------------------------------------------------------------
// Walk the BSP tree to the leaf containing a point.
//
// Mirrors CM_PointLeafnum's descent: negative child index is -(leaf+1).
//-----------------------------------------------------------------------------
mleaf_t *PointInLeaf( worldbrushdata_t *pWorld, const Vector &vPoint )
{
    if ( !pWorld->nodes || pWorld->numnodes <= 0 )
        return NULL;

    mnode_t *pNode = pWorld->nodes;
    while ( true )
    {
        // contents >= 0 marks a leaf; nodes carry -1 (and -2/-3 for the
        // small-volume marks set at load).
        if ( pNode->contents >= 0 )
            return (mleaf_t *)pNode;

        const cplane_t *pPlane = pNode->plane;
        const float flDist = DotProduct( vPoint, pPlane->normal ) - pPlane->dist;
        pNode = pNode->children[ ( flDist <= 0.0f ) ? 1 : 0 ];

        if ( !pNode )
            return NULL;
    }
}

//-----------------------------------------------------------------------------
// The PVS DrawWorld computed for the pass currently being drawn, or NULL when
// the PVS is off. Models read it after the fact; DrawWorld always runs first.
//-----------------------------------------------------------------------------
const unsigned char *g_pCurrentVis = NULL;

//-----------------------------------------------------------------------------
// Is any part of a box inside a leaf the PVS says is visible?
//
// Static props and map entities are not in the BSP tree, so until now nothing
// culled them by visibility - only the frustum. That is survivable in the main
// view, where a prop in a sealed room is usually behind a wall anyway, and
// fatal for the 3D skybox: that pass views the map from a point out in the
// void, so without a visibility test every prop in the playable level is
// gathered into it and drawn at full size behind the miniature.
//
// Tests the box, not the origin. A prop's origin can sit in a leaf the PVS
// rejects while the model itself reaches into one it accepts, and culling on
// the origin alone makes tall props blink out at cluster boundaries.
//-----------------------------------------------------------------------------
bool BoxVisibleInPvs( mnode_t *pNode, const Vector &vMins, const Vector &vMaxs,
                      const unsigned char *pVis )
{
    while ( pNode )
    {
        if ( pNode->contents >= 0 )
        {
            const mleaf_t *pLeaf = (const mleaf_t *)pNode;
            if ( pLeaf->cluster < 0 )
                return false;

            const int nByte = pLeaf->cluster >> 3;
            const int nBit = 1 << ( pLeaf->cluster & 7 );
            return ( pVis[nByte] & nBit ) != 0;
        }

        // Which side(s) of the node plane the box occupies. Same convention
        // as PointInLeaf: children[0] is the front of the plane.
        const cplane_t *pPlane = pNode->plane;
        float flNear = 0.0f, flFar = 0.0f;
        for ( int a = 0; a < 3; ++a )
        {
            if ( pPlane->normal[a] >= 0.0f )
            {
                flNear += pPlane->normal[a] * vMins[a];
                flFar  += pPlane->normal[a] * vMaxs[a];
            }
            else
            {
                flNear += pPlane->normal[a] * vMaxs[a];
                flFar  += pPlane->normal[a] * vMins[a];
            }
        }

        if ( flNear > pPlane->dist )
        {
            pNode = pNode->children[0];
            continue;
        }
        if ( flFar <= pPlane->dist )
        {
            pNode = pNode->children[1];
            continue;
        }

        // Straddles the plane. Front subtree recursively, back subtree by
        // looping, so the recursion depth stays the tree depth.
        if ( BoxVisibleInPvs( pNode->children[0], vMins, vMaxs, pVis ) )
            return true;
        pNode = pNode->children[1];
    }

    return false;
}

//-----------------------------------------------------------------------------
// Recursive descent, gathering the surfaces of every leaf that survives both
// the frustum and the PVS.
//
// Culling happens at nodes as well as leaves: rejecting a node skips its whole
// subtree, which is the entire point of the tree. Testing only leaves would
// visit every one of them and cost more than it saved.
//-----------------------------------------------------------------------------
void RecurseWorld( worldbrushdata_t *pWorld, mnode_t *pNode,
                   const Frustum_t &frustum, const unsigned char *pVis )
{
    if ( !pNode )
        return;

    // m_vecCenter / m_vecHalfDiagonal are what the loader computed from the
    // node's short mins/maxs; R_CullBox wants corners.
    const Vector vMins = pNode->m_vecCenter - pNode->m_vecHalfDiagonal;
    const Vector vMaxs = pNode->m_vecCenter + pNode->m_vecHalfDiagonal;
    if ( R_CullBox( vMins, vMaxs, frustum ) )
        return;

    if ( pNode->contents >= 0 )
    {
        mleaf_t *pLeaf = (mleaf_t *)pNode;

        // Cluster -1 means the leaf is solid; it has no surfaces to draw and
        // no bit in anyone's PVS.
        if ( pLeaf->cluster < 0 )
            return;

        if ( pVis )
        {
            const int nByte = pLeaf->cluster >> 3;
            const int nBit = 1 << ( pLeaf->cluster & 7 );
            if ( !( pVis[nByte] & nBit ) )
                return;
        }

        for ( int i = 0; i < pLeaf->nummarksurfaces; ++i )
        {
            const int nIndex = pLeaf->firstmarksurface + i;
            if ( nIndex < 0 || nIndex >= pWorld->nummarksurfaces )
                continue;

            SurfaceHandle_t surfID = pWorld->marksurfaces[nIndex];
            const int nSurf = MSurf_Index( surfID, pWorld );
            if ( nSurf < 0 || nSurf >= g_SurfaceVisFrame.Count() )
                continue;

            if ( g_SurfaceVisFrame[nSurf] == g_nVisFrame )
                continue;
            g_SurfaceVisFrame[nSurf] = g_nVisFrame;

            g_VisibleSurfaces.AddToTail( nSurf );
        }
        return;
    }

    RecurseWorld( pWorld, pNode->children[0], frustum, pVis );
    RecurseWorld( pWorld, pNode->children[1], frustum, pVis );
}

//-----------------------------------------------------------------------------
// Order visible surfaces so that surfaces sharing a material and lightmap page
// end up adjacent, which is what lets consecutive ones share a batch.
//
// Sort id already encodes both: AllocateLightmap hands out ids in
// material-then-page order, which is exactly why Phase 3's registration sort
// mattered.
//-----------------------------------------------------------------------------
worldbrushdata_t *g_pSortWorld = NULL;

int VisibleSurfaceCompare( const void *pA, const void *pB )
{
    const int a = *(const int *)pA;
    const int b = *(const int *)pB;

    SurfaceHandle_t sa = SurfaceHandleFromIndex( a, g_pSortWorld );
    SurfaceHandle_t sb = SurfaceHandleFromIndex( b, g_pSortWorld );

    const int nSortA = MSurf_MaterialSortID( sa, g_pSortWorld );
    const int nSortB = MSurf_MaterialSortID( sb, g_pSortWorld );
    if ( nSortA != nSortB )
        return ( nSortA < nSortB ) ? -1 : 1;

    return ( a < b ) ? -1 : ( ( a > b ) ? 1 : 0 );
}

} // anonymous namespace

namespace world
{

//-----------------------------------------------------------------------------
void SetFrustumCullEnabled( bool bEnabled )
{
    g_bFrustumEnabled = bEnabled;
}

void SetPvsEnabled( bool bEnabled )
{
    g_bPvsEnabled = bEnabled;
}

//-----------------------------------------------------------------------------
void SetSky3DEnabled( bool bEnabled )
{
    g_bSky3DEnabled = bEnabled;
}

//-----------------------------------------------------------------------------
void SetDumpSkin( bool bEnabled )
{
    g_bDumpSkin = bEnabled;
}

void SetSkinningEnabled( bool bEnabled )
{
    g_bSkinningEnabled = bEnabled;
}

//-----------------------------------------------------------------------------
void SetBoneProbe( float flUnits )
{
    g_flBoneProbe = flUnits;
    g_nProbeSlot = 0;
}

void SetSlotProbe( int nSlot, float flUnits )
{
    g_nProbeSlot = nSlot;
    g_flBoneProbe = flUnits;
}

//-----------------------------------------------------------------------------
void SetCameraFrozen( bool bFrozen )
{
    g_bCameraFrozen = bFrozen;
}

//-----------------------------------------------------------------------------
void SetCamera( const Vector &origin, const QAngle &angles )
{
    g_vecCameraOrigin = origin;
    g_angCameraAngles = angles;
    g_bCameraPlaced = true;
}

void GetCamera( Vector &origin, QAngle &angles )
{
    origin = g_vecCameraOrigin;
    angles = g_angCameraAngles;
}

//-----------------------------------------------------------------------------
void ResetCameraToPlayerStart()
{
    worldbrushdata_t *pWorld = WorldBrush();
    if ( !pWorld )
        return;

    // Try the map's own player start first.
    const char *pszEntities = EntityText();
    if ( pszEntities )
    {
        static const char *const kClasses[] =
        {
            "info_player_start",
            "info_player_deathmatch",
            "info_observer_start",
        };

        for ( int c = 0; c < (int)( sizeof( kClasses ) / sizeof( kClasses[0] ) ); ++c )
        {
            for ( const char *p = pszEntities; ( p = V_strstr( p, "{" ) ) != NULL; ++p )
            {
                const char *pEnd = V_strstr( p, "}" );
                if ( !pEnd )
                    break;

                char szClass[64];
                if ( EntityKeyValue( p, pEnd, "classname", szClass, sizeof( szClass ) ) &&
                     !V_stricmp( szClass, kClasses[c] ) )
                {
                    char szOrigin[128];
                    if ( EntityKeyValue( p, pEnd, "origin", szOrigin, sizeof( szOrigin ) ) )
                    {
                        Vector vOrigin( 0, 0, 0 );
                        sscanf( szOrigin, "%f %f %f", &vOrigin.x, &vOrigin.y, &vOrigin.z );

                        QAngle ang( 0, 0, 0 );
                        char szAngles[128];
                        if ( EntityKeyValue( p, pEnd, "angles", szAngles, sizeof( szAngles ) ) )
                            sscanf( szAngles, "%f %f %f", &ang.x, &ang.y, &ang.z );

                        // Eye height. A player start marks the feet.
                        vOrigin.z += 64.0f;

                        SetCamera( vOrigin, ang );
                        Msg( "HL2U: world: camera at %s (%.0f %.0f %.0f)\n",
                             kClasses[c], vOrigin.x, vOrigin.y, vOrigin.z );
                        return;
                    }
                }
                p = pEnd;
            }
        }
    }

    // Fall back to the centre of the world's vertices. On a real map this is
    // usually inside solid geometry, which is why the entity lump is worth
    // reading - but it is better than the origin, which may be nowhere near
    // the map at all.
    Vector vMins( 1e9f, 1e9f, 1e9f ), vMaxs( -1e9f, -1e9f, -1e9f );
    for ( int i = 0; i < pWorld->numvertexes; ++i )
    {
        const Vector &v = pWorld->vertexes[i].position;
        vMins = vMins.Min( v );
        vMaxs = vMaxs.Max( v );
    }

    const Vector vCenter = ( vMins + vMaxs ) * 0.5f;
    SetCamera( vCenter, QAngle( 0, 0, 0 ) );
    Msg( "HL2U: world: no player start; camera at world centre "
         "(%.0f %.0f %.0f)\n", vCenter.x, vCenter.y, vCenter.z );
}

//-----------------------------------------------------------------------------
void UpdateCamera( float flDeltaSeconds )
{
    if ( !g_bCameraPlaced )
        ResetCameraToPlayerStart();

    if ( g_bCameraFrozen )
        return;

    // Real input, when a GamePad is there.
    //
    //   left stick   move forward/back and strafe
    //   right stick  look
    //   ZL / ZR      down / up
    //   L or R       hold to move faster
    //
    // Source's world convention is x forward, y left, z up, and AngleVectors
    // returns basis vectors in that space - so movement composes from them
    // directly and no basis change belongs here. The one change there is lives
    // in ComputeViewMatrix, where it belongs, because it is a property of the
    // renderer's camera space rather than of the world.
    // "A pad is connected" is not the same as "someone is driving".
    //
    // Cemu reports a successful VPAD read with every stick at zero when no
    // controller is bound to it, and hardware does the same whenever the pad is
    // simply sitting there. Handing the camera over on connection alone leaves
    // a perfectly still frame - which is the exact failure mode the automatic
    // turn exists to prevent, and it looks identical to a frozen camera.
    //
    // So the pad has to *do* something once. After that it owns the camera for
    // good, including when the player deliberately holds still.
    // Read through IInputSystem, the same door vgui, the menu and the client
    // DLL use. Nothing in the port reads VPAD directly any more;
    // inputsystem_wiiu.cpp owns it.
    //
    // Source's joystick range is DirectInput's -32768..32767.
    const float kInvScale = 1.0f / 32767.0f;

    // The deadzone lives here rather than in the input system, because the
    // input system reports what the hardware said and Source applies its own
    // joy_deadzone downstream. Two deadzones in series compose silently: the
    // player sets one and gets a bigger one, with nothing to explain it.
    const float kDeadzone = 0.15f;

    float lx = 0.0f, ly = 0.0f, rx = 0.0f, ry = 0.0f;
    bool bFast = false, bUp = false, bDown = false;

    if ( g_pInputSystem )
    {
        lx = g_pInputSystem->GetAnalogValue( JOYSTICK_AXIS( 0, JOY_AXIS_X ) ) * kInvScale;
        ly = g_pInputSystem->GetAnalogValue( JOYSTICK_AXIS( 0, JOY_AXIS_Y ) ) * kInvScale;
        rx = g_pInputSystem->GetAnalogValue( JOYSTICK_AXIS( 0, JOY_AXIS_U ) ) * kInvScale;
        ry = g_pInputSystem->GetAnalogValue( JOYSTICK_AXIS( 0, JOY_AXIS_R ) ) * kInvScale;

        if ( fabsf( lx ) <= kDeadzone ) lx = 0.0f;
        if ( fabsf( ly ) <= kDeadzone ) ly = 0.0f;
        if ( fabsf( rx ) <= kDeadzone ) rx = 0.0f;
        if ( fabsf( ry ) <= kDeadzone ) ry = 0.0f;

        bUp   = g_pInputSystem->IsButtonDown( KEY_XBUTTON_RTRIGGER );
        bDown = g_pInputSystem->IsButtonDown( KEY_XBUTTON_LTRIGGER );
        bFast = g_pInputSystem->IsButtonDown( KEY_XBUTTON_LEFT_SHOULDER ) ||
                g_pInputSystem->IsButtonDown( KEY_XBUTTON_RIGHT_SHOULDER );

        // "A pad is connected" is not "someone is driving". Cemu reports a
        // successful read with every stick at zero when no controller is
        // bound, and hardware does the same when the pad is just sitting
        // there. Handing the camera over on connection alone leaves a
        // perfectly still frame - the exact failure the automatic turn exists
        // to prevent, and indistinguishable from a frozen camera. So the pad
        // has to move something once; after that it owns the camera for good.
        if ( !g_bPadEverUsed &&
             ( lx != 0.0f || ly != 0.0f || rx != 0.0f || ry != 0.0f ||
               bUp || bDown || bFast ||
               g_pInputSystem->IsButtonDown( KEY_XBUTTON_A ) ||
               g_pInputSystem->IsButtonDown( KEY_XBUTTON_B ) ) )
        {
            g_bPadEverUsed = true;
            Msg( "HL2U: world: pad input detected, camera is now on the sticks\n" );
        }
    }

    if ( g_pInputSystem && g_bPadEverUsed )
    {
        // Look. Yaw is inverted against stick x because yaw increases
        // counter-clockwise (towards +y, which is left) while pushing the
        // stick right should turn right.
        const float flLookSpeed = 120.0f;   // degrees per second at full stick
        g_angCameraAngles.y -= rx * flLookSpeed * flDeltaSeconds;
        g_angCameraAngles.x += ry * flLookSpeed * flDeltaSeconds;

        // Stop just short of straight up and down. At exactly +/-90 the yaw
        // axis and the view direction line up and the camera gimbal-locks -
        // it does not crash, it just stops responding to yaw, which reads as
        // the stick having died.
        if ( g_angCameraAngles.x > 89.0f )  g_angCameraAngles.x = 89.0f;
        if ( g_angCameraAngles.x < -89.0f ) g_angCameraAngles.x = -89.0f;

        g_angCameraAngles.y = fmodf( g_angCameraAngles.y, 360.0f );
        g_angCameraAngles.z = 0.0f;

        // Move.
        Vector vForward, vRight, vUp;
        AngleVectors( g_angCameraAngles, &vForward, &vRight, &vUp );

        // 400 units/s is roughly HL2's sprint. The multiplier exists because a
        // map is thousands of units across and crossing one at walking pace to
        // check a far corner is its own kind of debugging cost.
        float flSpeed = 400.0f;
        if ( bFast )
            flSpeed *= 4.0f;

        Vector vMove( 0.0f, 0.0f, 0.0f );
        // Source's joystick y is positive-back, so forward is -ly.
        vMove += vForward * -ly;
        vMove += vRight * lx;
        if ( bUp )   vMove.z += 1.0f;
        if ( bDown ) vMove.z -= 1.0f;

        if ( vMove.LengthSqr() > 0.0f )
            g_vecCameraOrigin += vMove * ( flSpeed * flDeltaSeconds );

        // Any stick input at all takes over from the automatic turn; otherwise
        // a connected pad that is merely sitting there would leave the camera
        // spinning under it.
        return;
    }

    // Nothing driving. 18 degrees a second: a full turn every 20 seconds. Slow enough to read a
    // surface as it goes past, fast enough that a frame capture taken at two
    // different moments is obviously different.
    g_angCameraAngles.y = fmodf( g_angCameraAngles.y + 18.0f * flDeltaSeconds,
                                 360.0f );
}

//-----------------------------------------------------------------------------
void BeginWorldFrame()
{
    // Once per frame, not once per DrawWorld.
    //
    // The 3D skybox draws the world a SECOND time, from the sky camera, and
    // both passes spend the same per-frame dynamic vertex pool. Resetting
    // inside DrawWorld meant the second pass wiped the first one's accounting
    // and the budget guard then believed it had far more room than it did -
    // which is the flashing of section 8.9 reintroduced through the back door.
    g_nFrameVertsUsed = 0;
    g_nModelsSkippedBudget = 0;
    g_nStaticMeshDraws = 0;

    g_nSurfacesDrawn = 0;
    g_nSurfacesSkippedDisp = 0;
    g_nSurfacesSkippedSky = 0;
    g_nSurfacesSkippedNoMaterial = 0;
    g_nSurfacesSkippedTooBig = 0;
    g_nSurfacesSkippedNoDraw = 0;
    g_nTrianglesDrawn = 0;
    g_nBatches = 0;
    g_nLeavesVisited = 0;

    g_nDispDrawn = 0;
    g_nDispSkippedPvs = 0;
    g_nPropsDrawn = 0;
    g_nPropTriangles = 0;
    g_nPropDrawCalls = 0;
    g_nPropMaterialBinds = 0;
    g_nPropOpaqueMeshes = 0;
    g_nPropTranslucentMeshes = 0;
    g_nPropTranslucentProps = 0;
    g_nEntitiesDrawn = 0;
    g_nBrushEntitiesDrawn = 0;
    g_nBrushEntitiesCulled = 0;
    g_nBrushEntitiesVolume = 0;
    g_nBrushSurfacesDrawn = 0;
    g_nModelsSkippedPvs = 0;
    g_nSkinnedBatches = 0;
    g_nWeightedBatches = 0;
    g_flAmbientMin = 0.0f;
    g_flAmbientMax = 0.0f;
    g_nAmbientSampled = 0;
    g_nAmbientNeighborFallback = 0;
    g_nAmbientGreyFallback = 0;
    g_nModelLightsSet = 0;
    g_nModelLightsPvsCulled = 0;
    g_nModelLightsOccluded = 0;
    g_nModelLightsInCube = 0;
    g_nModelLightsFolded = 0;
    g_nModelsSpherical = 0;
    g_nModelsSunlit = 0;
    g_nModelsSunNoSkyLeaf = 0;
    g_nModelsSunOccluded = 0;
    g_nModelLightTraces = 0;
    g_nModelLightsResolved = 0;
    g_nStaticPropResolves = 0;
    g_nModelLightsDeferred = 0;
    g_flModelLightResolveMs = 0.0;

    g_flWorldDrawMs = 0.0;
    g_flPropDrawMs = 0.0;
}
//-----------------------------------------------------------------------------
// Draw a list of surface indices, batching consecutive ones that share a
// material and a lightmap page.
//
// Lifted out of DrawWorld unchanged so brush entities can use it. They are the
// same surfaces from the same array drawn with the same state - the only thing
// that differs is which indices are in the list and what the model matrix is
// while they are drawn.
//
// The caller owns the list and its order: this batches only ADJACENT entries,
// so an unsorted list still draws correctly but in more batches than it needs.
//-----------------------------------------------------------------------------
void DrawSurfaceList( IMatRenderContext *pRenderContext, worldbrushdata_t *pWorld,
                      const CUtlVector< int > &surfaces, int nMaxVerts,
                      int nMaxIndices )
{
    int i = 0;
    while ( i < surfaces.Count() )
    {
        SurfaceHandle_t surfID = SurfaceHandleFromIndex( surfaces[i], pWorld );
        const unsigned int nFlags = MSurf_Flags( surfID );

        if ( nFlags & SURFDRAW_HAS_DISP )
        {
            ++g_nSurfacesSkippedDisp;
            ++i;
            continue;
        }

        // Sky brushes are not sky. They are the shell the mapper drew to close
        // the level off, carrying a tools material that exists to tell the
        // compiler "sky goes here" - drawing it puts the editor's own texture
        // across the horizon, which is exactly what it used to do. The real
        // sky is six textures drawn around the camera; see sky_draw.
        if ( nFlags & SURFDRAW_SKY )
        {
            ++g_nSurfacesSkippedSky;
            ++i;
            continue;
        }

        if ( nFlags & SURFDRAW_NODRAW )
        {
            ++g_nSurfacesSkippedNoDraw;
            ++i;
            continue;
        }

        mtexinfo_t *pTexInfo = MSurf_TexInfo( surfID, pWorld );
        if ( !pTexInfo || !pTexInfo->material )
        {
            ++g_nSurfacesSkippedNoMaterial;
            ++i;
            continue;
        }

        const int nSortID = MSurf_MaterialSortID( surfID, pWorld );

        // How many consecutive surfaces share this sort id *and* fit in one
        // dynamic mesh. The vertex and index caps are the backend's
        // (8192/32768); overrunning them is the "geometry dropped" failure in
        // TESTING.md, so the batch is closed before it happens rather than
        // after.
        int nBatchEnd = i;
        int nBatchVerts = 0;
        int nBatchIndices = 0;
        while ( nBatchEnd < surfaces.Count() )
        {
            SurfaceHandle_t s = SurfaceHandleFromIndex( surfaces[nBatchEnd], pWorld );
            if ( MSurf_MaterialSortID( s, pWorld ) != nSortID )
                break;

            const unsigned int f = MSurf_Flags( s );
            if ( ( f & SURFDRAW_HAS_DISP ) || ( f & SURFDRAW_NODRAW ) ||
                 ( f & SURFDRAW_SKY ) )
                break;
            if ( MSurf_TexInfo( s, pWorld )->material != pTexInfo->material )
                break;

            const int nVerts = MSurf_VertCount( s );
            if ( nVerts < 3 )
                break;

            // A polygon fan of N vertices is (N-2) triangles.
            const int nIndices = ( nVerts - 2 ) * 3;
            if ( nBatchVerts + nVerts > nMaxVerts ||
                 nBatchIndices + nIndices > nMaxIndices )
                break;

            nBatchVerts += nVerts;
            nBatchIndices += nIndices;
            ++nBatchEnd;
        }

        if ( nBatchEnd == i )
        {
            // A single surface that does not fit at all.
            ++g_nSurfacesSkippedTooBig;
            ++i;
            continue;
        }

        const int nPage = SortIDToLightmapPage( nSortID );
        if ( nPage >= 0 )
            pRenderContext->BindLightmapPage( nPage );

        pRenderContext->Bind( pTexInfo->material );

        // MATERIAL_TRIANGLES with explicit indices rather than
        // MATERIAL_POLYGON, because a batch holds many polygons and the fan
        // has to restart at each one. The index pattern is the fan Source's
        // own world path builds.
        // The world spends the same per-frame dynamic budget the props and
        // entity models do, and it draws first. Accounted here so the models
        // that follow know what is actually left rather than assuming a full
        // buffer - otherwise they overcommit and the backend refuses, which is
        // the flashing this budget exists to stop.
        g_nFrameVertsUsed += nBatchVerts;

        IMesh *pMesh = pRenderContext->GetDynamicMesh();
        CMeshBuilder builder;
        builder.Begin( pMesh, MATERIAL_TRIANGLES, nBatchVerts, nBatchIndices );

        int nBaseVert = 0;
        for ( int s = i; s < nBatchEnd; ++s )
        {
            SurfaceHandle_t sID = SurfaceHandleFromIndex( surfaces[s], pWorld );
            const int nVertCount = MSurf_VertCount( sID );

            SurfaceCtx_t ctx;
            SetupSurfaceContext( ctx, sID, pWorld );

            const int nFirstVert = MSurf_FirstVertIndex( sID );
            const unsigned int nFirstNormal = MSurf_FirstVertNormal( sID, pWorld );
            const bool bBlend =
                ( MSurf_TexInfo( sID, pWorld )->texinfoFlags & TEXINFO_USING_BASETEXTURE2 ) != 0;

            for ( int v = 0; v < nVertCount; ++v )
            {
                const int nVertIndex = pWorld->vertindices[nFirstVert + v];
                const Vector &pos = pWorld->vertexes[nVertIndex].position;

                builder.Position3fv( pos.Base() );

                Vector2D uv;
                ComputeTextureCoordinate( sID, pWorld, pos, uv );
                builder.TexCoord2fv( 0, uv.Base() );

                ComputeLightmapCoordinate( ctx, sID, pWorld, pos, uv );
                builder.TexCoord2fv( 1, uv.Base() );

                if ( pWorld->vertnormals && pWorld->vertnormalindices &&
                     (int)( nFirstNormal + v ) < pWorld->numvertnormalindices )
                {
                    const unsigned short nNormal =
                        pWorld->vertnormalindices[nFirstNormal + v];
                    if ( (int)nNormal < pWorld->numvertnormals )
                        builder.Normal3fv( pWorld->vertnormals[nNormal].Base() );
                }

                if ( bBlend )
                    builder.Color4ub( 255, 255, 255, 0 );
                else
                    builder.Color4ub( 255, 255, 255, 255 );

                builder.AdvanceVertex();
            }

            for ( int t = 0; t < nVertCount - 2; ++t )
            {
                builder.FastIndex( nBaseVert );
                builder.FastIndex( nBaseVert + t + 1 );
                builder.FastIndex( nBaseVert + t + 2 );
            }

            nBaseVert += nVertCount;
            ++g_nSurfacesDrawn;
            g_nTrianglesDrawn += nVertCount - 2;
        }

        builder.End();
        pMesh->Draw();
        ++g_nBatches;

        i = nBatchEnd;
    }
}


//-----------------------------------------------------------------------------
// Which fog the next world pass uses.
//
// A pointer rather than a copy because DrawSky3D swaps it around its own calls
// and DrawWorld is what applies it - the 3D skybox draws the world a second
// time with a different camera AND a different fog, and the two have to stay
// together or the miniature is fogged for the playable level's distances.
const FogParams_t *g_pActiveFog = NULL;

//-----------------------------------------------------------------------------
// Hand the fog to the render context.
//
// Everything here exists already: the GX2 backend commits linear fog to
// VERTEX_SHADER_FOG_PARAMS and the colour to pixel constant 0, and the world,
// model and transition shaders all read them. Nothing was ever setting it from
// the map, so every surface drew with MATERIAL_FOG_NONE and the 3D skybox's
// far edge stayed crisp where it is meant to dissolve into the sky.
//
// MATERIAL_FOG_NONE rather than a start past the far plane for a disabled
// controller: the backend saturates the factor high for NONE, which is exactly
// "no fog" and costs nothing per vertex.
//-----------------------------------------------------------------------------
void ApplyFog( IMatRenderContext *pRenderContext, const FogParams_t &fog )
{
    if ( !pRenderContext )
        return;

    // end <= start is a degenerate range the backend would divide by; it also
    // describes a map that wants no fog, so treat it as one.
    if ( !fog.m_bEnabled || fog.m_flEnd <= fog.m_flStart )
    {
        pRenderContext->FogMode( MATERIAL_FOG_NONE );
        return;
    }

    pRenderContext->FogMode( MATERIAL_FOG_LINEAR );
    pRenderContext->FogStart( fog.m_flStart );
    pRenderContext->FogEnd( fog.m_flEnd );
    pRenderContext->FogColor3f( fog.m_vColor.x, fog.m_vColor.y,
                                fog.m_vColor.z );
}

//-----------------------------------------------------------------------------
void ApplyWorldFog( IMatRenderContext *pRenderContext )
{
    g_pActiveFog = &WorldFog();
    ApplyFog( pRenderContext, *g_pActiveFog );
}

//-----------------------------------------------------------------------------
void DrawWorld( IMatRenderContext *pRenderContext )
{
    const double flWorldStart = Plat_FloatTime();

    worldbrushdata_t *pWorld = WorldBrush();
    if ( !pWorld || !pRenderContext )
        return;

    int nWidth = 0, nHeight = 0;
    pRenderContext->GetRenderTargetDimensions( nWidth, nHeight );
    if ( nWidth <= 0 || nHeight <= 0 )
        return;

    const float flFovX = 75.0f;
    const float flAspect = (float)nWidth / (float)nHeight;
    const float flNear = 8.0f;
    const float flFar = 16384.0f;

    VMatrix proj, view, model;
    MatrixBuildPerspectiveX( proj, flFovX, flAspect, flNear, flFar );
    ComputeViewMatrix( &view, g_vecCameraOrigin, g_angCameraAngles );
    MatrixSetIdentity( model );

    pRenderContext->MatrixMode( MATERIAL_PROJECTION );
    pRenderContext->LoadMatrix( proj );
    pRenderContext->MatrixMode( MATERIAL_VIEW );
    pRenderContext->LoadMatrix( view );
    pRenderContext->MatrixMode( MATERIAL_MODEL );
    pRenderContext->LoadMatrix( model );

    // Whichever fog this pass is for. Set here rather than by the caller
    // because DrawSky3D calls straight back into this function.
    ApplyFog( pRenderContext, g_pActiveFog ? *g_pActiveFog : WorldFog() );

    //-------------------------------------------------------------------------
    // Gather.
    //-------------------------------------------------------------------------
    // New slots must start at a frame number no pass will ever use. EnsureCount
    // does not initialise them, and RecurseWorld skips a surface whose slot
    // already equals this pass's frame - so whatever the heap left there (a 1
    // or a 2 is common) silently dropped visible surfaces from the first pass
    // or two of a map. It showed as background01's first-frame census reading
    // 964 surfaces instead of 967 depending only on earlier allocations
    // (docs/ENGINE_BRINGUP.md 9.8). g_nVisFrame starts at 0 and is
    // pre-incremented, so -1 never matches.
    if ( g_SurfaceVisFrame.Count() < pWorld->numsurfaces )
    {
        const int nOld = g_SurfaceVisFrame.Count();
        g_SurfaceVisFrame.EnsureCount( pWorld->numsurfaces );
        for ( int i = nOld; i < pWorld->numsurfaces; ++i )
            g_SurfaceVisFrame[i] = -1;
    }
    g_VisibleSurfaces.RemoveAll();
    ++g_nVisFrame;

    if ( g_bFrustumEnabled || g_bPvsEnabled )
    {
        // The frustum has to be built from the same numbers the projection
        // matrix used, or culling and rasterisation disagree at the edges -
        // which shows up as surfaces popping in and out at the screen border
        // and nowhere else.
        //
        // With the frustum off, the tree is still walked the same way and only
        // the rejection changes; walking a different route in the reference
        // would let a traversal bug hide by being absent from both sides.
        Frustum_t frustum;
        if ( g_bFrustumEnabled )
        {
            GeneratePerspectiveFrustum( g_vecCameraOrigin, g_angCameraAngles,
                                        flNear, flFar, flFovX, flAspect, frustum );
        }
        else
        {
            // Planes so far away that R_CullBox never rejects.
            for ( int i = 0; i < FRUSTUM_NUMPLANES; ++i )
                frustum.SetPlane( i, PLANE_ANYZ, Vector( 0, 0, 1 ), -1.0e9f );
        }

        // PVS from the camera's own leaf. A camera in solid, or a map with no
        // vis, gets all-visible rather than nothing.
        const int nClusters = NumClusters();
        const unsigned char *pVis = NULL;
        if ( g_bPvsEnabled && nClusters > 0 )
        {
            g_ClusterVis.EnsureCount( ( nClusters + 7 ) >> 3 );
            const mleaf_t *pLeaf = PointInLeaf( pWorld, g_vecCameraOrigin );
            DecompressVis( pLeaf ? pLeaf->cluster : -1, g_ClusterVis.Base(),
                           g_ClusterVis.Count() );
            pVis = g_ClusterVis.Base();
        }

        // Props and entities are culled against the same set, after this.
        g_pCurrentVis = pVis;

        RecurseWorld( pWorld, pWorld->nodes, frustum, pVis );
    }
    else
    {
        // Everything, in index order. Useful for "what is actually in this
        // map", and NOT a valid reference for the PVS - see the note on the
        // toggles above.
        g_pCurrentVis = NULL;
        for ( int i = 0; i < pWorld->numsurfaces; ++i )
            g_VisibleSurfaces.AddToTail( i );
    }

    //-------------------------------------------------------------------------
    // Sort, so that surfaces sharing a material and lightmap page batch.
    //-------------------------------------------------------------------------
    g_pSortWorld = pWorld;
    if ( g_VisibleSurfaces.Count() > 1 )
    {
        qsort( g_VisibleSurfaces.Base(), g_VisibleSurfaces.Count(),
               sizeof( int ), VisibleSurfaceCompare );
    }

    //-------------------------------------------------------------------------
    // Draw, batching consecutive surfaces that share a sort id.
    //-------------------------------------------------------------------------
    const int nMaxVerts = pRenderContext->GetMaxVerticesToRender( NULL );
    const int nMaxIndices = pRenderContext->GetMaxIndicesToRender();

    DrawSurfaceList( pRenderContext, pWorld, g_VisibleSurfaces, nMaxVerts,
                     nMaxIndices );

    g_flWorldDrawMs += ( Plat_FloatTime() - flWorldStart ) * 1000.0;
}

//-----------------------------------------------------------------------------
// One tessellated displacement, uploaded once.
//
// Displacements never move and never change, so they belong on the GPU exactly
// like static prop geometry does (section 8.9). Building them per frame would
// put terrain back into the dynamic pool that static meshes just emptied.
//-----------------------------------------------------------------------------
struct DispMesh_t
{
    IMesh     *m_pMesh;
    IMaterial *m_pMaterial;
    int        m_nSortID;        // for the lightmap page
    int        m_nIndexCount;
    Vector     m_vMins;
    Vector     m_vMaxs;
};

CUtlVector< DispMesh_t > g_DispMeshes;
//-----------------------------------------------------------------------------
// Turn every displacement into geometry.
//
// A displacement is a base face quad plus a (2^power + 1) square grid of
// offsets. Each grid point starts as a bilinear blend of the four corners and
// is then pushed along its own stored direction by its own stored distance.
//
// The corner the grid starts from is NOT the face's first vertex - it is
// whichever face corner is nearest ddispinfo_t::startPosition, and the rest
// follow in the face's winding order from there. Getting that wrong does not
// fail, it produces terrain that is rotated or mirrored in place and still
// looks like plausible terrain, which is the hardest kind of wrong to spot.
//-----------------------------------------------------------------------------
void BuildDisplacements( IMatRenderContext *pRenderContext )
{
    for ( int i = 0; i < g_DispMeshes.Count(); ++i )
    {
        if ( g_DispMeshes[i].m_pMesh )
            pRenderContext->DestroyStaticMesh( g_DispMeshes[i].m_pMesh );
    }
    g_DispMeshes.RemoveAll();

    worldbrushdata_t *pWorld = WorldBrush();
    if ( !pWorld || !pRenderContext )
        return;

    const int nDisps = DispInfoCount();
    if ( nDisps <= 0 )
        return;

    int nBuilt = 0, nSkipped = 0;

    for ( int d = 0; d < nDisps; ++d )
    {
        const ddispinfo_t *pInfo = DispInfo( d );
        if ( !pInfo )
            continue;

        const int nFace = (int)pInfo->m_iMapFace;
        if ( nFace < 0 || nFace >= pWorld->numsurfaces )
        {
            ++nSkipped;
            continue;
        }

        SurfaceHandle_t surfID = SurfaceHandleFromIndex( nFace, pWorld );

        // A displacement's base face is always a quad. Anything else means the
        // face index is wrong, not that the map is unusual.
        if ( MSurf_VertCount( surfID ) != 4 )
        {
            ++nSkipped;
            continue;
        }

        mtexinfo_t *pTexInfo = MSurf_TexInfo( surfID, pWorld );
        if ( !pTexInfo || !pTexInfo->material )
        {
            ++nSkipped;
            continue;
        }

        // The four corners, in the face's own winding.
        Vector corner[4];
        const int nFirstVert = MSurf_FirstVertIndex( surfID );
        for ( int c = 0; c < 4; ++c )
        {
            const int nIdx = pWorld->vertindices[nFirstVert + c];
            corner[c] = pWorld->vertexes[nIdx].position;
        }

        // Rotate so corner[0] is the one nearest startPosition. Compared by
        // squared distance against a generous threshold rather than exactly:
        // startPosition is stored as floats written by the compiler and does
        // not always land exactly on the vertex it names.
        int nStart = 0;
        float flBest = ( corner[0] - pInfo->startPosition ).LengthSqr();
        for ( int c = 1; c < 4; ++c )
        {
            const float flDist = ( corner[c] - pInfo->startPosition ).LengthSqr();
            if ( flDist < flBest )
            {
                flBest = flDist;
                nStart = c;
            }
        }

        Vector c0 = corner[( nStart + 0 ) & 3];
        Vector c1 = corner[( nStart + 1 ) & 3];
        Vector c2 = corner[( nStart + 2 ) & 3];
        Vector c3 = corner[( nStart + 3 ) & 3];

        const int nPower = pInfo->power;
        if ( nPower < 2 || nPower > 4 )
        {
            ++nSkipped;
            continue;
        }

        const int nSide = ( 1 << nPower ) + 1;
        const int nVerts = nSide * nSide;
        const int nTris = ( nSide - 1 ) * ( nSide - 1 ) * 2;
        const int nIndices = nTris * 3;

        // One flat normal for the whole displacement, from the base quad.
        // Terrain is lightmapped, so the normal is not what shades it - the
        // lightmap is - and a per-vertex normal would cost a second pass over
        // the grid for no visible difference at this stage.
        Vector vNormal = CrossProduct( c1 - c0, c3 - c0 );
        VectorNormalize( vNormal );

        SurfaceCtx_t ctx;
        SetupSurfaceContext( ctx, surfID, pWorld );

        IMesh *pMesh = pRenderContext->CreateStaticMesh(
            VERTEX_POSITION | VERTEX_NORMAL | VERTEX_COLOR |
            VERTEX_TEXCOORD_SIZE( 0, 2 ) | VERTEX_TEXCOORD_SIZE( 1, 2 ),
            "HL2U_disp" );
        if ( !pMesh )
        {
            ++nSkipped;
            continue;
        }

        Vector vMins( 1.0e9f, 1.0e9f, 1.0e9f );
        Vector vMaxs( -1.0e9f, -1.0e9f, -1.0e9f );

        CMeshBuilder builder;
        builder.Begin( pMesh, MATERIAL_TRIANGLES, nVerts, nIndices );

        for ( int row = 0; row < nSide; ++row )
        {
            const float t = (float)row / (float)( nSide - 1 );

            // Down the two opposite edges, then across between them. This is
            // the order the disp vert array is stored in, so the grid index
            // below is a straight walk rather than a transpose.
            const Vector vLeft = c0 + ( c1 - c0 ) * t;
            const Vector vRight = c3 + ( c2 - c3 ) * t;

            for ( int col = 0; col < nSide; ++col )
            {
                const float s = (float)col / (float)( nSide - 1 );

                Vector vPos = vLeft + ( vRight - vLeft ) * s;

                const CDispVert *pDispVert =
                    DispVert( pInfo->m_iDispVertStart + row * nSide + col );
                if ( pDispVert )
                    vPos += pDispVert->m_vVector * pDispVert->m_flDist;

                vMins = vMins.Min( vPos );
                vMaxs = vMaxs.Max( vPos );

                builder.Position3fv( vPos.Base() );
                builder.Normal3fv( vNormal.Base() );

                // Texture and lightmap coordinates come from the base face's
                // projection of the DISPLACED position, which is what Source
                // does - the texture follows the terrain rather than being
                // stretched flat across the original quad.
                Vector2D uv;
                ComputeTextureCoordinate( surfID, pWorld, vPos, uv );
                builder.TexCoord2fv( 0, uv.Base() );

                ComputeLightmapCoordinate( ctx, surfID, pWorld, vPos, uv );
                builder.TexCoord2fv( 1, uv.Base() );

                // Vertex alpha is the terrain blend weight, not decoration.
                // Displacements commonly use a two-texture material
                // (WorldVertexTransition - rock under grass, sand under mud)
                // and CDispVert::m_flAlpha is what says which one shows at
                // this grid point. Hardcoding 255 paints every blended
                // displacement entirely as one of its two textures.
                const float flAlpha = pDispVert ? pDispVert->m_flAlpha : 255.0f;
                int nAlpha = (int)( flAlpha + 0.5f );
                if ( nAlpha < 0 )   nAlpha = 0;
                if ( nAlpha > 255 ) nAlpha = 255;

                builder.Color4ub( 255, 255, 255, (unsigned char)nAlpha );
                builder.AdvanceVertex();
            }
        }

        for ( int row = 0; row < nSide - 1; ++row )
        {
            for ( int col = 0; col < nSide - 1; ++col )
            {
                const int nBase = row * nSide + col;

                builder.FastIndex( (unsigned short)( nBase ) );
                builder.FastIndex( (unsigned short)( nBase + nSide ) );
                builder.FastIndex( (unsigned short)( nBase + 1 ) );

                builder.FastIndex( (unsigned short)( nBase + 1 ) );
                builder.FastIndex( (unsigned short)( nBase + nSide ) );
                builder.FastIndex( (unsigned short)( nBase + nSide + 1 ) );
            }
        }

        builder.End();

        DispMesh_t out;
        out.m_pMesh = pMesh;
        out.m_pMaterial = pTexInfo->material;
        out.m_nSortID = MSurf_MaterialSortID( surfID, pWorld );
        out.m_nIndexCount = nIndices;
        out.m_vMins = vMins;
        out.m_vMaxs = vMaxs;
        g_DispMeshes.AddToTail( out );
        ++nBuilt;
    }

    Msg( "HL2U: world: displacements %d built, %d skipped\n", nBuilt, nSkipped );
}

//-----------------------------------------------------------------------------
// Draw the displacements. Frustum-culled by their own tessellated bounds,
// which are the real ones - the base face's bounds do not include the offsets
// and a displaced hillside can reach a long way off its own quad.
//-----------------------------------------------------------------------------
void DrawDisplacements( IMatRenderContext *pRenderContext )
{
    if ( !pRenderContext || g_DispMeshes.Count() == 0 )
        return;

    int nWidth = 0, nHeight = 0;
    pRenderContext->GetRenderTargetDimensions( nWidth, nHeight );
    if ( nWidth <= 0 || nHeight <= 0 )
        return;

    Frustum_t frustum;
    if ( g_bFrustumEnabled )
    {
        GeneratePerspectiveFrustum( g_vecCameraOrigin, g_angCameraAngles,
                                    8.0f, 16384.0f, 75.0f,
                                    (float)nWidth / (float)nHeight, frustum );
    }

    worldbrushdata_t *pWorld = WorldBrush();

    for ( int i = 0; i < g_DispMeshes.Count(); ++i )
    {
        const DispMesh_t &disp = g_DispMeshes[i];
        if ( !disp.m_pMesh || !disp.m_pMaterial )
            continue;

        if ( g_bFrustumEnabled && R_CullBox( disp.m_vMins, disp.m_vMaxs, frustum ) )
            continue;

        // Displacements are built once into their own mesh list and were
        // never tested against the PVS - only the frustum. World surfaces
        // are culled by the tree walk and props are culled above, which left
        // terrain as the one category that crossed between regions: the sky
        // pass drew the playable level's hillsides at full size around the
        // miniature, and the main pass returned the favour. That is the
        // floating rock shelf in the sky.
        if ( g_pCurrentVis && pWorld && pWorld->nodes &&
             !BoxVisibleInPvs( pWorld->nodes, disp.m_vMins, disp.m_vMaxs,
                               g_pCurrentVis ) )
        {
            ++g_nDispSkippedPvs;
            continue;
        }

        const int nPage = SortIDToLightmapPage( disp.m_nSortID );
        if ( nPage >= 0 )
            pRenderContext->BindLightmapPage( nPage );

        pRenderContext->Bind( disp.m_pMaterial );
        disp.m_pMesh->Draw();

        ++g_nDispDrawn;
    }
}

//-----------------------------------------------------------------------------
// One resolved model pointer per prop model index. See the note in the header.
CUtlVector< const CStudioModel * > g_PropModelCache;

// The same, per map entity, indexed by entity index so a lookup is an array
// read. Entries for non-drawable entities stay NULL.
CUtlVector< const CStudioModel * > g_EntityModelCache;

//-----------------------------------------------------------------------------
void BuildPropModelCache()
{
    g_PropModelCache.RemoveAll();

    const int nModels = StaticPropModelCount();
    g_PropModelCache.EnsureCapacity( nModels );

    int nResolved = 0;
    for ( int i = 0; i < nModels; ++i )
    {
        const char *pszModel = StaticPropModelName( i );
        const CStudioModel *pModel = pszModel ? LoadModel( NULL, pszModel ) : NULL;
        g_PropModelCache.AddToTail( pModel );
        if ( pModel )
            ++nResolved;
    }

    Msg( "HL2U: world: prop model cache - %d of %d resolved\n",
         nResolved, nModels );
}

//-----------------------------------------------------------------------------
void BuildEntityModelCache( IFileSystem *pFileSystem )
{
    g_EntityModelCache.RemoveAll();

    const int nEntities = EntityCount();
    g_EntityModelCache.EnsureCapacity( nEntities );

    int nLoaded = 0, nFailed = 0;
    for ( int e = 0; e < nEntities; ++e )
    {
        const MapEntity_t *pEnt = Entity( e );
        const CStudioModel *pModel = NULL;

        if ( pEnt && pEnt->m_bDrawable )
        {
            // Same cache as the static props use - a map places the same
            // physics prop dozens of times, and LoadModel returns the existing
            // one rather than reading the files again.
            pModel = LoadModel( pFileSystem, pEnt->m_Model.Get() );
            if ( pModel )
                ++nLoaded;
            else
                ++nFailed;
        }

        g_EntityModelCache.AddToTail( pModel );
    }

    Msg( "HL2U: ent: models %d resolved, %d failed\n", nLoaded, nFailed );
}

//-----------------------------------------------------------------------------
//-----------------------------------------------------------------------------
// Put the camera where the model fills the frame, aimed where it was asked to
// aim.
//
// The pitch used to be a flat 15 degrees down from chest height, which frames
// a crate and points at the shins of anything tall - the first look at a
// citizen's face produced a photograph of their jeans. The pitch is now
// derived from the two points instead of assumed, so the aim point is on the
// centre of the screen whatever the model's proportions.
//
// flDistScale and flAimFrac come from the lookat keyword; see the header.
//-----------------------------------------------------------------------------
void FrameModel( const Vector &vOrigin, const QAngle &angModel,
                 const CStudioModel *pModel,
                 float flDistScale, float flAimFrac, float flYawOffset )
{
    const Vector vMins = pModel ? pModel->m_vMins : Vector( -16, -16, 0 );
    const Vector vMaxs = pModel ? pModel->m_vMaxs : Vector( 16, 16, 64 );

    const float flSize = vMaxs.DistTo( vMins );
    const float flBack = ( flSize > 32.0f ? flSize : 32.0f ) * 1.6f * flDistScale;

    // Aim at a height chosen as a fraction of the model, so 0.5 is the middle
    // and 0.9 is a head.
    const float flAimZ = vMins.z + ( vMaxs.z - vMins.z ) * flAimFrac;
    const Vector vTarget = vOrigin + Vector( 0.0f, 0.0f, flAimZ );

    // Stand in FRONT of the model, not at a fixed compass direction.
    //
    // A citizen faces wherever the mapper turned them, so a camera parked at
    // -x photographs whichever side of the head happens to point that way -
    // which is how the first look at a face came out in profile. The model's
    // own yaw is right there in the entity, so use it.
    // The yaw offset is not a fudge factor - it is the only honest way to
    // aim at a model whose BIND POSE does not face +x, and every Half-Life 2
    // character is one. Measured from female_07's mesh: in the head band the
    // x extent is symmetric (-4.2..4.2, ear to ear) and the y extent is not
    // (-5.4..4.6, nose to skull), so the reference pose faces -y. Props are
    // authored facing +x as expected - bench01a is symmetric on both axes with
    // its long side along y - so this only ever applies to characters.
    //
    // It stops being needed the moment the skeleton is posed by an animation,
    // because an animation's root bone is what turns a character to face their
    // entity yaw. Until then a citizen stands 90 degrees off wherever the
    // mapper pointed them, and that is a missing feature rather than a
    // transform bug. See docs/WORLD.md section 9.9.6.
    QAngle angAim = angModel;
    angAim.y += flYawOffset;

    Vector vForward, vRight, vUp;
    AngleVectors( angAim, &vForward, &vRight, &vUp );

    const float flEyeZ = vMins.z + ( vMaxs.z - vMins.z ) * 0.5f;
    const Vector vEye = vOrigin + vForward * flBack + Vector( 0.0f, 0.0f, flEyeZ );

    const Vector vDelta = vTarget - vEye;
    const float flFlat = sqrtf( vDelta.x * vDelta.x + vDelta.y * vDelta.y );

    QAngle ang( 0.0f, 0.0f, 0.0f );
    // Source pitch is positive DOWNWARDS, hence the negation.
    ang.x = -RAD2DEG( atan2f( vDelta.z, flFlat > 0.001f ? flFlat : 0.001f ) );
    ang.y = RAD2DEG( atan2f( vDelta.y, vDelta.x ) );

    SetCamera( vEye, ang );
    SetCameraFrozen( true );
}

//-----------------------------------------------------------------------------
bool PointCameraAtProp( const char *pszModelSubstring )
{
    if ( !pszModelSubstring || !pszModelSubstring[0] )
        return false;

    // "male,0.35,0.92" - substring, then optional distance scale and aim
    // height. Packed into one token with commas because the hl2u_map.txt
    // tokeniser splits on whitespace and a face needs both knobs.
    char szMatch[128];
    V_strncpy( szMatch, pszModelSubstring, sizeof( szMatch ) );

    float flDistScale = 1.0f;
    float flAimFrac = 0.5f;
    float flYawOffset = 0.0f;

    // Split on commas, in order: distance scale, aim height, yaw offset.
    //
    // The terminator goes in ONCE, to end the match substring. Doing it every
    // time round the loop consumes the first character of each field, which is
    // silent for "0.94" (.94 parses the same) and fatal for "-90" (the sign is
    // eaten, leaving +90). That made a correct measurement of the model's
    // facing look wrong and nearly got the measurement rewritten instead of
    // the parser.
    char *pField = strchr( szMatch, ',' );
    if ( pField )
    {
        *pField++ = '\0';

        float *pOut[3] = { &flDistScale, &flAimFrac, &flYawOffset };
        for ( int f = 0; f < 3 && pField && *pField; ++f )
        {
            char *pNext = strchr( pField, ',' );
            if ( pNext )
                *pNext++ = '\0';
            *pOut[f] = (float)atof( pField );
            pField = pNext;
        }
    }
    if ( flDistScale <= 0.0f )
        flDistScale = 1.0f;
    pszModelSubstring = szMatch;

    const int nProps = StaticPropCount();
    for ( int p = 0; p < nProps; ++p )
    {
        const StaticProp_t *pProp = StaticProp( p );
        if ( !pProp )
            continue;

        const char *pszModel = StaticPropModelName( pProp->m_nModelIndex );
        if ( !pszModel || !Q_stristr( pszModel, pszModelSubstring ) )
            continue;

        const CStudioModel *pModel =
            g_PropModelCache.IsValidIndex( pProp->m_nModelIndex )
                ? g_PropModelCache[ pProp->m_nModelIndex ] : NULL;

        FrameModel( pProp->m_vOrigin, pProp->m_angAngles, pModel,
                    flDistScale, flAimFrac, flYawOffset );

        Msg( "HL2U: world: lookat '%s' -> prop %d at (%.0f %.0f %.0f)\n",
             pszModel, p, pProp->m_vOrigin.x, pProp->m_vOrigin.y,
             pProp->m_vOrigin.z );
        return true;
    }

    // Then map entities, which is where the NPCs are. Searched after the
    // static props only because props were here first; a name that matches
    // both finds the prop.
    const int nEntities = EntityCount();
    for ( int e = 0; e < nEntities; ++e )
    {
        const MapEntity_t *pEnt = Entity( e );
        if ( !pEnt || !pEnt->m_bDrawable )
            continue;

        // Match on either the model path or the classname, so both
        // "lookat male_01" and "lookat npc_citizen" work - the classname is
        // usually what you know.
        if ( !Q_stristr( pEnt->m_Model.Get(), pszModelSubstring ) &&
             !Q_stristr( pEnt->m_Classname.Get(), pszModelSubstring ) )
            continue;

        const CStudioModel *pEntModel =
            g_EntityModelCache.IsValidIndex( e ) ? g_EntityModelCache[e] : NULL;
        FrameModel( pEnt->m_vOrigin, pEnt->m_angAngles, pEntModel,
                    flDistScale, flAimFrac, flYawOffset );

        Msg( "HL2U: world: lookat entity %d '%s' model '%s' at (%.0f %.0f %.0f)\n",
             e, pEnt->m_Classname.Get(), pEnt->m_Model.Get(),
             pEnt->m_vOrigin.x, pEnt->m_vOrigin.y, pEnt->m_vOrigin.z );
        return true;
    }

    // Nothing matched. Say what is actually here rather than only that the
    // search failed - the usual cause is a guess at the model path.
    Warning( "HL2U: world: lookat '%s' matched nothing. Models in this map:\n",
             pszModelSubstring );
    const int nModels = StaticPropModelCount();
    for ( int i = 0; i < nModels; ++i )
    {
        const char *pszModel = StaticPropModelName( i );
        if ( pszModel )
            Msg( "HL2U: world:   %s\n", pszModel );
    }
    return false;
}

//-----------------------------------------------------------------------------
// One thing to draw this frame: a model, where it is, and how far away.
//
// Static props and map entities share this list rather than each keeping their
// own. That is not tidiness - it is required for the translucent pass to be
// correct. Sorting props among themselves and entities among themselves gives
// two individually-ordered sequences that are still wrong with respect to each
// other, and the bug that produces looks exactly like no sorting at all.
//-----------------------------------------------------------------------------
struct VisibleModel_t
{
    const CStudioModel *m_pModel;
    Vector              m_vOrigin;
    QAngle              m_angAngles;
    float               m_flDistSq;

    // Where in its idle this instance stands relative to the model's shared
    // cycle, 0..1. A hash of the placement, so it is stable run to run and
    // two copies of one model get different values (HashInstancePhase).
    float               m_flPosePhase;

    // The six-sided ambient cube this instance stands in, resolved from the
    // leaf it occupies. Sampled at gather time rather than at draw time
    // because a model is drawn twice - once for its opaque meshes and once for
    // its translucent ones - and the answer cannot change between them.
    Vector4D            m_AmbientCube[6];

    // The local lights reaching it, chosen the same way and for the same
    // reason. Choosing them at DRAW time cost 11 ms a frame on
    // d1_trainstation_01: 1273 world lights scored against every instance, and
    // then scored again for the translucent pass.
    LightDesc_t         m_Lights[4];
    int                 m_nLights;
};

CUtlVector< VisibleModel_t > g_VisibleModels;

//-----------------------------------------------------------------------------
// Nearest first.
//
// Sorted this way round rather than back-to-front because the opaque pass wants
// near-to-far - it spends the vertex budget on what is closest, and early-Z
// rejects more - and the translucent pass gets its back-to-front order by
// walking the same array backwards. One sort, both orders.
//-----------------------------------------------------------------------------
int VisibleModelCompare( const void *a, const void *b )
{
    const float flA = ( (const VisibleModel_t *)a )->m_flDistSq;
    const float flB = ( (const VisibleModel_t *)b )->m_flDistSq;
    if ( flA < flB ) return -1;
    if ( flA > flB ) return 1;
    return 0;
}
//-----------------------------------------------------------------------------
// A model's lighting: an ambient cube plus up to four local lights.
//
// A model has no lightmap. Source shades it from a six-sided ambient cube and
// up to four LightDesc_t, and everything from here to ResolveModelLighting is
// how the engine arrives at those for one model - transcribed from
// engine/lightcache.cpp and engine/l_studio.cpp rather than approximated,
// because every approximation this section has had was wrong in a way that
// only showed on screen (docs/WORLD.md 9.14). This whole block goes when the
// engine's own lightcache.cpp runs (ENGINE_BRINGUP 9.4 tasks 9-10).
//-----------------------------------------------------------------------------
const int kMaxModelLights = 4;      // r_worldlights default (lightcache.cpp:259)

// r_worldlightmin's default (lightcache.cpp:261): "about 1/256".
const float kWorldLightMin = 0.0002f;

// lightcache.cpp:288 - "Use standard RGB to gray conversion".
const Vector s_Grayscale( 0.299f, 0.587f, 0.114f );

// LightIntensityFlags_t (lightcache.cpp:114).
enum
{
    LIGHT_NO_OCCLUSION_CHECK = 0x1,
    LIGHT_NO_RADIUS_CHECK = 0x2,
};

//-----------------------------------------------------------------------------
// Engine_WorldLightDistanceFalloff, transcribed (engine/l_studio.cpp:447).
//
// One formula per type, which is the thing the first version here got wrong:
// emit_surface is plain inverse square and ignores the stored coefficients,
// emit_skylight does not fall off, and only point and spot use c/l/q (WORLD.md
// 9.14.3). The coefficients are the ones bsp_load.cpp's Mod_LoadWorldlights
// fixup leaves - a point or spot that stated none gets quadratic 1.
//-----------------------------------------------------------------------------
float Engine_WorldLightDistanceFalloff( const dworldlight_t *wl, const Vector &delta,
                                        bool bNoRadiusCheck )
{
    float falloff;

    switch ( wl->type )
    {
    case emit_surface:
        // Cull out stuff that's too far
        if ( wl->radius != 0 )
        {
            if ( DotProduct( delta, delta ) > ( wl->radius * wl->radius ) )
                return 0.0f;
        }
        return InvRSquared( delta );

    case emit_skylight:
        return 1.f;

    case emit_quakelight:
        // X - r;
        falloff = wl->linear_attn - FastSqrt( DotProduct( delta, delta ) );
        if ( falloff < 0 )
            return 0.f;
        return falloff;

    case emit_skyambient:
        return 1.f;

    case emit_point:
    case emit_spotlight:    // directional & positional
    {
        float dist2, dist;

        dist2 = DotProduct( delta, delta );
        dist = FastSqrt( dist2 );

        // Cull out stuff that's too far
        if ( !bNoRadiusCheck && ( wl->radius != 0 ) && ( dist > wl->radius ) )
            return 0.f;

        return 1.f / ( wl->constant_attn + wl->linear_attn * dist +
                       wl->quadratic_attn * dist2 );
    }

    default:
        // Bug: need to return an error
        break;
    }
    return 1.f;
}

//-----------------------------------------------------------------------------
// Engine_WorldLightAngle, transcribed (engine/l_studio.cpp:519). ON_EPSILON is
// bspfile.h's 0.1.
//-----------------------------------------------------------------------------
float Engine_WorldLightAngle( const dworldlight_t *wl, const Vector &lnormal,
                              const Vector &snormal, const Vector &delta )
{
    float dot, dot2, ratio = 0;

    switch ( wl->type )
    {
    case emit_surface:
        dot = DotProduct( snormal, delta );
        if ( dot < 0 )
            return 0;

        dot2 = -DotProduct( delta, lnormal );
        if ( dot2 <= ON_EPSILON / 10 )
            return 0; // behind light surface

        return dot * dot2;

    case emit_point:
        dot = DotProduct( snormal, delta );
        if ( dot < 0 )
            return 0;
        return dot;

    case emit_spotlight:
        dot = DotProduct( snormal, delta );
        if ( dot < 0 )
            return 0;

        dot2 = -DotProduct( delta, lnormal );
        if ( dot2 <= wl->stopdot2 )
            return 0; // outside light cone

        ratio = dot;
        if ( dot2 >= wl->stopdot )
            return ratio;   // inside inner cone

        if ( ( wl->exponent == 1 ) || ( wl->exponent == 0 ) )
        {
            ratio *= ( dot2 - wl->stopdot2 ) / ( wl->stopdot - wl->stopdot2 );
        }
        else
        {
            ratio *= pow( ( dot2 - wl->stopdot2 ) / ( wl->stopdot - wl->stopdot2 ),
                          wl->exponent );
        }
        return ratio;

    case emit_skylight:
        dot2 = -DotProduct( snormal, lnormal );
        if ( dot2 < 0 )
            return 0;
        return dot2;

    case emit_quakelight:
        // linear falloff
        dot = DotProduct( snormal, delta );
        if ( dot < 0 )
            return 0;
        return dot;

    case emit_skyambient:
        // not supported
        return 1;

    default:
        // Bug: need to return an error
        break;
    }
    return 0;
}

//-----------------------------------------------------------------------------
// WorldLightToMaterialLight, transcribed (engine/l_studio.cpp:176): what the
// engine hands the material system for each chosen world light.
//
// The earlier port uploaded everything that was not the sun as a point light
// with the light's raw coefficients - which for an emit_surface light are all
// zero. Valve makes a surface light a 180-degree spot with quadratic 1, and
// a light stating no attenuation at all constant 1.
//-----------------------------------------------------------------------------
#define MIN_LIGHT_VALUE 0.03f

bool WorldLightToMaterialLight( const dworldlight_t *pWorldLight, LightDesc_t &light )
{
    // BAD
    light.m_Attenuation0 = 0.0f;
    light.m_Attenuation1 = 0.0f;
    light.m_Attenuation2 = 0.0f;

    switch ( pWorldLight->type )
    {
    case emit_spotlight:
        light.m_Type = MATERIAL_LIGHT_SPOT;
        light.m_Attenuation0 = pWorldLight->constant_attn;
        light.m_Attenuation1 = pWorldLight->linear_attn;
        light.m_Attenuation2 = pWorldLight->quadratic_attn;
        light.m_Theta = 2.0 * acos( pWorldLight->stopdot );
        light.m_Phi = 2.0 * acos( pWorldLight->stopdot2 );
        light.m_ThetaDot = pWorldLight->stopdot;
        light.m_PhiDot = pWorldLight->stopdot2;
        light.m_Falloff = pWorldLight->exponent ? pWorldLight->exponent : 1.0f;
        break;

    case emit_surface:
        // A 180 degree spotlight
        light.m_Type = MATERIAL_LIGHT_SPOT;
        light.m_Attenuation2 = 1.0;
        light.m_Theta = M_PI;
        light.m_Phi = M_PI;
        light.m_ThetaDot = 0.0f;
        light.m_PhiDot = 0.0f;
        light.m_Falloff = 1.0f;
        break;

    case emit_point:
        light.m_Type = MATERIAL_LIGHT_POINT;
        light.m_Attenuation0 = pWorldLight->constant_attn;
        light.m_Attenuation1 = pWorldLight->linear_attn;
        light.m_Attenuation2 = pWorldLight->quadratic_attn;
        break;

    case emit_skylight:
        light.m_Type = MATERIAL_LIGHT_DIRECTIONAL;
        break;

    // NOTE: Can't do quake lights in hardware (x-r factor)
    case emit_quakelight:   // not supported
    case emit_skyambient:   // doesn't factor into local lighting
        // skip these
        return false;
    }

    // No attenuation case..
    if ( ( light.m_Attenuation0 == 0.0f ) && ( light.m_Attenuation1 == 0.0f ) &&
         ( light.m_Attenuation2 == 0.0f ) )
    {
        light.m_Attenuation0 = 1.0f;
    }

    // renormalize light intensity...
    light.m_Position = pWorldLight->origin;
    light.m_Direction = pWorldLight->normal;
    light.m_Color[0] = pWorldLight->intensity[0];
    light.m_Color[1] = pWorldLight->intensity[1];
    light.m_Color[2] = pWorldLight->intensity[2];

    // Make it stop when the lighting gets to min%...
    float intensity = sqrtf( DotProduct( light.m_Color, light.m_Color ) );

    // Compute the light range based on attenuation factors
    if ( pWorldLight->radius != 0 )
    {
        light.m_Range = pWorldLight->radius;
    }
    else
    {
        // FALLBACK: older lights use this
        if ( light.m_Attenuation2 == 0.0f )
        {
            if ( light.m_Attenuation1 == 0.0f )
            {
                light.m_Range = sqrtf( FLT_MAX );
            }
            else
            {
                light.m_Range = ( intensity / MIN_LIGHT_VALUE - light.m_Attenuation0 ) /
                                light.m_Attenuation1;
            }
        }
        else
        {
            float a = light.m_Attenuation2;
            float b = light.m_Attenuation1;
            float c = light.m_Attenuation0 - intensity / MIN_LIGHT_VALUE;
            float discrim = b * b - 4 * a * c;
            if ( discrim < 0.0f )
            {
                light.m_Range = sqrtf( FLT_MAX );
            }
            else
            {
                light.m_Range = ( -b + sqrtf( discrim ) ) / ( 2.0f * a );
                if ( light.m_Range < 0 )
                    light.m_Range = 0;
            }
        }
    }

    light.m_Flags = LIGHTTYPE_OPTIMIZATIONFLAGS_DERIVED_VALUES_CALCED;
    if ( light.m_Attenuation0 != 0.0f )
        light.m_Flags |= LIGHTTYPE_OPTIMIZATIONFLAGS_HAS_ATTENUATION0;
    if ( light.m_Attenuation1 != 0.0f )
        light.m_Flags |= LIGHTTYPE_OPTIMIZATIONFLAGS_HAS_ATTENUATION1;
    if ( light.m_Attenuation2 != 0.0f )
        light.m_Flags |= LIGHTTYPE_OPTIMIZATIONFLAGS_HAS_ATTENUATION2;
    return true;
}

//-----------------------------------------------------------------------------
// Can a model at one point see a world light? Valve's rules, transcribed.
//
// The port's selection used to have no visibility test at all: the scoring
// above ranks by falloff and facing only, so on d1_trainstation_01 a prop
// inside the station, under a roof, still took the map's one emit_skylight -
// the sun - as its strongest light, and every indoor model looked sunlit.
//
// What Valve does for a model's static lighting is AddStaticLighting ->
// AddWorldLightToLightingState (engine/lightcache.cpp:1822, :1350), per light:
//
//   - style != 0 is animated and cached separately         (port: skipped)
//   - emit_surface with DWL_FLAGS_INAMBIENTCUBE is skipped when the leaf
//     ambient cube was used - vrad already baked it into that cube, so taking
//     it again as a local light counts it twice (lightcache.cpp:1855)
//   - only one skylight counts (m_LightingStateHasSkylight)
//   - FastRejectLightSource (lightcache.cpp:1310): a skylight is rejected
//     unless the LEAF the point is in has LEAF_FLAGS_SKY or LEAF_FLAGS_SKY2D
//     (vrad sets these on leaves that can see sky); every other light is
//     rejected unless its cluster is >= 0 and in the point's cluster PVS.
//     The skylight is deliberately not PVS-tested: vrad gives it cluster -1
//     (d1_trainstation_01's is), so a PVS test would drop the sun everywhere.
//   - LightIntensityAndDirectionAtPoint (lightcache.cpp:809/910): a skylight
//     counts only if a ray from the point, AGAINST the light's direction, out
//     to COORD_EXTENT * 1.74, hits a sky surface first; any other light only
//     if a ray from the point to the light is not blocked more than 8 units
//     short of it ("(1 - fraction) * dist > 8").
//
// Valve traces those rays against the collision BSP (g_pEngineTraceClient ->
// CM_BoxTrace, MASK_OPAQUE, world only). hl2u has no collision BSP - linking
// the vendored cmodel*.cpp drags in modelloader.cpp and with it every one of
// ENGINE_BRINGUP 3.3's port-vs-engine collisions (docs/WORLD.md 9.14.6) - so
// the rays here go through R_LightVec instead: Valve's own ray against the
// render BSP, vendored unmodified (engine/gl_rlight.cpp, hl2u_rlight), which
// Valve's ambient sampler uses for exactly this question ("did this ray reach
// the sky?", ComputeAmbientFromSurface). The differences from a brush trace
// are listed in docs/WORLD.md 9.14.6.
//-----------------------------------------------------------------------------

// What R_LightVec walks. The port has no world model_t (host_state.worldmodel
// is NULL, bsp_load.cpp), so R_LightVecUseModel is pointed at this for the
// duration of one trace and cleared straight after: nothing outside
// LightVecTrace ever sees it set, so it cannot dangle across a map unload.
model_t g_LightVecWorld;

SurfaceHandle_t LightVecTraceColour( const Vector &vStart, const Vector &vEnd,
                                     Vector &vColour )
{
    worldbrushdata_t *pWorld = WorldBrush();
    if ( !pWorld || !pWorld->nodes || pWorld != host_state.worldbrush )
    {
        vColour.Init( 0.0f, 0.0f, 0.0f );
        return SURFACE_HANDLE_INVALID;
    }

    g_LightVecWorld.brush.pShared = pWorld;
    g_LightVecWorld.brush.firstnode = 0;
    R_LightVecUseModel( &g_LightVecWorld );

    vColour.Init( 0.0f, 0.0f, 0.0f );
    const SurfaceHandle_t surfID = R_LightVec( vStart, vEnd, false, vColour );

    R_LightVecUseModel( NULL );
    g_LightVecWorld.brush.pShared = NULL;

    ++g_nModelLightTraces;
    return surfID;
}

SurfaceHandle_t LightVecTrace( const Vector &vStart, const Vector &vEnd )
{
    Vector vColour;
    return LightVecTraceColour( vStart, vEnd, vColour );
}

// Where a segment first enters a solid leaf of the render tree, as a fraction
// of the segment, or a value above 1 if it never does.
//
// The point-ray case of CM_RecursiveHullCheckImpl's descent (engine/
// cmodel.cpp:1921) - front child first, split at the plane crossing - asked
// of the render BSP's leaf contents instead of the collision BSP's brushes.
// It exists for one reason, given in SkyVisibleFrom: R_LightVec does not stop
// at solid, and Valve's trace does.
float FirstSolidLeafFrac( const mnode_t *pNode, float t0, float t1,
                          const Vector &vStart, const Vector &vDelta )
{
    while ( pNode )
    {
        if ( pNode->contents >= 0 )
            return ( pNode->contents & CONTENTS_SOLID ) ? t0 : 2.0f;

        const cplane_t *pPlane = pNode->plane;
        const float d0 = DotProduct( vStart, pPlane->normal ) - pPlane->dist;
        const float dd = DotProduct( vDelta, pPlane->normal );
        const float f0 = d0 + t0 * dd;
        const float f1 = d0 + t1 * dd;

        // Same side convention as PointInLeaf: <= 0 is children[1].
        if ( f0 > 0.0f && f1 > 0.0f )
        {
            pNode = pNode->children[0];
            continue;
        }
        if ( f0 <= 0.0f && f1 <= 0.0f )
        {
            pNode = pNode->children[1];
            continue;
        }

        const int nSide = ( f0 > 0.0f ) ? 0 : 1;
        const float tMid = t0 + ( t1 - t0 ) * ( f0 / ( f0 - f1 ) );

        const float tNear = FirstSolidLeafFrac( pNode->children[nSide], t0, tMid,
                                                vStart, vDelta );
        if ( tNear <= 1.0f )
            return tNear;

        pNode = pNode->children[nSide ^ 1];
        t0 = tMid;
    }
    return 2.0f;
}

// emit_skylight: LightIntensityAndDirectionAtPoint's "check to see if you can
// hit the sky texture". R_LightVec returns a sky surface only when the ray
// crossed one and hit no lit surface, so indoors the ceiling wins.
//
// One correction to how R_LightVec is used here. Valve's trace stops at the
// first solid it enters and asks whether THAT surface is sky. R_LightVec does
// not stop at solid: it walks the whole segment, and the sun's segment is
// COORD_EXTENT * 1.74 long, so a low sun's ray that leaves the world through
// the sky can go on to cross the planes of rooms elsewhere in the map, whose
// faces it would report as a hit (FindIntersectionSurfaceAtNode does not cull
// by facing). So the segment is cut two units past the first solid leaf it
// enters: the face it entered through is still crossed, and nothing beyond
// it is. Measured on d1_trainstation_01 this changes no instance's answer
// (13 of 19 sunlit around train002 with and without it); it is here because
// it is what Valve's trace does, not because a case was seen.
bool SkyVisibleFrom( const Vector &vPos, const Vector &vLightNormal )
{
    Vector vEnd;
    VectorMA( vPos, -COORD_EXTENT * 1.74f, vLightNormal, vEnd );

    worldbrushdata_t *pWorld = WorldBrush();
    if ( pWorld && pWorld->nodes )
    {
        const Vector vDelta = vEnd - vPos;
        const float flLength = vDelta.Length();
        const float flSolid = FirstSolidLeafFrac( pWorld->nodes, 0.0f, 1.0f,
                                                  vPos, vDelta );
        if ( flSolid <= 0.0f )
            return false;   // starts in solid; Valve's trace would start solid too
        if ( flSolid <= 1.0f && flLength > 0.0f )
        {
            const float flCut = flSolid + 2.0f / flLength;
            if ( flCut < 1.0f )
                VectorMA( vPos, flCut, vDelta, vEnd );
        }
    }

    const SurfaceHandle_t surfID = LightVecTrace( vPos, vEnd );
    return IS_SURF_VALID( surfID ) && ( MSurf_Flags( surfID ) & SURFDRAW_SKY );
}

// Every other light: the point -> light trace and Valve's 8-unit allowance
// (a light sits on or just off the surface that emits it, so a ray that
// stops right at the light has reached it). R_LightVec does not hand back
// the hit fraction, so it is recomputed from the hit surface's plane - which
// is exact, because R_LightVec only reports a surface where the ray crosses
// that surface's own plane.
//
// A SKY surface coming back is not a hit: R_LightVec records any sky face on
// a node plane the ray crosses without testing that the crossing lies on the
// face (FindIntersectionSurfaceAtNode), and returns it only when nothing lit
// was hit. For "can this ray reach the sky" that is its purpose; for "is
// anything between here and a lamp" it would be a false block.
bool LightOccluded( const Vector &vPos, const Vector &vLight )
{
    const SurfaceHandle_t surfID = LightVecTrace( vPos, vLight );
    if ( !IS_SURF_VALID( surfID ) || ( MSurf_Flags( surfID ) & SURFDRAW_SKY ) )
        return false;

    const Vector vDelta = vLight - vPos;
    const cplane_t &plane = MSurf_Plane( surfID );
    const float flDen = DotProduct( vDelta, plane.normal );

    float flFrac = 0.0f;
    if ( flDen > 1e-6f || flDen < -1e-6f )
        flFrac = ( plane.dist - DotProduct( vPos, plane.normal ) ) / flDen;
    flFrac = clamp( flFrac, 0.0f, 1.0f );

    return ( 1.0f - flFrac ) * vDelta.Length() > 8.0f;
}

// The point's cluster PVS, decompressed once per cluster and kept until the
// next point lands in a different one. Mirrors CM_ClusterPVS -> CM_Vis:
// cluster -1 (the point is in solid) sees NOTHING (CM_Vis memsets zero),
// which is the opposite of what DecompressVis does for its own callers - so
// that case is handled here rather than passed through. NULL means the map
// has no vis at all, and then every cluster counts as visible.
CUtlVector< unsigned char > g_ModelLightPvs;
int g_nModelLightPvsCluster = -2;

const unsigned char *ModelLightPvs( int nCluster )
{
    const int nClusters = NumClusters();
    if ( nClusters <= 0 )
        return NULL;

    const int nBytes = ( nClusters + 7 ) >> 3;
    if ( g_nModelLightPvsCluster == nCluster && g_ModelLightPvs.Count() == nBytes )
        return g_ModelLightPvs.Base();

    g_ModelLightPvs.SetCount( nBytes );
    if ( nCluster < 0 || nCluster >= nClusters )
        memset( g_ModelLightPvs.Base(), 0, nBytes );
    else
        DecompressVis( nCluster, g_ModelLightPvs.Base(), nBytes );

    g_nModelLightPvsCluster = nCluster;
    return g_ModelLightPvs.Base();
}

// Why lights did not make it, and what happened to the ones that did, per
// instance. Summed into the frame census.
struct ModelLightCensus_t
{
    short m_nPvsCulled;     // FastRejectLightSource: not in the point's PVS
                            // (for the sun: the point's leaf sees no sky)
    short m_nOccluded;      // failed the R_LightVec trace
    short m_nInAmbientCube; // DWL_FLAGS_INAMBIENTCUBE, already in the leaf cube
    short m_nFolded;        // went into the ambient cube instead of a slot
    short m_nTraces;        // R_LightVec calls, ambient sampling included
    bool  m_bSunlit;        // a skylight passed (it is a slot or in the cube)
    bool  m_bSunNoSkyLeaf;  // the skylight fell to the leaf-flag test
    bool  m_bSunOccluded;   // the skylight fell to the trace
    bool  m_bSpherical;     // ambient from 162 world samples (static prop)
};

//-----------------------------------------------------------------------------
// The lighting state lightcache.cpp builds for one cache entry
// (LightingState_t + the m_pIllum / m_LightingStateHasSkylight it keeps in
// LightingStateInfo_t).
//-----------------------------------------------------------------------------
struct ModelLightingState_t
{
    Vector               r_boxcolor[6];
    int                  numlights;
    const dworldlight_t *locallight[kMaxModelLights];
    float                illum[kMaxModelLights];
    bool                 bHasSkylight;
};

// The six directions an ambient cube is sampled along, in the cube's order.
// What g_pStudioRender->GetAmbientLightDirections() returns
// (studiorender/studiorendercontext.cpp:1576); used directly when the
// interface is up, this copy otherwise.
const Vector &AmbientLightDirection( int j )
{
    static const Vector s_Dir[6] =
    {
        Vector(  1,  0,  0 ), Vector( -1,  0,  0 ),
        Vector(  0,  1,  0 ), Vector(  0, -1,  0 ),
        Vector(  0,  0,  1 ), Vector(  0,  0, -1 ),
    };
    if ( g_pStudioRender )
        return g_pStudioRender->GetAmbientLightDirections()[j];
    return s_Dir[j];
}

//-----------------------------------------------------------------------------
// ComputeLightcacheBounds, transcribed (lightcache.cpp:543): the light-cache
// bucket a point falls in, which is the box LightIntensityAndDirectionInBox
// tests a light's reach against.
//-----------------------------------------------------------------------------
#define HASH_GRID_SIZEX 5
#define HASH_GRID_SIZEY 5
#define HASH_GRID_SIZEZ 7

void ComputeLightcacheBounds( const Vector &vecOrigin, Vector *pMins, Vector *pMaxs )
{
    bool bXPos = ( vecOrigin[0] >= 0 );
    bool bYPos = ( vecOrigin[1] >= 0 );
    bool bZPos = ( vecOrigin[2] >= 0 );

    // can't snap and shift negative values
    // truncate positive number and shift
    int ix = ( (int)( fabs( vecOrigin[0] ) ) ) >> HASH_GRID_SIZEX;
    int iy = ( (int)( fabs( vecOrigin[1] ) ) ) >> HASH_GRID_SIZEY;
    int iz = ( (int)( fabs( vecOrigin[2] ) ) ) >> HASH_GRID_SIZEZ;

    // mins is floored as fixup depending on <0 or >0
    pMins->x = ( bXPos ? ix : -( ix + 1 ) ) << HASH_GRID_SIZEX;
    pMins->y = ( bYPos ? iy : -( iy + 1 ) ) << HASH_GRID_SIZEY;
    pMins->z = ( bZPos ? iz : -( iz + 1 ) ) << HASH_GRID_SIZEZ;

    // maxs is exactly one grid increasing from mins
    pMaxs->x = pMins->x + ( 1 << HASH_GRID_SIZEX );
    pMaxs->y = pMins->y + ( 1 << HASH_GRID_SIZEY );
    pMaxs->z = pMins->z + ( 1 << HASH_GRID_SIZEZ );
}

//-----------------------------------------------------------------------------
// LightIntensityAndDirectionAtPointOld, transcribed (lightcache.cpp:809) -
// the path Valve takes with r_lightcache_zbuffercache at its default of 0.
// The two traces are SkyVisibleFrom and LightOccluded above (R_LightVec, not
// CM_BoxTrace; see there). World only, as CTraceFilterWorldOnly is when
// LIGHT_OCCLUDE_VS_PROPS is not passed, which no static-lighting call does.
//-----------------------------------------------------------------------------
float LightIntensityAndDirectionAtPoint( const dworldlight_t *pLight, const Vector &mid,
                                         int fFlags, Vector *pDirection,
                                         ModelLightCensus_t &census )
{
    // Special case lights
    switch ( pLight->type )
    {
    case emit_skylight:
    {
        // There can be more than one skylight, but we should only
        // ever be affected by one of them (multiple ones are created from
        // a single light in vrad)
        VectorFill( *pDirection, 0 );

        // check to see if you can hit the sky texture
        ++census.m_nTraces;
        if ( !SkyVisibleFrom( mid, pLight->normal ) )
        {
            // Here, we didn't hit the sky, so we must be in shadow
            ++census.m_nOccluded;
            census.m_bSunOccluded = true;
            return 0.0f;
        }

        // fudge delta and dist for skylights
        *pDirection = -pLight->normal;
        return 1.0f;
    }

    case emit_skyambient:
        // always ignore these
        return 0.0f;
    }

    // all other lights

    // check distance
    VectorSubtract( pLight->origin, mid, *pDirection );
    float ratio = Engine_WorldLightDistanceFalloff( pLight, *pDirection,
                                                    ( fFlags & LIGHT_NO_RADIUS_CHECK ) != 0 );

    // Add in light style component
    ratio *= LightStyleValue( pLight->style );

    // Early out for really low-intensity lights
    // That way we don't need to ray-cast or normalize
    float intensity = fpmax( pLight->intensity[0], pLight->intensity[1] );
    intensity = fpmax( intensity, pLight->intensity[2] );

    // This is about 1/256
    // See the comment titled "EMIT_SURFACE LIGHTS" at the top for info about why we don't
    // test emit_surface lights here.
    if ( pLight->type != emit_surface )
    {
        if ( intensity * ratio < kWorldLightMin )
            return 0.0f;
    }

    VectorNormalize( *pDirection );

    if ( fFlags & LIGHT_NO_OCCLUSION_CHECK )
        return ratio;

    ++census.m_nTraces;
    if ( LightOccluded( mid, pLight->origin ) )
    {
        ++census.m_nOccluded;
        return 0.f;
    }

    return ratio;
}

//-----------------------------------------------------------------------------
// LightIntensityAndDirectionInBox, transcribed (lightcache.cpp:1076), with
// r_oldlightselection at its default of 0: the light's reach is tested
// against the whole cache box, and the point test then skips its own radius
// check. Radii are the ones bsp_load.cpp's Mod_LoadWorldlights fixup computes
// - every light on d1_trainstation_01 is stored with 0, which here would
// reject almost everything.
//-----------------------------------------------------------------------------
float LightIntensityAndDirectionInBox( const dworldlight_t *pLight, const Vector &mid,
                                       const Vector &mins, const Vector &maxs, int fFlags,
                                       Vector *pDirection, ModelLightCensus_t &census )
{
    // Choose the point closest on the box to the light to get max intensity
    // within the box....
    switch ( pLight->type )
    {
    case emit_spotlight:    // directional & positional
    {
        float sphereRadius = ( maxs - mid ).Length();
        // first do a sphere/sphere check
        float dist = ( pLight->origin - mid ).Length();
        if ( dist > ( sphereRadius + pLight->radius ) )
            return 0;
        // PERFORMANCE: precalc this and store in the light?
        float angle = acos( pLight->stopdot2 );
        float sinAngle = sin( angle );
        if ( !IsSphereIntersectingCone( mid, sphereRadius, pLight->origin, pLight->normal,
                                        sinAngle, pLight->stopdot2 ) )
            return 0;
    }
    // NOTE: fall through to radius check in point case
    case emit_point:
    {
        float distSqr = CalcSqrDistanceToAABB( mins, maxs, pLight->origin );
        if ( distSqr > pLight->radius * pLight->radius )
            return 0;
    }
    break;

    case emit_surface:  // directional & positional, fixed cone size
    {
        float sphereRadius = ( maxs - mid ).Length();
        // first do a sphere/sphere check
        float dist = ( pLight->origin - mid ).Length();
        if ( dist > ( sphereRadius + pLight->radius ) )
            return 0;
        // PERFORMANCE: precalc this and store in the light?
        if ( !IsSphereIntersectingCone( mid, sphereRadius, pLight->origin, pLight->normal,
                                        1.0f, 0.0f ) )
            return 0;
    }
    break;
    }

    return LightIntensityAndDirectionAtPoint( pLight, mid, fFlags | LIGHT_NO_RADIUS_CHECK,
                                              pDirection, census );
}

//-----------------------------------------------------------------------------
// AddWorldLightToLightCube, transcribed (lightcache.cpp:1275): a light that
// does not get one of the four slots is not dropped, it goes into the cube.
//-----------------------------------------------------------------------------
void AddWorldLightToLightCube( const dworldlight_t *pWorldLight, Vector *pBoxColor,
                               const Vector &direction, float ratio )
{
    if ( ratio == 0.0f )
        return;

    // add whatever didn't stay in the list to lightBoxColor
    // FIXME: This method is a guess, I don't know how it should be done
    for ( int j = 6; --j >= 0; )
    {
        float t = DotProduct( AmbientLightDirection( j ), direction );
        if ( t > 0 )
        {
            VectorMA( pBoxColor[j], ratio * t, pWorldLight->intensity, pBoxColor[j] );
        }
    }
}

//-----------------------------------------------------------------------------
// FindDarkestWorldLight, transcribed (lightcache.cpp:1253).
//-----------------------------------------------------------------------------
int FindDarkestWorldLight( int numLights, const float *pLightIllum, float newIllum )
{
    // FIXME: make the list sorted?
    int minLightIndex = -1;
    float minillum = newIllum;
    for ( int j = 0; j < numLights; ++j )
    {
        // only check ones dimmer than have already been checked
        if ( pLightIllum[j] < minillum )
        {
            minillum = pLightIllum[j];
            minLightIndex = j;
        }
    }

    return minLightIndex;
}

//-----------------------------------------------------------------------------
// AddWorldLightToLightingState, transcribed (lightcache.cpp:1350) for the
// static-lighting call (dynamic false, vis not ignored), FastRejectLightSource
// (lightcache.cpp:1310) folded in with the point's leaf and PVS computed once
// by the caller.
//-----------------------------------------------------------------------------
void AddWorldLightToLightingState( const dworldlight_t *pWorldLight,
                                   ModelLightingState_t &state,
                                   const Vector &bucketOrigin,
                                   const mleaf_t *pBucketLeaf,
                                   const unsigned char *pVis,
                                   ModelLightCensus_t &census )
{
    // FIXME: This is sort of a hack; only one skylight is allowed in the
    // lighting...
    if ( ( pWorldLight->type == emit_skylight ) && state.bHasSkylight )
        return;

    // only do it if the entity can see into the lights leaf
    // (FastRejectLightSource)
    if ( pWorldLight->type == emit_skylight )
    {
        if ( !pBucketLeaf || !( pBucketLeaf->flags & ( LEAF_FLAGS_SKY | LEAF_FLAGS_SKY2D ) ) )
        {
            ++census.m_nPvsCulled;
            census.m_bSunNoSkyLeaf = true;
            return;
        }
    }
    else if ( pVis )    // NULL: the map has no vis, every cluster is visible
    {
        const int c = pWorldLight->cluster;
        if ( ( c < 0 ) || c >= NumClusters() || !( pVis[c >> 3] & ( 1 << ( c & 7 ) ) ) )
        {
            ++census.m_nPvsCulled;
            return;
        }
    }

    // Get the lighting ratio
    Vector direction;
    Vector mins, maxs;
    ComputeLightcacheBounds( bucketOrigin, &mins, &maxs );
    float ratio = LightIntensityAndDirectionInBox( pWorldLight, bucketOrigin, mins, maxs, 0,
                                                   &direction, census );

    // No light contribution? Get outta here!
    if ( ratio <= 0.0f )
        return;

    // Check if we've got a skylight
    if ( pWorldLight->type == emit_skylight )
    {
        state.bHasSkylight = true;
        census.m_bSunlit = true;
    }

    // Figure out spotlight attenuation
    float angularRatio = Engine_WorldLightAngle( pWorldLight, pWorldLight->normal,
                                                 direction, direction );

    // Use standard RGB to gray conversion
    float illum = ratio * DotProduct( pWorldLight->intensity, s_Grayscale );   // Don't multiply by cone angle?

    // It can't be a local light if it's too dark
    // See the comment titled "EMIT_SURFACE LIGHTS" at the top for info.
    if ( pWorldLight->type == emit_surface || illum >= kWorldLightMin )    // FIXME: tune this value
    {
        // if remaining slots, add to list
        if ( state.numlights < kMaxModelLights )
        {
            // save pointer to world light
            state.locallight[state.numlights] = pWorldLight;
            state.illum[state.numlights] = illum;
            ++state.numlights;
            return;
        }

        // no remaining slots
        // find the dimmest existing light and replace
        int minLightIndex = FindDarkestWorldLight( state.numlights, state.illum, illum );
        if ( minLightIndex != -1 )
        {
            // found a light was was dimmer, swap it with the current light
            V_swap( pWorldLight, state.locallight[minLightIndex] );
            V_swap( illum, state.illum[minLightIndex] );

            // NOTE: We know the dot product can't be zero or illum would have been 0 to start with!
            ratio = illum / DotProduct( pWorldLight->intensity, s_Grayscale );

            if ( pWorldLight->type == emit_skylight )
            {
                VectorFill( direction, 0 );
                angularRatio = 1.0f;
            }
            else
            {
                VectorSubtract( pWorldLight->origin, bucketOrigin, direction );
                VectorNormalize( direction );

                // Recompute the ratios
                angularRatio = Engine_WorldLightAngle( pWorldLight, pWorldLight->normal,
                                                       direction, direction );
            }
        }
    }

    // Add the low light to the ambient box color
    ++census.m_nFolded;
    AddWorldLightToLightCube( pWorldLight, state.r_boxcolor, direction, ratio * angularRatio );
}

//-----------------------------------------------------------------------------
// FindAmbientLight and ComputeAmbientFromSurface, transcribed
// (lightcache.cpp:583, :601).
//-----------------------------------------------------------------------------
const dworldlight_t *FindAmbientLight()
{
    // find any ambient lights
    for ( int i = 0; i < WorldLightCount(); i++ )
    {
        if ( WorldLight( i )->type == emit_skyambient )
            return WorldLight( i );
    }
    return NULL;
}

void ComputeAmbientFromSurface( SurfaceHandle_t surfID, const dworldlight_t *pSkylight,
                                Vector &radcolor )
{
    if ( IS_SURF_VALID( surfID ) )
    {
        // If we hit the sky, use the sky ambient
        if ( MSurf_Flags( surfID ) & SURFDRAW_SKY )
        {
            if ( pSkylight )
            {
                // add in sky ambient
                VectorCopy( pSkylight->intensity, radcolor );
            }
        }
        else
        {
            Vector reflectivity;
            IMaterial *pMaterial = MSurf_TexInfo( surfID )->material;
            if ( pMaterial )
                pMaterial->GetReflectivity( reflectivity );
            else
                reflectivity.Init( 0.0f, 0.0f, 0.0f );
            VectorMultiply( radcolor, reflectivity, radcolor );
        }
    }
}

//-----------------------------------------------------------------------------
// ComputeAmbientFromSphericalSamples, transcribed (lightcache.cpp:628).
//
// How Valve lights a STATIC PROP's ambient term (r_radiosity 4, its default):
// not from the leaf's ambient cube but from 162 rays into the world, each
// taking the average lightmap colour of the surface it hits times that
// surface's reflectivity - or the sky's ambient light where it reaches sky.
// That is why a rail sitting on lit ground looks like the ground: its lower
// half sees the ground's own lightmap. d1_trainstation_01 ships no baked
// static-prop lighting (it is BSP version 19; the pak lump has no .vhv and
// there are no prop-lighting lumps), so this is what Valve draws there.
//-----------------------------------------------------------------------------
void ComputeAmbientFromSphericalSamples( const Vector &start, Vector *lightBoxColor,
                                         ModelLightCensus_t &census )
{
    // find any ambient lights
    const dworldlight_t *pSkylight = FindAmbientLight();

    Vector radcolor[NUMVERTEXNORMALS];

    // sample world by casting N rays distributed across a sphere
    Vector upend;
    int i;
    for ( i = 0; i < NUMVERTEXNORMALS; i++ )
    {
        // FIXME: a good optimization would be to scale this per leaf
        VectorMA( start, COORD_EXTENT * 1.74, g_anorms[i], upend );

        // Now that we've got a ray, see what surface we've hit
        ++census.m_nTraces;
        SurfaceHandle_t surfID = LightVecTraceColour( start, upend, radcolor[i] );
        if ( !IS_SURF_VALID( surfID ) )
            continue;

        ComputeAmbientFromSurface( surfID, pSkylight, radcolor[i] );
    }

    // accumulate samples into radiant box
    for ( int j = 6; --j >= 0; )
    {
        float c, t;
        t = 0;

        lightBoxColor[j][0] = 0;
        lightBoxColor[j][1] = 0;
        lightBoxColor[j][2] = 0;

        for ( i = 0; i < NUMVERTEXNORMALS; i++ )
        {
            c = DotProduct( g_anorms[i], AmbientLightDirection( j ) );
            if ( c > 0 )
            {
                t += c;
                VectorMA( lightBoxColor[j], c, radcolor[i], lightBoxColor[j] );
            }
        }
        VectorMultiply( lightBoxColor[j], 1 / t, lightBoxColor[j] );
    }
}

//-----------------------------------------------------------------------------
// One model's lighting, the way ComputeStaticLightingForCacheEntry +
// AddStaticLighting build it (lightcache.cpp:2070, :1822).
//
// bStaticProp chooses the ambient term the way R_StudioGetAmbientLightForPoint
// does at r_radiosity 4: a static prop takes the 162 world samples above, an
// entity takes the leaf's ambient cube (SampleAmbientCube). Only the leaf cube
// already contains vrad's emit_surface lights (DWL_FLAGS_INAMBIENTCUBE), so
// only then are those skipped as local lights.
//
// pCubeInOut carries the leaf cube in for an entity (already sampled by the
// caller, with bLeafCube saying it was real vrad data rather than the grey
// fallback) and the finished cube out for both.
//-----------------------------------------------------------------------------
int ComputeModelLighting( const Vector &origin, bool bStaticProp, bool bLeafCube,
                          Vector4D pCubeInOut[6], LightDesc_t *pOut,
                          ModelLightCensus_t &census )
{
    memset( &census, 0, sizeof( census ) );

    ModelLightingState_t state;
    state.numlights = 0;
    state.bHasSkylight = false;

    bool bAddedLeafAmbientCube = false;
    if ( bStaticProp )
    {
        census.m_bSpherical = true;
        ComputeAmbientFromSphericalSamples( origin, state.r_boxcolor, census );
    }
    else
    {
        for ( int j = 0; j < 6; ++j )
            state.r_boxcolor[j].Init( pCubeInOut[j].x, pCubeInOut[j].y, pCubeInOut[j].z );
        bAddedLeafAmbientCube = bLeafCube;
    }

    worldbrushdata_t *pWorld = WorldBrush();
    const mleaf_t *pLeaf = ( pWorld && pWorld->nodes ) ? PointInLeaf( pWorld, origin ) : NULL;
    const unsigned char *pVis = ModelLightPvs( pLeaf ? pLeaf->cluster : -1 );

    // AddStaticLighting's loop.
    const int nWorldLights = WorldLightCount();
    for ( int i = 0; i < nWorldLights; ++i )
    {
        const dworldlight_t *wl = WorldLight( i );
        if ( !wl )
            continue;

        // See the comment titled "EMIT_SURFACE LIGHTS" at the top for info.
        if ( bAddedLeafAmbientCube && ( wl->flags & DWL_FLAGS_INAMBIENTCUBE ) )
        {
            ++census.m_nInAmbientCube;
            continue;
        }

        // Don't add lights without lightstyles... we cache static lighting +
        // lightstyles separately from static lighting. (Lightstyle lights
        // need the per-frame lightstyle table the port does not tick.)
        if ( wl->style == 0 )
            AddWorldLightToLightingState( wl, state, origin, pLeaf, pVis, census );
    }

    for ( int j = 0; j < 6; ++j )
        pCubeInOut[j].Init( state.r_boxcolor[j].x, state.r_boxcolor[j].y,
                            state.r_boxcolor[j].z, 1.0f );

    // R_SetNonAmbientLightingState (l_studio.cpp:296): each kept world light
    // becomes a LightDesc_t.
    int nOut = 0;
    for ( int i = 0; i < state.numlights; ++i )
    {
        if ( WorldLightToMaterialLight( state.locallight[i], pOut[nOut] ) )
            ++nOut;
    }

    return nOut;
}


//-----------------------------------------------------------------------------
// Draw one model's meshes, taking either the opaque ones or the translucent
// ones.
//
// Split into two passes by the caller, because translucent geometry has to come
// after everything it blends over and in back-to-front order. Walking a model
// twice costs a second pass over its mesh list and nothing else - meshes that
// do not belong to this pass are rejected before any state is set or any buffer
// filled.
//-----------------------------------------------------------------------------
void DrawModelMeshes( IMatRenderContext *pRenderContext,
                      const VisibleModel_t &inst, bool bTranslucentPass,
                      int nMaxVerts, int nMaxIndices )
{
    const CStudioModel *pModel = inst.m_pModel;
    if ( !pModel )
        return;

    // Does this model have anything for this pass? Checked before touching the
    // matrix stack, so an opaque model costs almost nothing in the translucent
    // pass.
    bool bAny = false;
    for ( int m = 0; m < pModel->m_Meshes.Count(); ++m )
    {
        const ModelMesh_t &mesh = pModel->m_Meshes[m];
        if ( mesh.m_nMaterial < 0 ||
             mesh.m_nMaterial >= pModel->m_Materials.Count() )
            continue;

        IMaterial *pMat = pModel->m_Materials[mesh.m_nMaterial];
        if ( pMat && pMat->IsTranslucent() == bTranslucentPass )
        {
            bAny = true;
            break;
        }
    }

    if ( !bAny )
        return;

    if ( bTranslucentPass )
        ++g_nPropTranslucentProps;

    // AngleMatrix gives Source's rotation for a QAngle; the model matrix
    // carries it, so the vertices go up unmodified and one model's buffer
    // serves every instance of it.
    matrix3x4_t rot;
    AngleMatrix( inst.m_angAngles, inst.m_vOrigin, rot );

    VMatrix model;
    model.Init( rot );

    pRenderContext->MatrixMode( MATERIAL_MODEL );
    pRenderContext->PushMatrix();
    pRenderContext->LoadMatrix( model );

    // What lights this instance. Six constants, per model rather than per
    // frame - which is the whole point: two crates in the same room but
    // different corners are lit differently, and that is what stops a prop
    // reading as a sticker on the scene.
    pRenderContext->SetAmbientLightCube( const_cast< Vector4D * >( inst.m_AmbientCube ) );

    // And the local lights, chosen at gather time for where this model stands.
    // Together with the cube above these are the whole of a model's lighting;
    // the four slots used to be set to MATERIAL_LIGHT_DISABLE once per pass.
    for ( int i = 0; i < kMaxModelLights; ++i )
    {
        if ( i < inst.m_nLights )
        {
            pRenderContext->SetLight( i, inst.m_Lights[i] );
        }
        else
        {
            LightDesc_t off;
            memset( &off, 0, sizeof( off ) );
            off.m_Type = MATERIAL_LIGHT_DISABLE;
            pRenderContext->SetLight( i, off );
        }
    }

    // This instance's own pose, when its model animates: the shared cycle plus
    // the instance's phase, so two copies of one model do not move in
    // lockstep. Built once per instance, at its first skinned batch, and never
    // written back into the shared model (see BuildInstancePose). NULL means
    // the shared m_PosedToModel is the answer - static props, one-frame idles,
    // `nopose` and `noanim`.
    const matrix3x4_t *pInstanceBones = NULL;
    bool bInstancePoseBuilt = false;

    for ( int m = 0; m < pModel->m_Meshes.Count(); ++m )
    {
        const ModelMesh_t &mesh = pModel->m_Meshes[m];
        if ( mesh.m_nMaterial < 0 ||
             mesh.m_nMaterial >= pModel->m_Materials.Count() )
            continue;

        IMaterial *pMat = pModel->m_Materials[mesh.m_nMaterial];
        if ( !pMat || pMat->IsTranslucent() != bTranslucentPass )
            continue;

        //---------------------------------------------------------------------
        // Bone matrices, for a batch that declares a bone table.
        //
        // Uploaded per batch, not per model: the table is a per-strip thing
        // and slot 3 means a different bone in the next strip along.
        //
        // The matrix is the whole chain - instance placement, the bone's
        // model-space transform, and poseToBone to carry the vertex into the
        // bone's own space first:
        //
        //     skin = instance * boneToModel * poseToBone
        //
        // With the bind pose, boneToModel * poseToBone is the identity by
        // definition (mdl_load checks it at load), so every slot receives the
        // instance matrix and the result is exactly what the rigid path draws.
        // That is deliberate - it makes this testable by frame diff before any
        // animation exists to complicate it.
        //---------------------------------------------------------------------
        const bool bSkinBatch =
            ( g_bSkinningEnabled && mesh.m_nBoneCount > 0 &&
              pModel->m_Bones.Count() > 1 );

        if ( bSkinBatch )
        {
            if ( !bInstancePoseBuilt )
            {
                pInstanceBones =
                    world::BuildInstancePose( pModel, inst.m_flPosePhase );
                bInstancePoseBuilt = true;
            }

            // Fill EVERY slot the constant file holds, not just the ones this
            // batch declares.
            //
            // A vertex reading a slot past its batch's table would otherwise
            // pick up whatever the previous batch left in that register - a
            // different model's instance matrix - and fly across the level to
            // it. That is invisible in a close-up of one model, where the
            // stale matrix is that model's own, and obvious in a wide shot,
            // where it is somebody else's.
            //
            // The unused slots get this instance's matrix, so a stray index
            // lands the vertex in the right place rather than in another
            // model. Not a substitute for a correct index - it is what makes
            // a wrong one survivable.
            {
                matrix3x4_t fill;
                fill = rot;
                for ( int sIdx = mesh.m_nBoneCount; sIdx < 53; ++sIdx )
                {
                    if ( sIdx == g_nProbeSlot && g_flBoneProbe != 0.0f )
                    {
                        matrix3x4_t probed = fill;
                        probed[2][3] += g_flBoneProbe;
                        pRenderContext->LoadBoneMatrix( sIdx, probed );
                    }
                    else
                    {
                        pRenderContext->LoadBoneMatrix( sIdx, fill );
                    }
                }
            }

            // One-shot: what every slot is actually handed, for one batch.
            //
            // With `nopose` every slot must receive the SAME matrix -
            // boneToModel * poseToBone is the identity in the bind pose - so
            // the skinned draw is obliged to match the rigid one, and one
            // deviation number per batch says whether the CPU side of that
            // sentence holds. It did, to 1.5e-5, while the frame was torn:
            // that is what sent section 9.17 looking at the GPU instead.
            //
            // Every batch of the first frame, not just the first batch. One
            // batch was enough while the suspicion was "the bone table is
            // wrong"; it was useless for "which of these 41 slots tears",
            // because the batch it happened to pick declares a single slot.
            const bool bDumpThis = ( g_bDumpSkin && g_nDumpedSkinBatches < 24 );
            float flWorstSlotDev = 0.0f;
            int   nWorstSlot = -1;
            if ( bDumpThis )
            {
                ++g_nDumpedSkinBatches;
            }

            for ( int sIdx = 0; sIdx < mesh.m_nBoneCount; ++sIdx )
            {
                const int nTableIdx = mesh.m_nFirstBone + sIdx;
                if ( !pModel->m_BoneTable.IsValidIndex( nTableIdx ) )
                    break;

                const int nBone = pModel->m_BoneTable[nTableIdx];
                if ( !pModel->m_Bones.IsValidIndex( nBone ) )
                    continue;

                matrix3x4_t skin, boneToModel;
                // POSED, not bind. Until ApplyIdlePose runs these are the
                // same matrix, which is what made the skinned path testable
                // against the rigid one before any animation existed.
                const matrix3x4_t &posedToModel =
                    pInstanceBones ? pInstanceBones[nBone]
                                   : pModel->m_Bones[nBone].m_PosedToModel;
                ConcatTransforms( posedToModel,
                                  pModel->m_Bones[nBone].m_PoseToBone,
                                  boneToModel );
                ConcatTransforms( rot, boneToModel, skin );

                // The render context takes a matrix3x4_t; the shaderapi
                // below it takes the raw rows and writes them straight to the
                // same registers the model matrix is transposed into.
                if ( sIdx == g_nProbeSlot && g_flBoneProbe != 0.0f )
                    skin[2][3] += g_flBoneProbe;

                if ( bDumpThis )
                {
                    // How far this slot's matrix is from the instance matrix.
                    // In the bind pose it must be zero to within the float
                    // precision of poseToBone (~2e-5), for every slot - so one
                    // number per batch says whether the CPU handed all 41
                    // slots the same matrix, which 41 printed translations say
                    // no more clearly and much more loudly.
                    for ( int r = 0; r < 3; ++r )
                    {
                        for ( int c = 0; c < 4; ++c )
                        {
                            const float d = fabsf( skin[r][c] - rot[r][c] );
                            if ( d > flWorstSlotDev )
                            {
                                flWorstSlotDev = d;
                                nWorstSlot = sIdx;
                            }
                        }
                    }
                }

                pRenderContext->LoadBoneMatrix( sIdx, skin );
            }

            if ( bDumpThis )
            {
                Msg( "HL2U: skin: %s m%d - %d slot(s) from %d, mw %d, "
                     "instance t (%.1f %.1f %.1f), worst slot dev %.6f "
                     "(slot %d)\n",
                     pModel->m_Name.Get(), m, mesh.m_nBoneCount,
                     mesh.m_nFirstBone, mesh.m_nMaxBoneWeights,
                     rot[0][3], rot[1][3], rot[2][3],
                     flWorstSlotDev, nWorstSlot );
            }

            // 1 selects the rigid skinned combo (one matrix per vertex); 2
            // and 3 select the weighted one, which blends up to three.
            //
            // This was pinned at 1, which is what made every character stretch
            // at its joints: a vertex on an elbow belongs partly to the upper
            // arm and partly to the forearm, and giving it wholly to one pulls
            // the surface apart as the joint bends. The weighted shader has
            // existed the whole time (vertexlitweighted.vsh, exercised by
            // DrawWeightedStrip in main.cpp) - nothing asked for it.
            //
            // Taken per batch rather than per model: a strip whose vertices
            // are all single-bone still draws through the cheaper combo.
            const int nWeights = ( mesh.m_nMaxBoneWeights >= 1 &&
                                   mesh.m_nMaxBoneWeights <= 3 )
                                     ? mesh.m_nMaxBoneWeights : 1;
            pRenderContext->SetNumBoneWeights( nWeights );
            ++g_nSkinnedBatches;
            if ( nWeights > 1 )
                ++g_nWeightedBatches;
        }
        else
        {
            // And back to zero for a batch with no skeleton, which nothing did
            // before. The count is shader-api state, not per-draw state:
            // VertexLitGenericWiiU picks its combo from GetCurrentNumBones()
            // alone, so one skinned batch left every later draw in the frame
            // asking for a skinned combo and reading bone slot 0 - some other
            // model's matrix - instead of the model matrix. Invisible while
            // every vertex carried slot 0 and the matrix there was close
            // enough; `forceslot` made it obvious by deleting every prop.
            pRenderContext->SetNumBoneWeights( 0 );
        }

        // Only this mesh's own vertices. Uploading the whole model per mesh
        // multiplied the cost by the mesh count and blew the per-frame dynamic
        // budget - 1219 "geometry dropped" refusals in one frame, with the
        // models that fell off simply absent.
        const int nVerts = mesh.m_nVertexCount;
        if ( nVerts <= 0 || nVerts > nMaxVerts ||
             mesh.m_nIndexCount > nMaxIndices )
            continue;
        if ( mesh.m_nFirstVertex + nVerts > pModel->m_Vertices.Count() )
            continue;

        // The fast path: geometry already on the GPU.
        //
        // The model's vertices are identical every frame and identical across
        // every instance of it, so they were uploaded once at load. Nothing is
        // copied here, nothing is flushed, and - the part that matters - none
        // of the per-frame vertex budget is spent. That budget is what a real
        // level was exhausting.
        if ( pModel->m_pStaticMesh )
        {
            ++g_nPropMaterialBinds;
            pRenderContext->Bind( pMat );

            pModel->m_pStaticMesh->Draw( mesh.m_nFirstIndex, mesh.m_nIndexCount );

            g_nPropTriangles += mesh.m_nIndexCount / 3;
            ++g_nPropDrawCalls;
            ++g_nStaticMeshDraws;
            if ( bTranslucentPass )
                ++g_nPropTranslucentMeshes;
            else
                ++g_nPropOpaqueMeshes;
            continue;
        }

        // Stop before the backend has to refuse. Checked here rather than
        // relying on the dynamic mesh to reject the lock, because a refusal is
        // decided by whatever order the frame happened to submit in - which is
        // what turns a full buffer into flashing.
        if ( g_nFrameVertsUsed + nVerts > kFrameVertexBudget )
        {
            ++g_nModelsSkippedBudget;
            continue;
        }
        g_nFrameVertsUsed += nVerts;

        ++g_nPropMaterialBinds;
        pRenderContext->Bind( pMat );

        IMesh *pMesh = pRenderContext->GetDynamicMesh();
        CMeshBuilder builder;
        builder.Begin( pMesh, MATERIAL_TRIANGLES, nVerts, mesh.m_nIndexCount );

        for ( int v = 0; v < nVerts; ++v )
        {
            const ModelVertex_t &src =
                pModel->m_Vertices[mesh.m_nFirstVertex + v];
            builder.Position3fv( src.m_vPos.Base() );
            builder.Normal3fv( src.m_vNormal.Base() );
            builder.TexCoord2fv( 0, src.m_vTexCoord.Base() );
            builder.Color4ub( 255, 255, 255, 255 );
            // All three bone slots and the two stored weights.
            //
            // The third weight is not written: the shader derives it as
            // 1 - w0 - w1 (vertexlitweighted.vsh), which is also why the two
            // written here have to be the two largest - mdl_load sorts them.
            // A single-bone vertex carries w0 = 1, which makes the weighted
            // shader agree exactly with the rigid one for that vertex.
            // `forceslot k` overrides all three, the same way it does on the
            // static path - the two paths have to agree or the diagnostic
            // means different things for a model that missed the static
            // upload.
            const int nForced = ForcedSlot();
            builder.BoneMatrix( 0, nForced >= 0 ? nForced : src.m_nBone[0] );
            builder.BoneMatrix( 1, nForced >= 0 ? nForced : src.m_nBone[1] );
            builder.BoneMatrix( 2, nForced >= 0 ? nForced : src.m_nBone[2] );
            builder.BoneWeight( 0, src.m_flWeight[0] );
            builder.BoneWeight( 1, src.m_flWeight[1] );
            builder.AdvanceVertex();
        }

        for ( int i = 0; i < mesh.m_nIndexCount; ++i )
            builder.FastIndex( pModel->m_Indices[mesh.m_nFirstIndex + i] );

        builder.End();
        pMesh->Draw();

        g_nPropTriangles += mesh.m_nIndexCount / 3;
        ++g_nPropDrawCalls;
        if ( bTranslucentPass )
            ++g_nPropTranslucentMeshes;
        else
            ++g_nPropOpaqueMeshes;
    }

    // Back to rigid, so the next model does not inherit a skinned combo and
    // read bone matrices nobody uploaded for it.
    pRenderContext->SetNumBoneWeights( 0 );

    pRenderContext->MatrixMode( MATERIAL_MODEL );
    pRenderContext->PopMatrix();
}

//-----------------------------------------------------------------------------
// The ambient cube at a point in the world.
//
// A lightmap lights world surfaces and does nothing for a model: a prop has no
// lightmap coordinates and never did. Source lights models from a six-sided
// ambient cube instead - one colour per axis direction, sampled from the leaf
// the model stands in - which is why a crate in a dark corner is dark on every
// face and a crate under a sodium lamp is orange on top and brown underneath.
//
// vbsp computes those cubes per leaf and the loader has been keeping them
// since the leaf lump was first read (worldbrushdata_t::m_pAmbientSamples).
// Nothing read them. Every prop, every NPC and every physics object in every
// map was lit by a flat 0.55 grey on all six faces, which is why they looked
// pasted onto the scene rather than standing in it.
//
// ColorRGBExp32ToVector, NOT TexLightToLinear. Matching the lightmap upload
// looked like the consistent choice and is wrong by a factor of 255: the two
// conversions target different spaces. A lightmap goes into an 8-bit texture
// where 1.0 means fully lit, so it uses TexLightToLinear (c * 2^e / 255); an
// ambient cube is a light value in the same units as a LightDesc_t colour, so
// it uses ColorRGBExp32ToVector, which is the same thing times 255. Using the
// texture conversion here made every cube come out at a luminance of 0.0002
// and every prop black - which the census caught on the first run.
//-----------------------------------------------------------------------------
void SampleAmbientCube( const Vector &vPos, Vector4D pCubeOut[6] )
{
    // Flat grey, as before, for a map with no ambient data at all. Not black:
    // an unlit model should be visibly unlit rather than invisible, which is
    // the same choice the loader makes when a leaf has no cube.
    for ( int i = 0; i < 6; ++i )
        pCubeOut[i].Init( 0.55f, 0.55f, 0.55f, 1.0f );

    worldbrushdata_t *pWorld = WorldBrush();
    if ( !pWorld || !pWorld->nodes || !pWorld->m_pLeafAmbient ||
         !pWorld->m_pAmbientSamples )
    {
        ++g_nAmbientGreyFallback;
        return;
    }

    const mleaf_t *pLeaf = PointInLeaf( pWorld, vPos );
    if ( !pLeaf )
    {
        ++g_nAmbientGreyFallback;
        return;
    }

    int nLeaf = (int)( pLeaf - pWorld->leafs );
    if ( nLeaf < 0 || nLeaf >= pWorld->numleafs )
    {
        ++g_nAmbientGreyFallback;
        return;
    }

    //-------------------------------------------------------------------------
    // Transcribed from Mod_LeafAmbientColorAtPos (engine/modelloader.cpp:6083).
    //
    // A solid leaf carries no ambient sample of its own - vrad's
    // ComputeAmbientForLeaf explicitly skips solid content
    // (utils/vrad/leaf_ambient_lighting.cpp:547) - so its dleafambientindex_t
    // has ambientSampleCount 0 and, in that case only, firstAmbientSample is
    // repurposed to hold the index of a LEAF to borrow from instead of a
    // sample offset. That leaf is chosen once, at compile time, by
    // NearestNeighborWithLight (same file:486), which really does search
    // neighbouring leaves; the engine's runtime half of this, reproduced
    // here, is just the one indirection it left behind. There is no runtime
    // search and no chain - Valve's function does exactly one hop, and so
    // does this.
    //-------------------------------------------------------------------------
    mleafambientindex_t index = pWorld->m_pLeafAmbient[nLeaf];
    bool bRedirected = false;
    if ( index.ambientSampleCount == 0 && index.firstAmbientSample != 0 )
    {
        const int nNeighbor = index.firstAmbientSample;
        if ( nNeighbor < 0 || nNeighbor >= pWorld->numleafs )
        {
            ++g_nAmbientGreyFallback;
            return;
        }
        nLeaf = nNeighbor;
        index = pWorld->m_pLeafAmbient[nLeaf];
        bRedirected = true;
    }

    // Deviation from Valve: Mod_LeafAmbientColorAtPos trusts
    // ambientSampleCount alone and never looks at CONTENTS_SOLID, because in
    // the real per-sample lump format above a solid leaf always has count 0
    // and is handled by the redirect. This port's older-format leaves - the
    // version-0 inline cube and the "one sample per leaf" fallback the loader
    // uses when a v1 map has no leaf-ambient index lump (see LoadLeafs,
    // bsp_load.cpp) - have no redirect mechanism at all: every leaf is forced
    // to ambientSampleCount 1 whether or not vrad actually lit it, which is
    // what let a solid leaf's zeroed struct through as a black prop before
    // (docs/WORLD.md 9.14.1, "mistake two"). So a sample this function did
    // NOT reach through a redirect is still rejected when its leaf is solid;
    // one that came from following firstAmbientSample is real vrad data for a
    // leaf vrad confirmed was not solid, and is trusted the way Valve trusts
    // it.
    if ( !bRedirected && ( pLeaf->cluster < 0 || ( pLeaf->contents & CONTENTS_SOLID ) ) )
    {
        ++g_nAmbientGreyFallback;
        return;
    }

    if ( index.ambientSampleCount <= 0 )
    {
        ++g_nAmbientGreyFallback;
        return;
    }

    const mleaf_t *pSampleLeaf = &pWorld->leafs[nLeaf];
    const int nFirst = index.firstAmbientSample;
    const int nCount = index.ambientSampleCount;
    const mleafambientlighting_t *pSamples = pWorld->m_pAmbientSamples + nFirst;

    // Inverse-square-distance weighted average across every sample in the
    // leaf - not a nearest-sample pick. This is what Mod_LeafAmbientColorAtPos
    // does (same function, the loop over "count"); a leaf's samples are
    // spread through its volume specifically so a point near one wall and a
    // point near the opposite one read differently, and averaging with a
    // 1/(d^2+1) weight lets a near sample dominate without a hard cut at the
    // boundary between two samples' "territory". With one sample - the
    // version-0 and collapsed-fallback case - this reduces to just that
    // sample, same as before.
    Vector vAccum[6];
    for ( int i = 0; i < 6; ++i )
        vAccum[i].Init();

    float flTotalFactor = 0.0f;
    for ( int i = 0; i < nCount; ++i )
    {
        const mleafambientlighting_t &sample = pSamples[i];

        // x/y/z are the sample's position inside ITS leaf (pSampleLeaf, which
        // is the redirect target when redirected, not the leaf vPos landed
        // in), packed as a 0.8 fixed-point fraction of that leaf's bounding
        // box (Fixed8Fraction, utils/vrad/leaf_ambient_lighting.cpp:514).
        const Vector vSamplePos(
            pSampleLeaf->m_vecCenter.x - pSampleLeaf->m_vecHalfDiagonal.x +
                float( sample.x ) * pSampleLeaf->m_vecHalfDiagonal.x * ( 2.0f / 255.0f ),
            pSampleLeaf->m_vecCenter.y - pSampleLeaf->m_vecHalfDiagonal.y +
                float( sample.y ) * pSampleLeaf->m_vecHalfDiagonal.y * ( 2.0f / 255.0f ),
            pSampleLeaf->m_vecCenter.z - pSampleLeaf->m_vecHalfDiagonal.z +
                float( sample.z ) * pSampleLeaf->m_vecHalfDiagonal.z * ( 2.0f / 255.0f ) );

        const float flDistSq = ( vSamplePos - vPos ).LengthSqr();
        const float flFactor = 1.0f / ( flDistSq + 1.0f );
        flTotalFactor += flFactor;

        for ( int j = 0; j < 6; ++j )
        {
            Vector v;
            ColorRGBExp32ToVector( sample.cube.m_Color[j], v );
            vAccum[j] += v * flFactor;
        }
    }

    if ( flTotalFactor <= 0.0f )
    {
        ++g_nAmbientGreyFallback;
        return;
    }

    const float flInvTotal = 1.0f / flTotalFactor;
    for ( int j = 0; j < 6; ++j )
    {
        pCubeOut[j].Init( vAccum[j].x * flInvTotal, vAccum[j].y * flInvTotal,
                           vAccum[j].z * flInvTotal, 1.0f );
    }

    if ( bRedirected )
        ++g_nAmbientNeighborFallback;
}

//-----------------------------------------------------------------------------
// A stable per-instance animation phase, 0..1.
//
// FNV-1a over the model name and the placement. The same model at the same
// place gets the same phase every run and every frame, so a frozen camera
// stays comparable across runs; two copies of one model at two places do not
// share one. It stands in for the per-entity m_flCycle a game DLL would own.
//-----------------------------------------------------------------------------
unsigned int HashBytes( unsigned int h, const void *pData, size_t nData )
{
    const unsigned char *p = (const unsigned char *)pData;
    for ( size_t i = 0; i < nData; ++i )
    {
        h ^= p[i];
        h *= 16777619u;
    }
    return h;
}

float HashInstancePhase( const CStudioModel *pModel, const Vector &vOrigin,
                         const QAngle &angAngles )
{
    unsigned int h = 2166136261u;
    const char *pszName = pModel ? pModel->m_Name.Get() : "";
    h = HashBytes( h, pszName, strlen( pszName ) );
    h = HashBytes( h, &vOrigin, sizeof( vOrigin ) );
    h = HashBytes( h, &angAngles, sizeof( angAngles ) );

    return (float)( (double)h / 4294967296.0 );
}

//-----------------------------------------------------------------------------
// Per-instance model lighting, resolved once and kept.
//
// The ambient cube and the four lights depend only on where a model's centre
// is, and nothing in the port moves a model: static props never do, and map
// entities stand where the entity lump put them. So the answer is computed the
// first time an instance is gathered and replayed every frame after that.
// This is what pays for the visibility traces: a trace per candidate light per
// instance is fine once, and would not be fine sixty times a second.
//
// Keyed by the exact sample point. Something that did move would simply miss
// and get a new entry; the table is capped so that cannot grow without bound,
// and past the cap an instance is resolved uncached rather than dropped.
// Everything is thrown away when the loaded map changes (CheckModelLightCache).
//-----------------------------------------------------------------------------
struct ModelLighting_t
{
    Vector              m_vPos;
    bool                m_bStaticProp;
    Vector4D            m_AmbientCube[6];
    LightDesc_t         m_Lights[kMaxModelLights];
    int                 m_nLights;

    // SampleAmbientCube's fallback counters are per frame; what this sample
    // added to them is replayed on every frame it is used.
    int                 m_nAmbientNeighbor;
    int                 m_nAmbientGrey;

    ModelLightCensus_t  m_Census;
};

const int kMaxModelLightCache = 4096;

// Frame time the full static-prop resolves may take before the rest wait.
const double kStaticPropResolveBudgetMs = 6.0;

CUtlVector< ModelLighting_t > g_ModelLightCache;
CUtlMap< unsigned int, int > g_ModelLightIndex( DefLessFunc( unsigned int ) );

// Which map the cache belongs to.
const worldbrushdata_t *g_pModelLightWorld = NULL;
int  g_nModelLightWorldLights = -1;
char g_szModelLightMap[128] = "";

// Per-map cap on the per-instance "modellight" log line.
int g_nModelLightLogged = 0;

void ResetModelLightCache()
{
    g_ModelLightCache.Purge();
    g_ModelLightIndex.Purge();
    g_ModelLightPvs.Purge();
    g_nModelLightPvsCluster = -2;
    g_nModelLightLogged = 0;
    g_flModelLightResolveWorstMs = 0.0;
    g_flModelLightResolveTotalMs = 0.0;

    // R_ResetLightStyles (engine/gl_rmisc.cpp:131), which the engine runs at
    // level load. See d_lightstylevalue at the top of this file.
    for ( int i = 0; i < 256; ++i )
        d_lightstylevalue[i] = 264;
}

void CheckModelLightCache()
{
    const worldbrushdata_t *pWorld = WorldBrush();
    const char *pszMap = LoadedMapName();
    if ( !pszMap )
        pszMap = "";

    if ( pWorld == g_pModelLightWorld &&
         WorldLightCount() == g_nModelLightWorldLights &&
         V_strcmp( pszMap, g_szModelLightMap ) == 0 )
        return;

    ResetModelLightCache();
    g_pModelLightWorld = pWorld;
    g_nModelLightWorldLights = WorldLightCount();
    V_strncpy( g_szModelLightMap, pszMap, sizeof( g_szModelLightMap ) );
}

void ResolveModelLightingUncached( const CStudioModel *pModel, const Vector &vPos,
                                   bool bStaticProp, ModelLighting_t &out,
                                   bool bProvisional = false )
{
    const double flStart = Plat_FloatTime();

    out.m_vPos = vPos;
    out.m_bStaticProp = bStaticProp;

    // An entity's ambient term is the leaf cube; a static prop's is computed
    // from the world in ComputeModelLighting instead, so it does not sample
    // the leaf at all (and so does not count in the leaf-cube fallbacks).
    out.m_nAmbientNeighbor = 0;
    out.m_nAmbientGrey = 0;
    bool bLeafCube = false;
    if ( !bStaticProp )
    {
        const int nNeighborBefore = g_nAmbientNeighborFallback;
        const int nGreyBefore = g_nAmbientGreyFallback;
        SampleAmbientCube( vPos, out.m_AmbientCube );
        out.m_nAmbientNeighbor = g_nAmbientNeighborFallback - nNeighborBefore;
        out.m_nAmbientGrey = g_nAmbientGreyFallback - nGreyBefore;

        // Valve's bAddedLeafAmbientCube: the cube is vrad's, not the grey stand-in.
        bLeafCube = ( out.m_nAmbientGrey == 0 );
    }

    out.m_nLights = ComputeModelLighting( vPos, bStaticProp, bLeafCube, out.m_AmbientCube,
                                          out.m_Lights, out.m_Census );

    if ( bProvisional )
    {
        // Not counted as a resolve and not logged: it is redone every frame
        // until the real one has run (see ResolveModelLighting).
        const double flMs = ( Plat_FloatTime() - flStart ) * 1000.0;
        g_flModelLightResolveMs += flMs;
        g_flModelLightResolveTotalMs += flMs;
        return;
    }

    ++g_nModelLightsResolved;
    if ( bStaticProp )
        ++g_nStaticPropResolves;
    {
        const double flMs = ( Plat_FloatTime() - flStart ) * 1000.0;
        g_flModelLightResolveMs += flMs;
        g_flModelLightResolveTotalMs += flMs;
    }
    if ( g_flModelLightResolveMs > g_flModelLightResolveWorstMs )
        g_flModelLightResolveWorstMs = g_flModelLightResolveMs;

    // One line per instance, the first time it is resolved - the input to
    // the host-side witness (scratch lightsel.py) and the answer to "why does
    // this model look like that". Capped, because a map could have thousands.
    if ( g_nModelLightLogged < 256 )
    {
        ++g_nModelLightLogged;

        char szKept[96];
        szKept[0] = 0;
        for ( int i = 0; i < out.m_nLights; ++i )
        {
            const LightDesc_t &d = out.m_Lights[i];
            V_strncat( szKept,
                       d.m_Type == MATERIAL_LIGHT_DIRECTIONAL ? " sun"
                       : ( d.m_Type == MATERIAL_LIGHT_SPOT ? " spot" : " pt" ),
                       sizeof( szKept ) );
        }

        float flCubeLum = 0.0f;
        for ( int j = 0; j < 6; ++j )
            flCubeLum += DotProduct( out.m_AmbientCube[j].AsVector3D(), s_Grayscale );
        flCubeLum *= ( 1.0f / 6.0f );

        const ModelLightCensus_t &c = out.m_Census;
        Msg( "HL2U: world: modellight %s at (%.1f %.1f %.1f) %s - sun %s, "
             "%d PVS-culled, %d occluded, %d in leaf cube, %d folded, %d trace(s); "
             "cube lum %.3f; kept %d:%s\n",
             pModel ? V_UnqualifiedFileName( pModel->m_Name.Get() ) : "?",
             vPos.x, vPos.y, vPos.z,
             bStaticProp ? "static, 162 samples"
                         : ( bLeafCube ? "entity, leaf cube" : "entity, GREY cube" ),
             c.m_bSunlit ? "LIT" : ( c.m_bSunOccluded ? "occluded"
                                   : ( c.m_bSunNoSkyLeaf ? "no-sky-leaf" : "-" ) ),
             c.m_nPvsCulled, c.m_nOccluded, c.m_nInAmbientCube, c.m_nFolded,
             c.m_nTraces, flCubeLum, out.m_nLights, szKept[0] ? szKept : " none" );
    }
}

void ResolveModelLighting( const CStudioModel *pModel, const Vector &vPos,
                           bool bStaticProp, VisibleModel_t &inst )
{
    unsigned int nKey = HashBytes( 2166136261u, &vPos, sizeof( vPos ) );
    nKey = HashBytes( nKey, &bStaticProp, sizeof( bStaticProp ) );

    const ModelLighting_t *pLit = NULL;
    static ModelLighting_t s_Uncached;     // the rare uncacheable case

    const unsigned short nIndex = g_ModelLightIndex.Find( nKey );
    if ( g_ModelLightIndex.IsValidIndex( nIndex ) )
    {
        const ModelLighting_t &cached = g_ModelLightCache[ g_ModelLightIndex[nIndex] ];
        if ( cached.m_vPos == vPos && cached.m_bStaticProp == bStaticProp )
        {
            // Replay what this sample added to the per-frame counters.
            g_nAmbientNeighborFallback += cached.m_nAmbientNeighbor;
            g_nAmbientGreyFallback += cached.m_nAmbientGrey;
            pLit = &cached;
        }
    }

    // A static prop's full resolve is about 460 R_LightVec traces (162 for the
    // ambient samples plus every visible light), ~20 ms on Espresso, and a
    // first frame can meet thirty of them. Valve pays this at level load; the
    // port pays it when a prop is first gathered, so it is rationed: past
    // kStaticPropResolveBudgetMs in one frame (always allowing one), a new
    // static prop is drawn this frame on provisional lighting - the entity
    // path, leaf cube and local lights, a few traces - and resolved for real
    // on a later frame. The lighting settles over a few frames instead of the
    // game stopping for most of a second.
    if ( !pLit && bStaticProp && g_nStaticPropResolves > 0 &&
         g_flModelLightResolveMs >= kStaticPropResolveBudgetMs )
    {
        ResolveModelLightingUncached( pModel, vPos, false, s_Uncached, true );
        ++g_nModelLightsDeferred;
        pLit = &s_Uncached;
    }

    if ( !pLit )
    {
        // A hash that collides with a different point, or a full table, is
        // resolved every time rather than cached - correct, just slower.
        if ( !g_ModelLightIndex.IsValidIndex( nIndex ) &&
             g_ModelLightCache.Count() < kMaxModelLightCache )
        {
            const int nNew = g_ModelLightCache.AddToTail();
            ResolveModelLightingUncached( pModel, vPos, bStaticProp,
                                          g_ModelLightCache[nNew] );
            g_ModelLightIndex.Insert( nKey, nNew );
            pLit = &g_ModelLightCache[nNew];
        }
        else
        {
            ResolveModelLightingUncached( pModel, vPos, bStaticProp, s_Uncached );
            pLit = &s_Uncached;
        }
    }

    for ( int i = 0; i < 6; ++i )
        inst.m_AmbientCube[i] = pLit->m_AmbientCube[i];
    inst.m_nLights = pLit->m_nLights;
    for ( int i = 0; i < pLit->m_nLights; ++i )
        inst.m_Lights[i] = pLit->m_Lights[i];

    const ModelLightCensus_t &c = pLit->m_Census;
    g_nModelLightsSet += pLit->m_nLights;
    g_nModelLightsPvsCulled += c.m_nPvsCulled;
    g_nModelLightsOccluded += c.m_nOccluded;
    g_nModelLightsInCube += c.m_nInAmbientCube;
    g_nModelLightsFolded += c.m_nFolded;
    if ( c.m_bSpherical )
        ++g_nModelsSpherical;
    if ( c.m_bSunlit )
        ++g_nModelsSunlit;
    if ( c.m_bSunNoSkyLeaf )
        ++g_nModelsSunNoSkyLeaf;
    if ( c.m_bSunOccluded )
        ++g_nModelsSunOccluded;
}

//-----------------------------------------------------------------------------
// Where a model is lit from.
//
// Valve does not light a model at its bounds centre, which is what the port
// did: a static prop is lit from its lump's lighting origin when the mapper set
// one (STATIC_PROP_USE_LIGHTING_ORIGIN, CStaticProp::Init, engine/
// staticpropmgr.cpp:558) and otherwise, like every studio model, from the
// model's own $illumposition moved into place (R_ComputeLightingOrigin,
// engine/l_studio.cpp:336). An illumposition attachment needs a posed
// skeleton the lighting does not have here; such a model falls back to the
// unattached transform. The bounds centre remains only for a model whose
// header is not loaded.
//-----------------------------------------------------------------------------
Vector ModelLightingOrigin( const CStudioModel *pModel, const Vector &vOrigin,
                            const QAngle &angAngles, const StaticProp_t *pStaticProp )
{
    if ( pStaticProp && ( pStaticProp->m_nFlags & STATIC_PROP_USE_LIGHTING_ORIGIN ) )
        return pStaticProp->m_vLightingOrigin;

    studiohdr_t *pStudioHdr = ( g_pMDLCache && pModel->m_hMDL != MDLHANDLE_INVALID )
                                  ? g_pMDLCache->GetStudioHdr( pModel->m_hMDL )
                                  : NULL;
    if ( pStudioHdr )
    {
        matrix3x4_t matrix;
        AngleMatrix( angAngles, vOrigin, matrix );
        Vector vCenter;
        VectorTransform( pStudioHdr->illumposition, matrix, vCenter );
        return vCenter;
    }

    return vOrigin + ( pModel->m_vMins + pModel->m_vMaxs ) * 0.5f;
}

//-----------------------------------------------------------------------------
// Add one instance to this frame's list if it survives culling.
//-----------------------------------------------------------------------------
void GatherModel( const CStudioModel *pModel, const Vector &vOrigin,
                  const QAngle &angAngles, const Frustum_t &frustum,
                  const StaticProp_t *pStaticProp )
{
    if ( !pModel || !pModel->m_bValid )
        return;

    // Cull by the model's bounds moved to the instance's origin. Not rotated:
    // an axis-aligned box around a rotated model is conservative in the right
    // direction, and something wrongly kept is invisible while something
    // wrongly culled is a hole.
    const Vector vMins = vOrigin + pModel->m_vCullMins;
    const Vector vMaxs = vOrigin + pModel->m_vCullMaxs;

    if ( g_bFrustumEnabled && R_CullBox( vMins, vMaxs, frustum ) )
        return;

    if ( g_pCurrentVis )
    {
        worldbrushdata_t *pWorld = WorldBrush();
        if ( pWorld && pWorld->nodes &&
             !BoxVisibleInPvs( pWorld->nodes, vMins, vMaxs, g_pCurrentVis ) )
        {
            ++g_nModelsSkippedPvs;
            return;
        }
    }

    VisibleModel_t inst;
    inst.m_pModel = pModel;
    inst.m_vOrigin = vOrigin;
    inst.m_angAngles = angAngles;
    inst.m_flDistSq = ( vOrigin - g_vecCameraOrigin ).LengthSqr();
    inst.m_flPosePhase = HashInstancePhase( pModel, vOrigin, angAngles );

    ResolveModelLighting( pModel, ModelLightingOrigin( pModel, vOrigin, angAngles,
                                                       pStaticProp ),
                          pStaticProp != NULL, inst );

    {
        // Mean luminance over the six faces, tracked so the log can say
        // whether the map is actually lighting these.
        float flLum = 0.0f;
        for ( int i = 0; i < 6; ++i )
        {
            flLum += 0.30f * inst.m_AmbientCube[i].x +
                     0.59f * inst.m_AmbientCube[i].y +
                     0.11f * inst.m_AmbientCube[i].z;
        }
        flLum *= ( 1.0f / 6.0f );

        if ( g_nAmbientSampled == 0 || flLum < g_flAmbientMin )
            g_flAmbientMin = flLum;
        if ( g_nAmbientSampled == 0 || flLum > g_flAmbientMax )
            g_flAmbientMax = flLum;
        ++g_nAmbientSampled;
    }

    g_VisibleModels.AddToTail( inst );
}

//-----------------------------------------------------------------------------
void DrawStaticProps( IMatRenderContext *pRenderContext )
{
    const double flPropStart = Plat_FloatTime();

    // Per-instance lighting is cached per map; drop it when the map changed.
    CheckModelLightCache();

    const int nProps = StaticPropCount();
    if ( !pRenderContext || nProps <= 0 )
        return;

    int nWidth = 0, nHeight = 0;
    pRenderContext->GetRenderTargetDimensions( nWidth, nHeight );
    if ( nWidth <= 0 || nHeight <= 0 )
        return;

    Frustum_t frustum;
    if ( g_bFrustumEnabled )
    {
        GeneratePerspectiveFrustum( g_vecCameraOrigin, g_angCameraAngles,
                                    8.0f, 16384.0f, 75.0f,
                                    (float)nWidth / (float)nHeight, frustum );
    }

    // The ambient cube is no longer set here. It is a property of where each
    // model stands, not of the pass, so it is sampled per instance at gather
    // time and uploaded in DrawModelMeshes. Setting one value for the whole
    // frame was the stand-in this replaces.

    // The four light slots are no longer cleared here. They are filled per
    // instance in DrawModelMeshes from the map's own worldlights, because
    // which lights reach a model is a property of where it stands.

    // Props and entity models are rigid. Pin the bone count rather than
    // inheriting whatever the last draw left set: the vertexlit shader picks
    // its combo from GetCurrentNumBones, so a stale non-zero value selects a
    // skinned variant that then reads bone matrices nobody uploaded. The
    // result is vertices transformed by whatever happens to be in the constant
    // file - a model that is present, textured, and geometrically wrong.
    pRenderContext->SetNumBoneWeights( 0 );

    const int nMaxVerts = pRenderContext->GetMaxVerticesToRender( NULL );
    const int nMaxIndices = pRenderContext->GetMaxIndicesToRender();

    //-------------------------------------------------------------------------
    // Gather everything drawable, from both sources, into one list.
    //-------------------------------------------------------------------------
    g_VisibleModels.RemoveAll();

    // Static props: the sprp game lump.
    for ( int p = 0; p < nProps; ++p )
    {
        const StaticProp_t *pProp = StaticProp( p );
        if ( !pProp )
            continue;

        // Resolved once per map, not once per prop per frame. The by-name
        // lookup this replaces was a linear scan with string compares.
        if ( !g_PropModelCache.IsValidIndex( pProp->m_nModelIndex ) )
            continue;

        GatherModel( g_PropModelCache[ pProp->m_nModelIndex ],
                     pProp->m_vOrigin, pProp->m_angAngles, frustum, pProp );
    }

    const int nPropsThisPass = g_VisibleModels.Count();

    // Map entities: prop_dynamic, prop_physics, the NPCs. Everything a map
    // places that is not static-prop scenery, and none of it was drawn at all
    // before - a station with 178 physics props in it rendered as an empty
    // room.
    const int nEntities = EntityCount();
    for ( int e = 0; e < nEntities; ++e )
    {
        const MapEntity_t *pEnt = Entity( e );
        if ( !pEnt || !pEnt->m_bDrawable )
            continue;

        if ( !g_EntityModelCache.IsValidIndex( e ) )
            continue;

        GatherModel( g_EntityModelCache[e], pEnt->m_vOrigin,
                     pEnt->m_angAngles, frustum, NULL );
    }

    g_nPropsDrawn += nPropsThisPass;
    g_nEntitiesDrawn += g_VisibleModels.Count() - nPropsThisPass;

    //-------------------------------------------------------------------------
    // Sort once, nearest first. Both passes read this order - forwards for
    // opaque, backwards for translucent.
    //-------------------------------------------------------------------------
    if ( g_VisibleModels.Count() > 1 )
    {
        qsort( g_VisibleModels.Base(), g_VisibleModels.Count(),
               sizeof( VisibleModel_t ), VisibleModelCompare );
    }

    //-------------------------------------------------------------------------
    // Opaque, nearest first. The depth buffer sorts these, so the order is
    // free to serve the vertex budget instead: what runs out is the farthest
    // geometry, the same geometry every frame.
    //-------------------------------------------------------------------------
    for ( int i = 0; i < g_VisibleModels.Count(); ++i )
    {
        DrawModelMeshes( pRenderContext, g_VisibleModels[i], false,
                         nMaxVerts, nMaxIndices );
    }

    //-------------------------------------------------------------------------
    // Then translucent, back to front, across props and entities together.
    //
    // A blended surface reads the colour already in the buffer, so whatever is
    // behind it has to be drawn first, and it must not write depth or it will
    // occlude things behind it that have not drawn yet. The shader already
    // gets the blend and depth-write state right per material
    // (wiiu_vertexlit.cpp) - what was missing was the ORDER.
    //
    // Sorted per instance rather than per mesh. Per-mesh is what the engine
    // does and is strictly more correct, but it needs a full sort of every
    // translucent mesh in the frame; per-instance fixes the case that shows -
    // two translucent objects overlapping - and leaves only the ordering of
    // translucent meshes within one model wrong.
    //-------------------------------------------------------------------------
    for ( int i = g_VisibleModels.Count() - 1; i >= 0; --i )
    {
        DrawModelMeshes( pRenderContext, g_VisibleModels[i], true,
                         nMaxVerts, nMaxIndices );
    }

    g_flPropDrawMs += ( Plat_FloatTime() - flPropStart ) * 1000.0;
}
//-----------------------------------------------------------------------------
// Brush entities: the half of a map's entities that is made of world geometry.
//
// A mapper builds a door, a lift, a breakable window or a piece of func_brush
// detail out of brushes exactly like the rest of the level, then turns it into
// an entity. vbsp pulls those brushes out of the world model into a submodel of
// their own and leaves the entity referencing it as "*N". The faces stay in the
// same LUMP_FACES array as everything else - they are simply no longer reachable
// from the world's BSP tree, because no leaf's marksurfaces point at them.
//
// That is why nothing here drew them and nothing reported them missing: the
// tree walk visited every leaf it could and gathered every surface those leaves
// named, and was complete by its own measure while a third of the map's faces
// sat outside it. On background01 that is 31 submodels; on a real level it is
// every door in it.
//
// The transform is the entity's, not the submodel's. vbsp writes brush vertices
// in map coordinates and leaves the entity origin at 0 0 0 for anything that
// does not rotate, so the common case is an identity matrix and geometry that
// lands exactly where the world left a hole for it. Rotating entities get an
// origin brush, vbsp recentres their geometry on it, and the origin/angles keys
// put it back - which is the same thing R_DrawBrushModel does with
// g_BrushToWorldMatrix.
//-----------------------------------------------------------------------------
void DrawBrushEntities( IMatRenderContext *pRenderContext )
{
    worldbrushdata_t *pWorld = WorldBrush();
    if ( !pRenderContext || !pWorld )
        return;

    const int nEntities = EntityCount();
    if ( nEntities <= 0 || SubmodelCount() <= 1 )
        return;

    const double flStart = Plat_FloatTime();

    int nWidth = 0, nHeight = 0;
    pRenderContext->GetRenderTargetDimensions( nWidth, nHeight );
    if ( nWidth <= 0 || nHeight <= 0 )
        return;

    Frustum_t frustum;
    if ( g_bFrustumEnabled )
    {
        GeneratePerspectiveFrustum( g_vecCameraOrigin, g_angCameraAngles,
                                    8.0f, 16384.0f, 75.0f,
                                    (float)nWidth / (float)nHeight, frustum );
    }

    const int nMaxVerts = pRenderContext->GetMaxVerticesToRender( NULL );
    const int nMaxIndices = pRenderContext->GetMaxIndicesToRender();

    for ( int e = 0; e < nEntities; ++e )
    {
        const MapEntity_t *pEnt = Entity( e );
        if ( !pEnt || pEnt->m_nBrushModel <= 0 )
            continue;

        // A trigger's faces are as real as a door's and wear a tools material
        // that says nothing about being invisible. Only the classname does.
        if ( pEnt->m_bVolumeOnly )
        {
            ++g_nBrushEntitiesVolume;
            continue;
        }

        const Submodel_t *pSub = Submodel( pEnt->m_nBrushModel );
        if ( !pSub || pSub->m_nFaceCount <= 0 )
            continue;

        // Cull by the submodel's own bounds moved to the entity. Not rotated,
        // for the same reason GatherModel does not rotate a prop's box: an
        // axis-aligned box around a rotated thing is conservative in the
        // direction that keeps it, and something wrongly kept is invisible
        // while something wrongly culled is a hole in the level.
        const Vector vMins = pEnt->m_vOrigin + pSub->m_vMins;
        const Vector vMaxs = pEnt->m_vOrigin + pSub->m_vMaxs;

        if ( g_bFrustumEnabled && R_CullBox( vMins, vMaxs, frustum ) )
            continue;

        if ( g_pCurrentVis && pWorld->nodes &&
             !BoxVisibleInPvs( pWorld->nodes, vMins, vMaxs, g_pCurrentVis ) )
        {
            ++g_nBrushEntitiesCulled;
            continue;
        }

        // Sorted the same way the world's list is, so consecutive faces
        // sharing a material and a lightmap page still share a batch. A door
        // is a handful of faces, but a func_detail brush entity can be
        // hundreds.
        g_BrushSurfaces.RemoveAll();
        g_BrushSurfaces.EnsureCapacity( pSub->m_nFaceCount );
        for ( int f = 0; f < pSub->m_nFaceCount; ++f )
            g_BrushSurfaces.AddToTail( pSub->m_nFirstFace + f );

        g_pSortWorld = pWorld;
        if ( g_BrushSurfaces.Count() > 1 )
        {
            qsort( g_BrushSurfaces.Base(), g_BrushSurfaces.Count(),
                   sizeof( int ), VisibleSurfaceCompare );
        }

        matrix3x4_t rot;
        AngleMatrix( pEnt->m_angAngles, pEnt->m_vOrigin, rot );

        VMatrix model;
        model.Init( rot );

        pRenderContext->MatrixMode( MATERIAL_MODEL );
        pRenderContext->PushMatrix();
        pRenderContext->LoadMatrix( model );

        const int nBefore = g_nSurfacesDrawn;
        DrawSurfaceList( pRenderContext, pWorld, g_BrushSurfaces, nMaxVerts,
                         nMaxIndices );

        pRenderContext->MatrixMode( MATERIAL_MODEL );
        pRenderContext->PopMatrix();

        if ( g_nSurfacesDrawn > nBefore )
        {
            ++g_nBrushEntitiesDrawn;
            g_nBrushSurfacesDrawn += g_nSurfacesDrawn - nBefore;
        }
    }

    g_flWorldDrawMs += ( Plat_FloatTime() - flStart ) * 1000.0;
}


//-----------------------------------------------------------------------------
// The 3D skybox.
//
// A map's distant scenery - a skyline, a cliff face, a suspension bridge - is
// not drawn where it appears to be. It is built as a miniature at 1/scale in
// a sealed region off in the void, and a sky_camera marks the point in that
// miniature standing in for the world origin. The engine draws that region
// first, from skyCamOrigin + mainOrigin/scale, then clears depth so the real
// world covers all of it.
//
// The division is what sells it. Moving a metre in the world moves the sky
// view a sixteenth of a metre, so near miniature geometry parallaxes slightly
// and far miniature geometry does not move at all - which is exactly how
// something genuinely distant behaves.
//
// Angles are NOT scaled and NOT changed: the miniature is built in the same
// orientation as the world, so the same view direction looks at the matching
// part of it.
//-----------------------------------------------------------------------------
void DrawSky3D( IMatRenderContext *pRenderContext )
{
    g_nSky3DSurfaces = 0;
    g_nSky3DModels = 0;

    if ( !pRenderContext || !g_bSky3DEnabled || !HasSky3D() )
        return;

    const float flScale = Sky3DScale();
    if ( flScale <= 0.0f )
        return;

    const Vector vSavedOrigin = g_vecCameraOrigin;

    // The pass is the whole world draw over again with one number changed.
    // Nothing here knows it is drawing a skybox - the PVS does the separating,
    // because the miniature is a sealed region with its own clusters and the
    // sky camera stands inside it.
    g_vecCameraOrigin = Sky3DOrigin() + vSavedOrigin * ( 1.0f / flScale );

    const int nSurfacesBefore = g_nSurfacesDrawn;
    const int nModelsBefore = g_nPropsDrawn + g_nEntitiesDrawn;

    // The miniature's own fog, for the length of this pass only.
    //
    // This is what the 3D skybox is for. Its far edge is a model of a horizon,
    // and a horizon that ends in a hard silhouette against the sky reads as a
    // wall; fogging it to the sky colour is what makes it read as distance.
    // sky_camera carries the range in miniature units, which is why it cannot
    // share the world's - background01 asks for -2300..20000 against the
    // world's 512..20000.
    const FogParams_t *pSavedFog = g_pActiveFog;
    g_pActiveFog = &Sky3DFog();

    DrawWorld( pRenderContext );
    DrawBrushEntities( pRenderContext );
    DrawDisplacements( pRenderContext );
    DrawStaticProps( pRenderContext );

    g_nSky3DSurfaces = g_nSurfacesDrawn - nSurfacesBefore;
    g_nSky3DModels = ( g_nPropsDrawn + g_nEntitiesDrawn ) - nModelsBefore;

    g_vecCameraOrigin = vSavedOrigin;
    g_pActiveFog = pSavedFog;
    ApplyFog( pRenderContext, g_pActiveFog ? *g_pActiveFog : WorldFog() );

    // Depth only. The colour is the sky and has to stay; the depth is a
    // miniature's depth and is meaningless to the world about to be drawn on
    // top of it. Without this the world is z-fought by scenery a sixteenth
    // its size.
    pRenderContext->ClearBuffers( false, true, false );
}

//-----------------------------------------------------------------------------
void ReportLastFrame()
{
    worldbrushdata_t *pWorld = WorldBrush();
    const int nTotal = pWorld ? pWorld->numsurfaces : 0;

    Msg( "HL2U: world: frustum %s pvs %s - %d of %d surface(s) gathered, "
         "drew %d in %d batch(es), %d triangle(s)\n",
         g_bFrustumEnabled ? "ON" : "off", g_bPvsEnabled ? "ON" : "off",
         g_VisibleSurfaces.Count(), nTotal,
         g_nSurfacesDrawn, g_nBatches, g_nTrianglesDrawn );
    if ( HasSky3D() )
    {
        Msg( "HL2U: world: 3d skybox %s at (%.0f %.0f %.0f) scale %.0f - "
             "%d surface(s), %d model(s)\n",
             g_bSky3DEnabled ? "ON" : "off",
             Sky3DOrigin().x, Sky3DOrigin().y, Sky3DOrigin().z, Sky3DScale(),
             g_nSky3DSurfaces, g_nSky3DModels );
    }

    Msg( "HL2U: world: skipped %d disp, %d sky, %d no-material, %d too-big\n",
         g_nSurfacesSkippedDisp, g_nSurfacesSkippedSky,
         g_nSurfacesSkippedNoMaterial,
         g_nSurfacesSkippedTooBig );
    Msg( "HL2U: world: %d displacement(s) drawn, %d PVS-culled\n",
         g_nDispDrawn, g_nDispSkippedPvs );
    Msg( "HL2U: world: skinning %s - %d skinned batch(es), %d weighted\n",
         g_bSkinningEnabled ? "ON" : "off", g_nSkinnedBatches,
         g_nWeightedBatches );
    Msg( "HL2U: world: %d of %d static prop(s) drawn, %d triangle(s) "
         "(%d model(s) PVS-culled)\n",
         g_nPropsDrawn, StaticPropCount(), g_nPropTriangles,
         g_nModelsSkippedPvs );
    Msg( "HL2U: world: %d entity model(s) drawn of %d\n",
         g_nEntitiesDrawn, EntityCount() );
    Msg( "HL2U: world: %d brush entit(ies) drawn, %d surface(s) (%d PVS-culled)\n",
         g_nBrushEntitiesDrawn, g_nBrushSurfacesDrawn,
         g_nBrushEntitiesCulled );
    Msg( "HL2U: world: %d volume-only brush entit(ies) skipped (triggers, "
         "areaportals)\n", g_nBrushEntitiesVolume );
    Msg( "HL2U: world: %d nodraw surface(s) skipped (triggers, hint, skip)\n",
         g_nSurfacesSkippedNoDraw );
    Msg( "HL2U: world: model ambient - %d sampled, luminance %.3f..%.3f; %d world light(s), %d slot(s) filled; "
         "%d neighbour fallback, %d grey fallback\n",
         g_nAmbientSampled, g_flAmbientMin, g_flAmbientMax,
         WorldLightCount(), g_nModelLightsSet,
         g_nAmbientNeighborFallback, g_nAmbientGreyFallback );
    // Two lines: OSReport truncates one this long.
    Msg( "HL2U: world: model lights - %d PVS-culled, %d occluded, %d in leaf cube, "
         "%d folded into cube; %d static prop(s) on 162 samples; "
         "sun on %d, sun cut by leaf %d / by trace %d\n",
         g_nModelLightsPvsCulled, g_nModelLightsOccluded, g_nModelLightsInCube,
         g_nModelLightsFolded, g_nModelsSpherical,
         g_nModelsSunlit, g_nModelsSunNoSkyLeaf, g_nModelsSunOccluded );
    Msg( "HL2U: world: model light cache - %d trace(s), %d resolved, %d cached, "
         "%d deferred; resolve %.2f ms this frame, %.2f ms worst, %.0f ms total\n",
         g_nModelLightTraces, g_nModelLightsResolved, g_ModelLightCache.Count(),
         g_nModelLightsDeferred,
         g_flModelLightResolveMs, g_flModelLightResolveWorstMs,
         g_flModelLightResolveTotalMs );
    Msg( "HL2U: world: prop draw calls %d (%d material bind(s))\n",
         g_nPropDrawCalls, g_nPropMaterialBinds );
    Msg( "HL2U: world: prop meshes %d opaque, %d translucent across %d prop(s), "
         "sorted back to front\n",
         g_nPropOpaqueMeshes, g_nPropTranslucentMeshes,
         g_nPropTranslucentProps );
    Msg( "HL2U: world: dynamic verts %d of %d budget, %d mesh(es) skipped, "
         "%d static mesh draw(s)\n",
         g_nFrameVertsUsed, kFrameVertexBudget, g_nModelsSkippedBudget,
         g_nStaticMeshDraws );
    Msg( "HL2U: world: timing - world %.2f ms, props %.2f ms\n",
         g_flWorldDrawMs, g_flPropDrawMs );

    Msg( "HL2U: world: camera (%.0f %.0f %.0f) angles (%.0f %.0f %.0f)\n",
         g_vecCameraOrigin.x, g_vecCameraOrigin.y, g_vecCameraOrigin.z,
         g_angCameraAngles.x, g_angCameraAngles.y, g_angCameraAngles.z );

    // Which camera is actually driving, and the raw sticks.
    //
    // Worth logging because the two failure modes look the same on screen: a
    // GamePad that reads successfully but never moves leaves the camera
    // perfectly still, and so does a frozen camera. Under an emulator with no
    // controller bound, "input up with zero sticks" is the expected state.
    Msg( "HL2U: world: input %s, sticks L(%.2f %.2f) R(%.2f %.2f) - camera is %s\n",
         g_pInputSystem ? "up" : "ABSENT",
         g_pInputSystem ? g_pInputSystem->GetAnalogValue( JOYSTICK_AXIS( 0, JOY_AXIS_X ) ) / 32767.0f : 0.0f,
         g_pInputSystem ? g_pInputSystem->GetAnalogValue( JOYSTICK_AXIS( 0, JOY_AXIS_Y ) ) / 32767.0f : 0.0f,
         g_pInputSystem ? g_pInputSystem->GetAnalogValue( JOYSTICK_AXIS( 0, JOY_AXIS_U ) ) / 32767.0f : 0.0f,
         g_pInputSystem ? g_pInputSystem->GetAnalogValue( JOYSTICK_AXIS( 0, JOY_AXIS_R ) ) / 32767.0f : 0.0f,
         g_bCameraFrozen ? "frozen"
                         : ( ( g_pInputSystem && g_bPadEverUsed ) ? "on the sticks"
                                                                  : "auto-turning" ) );
}

} // namespace world
