//=============================================================================
// ent_load.cpp - parse LUMP_ENTITIES.
//
// The lump is text: a sequence of brace-delimited blocks, each a list of
// quoted key/value pairs. Parsing it needs no byteswap and no struct layout,
// which makes it the one lump in the file that cannot be got wrong by
// endianness - a pleasant change.
//=============================================================================

#include "ent_load.h"
#include "bsp_load.h"

#include "tier0/dbg.h"
#include "tier1/strtools.h"

#include <stdlib.h>

namespace world
{

namespace
{

CUtlVector< MapEntity_t > g_Entities;

// worldspawn's "skyname". The map names its own sky, and the six face
// textures are that name plus rt/lf/bk/ft/up/dn - there is no single
// texture by the bare name, which is why asking for one always failed.
char g_szSkyName[64] = { 0 };

// sky_camera: the origin and scale of the map's 3D skybox.
//
// A 3D skybox is a miniature of the distant world, built off in the void at
// 1/scale, with a sky_camera marking the point in it that corresponds to the
// world origin. Drawing it is a second pass over that region with the view
// translated to mainOrigin/scale + skyCamOrigin.
//
// Kept apart from the entity list because it is not drawable and never will
// be - it is a viewpoint, not a thing at a place.
Vector g_vSky3DOrigin( 0.0f, 0.0f, 0.0f );
float  g_flSky3DScale = 0.0f;
bool   g_bSky3D = false;
//-----------------------------------------------------------------------------
// Fog, for the world and for the 3D skybox.
//
// Kept apart from the entity list for the same reason sky_camera is: neither
// is a thing at a place, and drawing one would be drawing nothing.
//-----------------------------------------------------------------------------
CUtlVector< world::MapAmbient_t > g_Ambients;

world::FogParams_t g_WorldFog = { false, Vector( 0, 0, 0 ), 0.0f, 0.0f, 1.0f };
world::FogParams_t g_Sky3DFog = { false, Vector( 0, 0, 0 ), 0.0f, 0.0f, 1.0f };

//-----------------------------------------------------------------------------
// "223 216 173" or "0.87 0.85 0.68" -> a 0..1 colour.
//
// Source accepts both spellings and maps ship both. The discriminator is the
// same one Valve uses: any value above 1 means the whole triple was written in
// 0..255. A map that genuinely wants a colour of (1,1,1) reads the same either
// way, so the ambiguity costs nothing.
//-----------------------------------------------------------------------------
bool ParseFogColor( const char *pszValue, Vector &vOut )
{
    float r = 0.0f, g = 0.0f, b = 0.0f;
    if ( sscanf( pszValue, "%f %f %f", &r, &g, &b ) != 3 )
        return false;

    if ( r > 1.0f || g > 1.0f || b > 1.0f )
    {
        r *= ( 1.0f / 255.0f );
        g *= ( 1.0f / 255.0f );
        b *= ( 1.0f / 255.0f );
    }

    vOut.Init( r, g, b );
    return true;
}

//-----------------------------------------------------------------------------
// Brush entities that exist as volumes, not as things to look at.
//
// A trigger has real faces in the BSP wearing tools/toolstrigger, and those
// faces carry NO renderer-visible flag saying not to draw them - measured on
// background01, TOOLS/TOOLSTRIGGER texinfos have flags 0x400, which is
// SURF_NOLIGHT and nothing else. SURF_NODRAW is not set. The engine never
// draws them for a reason that is invisible from inside the BSP: triggers are
// server-side entities and the client is never given a renderable for one.
//
// With no game DLL the classname is the only information there is, so this is
// a list. It is the same shape as the classname whitelist that section 9.11.3
// deleted, and the reason it is right here and was wrong there is the
// direction: that one decided what MAY be drawn and silently lost anything not
// on it; this decides what must NOT be, and anything not on it still draws.
//
// Caught by looking at the screen. The log said "10 brush entit(ies) drawn,
// 42 surface(s)", which is exactly what success looks like.
//-----------------------------------------------------------------------------
bool IsNonRenderableVolume( const char *pszClass )
{
    if ( !pszClass || !pszClass[0] )
        return false;

    // Every trigger_*, of which HL2 has dozens.
    if ( !Q_strnicmp( pszClass, "trigger_", 8 ) )
        return true;

    static const char *kVolumes[] =
    {
        "func_areaportal",       // and func_areaportalwindow, by prefix
        "func_occluder",
        "func_viscluster",
        "func_ladder",           // the climb volume, not the visible ladder
        "func_instance",
        "func_nav_",
        "func_smokevolume",      // draws its own particles, not its brush
        "func_precipitation",
        "func_dustcloud",
        "func_fish_pool",
        "env_",                  // env_* brush volumes carry no geometry
        "point_",
        "info_",
        "logic_",
        "filter_",
        "ai_",
    };

    for ( int i = 0; i < (int)( sizeof( kVolumes ) / sizeof( kVolumes[0] ) ); ++i )
    {
        if ( !Q_strnicmp( pszClass, kVolumes[i], Q_strlen( kVolumes[i] ) ) )
            return true;
    }

    return false;
}

//-----------------------------------------------------------------------------
// Whether an entity's "model" key names a studio model this port can load.
//
// This used to be a whitelist of classname prefixes - prop_dynamic,
// prop_physics, npc_, item_, weapon_ and a few more - which is the wrong
// question asked of the wrong field. There is no game DLL here, so a classname
// carries no behaviour worth branching on; what decides whether something can
// be drawn is whether it names a model. The whitelist silently dropped every
// prop_door_rotating, prop_static, prop_vehicle, combine_mine, grenade, every
// mod's own classes, and anything Valve named without a matching prefix.
//
// Two things still have to be excluded, and the model name says both:
//   "*N"   is a brush model - a run of world faces, not a file. Those are
//          drawn by DrawBrushEntities instead; see Submodel_t.
//   ".spr" is a sprite, and .vmt/.pcf likewise: real files, but not studio
//          models, and handing one to the MDL loader is a guaranteed failure
//          report on a file that was never a model.
//-----------------------------------------------------------------------------
bool NamesStudioModel( const char *pszModel )
{
    if ( !pszModel || !pszModel[0] || pszModel[0] == '*' )
        return false;

    const int nLen = Q_strlen( pszModel );
    return nLen > 4 && !Q_stricmp( pszModel + nLen - 4, ".mdl" );
}

//-----------------------------------------------------------------------------
// Read one quoted string. Returns the character after the closing quote, or
// NULL if there is not one.
//-----------------------------------------------------------------------------
const char *ReadQuoted( const char *p, char *pszOut, int nOutLen )
{
    pszOut[0] = '\0';

    while ( *p && (unsigned char)*p <= ' ' )
        ++p;

    if ( *p != '"' )
        return NULL;
    ++p;

    int n = 0;
    while ( *p && *p != '"' )
    {
        if ( n < nOutLen - 1 )
            pszOut[n++] = *p;
        ++p;
    }
    pszOut[n] = '\0';

    if ( *p != '"' )
        return NULL;
    return p + 1;
}

} // namespace

//-----------------------------------------------------------------------------
int ParseEntities()
{
    g_Entities.RemoveAll();
    g_szSkyName[0] = '\0';

    g_vSky3DOrigin.Init( 0.0f, 0.0f, 0.0f );
    g_flSky3DScale = 0.0f;
    g_bSky3D = false;

    const world::FogParams_t kNoFog =
        { false, Vector( 0, 0, 0 ), 0.0f, 0.0f, 1.0f };
    g_WorldFog = kNoFog;
    g_Sky3DFog = kNoFog;
    g_Ambients.RemoveAll();

    const char *p = EntityText();
    if ( !p )
        return 0;

    while ( *p )
    {
        // To the next block.
        while ( *p && *p != '{' )
            ++p;
        if ( !*p )
            break;
        ++p;

        // sky_camera's "scale" has nowhere to live in MapEntity_t and no
        // meaning for anything else, so it is read into a local and committed
        // at the end of the block - the classname can arrive after it.
        float flScale = 0.0f;
        int nUseAngles = 0;
        int nFogBlend = 0;

        // Fog keys, collected as they are seen. An entity's keys arrive in no
        // particular order, so what they mean cannot be decided until the
        // block closes and the classname is known.
        world::FogParams_t fog = { false, Vector( 0, 0, 0 ), 0.0f, 0.0f, 1.0f };
        bool bSawFogEnable = false;

        // ambient_generic's own keys. "health" is Source's spelling of volume
        // and runs 0..10; "message" is the sound.
        char szMessage[160] = { 0 };
        float flHealth = 10.0f;
        float flRadius = 1250.0f;
        int   nSpawnFlags = 0;

        MapEntity_t ent;
        ent.m_vOrigin.Init( 0.0f, 0.0f, 0.0f );
        ent.m_angAngles.Init( 0.0f, 0.0f, 0.0f );
        ent.m_nModelIndex = -1;
        ent.m_nBrushModel = -1;
        ent.m_bVolumeOnly = false;
        ent.m_bDrawable = false;

        while ( *p )
        {
            while ( *p && (unsigned char)*p <= ' ' )
                ++p;

            if ( *p == '}' )
            {
                ++p;
                break;
            }
            if ( !*p )
                break;

            char szKey[128], szValue[256];
            const char *pNext = ReadQuoted( p, szKey, sizeof( szKey ) );
            if ( !pNext )
            {
                // Malformed. Skip to the end of the block rather than
                // abandoning the whole lump - one bad entity should not cost
                // every entity after it.
                while ( *p && *p != '}' )
                    ++p;
                if ( *p )
                    ++p;
                break;
            }
            p = pNext;

            pNext = ReadQuoted( p, szValue, sizeof( szValue ) );
            if ( !pNext )
            {
                while ( *p && *p != '}' )
                    ++p;
                if ( *p )
                    ++p;
                break;
            }
            p = pNext;

            if ( !Q_stricmp( szKey, "classname" ) )
            {
                ent.m_Classname.Set( szValue );
            }
            else if ( !Q_stricmp( szKey, "model" ) )
            {
                ent.m_Model.Set( szValue );
            }
            else if ( !Q_stricmp( szKey, "origin" ) )
            {
                float x = 0.0f, y = 0.0f, z = 0.0f;
                sscanf( szValue, "%f %f %f", &x, &y, &z );
                ent.m_vOrigin.Init( x, y, z );
            }
            else if ( !Q_stricmp( szKey, "message" ) )
            {
                V_strncpy( szMessage, szValue, sizeof( szMessage ) );
            }
            else if ( !Q_stricmp( szKey, "health" ) )
            {
                flHealth = (float)atof( szValue );
            }
            else if ( !Q_stricmp( szKey, "radius" ) )
            {
                flRadius = (float)atof( szValue );
            }
            else if ( !Q_stricmp( szKey, "spawnflags" ) )
            {
                nSpawnFlags = atoi( szValue );
            }
            else if ( !Q_stricmp( szKey, "fogenable" ) )
            {
                fog.m_bEnabled = ( atoi( szValue ) != 0 );
                bSawFogEnable = true;
            }
            else if ( !Q_stricmp( szKey, "fogcolor" ) )
            {
                ParseFogColor( szValue, fog.m_vColor );
            }
            else if ( !Q_stricmp( szKey, "fogstart" ) )
            {
                fog.m_flStart = (float)atof( szValue );
            }
            else if ( !Q_stricmp( szKey, "fogend" ) )
            {
                fog.m_flEnd = (float)atof( szValue );
            }
            else if ( !Q_stricmp( szKey, "fogmaxdensity" ) )
            {
                fog.m_flMaxDensity = (float)atof( szValue );
            }
            else if ( !Q_stricmp( szKey, "skyname" ) )
            {
                V_strncpy( g_szSkyName, szValue, sizeof( g_szSkyName ) );
            }
            else if ( !Q_stricmp( szKey, "scale" ) )
            {
                flScale = (float)atof( szValue );
            }
            else if ( !Q_stricmp( szKey, "use_angles" ) )
            {
                nUseAngles = atoi( szValue );
            }
            else if ( !Q_stricmp( szKey, "fogblend" ) )
            {
                nFogBlend = atoi( szValue );
            }
            else if ( !Q_stricmp( szKey, "angles" ) )
            {
                float pitch = 0.0f, yaw = 0.0f, roll = 0.0f;
                sscanf( szValue, "%f %f %f", &pitch, &yaw, &roll );
                ent.m_angAngles.Init( pitch, yaw, roll );
            }
        }

        if ( ent.m_Classname.IsEmpty() )
            continue;

        if ( !Q_stricmp( ent.m_Classname.Get(), "ambient_generic" ) )
        {
            if ( szMessage[0] )
            {
                world::MapAmbient_t amb;
                amb.m_Sound.Set( szMessage );
                amb.m_vOrigin = ent.m_vOrigin;
                // Source's "health" is 0..10. Clamped rather than trusted: a
                // map with 0 there wants silence, and one with a larger number
                // does not get to be louder than everything else.
                amb.m_flVolume = flHealth * 0.1f;
                if ( amb.m_flVolume < 0.0f ) amb.m_flVolume = 0.0f;
                if ( amb.m_flVolume > 1.0f ) amb.m_flVolume = 1.0f;
                amb.m_flRadius = flRadius;
                amb.m_nSpawnFlags = nSpawnFlags;
                g_Ambients.AddToTail( amb );
            }
            continue;
        }

        // The map's fog controller.
        //
        // A level carries several and switches between them as the player
        // moves - d1_trainstation_01 has three, one per area. Switching is
        // game-DLL logic (env_fog_controller is an entity with inputs), so
        // without one the only defensible choice is the one the map ships
        // enabled, and the only honest thing to do is say which was taken.
        //
        // Source picks by spawnflag 1 (Master) and falls back to the first
        // controller it finds. None of HL2's early maps set that flag, so the
        // fallback is what actually runs, and "first with fogenable 1" is the
        // same choice with the disabled ones skipped - which matters here
        // because two of trainstation's three are off and taking the first
        // regardless would fog the level with a controller the map has
        // switched out.
        if ( !Q_stricmp( ent.m_Classname.Get(), "env_fog_controller" ) ||
             !Q_stricmp( ent.m_Classname.Get(), "fog_controller" ) )
        {
            if ( fog.m_bEnabled && !g_WorldFog.m_bEnabled )
                g_WorldFog = fog;
            continue;
        }

        if ( !Q_stricmp( ent.m_Classname.Get(), "sky_camera" ) )
        {
            // The miniature's own fog, in miniature units. Taken whether or
            // not fogenable is set on the sky_camera: a 3D skybox that is not
            // fogged is simply a crisp one, and background01 asks for a start
            // of -2300 - fog from behind the camera outwards, no clear band at
            // all - which is not a value anything would arrive at by accident.
            if ( bSawFogEnable || fog.m_flEnd > fog.m_flStart )
                g_Sky3DFog = fog;

            // Scale 0 would divide by zero; scale 1 would draw the world on
            // top of itself. Either means the entity is not usable.
            if ( flScale > 0.0f )
            {
                g_vSky3DOrigin = ent.m_vOrigin;
                g_flSky3DScale = flScale;
                g_bSky3D = true;
            }

            // use_angles does NOT orient the miniature. Source's sky pass
            // keeps the main view's angles and changes only the origin
            // (CSkyboxView::DrawInternal, game/client/viewrender.cpp), and
            // CSkyCamera::Activate (game/server/SkyCamera.cpp) uses the
            // entity's angles for one thing: the fog blend direction, which
            // the client reads only when fogblend is set. The port has no fog
            // blending, so what is missing is fogblend - fogcolor2 mixed in by
            // view direction - and use_angles only matters through it.
            if ( nFogBlend )
            {
                Warning( "HL2U: ent: sky_camera fogblend=1 is ignored - no fog "
                         "blending, fogcolor alone is used%s\n",
                         nUseAngles ? " (use_angles would set its direction)"
                                    : "" );
            }
            continue;
        }

        // A model reference beginning with '*' is a brush model: an index into
        // the BSP's own submodel list, not a file. It is still drawable - a
        // func_door is geometry at a place like anything else - just drawn
        // from world faces rather than from a studio model.
        const char *pszModel = ent.m_Model.Get();

        ent.m_nBrushModel = -1;
        if ( pszModel && pszModel[0] == '*' )
        {
            const int nSubmodel = atoi( pszModel + 1 );

            // Submodel 0 is the world itself. An entity claiming it would draw
            // the whole level a second time at its own origin.
            if ( nSubmodel > 0 )
                ent.m_nBrushModel = nSubmodel;
        }

        ent.m_bDrawable = NamesStudioModel( pszModel );
        ent.m_bVolumeOnly = IsNonRenderableVolume( ent.m_Classname.Get() );

        g_Entities.AddToTail( ent );
    }

    return g_Entities.Count();
}

//-----------------------------------------------------------------------------
const char *SkyName()
{
    return g_szSkyName;
}

//-----------------------------------------------------------------------------
int AmbientCount()
{
    return g_Ambients.Count();
}

const MapAmbient_t *Ambient( int nIndex )
{
    if ( nIndex < 0 || nIndex >= g_Ambients.Count() )
        return NULL;
    return &g_Ambients[nIndex];
}

//-----------------------------------------------------------------------------
const FogParams_t &WorldFog()
{
    return g_WorldFog;
}

const FogParams_t &Sky3DFog()
{
    return g_Sky3DFog;
}

//-----------------------------------------------------------------------------
bool HasSky3D()
{
    return g_bSky3D;
}

const Vector &Sky3DOrigin()
{
    return g_vSky3DOrigin;
}

float Sky3DScale()
{
    return g_flSky3DScale;
}

//-----------------------------------------------------------------------------
int EntityCount()
{
    return g_Entities.Count();
}

const MapEntity_t *Entity( int nIndex )
{
    if ( nIndex < 0 || nIndex >= g_Entities.Count() )
        return NULL;
    return &g_Entities[nIndex];
}

//-----------------------------------------------------------------------------
void ReportEntities()
{
    Msg( "HL2U: ent: %d entit(ies)\n", g_Entities.Count() );

    // Histogram by classname, counting how many of each are drawable. Built
    // with a linear scan because the list is a few hundred entries and this
    // runs once per map.
    struct Bucket_t
    {
        CUtlString m_Class;
        int        m_nTotal;
        int        m_nDrawable;
        int        m_nBrush;
    };
    CUtlVector< Bucket_t > buckets;

    for ( int i = 0; i < g_Entities.Count(); ++i )
    {
        const MapEntity_t &ent = g_Entities[i];

        int nFound = -1;
        for ( int b = 0; b < buckets.Count(); ++b )
        {
            if ( !Q_stricmp( buckets[b].m_Class.Get(), ent.m_Classname.Get() ) )
            {
                nFound = b;
                break;
            }
        }

        if ( nFound < 0 )
        {
            Bucket_t bucket;
            bucket.m_Class.Set( ent.m_Classname.Get() );
            bucket.m_nTotal = 0;
            bucket.m_nDrawable = 0;
            bucket.m_nBrush = 0;
            nFound = buckets.AddToTail( bucket );
        }

        ++buckets[nFound].m_nTotal;
        if ( ent.m_bDrawable )
            ++buckets[nFound].m_nDrawable;
        if ( ent.m_nBrushModel > 0 )
            ++buckets[nFound].m_nBrush;
    }

    int nDrawableTotal = 0;
    int nBrushTotal = 0;
    for ( int b = 0; b < buckets.Count(); ++b )
    {
        // Only the classes that produce something to draw, plus a count of the
        // rest. A full histogram of a real map is a hundred lines of triggers
        // and logic entities, which buries the answer being looked for.
        if ( buckets[b].m_nDrawable > 0 || buckets[b].m_nBrush > 0 )
        {
            Msg( "HL2U: ent:   %-28s %3d (%d model, %d brush)\n",
                 buckets[b].m_Class.Get(), buckets[b].m_nTotal,
                 buckets[b].m_nDrawable, buckets[b].m_nBrush );
            nDrawableTotal += buckets[b].m_nDrawable;
            nBrushTotal += buckets[b].m_nBrush;
        }
    }

    Msg( "HL2U: ent: %d model + %d brush drawable across %d class(es)\n",
         nDrawableTotal, nBrushTotal, buckets.Count() );

    // Fog, which has no entity count to report it beside and is the kind of
    // thing that is either obviously right or invisible.
    if ( g_WorldFog.m_bEnabled )
    {
        Msg( "HL2U: ent: fog %.0f..%.0f colour (%.2f %.2f %.2f)\n",
             g_WorldFog.m_flStart, g_WorldFog.m_flEnd,
             g_WorldFog.m_vColor.x, g_WorldFog.m_vColor.y,
             g_WorldFog.m_vColor.z );
    }
    else
    {
        Msg( "HL2U: ent: no enabled env_fog_controller - world unfogged\n" );
    }

    if ( g_Sky3DFog.m_bEnabled )
    {
        Msg( "HL2U: ent: 3d sky fog %.0f..%.0f colour (%.2f %.2f %.2f)\n",
             g_Sky3DFog.m_flStart, g_Sky3DFog.m_flEnd,
             g_Sky3DFog.m_vColor.x, g_Sky3DFog.m_vColor.y,
             g_Sky3DFog.m_vColor.z );
    }
}

//-----------------------------------------------------------------------------
void UnloadEntities()
{
    g_Entities.Purge();
    g_Ambients.Purge();
}

} // namespace world
