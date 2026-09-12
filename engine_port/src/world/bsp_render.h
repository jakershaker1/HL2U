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

class IFileSystem;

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
// The 3D skybox pass, on its own switch.
//
// Same reasoning as the two above: what the pass adds is distant scenery at
// the horizon, which is exactly where it is hardest to tell miniature from
// world by looking. Turning it off and diffing the frame is the only way to
// say which pixels it actually produced.
//-----------------------------------------------------------------------------
void SetSky3DEnabled( bool bEnabled );

//-----------------------------------------------------------------------------
// Skinning, on its own switch, because it has the strictest test of the four.
//
// In the bind pose every skinning matrix is the identity by definition, so a
// correctly skinned draw must be PIXEL-IDENTICAL to the rigid draw it
// replaces. This is the reference half of that diff.
//
// What the test does NOT prove: with every matrix identity, a wrong bone index
// is invisible. Bone assignment is only exercised once a real pose exists.
//-----------------------------------------------------------------------------
void SetSkinningEnabled( bool bEnabled );

// Dump every bone slot one batch is handed, once. `dumpskin` in hl2u_map.txt.
void SetDumpSkin( bool bEnabled );

//-----------------------------------------------------------------------------
// Displace bone table slot 0 by this many units, to prove the per-vertex bone
// index actually reaches the shader. See the note in the .cpp - the bind pose
// makes a wrong bone index invisible, and this is what separates "slots are
// arriving" from "every vertex reads slot 0".
//-----------------------------------------------------------------------------
void SetBoneProbe( float flUnits );

//-----------------------------------------------------------------------------
// The same, on any slot rather than slot 0. `slotprobe <slot> <units>`.
//
// Slot 0 is the one slot a broken relative constant read still resolves
// correctly, so a probe of it cannot tell a working index path from a dead
// one. This displaces whichever slot is asked for, including slots past the
// batch's own bone table (which the draw fills with the instance matrix).
//-----------------------------------------------------------------------------
void SetSlotProbe( int nSlot, float flUnits );

//-----------------------------------------------------------------------------
// Stop the automatic camera, so a frame can be captured at a repeatable pose.
//-----------------------------------------------------------------------------
void SetCameraFrozen( bool bFrozen );

//-----------------------------------------------------------------------------
// Resolve every static prop's model once, after the models are loaded.
//
// DrawStaticProps used to look each prop's model up by name every frame, and
// the lookup is a linear scan with case-insensitive string compares. That is
// invisible on a small map and crippling on a real one: background01 does
// 118 props x 32 models, d1_trainstation_01 does 298 x 86 - about 6.7 times
// the work, which measured as 60 FPS against 10.
//
// Call after ResolveModelMaterials, and again after any map change.
//-----------------------------------------------------------------------------
void BuildPropModelCache();

//-----------------------------------------------------------------------------
// Load and resolve the model for every drawable map entity, once per map.
//
// Shares the model cache with the static props, so a physics prop placed forty
// times reads its files once. Call after ParseEntities and with a live
// material system, for the same reason the prop models need one.
//-----------------------------------------------------------------------------
void BuildEntityModelCache( IFileSystem *pFileSystem );

//-----------------------------------------------------------------------------
// Tessellate every displacement in the map into static geometry, once.
//
// Terrain, cliffs and most outdoor surfaces in HL2 are displacements. Until
// this runs they are flagged SURFDRAW_HAS_DISP and skipped outright, which
// leaves holes exactly where the ground should be.
//
// Needs a live render context (it uploads) and a resolved material system.
//-----------------------------------------------------------------------------
void BuildDisplacements( IMatRenderContext *pRenderContext );

//-----------------------------------------------------------------------------
// Draw them. Call after DrawWorld - they share its lightmap pages.
//-----------------------------------------------------------------------------
void DrawDisplacements( IMatRenderContext *pRenderContext );

//-----------------------------------------------------------------------------
// Put the camera in front of the first static prop whose model name contains
// pszModelSubstring, and freeze it there.
//
// Chasing a bug in one specific prop otherwise means flying around a level
// hoping to find it, which on a map with 298 props is most of the work. This
// takes the question "what does props_combine/x look like" and answers it
// directly. Case-insensitive, matches anywhere in the path.
//
// Returns false if nothing matched, and lists what the map does contain.
//-----------------------------------------------------------------------------
bool PointCameraAtProp( const char *pszModelSubstring );

//-----------------------------------------------------------------------------
// Hand the map's own fog to the render context.
//
// Call once per frame before the world is drawn. DrawSky3D swaps in the
// sky_camera's fog for its own pass and puts this one back afterwards, so a
// caller only ever has to state the world's.
//-----------------------------------------------------------------------------
void ApplyWorldFog( IMatRenderContext *pRenderContext );

//-----------------------------------------------------------------------------
// Draw every visible surface in the map.
//
// Sets projection, view and model matrices, then walks surfaces binding the
// material and lightmap page per surface. Displacements are skipped (Phase 7).
//-----------------------------------------------------------------------------
void DrawWorld( IMatRenderContext *pRenderContext );

//-----------------------------------------------------------------------------
// Start a frame: zero the per-frame counters and the dynamic vertex budget.
//
// Call once, before anything is drawn. It is separate from DrawWorld because
// DrawWorld is no longer called once per frame - the 3D skybox calls it a
// second time, from the sky camera, and both passes spend the same vertex
// pool. Resetting inside DrawWorld let the second pass wipe the first one's
// accounting, and the budget guard then believed it had room it did not.
//-----------------------------------------------------------------------------
void BeginWorldFrame();

//-----------------------------------------------------------------------------
// Draw the map's 3D skybox, if it has one.
//
// Call after DrawSky (the 2D box) and before DrawWorld. It draws the world
// again from the sky camera - the PVS is what separates the miniature from the
// playable level - and clears depth afterwards, so everything drawn later
// covers it unconditionally.
//
// Does nothing on a map with no sky_camera, which is most indoor maps.
//-----------------------------------------------------------------------------
void DrawSky3D( IMatRenderContext *pRenderContext );

//-----------------------------------------------------------------------------
// Draw the map's brush entities.
//
// Doors, lifts, breakable glass and func_brush detail are world geometry that
// vbsp moved out of the world model into a submodel of its own, referenced by
// the entity as "*N". Nothing reaches them from the BSP tree, so DrawWorld
// cannot draw them however complete its traversal is - they need their own
// pass, with the entity's origin and angles as the model matrix.
//
// Call after DrawWorld, with the same camera and the same PVS still current:
// it reuses the visibility set DrawWorld computed.
//-----------------------------------------------------------------------------
void DrawBrushEntities( IMatRenderContext *pRenderContext );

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
