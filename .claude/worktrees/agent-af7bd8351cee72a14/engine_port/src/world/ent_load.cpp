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
// Which classnames are worth drawing.
//
// Deliberately a list rather than "anything with a model key". Plenty of
// entities carry a model they do not render: triggers reference the brush
// model they occupy ("*17"), and env_sprite names a material rather than a
// studio model. Drawing those puts brush-shaped holes and flat squares in the
// level and looks like a renderer fault.
//
// prop_* is scenery. npc_* is the interesting half - without a game DLL they
// have no AI and no animation, so what appears is the bind pose, but a station
// with citizens standing in it is a much better test of the model path than an
// empty one.
//-----------------------------------------------------------------------------
bool IsDrawableClass( const char *pszClass )
{
    if ( !pszClass || !pszClass[0] )
        return false;

    static const char *kPrefixes[] =
    {
        "prop_dynamic",
        "prop_physics",
        "prop_ragdoll",
        "npc_",
        "monster_",
        "item_",
        "weapon_",
        "generic_actor",
        "cycler",
    };

    for ( int i = 0; i < (int)( sizeof( kPrefixes ) / sizeof( kPrefixes[0] ) ); ++i )
    {
        if ( !Q_strnicmp( pszClass, kPrefixes[i], Q_strlen( kPrefixes[i] ) ) )
            return true;
    }
    return false;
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

        MapEntity_t ent;
        ent.m_vOrigin.Init( 0.0f, 0.0f, 0.0f );
        ent.m_angAngles.Init( 0.0f, 0.0f, 0.0f );
        ent.m_nModelIndex = -1;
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
            else if ( !Q_stricmp( szKey, "angles" ) )
            {
                float pitch = 0.0f, yaw = 0.0f, roll = 0.0f;
                sscanf( szValue, "%f %f %f", &pitch, &yaw, &roll );
                ent.m_angAngles.Init( pitch, yaw, roll );
            }
        }

        if ( ent.m_Classname.IsEmpty() )
            continue;

        if ( !Q_stricmp( ent.m_Classname.Get(), "sky_camera" ) )
        {
            // Scale 0 would divide by zero; scale 1 would draw the world on
            // top of itself. Either means the entity is not usable.
            if ( flScale > 0.0f )
            {
                g_vSky3DOrigin = ent.m_vOrigin;
                g_flSky3DScale = flScale;
                g_bSky3D = true;
            }

            // Not implemented, and worth saying so rather than quietly
            // drawing the sky at the wrong orientation.
            if ( nUseAngles )
            {
                Warning( "HL2U: ent: sky_camera use_angles=1 is ignored\n" );
            }
            continue;
        }

        // A model reference beginning with '*' is a brush model - an index
        // into the BSP's own model list, not a studio model. Those belong to
        // the world geometry and are not loaded from disk.
        const char *pszModel = ent.m_Model.Get();
        const bool bStudioModel =
            pszModel && pszModel[0] && pszModel[0] != '*';

        ent.m_bDrawable = bStudioModel && IsDrawableClass( ent.m_Classname.Get() );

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
            nFound = buckets.AddToTail( bucket );
        }

        ++buckets[nFound].m_nTotal;
        if ( ent.m_bDrawable )
            ++buckets[nFound].m_nDrawable;
    }

    int nDrawableTotal = 0;
    for ( int b = 0; b < buckets.Count(); ++b )
    {
        // Only the classes that produce something to draw, plus a count of the
        // rest. A full histogram of a real map is a hundred lines of triggers
        // and logic entities, which buries the answer being looked for.
        if ( buckets[b].m_nDrawable > 0 )
        {
            Msg( "HL2U: ent:   %-28s %3d (%d drawable)\n",
                 buckets[b].m_Class.Get(), buckets[b].m_nTotal,
                 buckets[b].m_nDrawable );
            nDrawableTotal += buckets[b].m_nDrawable;
        }
    }

    Msg( "HL2U: ent: %d drawable across %d class(es)\n",
         nDrawableTotal, buckets.Count() );
}

//-----------------------------------------------------------------------------
void UnloadEntities()
{
    g_Entities.Purge();
}

} // namespace world
