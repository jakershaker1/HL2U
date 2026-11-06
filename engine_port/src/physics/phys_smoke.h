//=============================================================================
// phys_smoke.h - the vphysics/IVP smoke test (HL2U).
//
// Valve's physics has never run on this target. This stands up what the
// server's physics.cpp stands up - surface properties, an IPhysicsEnvironment
// configured the way CPhysicsHook::LevelInitPreEntity configures it, the
// world's static collision from LUMP_PHYSCOLLIDE, and dynamic objects from
// real props' .phy files - steps it at the server's fixed tick, and logs
// enough to say whether it simulated correctly: free fall at sv_gravity,
// resting ON the floor the BSP says is there, stacking, sleeping, and a
// vphysics trace against the world collide compared with the BSP.
//
// Off unless hl2u_map.txt carries the word "physics". It drives the draw pose
// of the map's own prop_physics entities it borrows, so the result is visible.
//
// See docs/PHYSICS.md.
//=============================================================================

#ifndef HL2U_PHYSICS_PHYS_SMOKE_H
#define HL2U_PHYSICS_PHYS_SMOKE_H

class IFileSystem;

namespace physics
{

// From hl2u_map.txt: "physics" runs the drop scenario; "physicsall" also
// simulates every other prop_physics in the map from where the map put it;
// "physslow <n>" steps one tick every n frames, for screenshots of the fall.
void SetSmokeTest( bool bEnabled, bool bAllProps, int nFramesPerTick );
bool SmokeTestEnabled();

// After a map has finished loading (entities parsed, models loaded). Builds
// the environment and the objects. Safe to call when disabled (does nothing).
void SmokeTestMapLoaded( IFileSystem *pFileSystem, const char *pszMapName );

// Once per frame, before the world is drawn.
void SmokeTestFrame();

// Before the map is unloaded: destroys the environment and the collides.
void SmokeTestShutdown();

} // namespace physics

#endif // HL2U_PHYSICS_PHYS_SMOKE_H
