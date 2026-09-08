//=============================================================================
// bsp_render.h - drawing the loaded world.
//
// Phase 4: draw everything, cull nothing, sort by nothing. The goal is a
// recognisable frame, not a fast one - culling arrives in Phase 5 and needs
// this as the reference image to diff against.
//
// See docs/WORLD.md section 6.
//=============================================================================

#ifndef HL2U_WORLD_BSP_RENDER_H
#define HL2U_WORLD_BSP_RENDER_H

class IMatRenderContext;
class Vector;
class QAngle;

namespace world
{

//-----------------------------------------------------------------------------
// Place the camera. Source world convention: x forward, y left, z up.
//-----------------------------------------------------------------------------
void SetCamera( const Vector &origin, const QAngle &angles );
void GetCamera( Vector &origin, QAngle &angles );

//-----------------------------------------------------------------------------
// Put the camera somewhere the map can be seen from.
//
// Prefers the map's own info_player_start, and falls back to the centre of the
// world bounding box. The fallback is usually inside solid geometry on a real
// map, which is exactly why the entity lump is worth parsing for this.
//-----------------------------------------------------------------------------
void ResetCameraToPlayerStart();

//-----------------------------------------------------------------------------
// Advance the automatic camera by dt seconds.
//
// A static viewpoint hides most world bugs - wrong winding, wrong depth and a
// missing face all look like "that is just what is there" until something
// moves. Until Phase 6 wires the sticks, the camera turns on its own.
//-----------------------------------------------------------------------------
void UpdateCamera( float flDeltaSeconds );

//-----------------------------------------------------------------------------
// Frustum culling and PVS, independently.
//
// They are not the same kind of thing and cannot be tested the same way.
//
// The frustum only rejects geometry that is off-screen, so turning it off must
// change no pixel. That is a real invariant, and the frame diff in
// docs/WORLD.md section 7 tests it.
//
// The PVS rejects geometry that is elsewhere in the map, and "draw everything"
// is NOT a valid reference for it: a map with a 3D skybox keeps a miniature
// copy of the skyline in a separate region, which unculled gets drawn at full
// size in the middle of the view.
//-----------------------------------------------------------------------------
void SetFrustumCullEnabled( bool bEnabled );
void SetPvsEnabled( bool bEnabled );

//-----------------------------------------------------------------------------
// Stop the automatic camera, so a frame can be captured at a repeatable pose.
//-----------------------------------------------------------------------------
void SetCameraFrozen( bool bFrozen );

//-----------------------------------------------------------------------------
// Draw every visible surface in the map.
//
// Sets projection, view and model matrices, then walks surfaces binding the
// material and lightmap page per surface. Displacements are skipped (Phase 7).
//-----------------------------------------------------------------------------
void DrawWorld( IMatRenderContext *pRenderContext );

//-----------------------------------------------------------------------------
// Draw the map's static props.
//
// Separate from DrawWorld because they are a different kind of geometry:
// world surfaces are lightmapped brush faces in world space, props are
// studiomodels placed by a matrix and lit by an ambient cube. They share only
// the frustum.
//-----------------------------------------------------------------------------
void DrawStaticProps( IMatRenderContext *pRenderContext );

//-----------------------------------------------------------------------------
// Counters from the last DrawWorld, for reporting once rather than per frame.
//-----------------------------------------------------------------------------
void ReportLastFrame();

} // namespace world

#endif // HL2U_WORLD_BSP_RENDER_H
