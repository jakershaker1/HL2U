//=============================================================================
// sky_draw.h - the 2D skybox.
//
// A map's sky is six textures, not one. worldspawn carries a "skyname", and
// the faces are that name plus rt / lf / bk / ft / up / dn. There is no
// texture by the bare name, which is why every attempt to load one failed.
//
// The brushes the mapper drew to enclose the level are not the sky - they are
// tagged SURFDRAW_SKY and carry a tools material (toolsskybox) that exists to
// tell the compiler "this is sky", nothing more. Drawing them is what put the
// editor's own texture on screen where the sky should be. They are skipped
// now, and this draws a box around the camera in their place.
//
// What this is NOT: the 3D skybox. That is a second, separate thing - a
// miniature of the world built at 1/16 scale around a sky_camera, drawn as a
// pass of its own. See docs/WORLD.md section 8.6.8.
//=============================================================================

#ifndef HL2U_WORLD_SKY_DRAW_H
#define HL2U_WORLD_SKY_DRAW_H

class IMatRenderContext;

namespace world
{

//-----------------------------------------------------------------------------
// Resolve the six face materials for pszSkyName ("sky_day01_01").
//
// Needs a live material system. Returns false and says which faces are missing
// if any of the six does not resolve; the ones that did still draw, because a
// sky with one bad face is much easier to diagnose on screen than no sky.
//-----------------------------------------------------------------------------
bool LoadSky( const char *pszSkyName );

//-----------------------------------------------------------------------------
// Draw the box, centred on the camera.
//
// Call FIRST, before the world: it writes no depth and tests none, so
// everything drawn afterwards simply covers it. That is what makes a box a few
// hundred units across read as an infinitely distant sky - it is not far away,
// it is just always behind.
//-----------------------------------------------------------------------------
void DrawSky( IMatRenderContext *pRenderContext );

//-----------------------------------------------------------------------------
// Drop the materials. Called on map change.
//-----------------------------------------------------------------------------
void UnloadSky();

} // namespace world

#endif // HL2U_WORLD_SKY_DRAW_H
