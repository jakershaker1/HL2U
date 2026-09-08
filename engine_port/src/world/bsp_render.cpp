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

#include "inputsystem/iinputsystem.h"
#include "tier2/tier2.h"

#include "gl_model_private.h"
#include "gl_matsysiface.h"

#include "materialsystem/imaterial.h"
#include "materialsystem/imaterialsystem.h"
#include "materialsystem/imesh.h"
#include "mathlib/mathlib.h"
#include "mathlib/vmatrix.h"
#include "tier0/dbg.h"
#include "tier1/strtools.h"

#include <string.h>

namespace
{

Vector  g_vecCameraOrigin( 0.0f, 0.0f, 0.0f );
QAngle  g_angCameraAngles( 0.0f, 0.0f, 0.0f );
bool    g_bCameraPlaced = false;
bool    g_bCameraFrozen = false;
bool    g_bPadEverUsed = false;

// Last frame's counters.
int g_nSurfacesDrawn = 0;
int g_nSurfacesSkippedDisp = 0;
int g_nSurfacesSkippedNoMaterial = 0;
int g_nSurfacesSkippedTooBig = 0;
int g_nTrianglesDrawn = 0;
int g_nBatches = 0;
int g_nLeavesVisited = 0;
int g_nPropsDrawn = 0;
int g_nPropTriangles = 0;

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
void DrawWorld( IMatRenderContext *pRenderContext )
{
    worldbrushdata_t *pWorld = WorldBrush();
    if ( !pWorld || !pRenderContext )
        return;

    g_nSurfacesDrawn = 0;
    g_nSurfacesSkippedDisp = 0;
    g_nSurfacesSkippedNoMaterial = 0;
    g_nSurfacesSkippedTooBig = 0;
    g_nTrianglesDrawn = 0;
    g_nBatches = 0;
    g_nLeavesVisited = 0;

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

    //-------------------------------------------------------------------------
    // Gather.
    //-------------------------------------------------------------------------
    g_SurfaceVisFrame.EnsureCount( pWorld->numsurfaces );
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

        RecurseWorld( pWorld, pWorld->nodes, frustum, pVis );
    }
    else
    {
        // Everything, in index order. Useful for "what is actually in this
        // map", and NOT a valid reference for the PVS - see the note on the
        // toggles above.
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

    int i = 0;
    while ( i < g_VisibleSurfaces.Count() )
    {
        SurfaceHandle_t surfID = SurfaceHandleFromIndex( g_VisibleSurfaces[i], pWorld );
        const unsigned int nFlags = MSurf_Flags( surfID );

        if ( nFlags & SURFDRAW_HAS_DISP )
        {
            ++g_nSurfacesSkippedDisp;
            ++i;
            continue;
        }
        if ( nFlags & SURFDRAW_NODRAW )
        {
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
        while ( nBatchEnd < g_VisibleSurfaces.Count() )
        {
            SurfaceHandle_t s = SurfaceHandleFromIndex( g_VisibleSurfaces[nBatchEnd], pWorld );
            if ( MSurf_MaterialSortID( s, pWorld ) != nSortID )
                break;

            const unsigned int f = MSurf_Flags( s );
            if ( ( f & SURFDRAW_HAS_DISP ) || ( f & SURFDRAW_NODRAW ) )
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
        IMesh *pMesh = pRenderContext->GetDynamicMesh();
        CMeshBuilder builder;
        builder.Begin( pMesh, MATERIAL_TRIANGLES, nBatchVerts, nBatchIndices );

        int nBaseVert = 0;
        for ( int s = i; s < nBatchEnd; ++s )
        {
            SurfaceHandle_t sID = SurfaceHandleFromIndex( g_VisibleSurfaces[s], pWorld );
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
void DrawStaticProps( IMatRenderContext *pRenderContext )
{
    g_nPropsDrawn = 0;
    g_nPropTriangles = 0;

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

    // Props are VertexLitGeneric: they have no lightmap and are shaded by an
    // ambient cube plus directional lights. A flat neutral cube is a stand-in -
    // the real value comes from the leaf ambient samples the loader already
    // reads (m_pAmbientSamples), which is the obvious next step and is why the
    // loader keeps them.
    Vector4D ambientCube[6];
    for ( int i = 0; i < 6; ++i )
        ambientCube[i].Init( 0.55f, 0.55f, 0.55f, 1.0f );
    pRenderContext->SetAmbientLightCube( ambientCube );

    LightDesc_t off;
    memset( &off, 0, sizeof( off ) );
    off.m_Type = MATERIAL_LIGHT_DISABLE;
    for ( int i = 0; i < 4; ++i )
        pRenderContext->SetLight( i, off );

    const int nMaxVerts = pRenderContext->GetMaxVerticesToRender( NULL );
    const int nMaxIndices = pRenderContext->GetMaxIndicesToRender();

    for ( int p = 0; p < nProps; ++p )
    {
        const StaticProp_t *pProp = StaticProp( p );
        if ( !pProp )
            continue;

        const char *pszModel = StaticPropModelName( pProp->m_nModelIndex );
        if ( !pszModel )
            continue;

        const CStudioModel *pModel = LoadModel( NULL, pszModel );
        if ( !pModel || !pModel->m_bValid )
            continue;

        // Cull by the model's bounds moved to the prop's origin. Not rotated:
        // an axis-aligned box around a rotated model is conservative in the
        // right direction, and a prop wrongly kept is invisible while one
        // wrongly culled is a hole.
        if ( g_bFrustumEnabled )
        {
            const Vector vMins = pProp->m_vOrigin + pModel->m_vMins;
            const Vector vMaxs = pProp->m_vOrigin + pModel->m_vMaxs;
            if ( R_CullBox( vMins, vMaxs, frustum ) )
                continue;
        }

        // Place it. AngleMatrix gives Source's rotation for a QAngle; the
        // model matrix carries it, so the vertices go up unmodified and the
        // same model's buffer serves every instance.
        matrix3x4_t rot;
        AngleMatrix( pProp->m_angAngles, pProp->m_vOrigin, rot );

        VMatrix model;
        model.Init( rot );

        pRenderContext->MatrixMode( MATERIAL_MODEL );
        pRenderContext->PushMatrix();
        pRenderContext->LoadMatrix( model );

        for ( int m = 0; m < pModel->m_Meshes.Count(); ++m )
        {
            const ModelMesh_t &mesh = pModel->m_Meshes[m];
            if ( mesh.m_nMaterial < 0 ||
                 mesh.m_nMaterial >= pModel->m_Materials.Count() )
                continue;

            IMaterial *pMat = pModel->m_Materials[mesh.m_nMaterial];
            if ( !pMat )
                continue;

            // Only this mesh's own vertices. Uploading the whole model per
            // mesh multiplied the cost by the mesh count and blew the
            // per-frame dynamic budget - 1219 "geometry dropped" refusals in
            // one frame, with the props that fell off simply absent.
            const int nVerts = mesh.m_nVertexCount;
            if ( nVerts <= 0 || nVerts > nMaxVerts ||
                 mesh.m_nIndexCount > nMaxIndices )
                continue;
            if ( mesh.m_nFirstVertex + nVerts > pModel->m_Vertices.Count() )
                continue;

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
                builder.AdvanceVertex();
            }

            for ( int i = 0; i < mesh.m_nIndexCount; ++i )
                builder.FastIndex( pModel->m_Indices[mesh.m_nFirstIndex + i] );

            builder.End();
            pMesh->Draw();

            g_nPropTriangles += mesh.m_nIndexCount / 3;
        }

        pRenderContext->MatrixMode( MATERIAL_MODEL );
        pRenderContext->PopMatrix();

        ++g_nPropsDrawn;
    }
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
    Msg( "HL2U: world: skipped %d disp, %d no-material, %d too-big\n",
         g_nSurfacesSkippedDisp, g_nSurfacesSkippedNoMaterial,
         g_nSurfacesSkippedTooBig );
    Msg( "HL2U: world: %d of %d static prop(s) drawn, %d triangle(s)\n",
         g_nPropsDrawn, StaticPropCount(), g_nPropTriangles );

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
