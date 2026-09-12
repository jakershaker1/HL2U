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

    // The BSP submodel this entity is, for a "*N" model reference, or -1.
    //
    // These are the brush entities: doors, lifts, breakable glass, func_brush
    // detail, the trigger volumes that happen to be visible. Their geometry is
    // a run of faces in the map's own face array rather than a file on disk,
    // so they are drawn by a different path from m_nModelIndex - but they are
    // just as much "an entity that should appear".
    int        m_nBrushModel;

    // True for a brush entity that is a volume rather than something to look
    // at: a trigger, an areaportal, an occluder. Its faces are real and wear a
    // tools material that carries no "do not draw" flag, so nothing in the BSP
    // says to skip them - only the classname does.
    bool       m_bVolumeOnly;

    // Set when m_Model names a studio model. An entity without either this or
    // m_nBrushModel is parsed and counted but never submitted - a logic_relay
    // has an origin too, and drawing one would be drawing nothing at a place.
    bool       m_bDrawable;
};

//-----------------------------------------------------------------------------
// Linear distance fog, as the map asks for it.
//
// Two sets, because a map fogs its world and its 3D skybox separately and the
// second is the point of the first: the miniature is meant to dissolve into
// the sky at its far edge, which is what hides the seam between a model of a
// skyline and the sky behind it. The sky_camera carries its own fogstart and
// fogend for exactly that, in miniature units, and background01's start is
// NEGATIVE - the miniature is fogged from the camera outwards, with no clear
// near band at all.
//
// Colour is 0..1, ready for IMatRenderContext::FogColor3f.
//-----------------------------------------------------------------------------
struct FogParams_t
{
    bool   m_bEnabled;
    Vector m_vColor;
    float  m_flStart;
    float  m_flEnd;
    float  m_flMaxDensity;
};

const FogParams_t &WorldFog();
const FogParams_t &Sky3DFog();

//-----------------------------------------------------------------------------
// An ambient_generic: a sound at a place.
//
// Kept apart from MapEntity_t because it is the one entity class that is not
// drawable and still matters - a station with a train idling in it and wind
// over the platform is a different place from a silent one, and none of that
// is geometry.
//
// m_Sound is what the map wrote in "message". It is usually a soundscript name
// ("Trainyard.train_idle") rather than a file, which is what the sound system
// resolves through Valve's soundemittersystem.
//-----------------------------------------------------------------------------
struct MapAmbient_t
{
    CUtlString m_Sound;
    Vector     m_vOrigin;
    float      m_flVolume;      // 0..1, from "health" (which Source stores 0..10)
    float      m_flRadius;
    int        m_nSpawnFlags;

    // Start silent (spawnflag 16) means the map triggers it later, which needs
    // a game DLL. Not looping (32) means it is a one-shot.
    bool StartsSilent() const   { return ( m_nSpawnFlags & 16 ) != 0; }
    bool IsLooping() const      { return ( m_nSpawnFlags & 32 ) == 0; }

    // Spawnflag 1 is SF_AMBIENT_SOUND_EVERYWHERE: no falloff, no pan.
    bool IsEverywhere() const   { return ( m_nSpawnFlags & 1 ) != 0; }
};

int                 AmbientCount();
const MapAmbient_t *Ambient( int nIndex );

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
