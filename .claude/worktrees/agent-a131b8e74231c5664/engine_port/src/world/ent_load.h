//=============================================================================
// ent_load.h - the map's entity lump, parsed.
//
// LUMP_ENTITIES is a plain text block of brace-delimited key/value blocks, and
// bsp_load already keeps it as a string. This turns it into something that can
// be walked.
//
// Why it matters for rendering: static props are only half of what is placed in
// a map. The other half - doors, physics props, signs, and every NPC - lives
// here as an entity with an origin, angles and usually a model. None of it is
// in worldbrushdata_t and none of it is in the sprp game lump.
//
// What this deliberately is NOT: an entity system. There is no server, no
// think, no AI and no physics. An NPC parsed here is a model at a position -
// a statue in its bind pose. That is the honest ceiling without a game DLL,
// and it is still the difference between an empty station and a populated one.
//
// See docs/WORLD.md section 8.8.
//=============================================================================

#ifndef HL2U_WORLD_ENT_LOAD_H
#define HL2U_WORLD_ENT_LOAD_H

#include "mathlib/vector.h"
#include "tier1/utlstring.h"
#include "tier1/utlvector.h"

namespace world
{

//-----------------------------------------------------------------------------
// One entity, reduced to what can actually be drawn.
//
// The full key/value set is not kept. Everything else in an entity block
// describes behaviour - targetnames, outputs, spawnflags, squad names - and
// behaviour is what this port does not have.
//-----------------------------------------------------------------------------
struct MapEntity_t
{
    CUtlString m_Classname;
    CUtlString m_Model;      // "models/..." if the entity names one
    Vector     m_vOrigin;
    QAngle     m_angAngles;

    // Index into the loaded model list once resolved, or -1.
    int        m_nModelIndex;

    // Set for classnames the port recognises as drawable. An entity without
    // this is parsed and counted but never submitted - a logic_relay has an
    // origin too, and drawing one would be drawing nothing at a place.
    bool       m_bDrawable;
};

//-----------------------------------------------------------------------------
// Parse the loaded map's entity lump. Safe to call with no map loaded.
// Returns the number of entities parsed.
//-----------------------------------------------------------------------------
int ParseEntities();

//-----------------------------------------------------------------------------
// worldspawn's "skyname" - the map's own choice of sky, empty if it names none.
//
// The six sky faces are this name plus rt/lf/bk/ft/up/dn. There is no texture
// by the bare name, so anything asking for one is asking the wrong question.
//-----------------------------------------------------------------------------
const char        *SkyName();

//-----------------------------------------------------------------------------
// The map's sky_camera, if it has one.
//
// A 3D skybox is a miniature of the distant world - a skyline, a mountain
// range, a sun - built somewhere out in the void at 1/scale. sky_camera marks
// the point in that miniature standing in for the world origin, so the sky
// pass views it from skyCamOrigin + mainOrigin/scale.
//
// HasSky3D is false on maps that build no miniature, and there is nothing to
// draw for those. Scale is guaranteed positive when HasSky3D is true.
//-----------------------------------------------------------------------------
bool               HasSky3D();
const Vector      &Sky3DOrigin();
float              Sky3DScale();

//-----------------------------------------------------------------------------
// What came out.
//-----------------------------------------------------------------------------
int                EntityCount();
const MapEntity_t *Entity( int nIndex );

//-----------------------------------------------------------------------------
// Log a histogram of what the map contains: classnames by count, and which of
// them name a model.
//
// This is the measurement that decides what is worth rendering. Guessing which
// entity classes matter from the outside produces a list that does not match
// any actual map.
//-----------------------------------------------------------------------------
void ReportEntities();

//-----------------------------------------------------------------------------
// Drop everything. Called on map change.
//-----------------------------------------------------------------------------
void UnloadEntities();

} // namespace world

#endif // HL2U_WORLD_ENT_LOAD_H
