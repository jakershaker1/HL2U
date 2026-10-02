//=============================================================================
// sky_draw.cpp - the six-sided sky, drawn by Valve's own gl_warp.cpp.
//
// This file used to contain the box itself: its own face table, its own material
// lookup, its own quad builder. All of that exists in engine/gl_warp.cpp, which
// compiles for this target unmodified, so what remains here is the adapter
// between the port's camera and the three functions that file exports:
//
//   R_LoadNamedSkys( name )   resolve the six face materials
//   R_DrawSkyBox( zFar, mask) draw them around the view origin
//   R_UnloadSkys()            drop the references
//
// Two things the port's own version did not do, gained for free:
//
//   - `skytexorder` is Valve's table rather than a mapping worked out by hand.
//     Section 9.8.1 records getting that wrong - "lf" and "rt" swapped, which
//     leaves the box closed and UV-continuous and only shows up as one
//     brightness step. That class of bug is now impossible here.
//   - Faces pointing away from the view are rejected before their material is
//     bound, so a typical frame binds three or four rather than six.
//
// See docs/WORLD.md sections 9.8 and 9.10.12.
//=============================================================================

#include "sky_draw.h"
#include "bsp_render.h"

#include "mathlib/mathlib.h"
#include "mathlib/vector.h"
#include "tier0/dbg.h"
#include "tier1/convar.h"
#include "tier1/strtools.h"

//-----------------------------------------------------------------------------
// The engine globals gl_warp.cpp reads, and the camera this file hands it:
//
//   g_CurrentView*    engine/gl_draw.cpp
//   mat_loadtextures  engine/modelloader.cpp (gl_warp reads it; nothing here)
//
// HL2U: this file used to define all five, because neither engine file was on
// hl2u's link line. nilusr_engine is linked now (docs/ENGINE_BRINGUP.md
// section 9.13), so the port yields: the definitions are gone and DrawSky below
// writes the port's camera into the engine's objects. The engine's have the
// same initial values, and mat_loadtextures the same default and flags, as the
// port's copies did. All of this goes when the render path becomes
// gl_rsurf.cpp's (task 10), which sets g_CurrentView* itself.
//
// CurrentViewForward() is what R_DrawSkyBox backface-culls against and
// CurrentViewOrigin() is what MakeSkyVec centres the box on, so both have to be
// current before the draw, not merely non-zero.
//-----------------------------------------------------------------------------
extern Vector g_CurrentViewOrigin;
extern Vector g_CurrentViewForward;
extern Vector g_CurrentViewRight;
extern Vector g_CurrentViewUp;

// From engine/gl_warp.cpp. Declared rather than included: gl_warp has no header
// of its own, and the engine headers that would carry these drag in the view
// and model world with them.
extern bool R_LoadNamedSkys( const char *pszSkyName );
extern void R_DrawSkyBox( float zFar, int nDrawFlags );
extern void R_UnloadSkys( void );

namespace world
{

namespace
{

bool g_bSkyLoaded = false;

// Half-extent of the box, in the sense R_DrawSkyBox means it: MakeSkyVec scales
// by zFar * 1/sqrt(3), so this is a far-plane distance rather than a size. The
// value does not decide how distant the sky looks - nothing writes depth before
// it, so everything drawn afterwards covers it regardless - it only has to
// clear the near plane and stay inside the projection.
const float kSkyFar = 1000.0f;

} // anonymous namespace

//-----------------------------------------------------------------------------
bool LoadSky( const char *pszSkyName )
{
    UnloadSky();

    if ( !pszSkyName || !pszSkyName[0] )
        return false;

    // R_LoadNamedSkys resolves all six and reports which are missing itself; it
    // returns false if any one of them failed, having still kept the rest.
    g_bSkyLoaded = R_LoadNamedSkys( pszSkyName );

    Msg( "HL2U: sky: '%s' - %s\n", pszSkyName,
         g_bSkyLoaded ? "6 of 6 face(s)"
                      : "INCOMPLETE, some faces missing (see warnings above)" );

    // A partial sky still draws. Six magenta panels would be a worse answer
    // than a gap, and the faces that did resolve are worth having.
    return g_bSkyLoaded;
}

//-----------------------------------------------------------------------------
void DrawSky( IMatRenderContext * )
{
    if ( !g_bSkyLoaded )
        return;

    // Hand the port's camera to the globals gl_warp reads. Done here rather
    // than once per frame elsewhere because this is the only consumer, and a
    // stale forward vector would silently cull the wrong faces - a failure that
    // looks like missing sky rather than like a bookkeeping error.
    Vector vOrigin;
    QAngle angAngles;
    GetCamera( vOrigin, angAngles );

    g_CurrentViewOrigin = vOrigin;
    AngleVectors( angAngles, &g_CurrentViewForward, &g_CurrentViewRight,
                  &g_CurrentViewUp );

    // 0x3F is all six faces; R_DrawSkyBox culls the ones facing away itself.
    R_DrawSkyBox( kSkyFar, 0x3F );
}

//-----------------------------------------------------------------------------
void UnloadSky()
{
    if ( !g_bSkyLoaded )
        return;

    R_UnloadSkys();
    g_bSkyLoaded = false;
}

} // namespace world
