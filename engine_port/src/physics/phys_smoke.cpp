//=============================================================================
// phys_smoke.cpp - the vphysics/IVP smoke test (HL2U). See phys_smoke.h and
// docs/PHYSICS.md.
//
// What is transcribed from the game DLL, and from where, so a later switch to
// the real server code is a deletion:
//   - ParseSurfaceProps       game/shared/physics_shared.cpp PhysParseSurfaceData
//                             + AddSurfacepropFile
//   - kDefaultObjectParams    game/shared/physics_shared.cpp g_PhysDefaultObjectParams
//   - CSolidSetup             game/shared/physics_shared.cpp CSolidSetDefaults
//   - environment settings    game/server/physics.cpp CPhysicsHook::LevelInitPreEntity
//   - CreateWorld             game/shared/physics_shared.cpp PhysCreateWorld_Shared
//   - CreateProp              game/shared/physics_shared.cpp PhysModelParseSolid +
//                             PhysModelCreate
// Everything else is test scaffolding: placing objects, logging, checking.
//=============================================================================

#include "physics/phys_smoke.h"
#include "physics/ivp_probe.h"

#include "tier0/dbg.h"
#include "tier0/platform.h"
#include "tier1/KeyValues.h"
#include "tier1/strtools.h"
#include "tier1/utlvector.h"
#include "filesystem.h"
#include "vphysics_interface.h"
#include "vphysics/performance.h"
#include "vcollide_parse.h"
#include "phyfile.h"
#include "gametrace.h"
#include "bspflags.h"
#include "mathlib/mathlib.h"
#include "studiobyteswap.h"

#include "gl_model_private.h"       // worldbrushdata_t, mnode_t, mleaf_t

#include "engine/appsystem_group.h"
#include "world/bsp_load.h"
#include "world/bsp_render.h"
#include "world/ent_load.h"
#include "platform_wiiu.h"

#include <stdlib.h>
#include <string.h>

using world::MapEntity_t;

namespace
{

//-----------------------------------------------------------------------------
// Configuration from hl2u_map.txt.
//-----------------------------------------------------------------------------
bool g_bEnabled = false;
bool g_bAllProps = false;
int  g_nFramesPerTick = 1;

// The server's tick and HL2's sv_gravity.
const float kTick = 0.015f;
const float kGravity = 600.0f;

// Simulated ticks logged per cycle (5.25 s), frames held before the first
// tick and after the last, before the drop is reset and replayed.
const int kTicksPerCycle = 350;
const int kHoldBeforeFrames = 180;
const int kHoldAfterFrames = 240;

// One metre in HL units, for "a meter above the floor".
const float kMetre = 39.37f;

IPhysics             *g_pPhys = NULL;
IPhysicsCollision    *g_pColl = NULL;
IPhysicsSurfaceProps *g_pProps = NULL;
IPhysicsEnvironment  *g_pEnv = NULL;
bool                  g_bSurfacePropsParsed = false;

vcollide_t            g_WorldCollide;
bool                  g_bWorldLoaded = false;
IPhysicsObject       *g_pWorldObject = NULL;

struct ModelCollide_t
{
    char        m_szModel[128];
    vcollide_t  m_Collide;
    bool        m_bOk;
};
CUtlVector< ModelCollide_t * > g_ModelCollides;

struct Body_t
{
    const char     *m_pszLabel;        // "A" .. or NULL for an all-props body
    IPhysicsObject *m_pObj;
    int             m_nEntity;         // map entity whose draw pose this drives, or -1
    Vector          m_vStart;
    QAngle          m_angStart;
    Vector          m_vMapOrigin;      // the entity's own placement, restored on shutdown
    QAngle          m_angMapAngles;
    float           m_flRestZ;         // expected resting origin z, or a big negative if unknown
    float           m_flMinZ;
    float           m_flMaxSpeed;
    float           m_flHalfHeight;
    int             m_nSpawnflags;     // all-props bodies: the map's, or -1
};
CUtlVector< Body_t > g_Bodies;

// The drop site: d1_trainstation_01's second info_player_start, where the
// host-side BSP walk (r13p_scratch/bsp_floor.py) puts solid below z = -32.
Vector g_vSite( -4096.0f, -1984.0f, 0.0f );
float  g_flSiteFloor = 0.0f;           // measured on device, BSP walk

// Cycle state.
int    g_nFrame = 0;                   // frames since the cycle started
int    g_nTick = 0;                    // ticks simulated this cycle
int    g_nCycle = 0;
double g_flStepTotal = 0.0, g_flStepMax = 0.0;
int    g_nSteps = 0;
bool   g_bActive = false;

//-----------------------------------------------------------------------------
// g_PhysDefaultObjectParams, physics_shared.cpp:43.
//-----------------------------------------------------------------------------
objectparams_t DefaultObjectParams()
{
    objectparams_t p;
    memset( &p, 0, sizeof( p ) );
    p.massCenterOverride = NULL;
    p.mass = 1.0f;
    p.inertia = 1.0f;
    p.damping = 0.1f;
    p.rotdamping = 0.1f;
    p.rotInertiaLimit = 0.05f;
    p.pName = "DEFAULT";
    p.pGameData = NULL;
    p.volume = 0.0f;
    p.dragCoefficient = 1.0f;
    p.enableCollisions = true;
    return p;
}

//-----------------------------------------------------------------------------
// CSolidSetDefaults, physics_shared.cpp:59.
//-----------------------------------------------------------------------------
class CSolidSetup : public IVPhysicsKeyHandler
{
public:
    virtual void ParseKeyValue( void *pData, const char *pKey, const char *pValue )
    {
        if ( !Q_stricmp( pKey, "contents" ) )
            m_contentsMask = atoi( pValue );
    }
    virtual void SetDefaults( void *pData )
    {
        solid_t *pSolid = (solid_t *)pData;
        pSolid->params = DefaultObjectParams();
        m_contentsMask = CONTENTS_SOLID;
    }
    unsigned int m_contentsMask;
};
CSolidSetup g_SolidSetup;

//-----------------------------------------------------------------------------
// PhysParseSurfaceData + AddSurfacepropFile, physics_shared.cpp:500-561.
//-----------------------------------------------------------------------------
void ParseSurfaceProps( IFileSystem *pFileSystem )
{
    const char *kManifest = "scripts/surfaceproperties_manifest.txt";
    KeyValues *manifest = new KeyValues( kManifest );
    int nFiles = 0;
    if ( manifest->LoadFromFile( pFileSystem, kManifest, "GAME" ) )
    {
        for ( KeyValues *sub = manifest->GetFirstSubKey(); sub; sub = sub->GetNextKey() )
        {
            if ( Q_stricmp( sub->GetName(), "file" ) )
            {
                Warning( "HL2U: phys: manifest '%s' has bogus key '%s'\n",
                         kManifest, sub->GetName() );
                continue;
            }
            const char *pszFile = sub->GetString();
            FileHandle_t h = pFileSystem->Open( pszFile, "rb", "GAME" );
            if ( !h )
            {
                Warning( "HL2U: phys: unable to load surface prop file '%s'\n", pszFile );
                continue;
            }
            const int len = pFileSystem->Size( h );
            char *buffer = (char *)malloc( len + 1 );
            pFileSystem->Read( buffer, len, h );
            pFileSystem->Close( h );
            buffer[len] = 0;
            g_pProps->ParseSurfaceData( pszFile, buffer );
            free( buffer );
            ++nFiles;
        }
    }
    else
    {
        Warning( "HL2U: phys: unable to load manifest '%s'\n", kManifest );
    }
    manifest->deleteThis();

    float flDensity = 0, flThickness = 0, flFriction = 0, flElasticity = 0;
    const int nCrate = g_pProps->GetSurfaceIndex( "Wood_Crate" );
    g_pProps->GetPhysicsProperties( nCrate, &flDensity, &flThickness,
                                    &flFriction, &flElasticity );
    Msg( "HL2U: phys: surface props: %d file(s), %d properties; Wood_Crate=%d "
         "density %.1f friction %.2f elasticity %.2f; metal_barrel=%d default=%d\n",
         nFiles, g_pProps->SurfacePropCount(), nCrate, flDensity, flFriction,
         flElasticity, g_pProps->GetSurfaceIndex( "metal_barrel" ),
         g_pProps->GetSurfaceIndex( "default" ) );
}

//-----------------------------------------------------------------------------
// Serialise one loaded collide back out (native order: vphysics swapped it
// in VCollideLoad) and run IVP's own accessors over it. The serialised form is
// vphysics' 28-byte compactsurfaceheader_t followed by the IVP surface.
//-----------------------------------------------------------------------------
bool ProbeCollide( const char *pszWhat, CPhysCollide *pCollide,
                   physics::IvpSurfaceCensus_t *pOut )
{
    if ( !pCollide )
        return false;
    const int nSize = g_pColl->CollideSize( pCollide );
    char *pBuf = (char *)malloc( nSize );
    const int nWritten = g_pColl->CollideWrite( pBuf, pCollide, false );
    const int kHeader = 28;   // sizeof( compactsurfaceheader_t ), physics_collide.cpp
    bool bOk = false;
    if ( nWritten > kHeader )
        bOk = physics::IvpProbeSurface( pszWhat, pBuf + kHeader, nWritten - kHeader, pOut );
    free( pBuf );

    Vector mins, maxs;
    g_pColl->CollideGetAABB( &mins, &maxs, pCollide, vec3_origin, vec3_angle );
    Msg( "HL2U: phys: %s: CollideGetAABB (HL units) (%.2f %.2f %.2f) .. "
         "(%.2f %.2f %.2f), volume %.1f, %d bytes\n", pszWhat,
         mins.x, mins.y, mins.z, maxs.x, maxs.y, maxs.z,
         g_pColl->CollideVolume( pCollide ), nSize );
    return bOk;
}

//-----------------------------------------------------------------------------
// The BSP's own answer to "where is the floor below p": walk worldbrushdata's
// node tree for the leaf containing a point, then bisect between the last
// empty and first solid sample. Independent of vphysics entirely.
//-----------------------------------------------------------------------------
int PointContents( const Vector &p )
{
    worldbrushdata_t *pWorld = world::WorldBrush();
    if ( !pWorld || !pWorld->nodes )
        return 0;
    mnode_t *pNode = pWorld->nodes;
    while ( pNode->contents < 0 )
    {
        const cplane_t *pPlane = pNode->plane;
        const float d = DotProduct( p, pPlane->normal ) - pPlane->dist;
        pNode = pNode->children[ d >= 0 ? 0 : 1 ];
    }
    return ( (mleaf_t *)pNode )->contents;
}

float BspFloorBelow( const Vector &p, float flMaxDrop )
{
    float hi = p.z;
    if ( PointContents( p ) & CONTENTS_SOLID )
        return p.z;
    float lo = hi;
    bool bFound = false;
    for ( float drop = 1.0f; drop <= flMaxDrop; drop += 1.0f )
    {
        if ( PointContents( Vector( p.x, p.y, p.z - drop ) ) & CONTENTS_SOLID )
        {
            lo = p.z - drop;
            hi = lo + 1.0f;
            bFound = true;
            break;
        }
    }
    if ( !bFound )
        return -99999.0f;
    for ( int i = 0; i < 16; ++i )
    {
        const float mid = 0.5f * ( lo + hi );
        if ( PointContents( Vector( p.x, p.y, mid ) ) & CONTENTS_SOLID )
            lo = mid;
        else
            hi = mid;
    }
    return 0.5f * ( lo + hi );
}

//-----------------------------------------------------------------------------
// vphysics' answer: IPhysicsCollision::TraceBox against the world collide.
//-----------------------------------------------------------------------------
void TraceCompare( const char *pszWhat, const Vector &p )
{
    const float flBsp = BspFloorBelow( p, 1024.0f );
    trace_t tr;
    memset( &tr, 0, sizeof( tr ) );
    const Vector vEnd( p.x, p.y, p.z - 1024.0f );
    g_pColl->TraceBox( p, vEnd, vec3_origin, vec3_origin,
                       g_WorldCollide.solids[0], vec3_origin, vec3_angle, &tr );
    trace_t trBox;
    memset( &trBox, 0, sizeof( trBox ) );
    const Vector vHalf( 8, 8, 8 );
    g_pColl->TraceBox( p, vEnd, -vHalf, vHalf,
                       g_WorldCollide.solids[0], vec3_origin, vec3_angle, &trBox );
    Msg( "HL2U: phys: trace %s from (%.1f %.1f %.1f) down: ray hit z=%.3f "
         "frac=%.5f normal=(%.3f %.3f %.3f) startsolid=%d | 16^3 box hit "
         "z=%.3f (bottom %.3f) | BSP floor z=%.3f | ray-BSP %.3f\n",
         pszWhat, p.x, p.y, p.z, tr.endpos.z, tr.fraction, tr.plane.normal.x,
         tr.plane.normal.y, tr.plane.normal.z, (int)tr.startsolid,
         trBox.endpos.z, trBox.endpos.z - 8.0f, flBsp,
         ( tr.fraction < 1.0f ) ? tr.endpos.z - flBsp : 99999.0f );
}

//-----------------------------------------------------------------------------
// Load the world's collide from LUMP_PHYSCOLLIDE, swap=true.
//-----------------------------------------------------------------------------
bool LoadWorldCollide( IFileSystem *pFileSystem, const char *pszMapName )
{
    CUtlVector< unsigned char > lump;
    double t0 = Plat_FloatTime();
    const int nBytes = world::ReadPhysCollideLump( pFileSystem, pszMapName, lump );
    double t1 = Plat_FloatTime();
    if ( nBytes <= (int)sizeof( dphysmodel_t ) )
    {
        Warning( "HL2U: phys: %s has no usable LUMP_PHYSCOLLIDE (%d)\n",
                 pszMapName, nBytes );
        return false;
    }

    dphysmodel_t model;
    memcpy( &model, lump.Base(), sizeof( model ) );
    const unsigned char *pData = lump.Base() + sizeof( dphysmodel_t );
    int nFirstSize, nFirstId;
    memcpy( &nFirstSize, pData, 4 );
    memcpy( &nFirstId, pData + 4, 4 );
    Msg( "HL2U: phys: LUMP_PHYSCOLLIDE %d bytes, read+header swap %.1f ms; "
         "model 0: modelIndex=%d dataSize=%d keydataSize=%d solidCount=%d; "
         "solid 0 size=%d vphysicsID=0x%08x\n",
         nBytes, ( t1 - t0 ) * 1000.0, model.modelIndex, model.dataSize,
         model.keydataSize, model.solidCount, nFirstSize, (unsigned)nFirstId );
    if ( model.modelIndex != 0 || model.solidCount <= 0 )
        return false;

    // The IVP surface of solid 0 as it sits in the file, disk order, before
    // vphysics touches it: offset 4 (size) + 28 (header).
    const unsigned char *s = pData + 4 + 28;
    Msg( "HL2U: phys: world solid 0 surface raw (disk order) +36: "
         "%02x%02x%02x%02x %02x%02x%02x%02x (bitfield word, offset_ledgetree_root)\n",
         s[28], s[29], s[30], s[31], s[32], s[33], s[34], s[35] );

    t0 = Plat_FloatTime();
    g_pColl->VCollideLoad( &g_WorldCollide, model.solidCount, (const char *)pData,
                           model.dataSize + model.keydataSize, true );
    t1 = Plat_FloatTime();
    g_bWorldLoaded = true;
    Msg( "HL2U: phys: VCollideLoad(world, %d solids, swap=true) %.1f ms\n",
         model.solidCount, ( t1 - t0 ) * 1000.0 );

    for ( int i = 0; i < g_WorldCollide.solidCount; ++i )
    {
        char szWhat[32];
        V_snprintf( szWhat, sizeof( szWhat ), "world solid %d", i );
        if ( !g_WorldCollide.solids[i] )
        {
            Msg( "HL2U: phys: %s: NULL (a MOPP: vphysics is built without them, "
                 "as on PC; displacement collision comes from the virtual "
                 "terrain instead)\n", szWhat );
            continue;
        }
        ProbeCollide( szWhat, g_WorldCollide.solids[i], NULL );
    }
    return g_WorldCollide.solidCount > 0 && g_WorldCollide.solids[0] != NULL;
}

//-----------------------------------------------------------------------------
// PhysCreateWorld_Shared, physics_shared.cpp:588, without fluids (none of the
// test maps' world solids is one; counted and logged if met).
//-----------------------------------------------------------------------------
void CreateWorld()
{
    objectparams_t params = DefaultObjectParams();
    params.pName = "world";
    const int nDefault = g_pProps->GetSurfaceIndex( "default" );
    g_pWorldObject = g_pEnv->CreatePolyObjectStatic( g_WorldCollide.solids[0],
        nDefault, vec3_origin, vec3_angle, &params );
    if ( g_pWorldObject )
        g_pWorldObject->SetCallbackFlags( g_pWorldObject->GetCallbackFlags() |
                                          CALLBACK_NEVER_DELETED );

    int nStatic = 1, nNull = 0, nFluid = 0, nTable = 0;
    IVPhysicsKeyParser *pParse = g_pColl->VPhysicsKeyParserCreate( g_WorldCollide.pKeyValues );
    while ( !pParse->Finished() )
    {
        const char *pBlock = pParse->GetCurrentBlockName();
        if ( !Q_stricmp( pBlock, "solid" ) || !Q_stricmp( pBlock, "staticsolid" ) )
        {
            solid_t solid;
            pParse->ParseSolid( &solid, &g_SolidSetup );
            solid.params.enableCollisions = true;
            solid.params.pName = "world";
            if ( solid.index == 0 )
                continue;
            if ( solid.index < 0 || solid.index >= g_WorldCollide.solidCount ||
                 !g_WorldCollide.solids[solid.index] )
            {
                ++nNull;
                continue;
            }
            IPhysicsObject *pObject = g_pEnv->CreatePolyObjectStatic(
                g_WorldCollide.solids[solid.index], nDefault, vec3_origin,
                vec3_angle, &solid.params );
            if ( !pObject )
                continue;
            pObject->SetCallbackFlags( pObject->GetCallbackFlags() | CALLBACK_NEVER_DELETED );
            pObject->SetContents( g_SolidSetup.m_contentsMask );
            ++nStatic;
        }
        else if ( !Q_stricmp( pBlock, "fluid" ) )
        {
            ++nFluid;
            pParse->SkipBlock();
        }
        else if ( !Q_stricmp( pBlock, "materialtable" ) )
        {
            int surfaceTable[128];
            memset( surfaceTable, 0, sizeof( surfaceTable ) );
            pParse->ParseSurfaceTable( surfaceTable, NULL );
            g_pProps->SetWorldMaterialIndexTable( surfaceTable, 128 );
            ++nTable;
        }
        else
        {
            pParse->SkipBlock();
        }
    }
    g_pColl->VPhysicsKeyParserDestroy( pParse );
    Msg( "HL2U: phys: world: %d static object(s), %d NULL solid(s) skipped, "
         "%d fluid(s) skipped, %d material table(s)\n",
         nStatic, nNull, nFluid, nTable );
}

//-----------------------------------------------------------------------------
// A model's .phy through Valve's own 360 byteswapper, then VCollideLoad.
//
// StudioByteSwap::ByteswapPHY with a non-native source (datacache's Init has
// already set SourceIsNative(false), see docs/ENGINE_BRINGUP.md 9.8) is the
// foreign-to-native direction: it swaps the file and collide headers, has
// vphysics swap the IVP data with VCollideLoad( ..., swap = true ), and writes
// the result back out natively with CollideWrite. The output is an ordinary
// native .phy, loaded the ordinary way.
//-----------------------------------------------------------------------------
ModelCollide_t *LoadModelCollide( IFileSystem *pFileSystem, const char *pszModel )
{
    for ( int i = 0; i < g_ModelCollides.Count(); ++i )
    {
        if ( !Q_stricmp( g_ModelCollides[i]->m_szModel, pszModel ) )
            return g_ModelCollides[i]->m_bOk ? g_ModelCollides[i] : NULL;
    }

    ModelCollide_t *pMC = new ModelCollide_t;
    memset( pMC, 0, sizeof( *pMC ) );
    V_strncpy( pMC->m_szModel, pszModel, sizeof( pMC->m_szModel ) );
    g_ModelCollides.AddToTail( pMC );

    char szPhy[MAX_PATH];
    V_strncpy( szPhy, pszModel, sizeof( szPhy ) );
    V_SetExtension( szPhy, ".phy", sizeof( szPhy ) );

    CUtlBuffer file;
    if ( !pFileSystem->ReadFile( szPhy, "GAME", file ) || file.TellPut() < (int)sizeof( phyheader_t ) )
        return NULL;
    const int nFileSize = file.TellPut();

    // Room to grow: ByteswapPHY expands legacy-format headers.
    const int nOutSize = nFileSize * 2 + 256;
    unsigned char *pOut = (unsigned char *)malloc( nOutSize );
    StudioByteSwap::SetCollisionInterface( g_pColl );
    const int nNewSize = StudioByteSwap::ByteswapPHY( pOut, file.Base(), nFileSize );

    phyheader_t hdr;
    memcpy( &hdr, pOut, sizeof( hdr ) );
    if ( nNewSize <= 0 || hdr.size != (int)sizeof( phyheader_t ) || hdr.solidCount <= 0 ||
         nNewSize > nOutSize )
    {
        Warning( "HL2U: phys: %s: ByteswapPHY gave %d bytes, header size %d "
                 "solids %d\n", szPhy, nNewSize, hdr.size, hdr.solidCount );
        free( pOut );
        return NULL;
    }
    g_pColl->VCollideLoad( &pMC->m_Collide, hdr.solidCount,
                           (const char *)pOut + hdr.size, nNewSize - hdr.size, false );
    free( pOut );
    pMC->m_bOk = pMC->m_Collide.solidCount > 0 && pMC->m_Collide.solids[0];
    return pMC->m_bOk ? pMC : NULL;
}

//-----------------------------------------------------------------------------
// PhysModelParseSolid + PhysModelCreate, for solid 0. bStatic is the static
// prop case, engine/staticpropmgr.cpp CStaticProp::CreateVPhysics:
// CreatePolyObjectStatic on solid 0 with the model's own surface property.
//-----------------------------------------------------------------------------
IPhysicsObject *CreateProp( ModelCollide_t *pMC, const Vector &origin,
                            const QAngle &angles, float *pflMass,
                            bool bStatic = false )
{
    solid_t solid;
    memset( &solid, 0, sizeof( solid ) );
    solid.params = DefaultObjectParams();
    IVPhysicsKeyParser *pParse = g_pColl->VPhysicsKeyParserCreate( pMC->m_Collide.pKeyValues );
    bool bParsed = false;
    while ( !pParse->Finished() )
    {
        if ( !Q_stricmp( pParse->GetCurrentBlockName(), "solid" ) )
        {
            solid_t tmp;
            pParse->ParseSolid( &tmp, &g_SolidSetup );
            if ( tmp.index == 0 )
            {
                solid = tmp;
                bParsed = true;
                break;
            }
        }
        else
        {
            pParse->SkipBlock();
        }
    }
    g_pColl->VPhysicsKeyParserDestroy( pParse );
    if ( !bParsed )
        return NULL;

    solid.params.enableCollisions = true;
    solid.params.pName = pMC->m_szModel;
    int nSurface = -1;
    if ( solid.surfaceprop[0] )
        nSurface = g_pProps->GetSurfaceIndex( solid.surfaceprop );
    if ( nSurface < 0 )
        nSurface = g_pProps->GetSurfaceIndex( "default" );
    if ( pflMass )
        *pflMass = solid.params.mass;

    if ( bStatic )
        return g_pEnv->CreatePolyObjectStatic( pMC->m_Collide.solids[0],
            nSurface, origin, angles, &solid.params );
    IPhysicsObject *pObj = g_pEnv->CreatePolyObject( pMC->m_Collide.solids[0],
        nSurface, origin, angles, &solid.params );
    if ( pObj )
        pObj->Wake();
    return pObj;
}

//-----------------------------------------------------------------------------
// Map entities whose draw pose a body drives. Writing through the const
// pointer is deliberate and legal (the entities live in ent_load.cpp's
// CUtlVector); it keeps this test out of files it does not own.
//-----------------------------------------------------------------------------
MapEntity_t *MutableEntity( int nIndex )
{
    return const_cast< MapEntity_t * >( world::Entity( nIndex ) );
}

int FindUnusedEntity( const char *pszModel )
{
    for ( int e = 0; e < world::EntityCount(); ++e )
    {
        const MapEntity_t *pEnt = world::Entity( e );
        if ( !pEnt || Q_stricmp( pEnt->m_Model.Get(), pszModel ) )
            continue;
        bool bUsed = false;
        for ( int b = 0; b < g_Bodies.Count(); ++b )
            bUsed = bUsed || g_Bodies[b].m_nEntity == e;
        if ( !bUsed )
            return e;
    }
    return -1;
}

//-----------------------------------------------------------------------------
// A prop_physics' spawnflags, found by model and origin in the raw entity lump
// (MapEntity_t does not keep them). 1 = SF_PHYSPROP_START_ASLEEP,
// 8 = SF_PHYSPROP_MOTIONDISABLED (game/server/props.h). -1 if not found.
//-----------------------------------------------------------------------------
int PropSpawnflags( const char *pszModel, const Vector &origin )
{
    const char *p = world::EntityText();
    while ( p && ( p = strchr( p, '{' ) ) != NULL )
    {
        const char *pEnd = strchr( p, '}' );
        if ( !pEnd )
            break;
        char szModel[160] = "", szClass[64] = "";
        Vector o( 0, 0, 0 );
        int nFlags = 0;
        const char *q = p + 1;
        while ( q < pEnd )
        {
            char key[64], val[256];
            const char *k0 = strchr( q, '"' );
            if ( !k0 || k0 >= pEnd ) break;
            const char *k1 = strchr( k0 + 1, '"' );
            if ( !k1 || k1 >= pEnd ) break;
            const char *v0 = strchr( k1 + 1, '"' );
            if ( !v0 || v0 >= pEnd ) break;
            const char *v1 = strchr( v0 + 1, '"' );
            if ( !v1 || v1 >= pEnd ) break;
            V_strncpy( key, k0 + 1, MIN( (int)sizeof( key ), (int)( k1 - k0 ) ) );
            V_strncpy( val, v0 + 1, MIN( (int)sizeof( val ), (int)( v1 - v0 ) ) );
            if ( !Q_stricmp( key, "classname" ) ) V_strncpy( szClass, val, sizeof( szClass ) );
            else if ( !Q_stricmp( key, "model" ) ) V_strncpy( szModel, val, sizeof( szModel ) );
            else if ( !Q_stricmp( key, "origin" ) ) sscanf( val, "%f %f %f", &o.x, &o.y, &o.z );
            else if ( !Q_stricmp( key, "spawnflags" ) ) nFlags = atoi( val );
            q = v1 + 1;
        }
        if ( !V_strnicmp( szClass, "prop_physics", 12 ) && !Q_stricmp( szModel, pszModel ) &&
             ( o - origin ).Length() < 0.5f )
            return nFlags;
        p = pEnd + 1;
    }
    return -1;
}

void AddBody( IFileSystem *pFileSystem, const char *pszLabel, const char *pszModel,
              int nEntity, const Vector &vStart, const QAngle &angStart,
              bool bPredictRest )
{
    ModelCollide_t *pMC = LoadModelCollide( pFileSystem, pszModel );
    if ( !pMC )
    {
        if ( pszLabel )
            Warning( "HL2U: phys: body %s: no collide for %s\n", pszLabel, pszModel );
        return;
    }
    float flMass = 0;
    double t0 = Plat_FloatTime();
    IPhysicsObject *pObj = CreateProp( pMC, vStart, angStart, &flMass );
    double t1 = Plat_FloatTime();
    if ( !pObj )
        return;

    Body_t b;
    memset( &b, 0, sizeof( b ) );
    b.m_pszLabel = pszLabel;
    b.m_pObj = pObj;
    b.m_nEntity = nEntity;
    b.m_vStart = vStart;
    b.m_angStart = angStart;
    if ( nEntity >= 0 )
    {
        b.m_vMapOrigin = world::Entity( nEntity )->m_vOrigin;
        b.m_angMapAngles = world::Entity( nEntity )->m_angAngles;
    }
    Vector mins, maxs;
    g_pColl->CollideGetAABB( &mins, &maxs, pMC->m_Collide.solids[0], vec3_origin, vec3_angle );
    b.m_flHalfHeight = -mins.z;
    b.m_flRestZ = bPredictRest ? g_flSiteFloor - mins.z : -99999.0f;
    b.m_flMinZ = vStart.z;
    g_Bodies.AddToTail( b );

    if ( pszLabel )
    {
        Msg( "HL2U: phys: body %s: %s entity %d, mass %.1f kg, surface %s, "
             "start (%.1f %.1f %.1f) ang (%.0f %.0f %.0f), collide z %.2f..%.2f, "
             "expected rest z %.2f, created in %.2f ms\n",
             pszLabel, pszModel, nEntity, pObj->GetMass(),
             g_pProps->GetPropName( pObj->GetMaterialIndex() ),
             vStart.x, vStart.y, vStart.z, angStart.x, angStart.y, angStart.z,
             mins.z, maxs.z, b.m_flRestZ, ( t1 - t0 ) * 1000.0 );
    }
}

//-----------------------------------------------------------------------------
void ResetBodies()
{
    for ( int i = 0; i < g_Bodies.Count(); ++i )
    {
        Body_t &b = g_Bodies[i];
        b.m_pObj->SetPosition( b.m_vStart, b.m_angStart, true );
        const Vector vZero( 0, 0, 0 );
        const AngularImpulse aZero( 0, 0, 0 );
        b.m_pObj->SetVelocity( &vZero, &aZero );
        if ( b.m_pszLabel || b.m_nSpawnflags <= 0 || !( b.m_nSpawnflags & 9 ) )
            b.m_pObj->Wake();
        else if ( b.m_nSpawnflags & 1 )
            b.m_pObj->Sleep();
        b.m_flMinZ = b.m_vStart.z;
        b.m_flMaxSpeed = 0.0f;
    }
}

void SyncDrawPoses()
{
    for ( int i = 0; i < g_Bodies.Count(); ++i )
    {
        Body_t &b = g_Bodies[i];
        if ( b.m_nEntity < 0 )
            continue;
        MapEntity_t *pEnt = MutableEntity( b.m_nEntity );
        if ( pEnt )
            b.m_pObj->GetPosition( &pEnt->m_vOrigin, &pEnt->m_angAngles );
    }
}

void LogBodies( const char *pszWhen )
{
    for ( int i = 0; i < g_Bodies.Count(); ++i )
    {
        Body_t &b = g_Bodies[i];
        if ( !b.m_pszLabel )
            continue;
        Vector pos, vel;
        QAngle ang;
        AngularImpulse angVel;
        b.m_pObj->GetPosition( &pos, &ang );
        b.m_pObj->GetVelocity( &vel, &angVel );
        Msg( "HL2U: phys: %s t=%.3f %s pos (%.2f %.2f %.2f) ang (%.1f %.1f %.1f) "
             "vel (%.1f %.1f %.1f) |angvel| %.1f %s\n",
             pszWhen, g_nTick * kTick, b.m_pszLabel, pos.x, pos.y, pos.z,
             ang.x, ang.y, ang.z, vel.x, vel.y, vel.z, angVel.Length(),
             b.m_pObj->IsAsleep() ? "ASLEEP" : "awake" );
    }
}

//-----------------------------------------------------------------------------
// The end-of-cycle verdict.
//-----------------------------------------------------------------------------
void Verdict()
{
    int nPass = 0, nFail = 0;
    for ( int i = 0; i < g_Bodies.Count(); ++i )
    {
        Body_t &b = g_Bodies[i];
        if ( !b.m_pszLabel )
            continue;
        Vector pos, vel;
        QAngle ang;
        AngularImpulse angVel;
        b.m_pObj->GetPosition( &pos, &ang );
        b.m_pObj->GetVelocity( &vel, &angVel );
        const bool bAsleep = b.m_pObj->IsAsleep();
        const bool bSlow = vel.Length() < 1.0f && angVel.Length() < 5.0f;
        const bool bNoTunnel = b.m_flMinZ > g_flSiteFloor - 2.0f;
        const bool bNoExplode = b.m_flMaxSpeed < 2000.0f;
        bool bRest = true;
        char szRest[96] = "n/a";
        if ( b.m_flRestZ > -90000.0f )
        {
            bRest = fabsf( pos.z - b.m_flRestZ ) < 3.0f;
            V_snprintf( szRest, sizeof( szRest ), "z %.2f vs floor rest %.2f (%+.2f)",
                        pos.z, b.m_flRestZ, pos.z - b.m_flRestZ );
        }
        else
        {
            V_snprintf( szRest, sizeof( szRest ), "z %.2f = floor %+.2f",
                        pos.z, pos.z - g_flSiteFloor );
        }
        const bool bOk = bSlow && bNoTunnel && bNoExplode && bRest;
        bOk ? ++nPass : ++nFail;
        Msg( "HL2U: phys: verdict cycle %d body %s: %s | rest %s | %s | min z %.2f "
             "(floor %.2f) | max speed %.1f -> %s\n",
             g_nCycle, b.m_pszLabel, szRest, bRest ? "ok" : "WRONG",
             bAsleep ? "asleep" : ( bSlow ? "still, awake" : "MOVING" ),
             b.m_flMinZ, g_flSiteFloor, b.m_flMaxSpeed,
             bOk ? "PASS" : "FAIL" );
    }

    // The all-props census: how far each one moved from where the map put it.
    int nAll = 0, nMoved = 0, nAsleep = 0;
    float flWorst = 0.0f;
    for ( int i = 0; i < g_Bodies.Count(); ++i )
    {
        Body_t &b = g_Bodies[i];
        if ( b.m_pszLabel )
            continue;
        Vector pos;
        b.m_pObj->GetPosition( &pos, NULL );
        const float d = ( pos - b.m_vStart ).Length();
        ++nAll;
        if ( d > 2.0f )
        {
            ++nMoved;
            if ( g_nCycle == 1 && b.m_nEntity >= 0 )
            {
                // Where it went, against where the BSP says the floor is
                // under where it started: a prop that fell off something the
                // test does not model lands on the world floor.
                const float flFloor = BspFloorBelow( b.m_vStart, 2048.0f );
                Msg( "HL2U: phys: moved: %s from (%.1f %.1f %.1f) to (%.1f %.1f "
                     "%.1f), %.1f units; BSP floor below start z=%.1f; spawnflags %d; %s\n",
                     world::Entity( b.m_nEntity )->m_Model.Get(),
                     b.m_vStart.x, b.m_vStart.y, b.m_vStart.z, pos.x, pos.y,
                     pos.z, d, flFloor, b.m_nSpawnflags,
                     b.m_pObj->IsAsleep() ? "asleep" : "awake" );
            }
        }
        if ( b.m_pObj->IsAsleep() ) ++nAsleep;
        if ( d > flWorst ) flWorst = d;
    }
    if ( nAll )
    {
        Msg( "HL2U: phys: all-props cycle %d: %d props, %d moved > 2 units from "
             "the map's placement (worst %.1f), %d asleep\n",
             g_nCycle, nAll, nMoved, flWorst, nAsleep );
    }
    Msg( "HL2U: phys: cycle %d: %d PASS, %d FAIL; Simulate(%.3f) x %d: avg %.3f "
         "ms, max %.3f ms; active objects now %d\n",
         g_nCycle, nPass, nFail, kTick, g_nSteps,
         g_nSteps ? g_flStepTotal * 1000.0 / g_nSteps : 0.0, g_flStepMax * 1000.0,
         g_pEnv->GetActiveObjectCount() );
}

} // anonymous namespace

namespace physics
{

static void Teardown( bool bRestorePoses );

//-----------------------------------------------------------------------------
void SetSmokeTest( bool bEnabled, bool bAllProps, int nFramesPerTick )
{
    g_bEnabled = bEnabled;
    g_bAllProps = bAllProps;
    g_nFramesPerTick = nFramesPerTick > 0 ? nFramesPerTick : 1;
}

bool SmokeTestEnabled()
{
    return g_bEnabled;
}

//-----------------------------------------------------------------------------
void SmokeTestMapLoaded( IFileSystem *pFileSystem, const char *pszMapName )
{
    if ( !g_bEnabled || !pFileSystem || !pszMapName )
        return;
    Teardown( false );     // ChangeMap already called SmokeTestShutdown

    Msg( "HL2U: phys: smoke test on %s (all props %d, %d frame(s) per tick)\n",
         pszMapName, (int)g_bAllProps, g_nFramesPerTick );
    IvpProbeFloat();

    CreateInterfaceFn factory = HL2U_AppSystemFactory();
    if ( factory )
    {
        g_pPhys = (IPhysics *)factory( VPHYSICS_INTERFACE_VERSION, NULL );
        g_pColl = (IPhysicsCollision *)factory( VPHYSICS_COLLISION_INTERFACE_VERSION, NULL );
        g_pProps = (IPhysicsSurfaceProps *)factory( VPHYSICS_SURFACEPROPS_INTERFACE_VERSION, NULL );
    }
    Msg( "HL2U: phys: interfaces %s=%p %s=%p %s=%p\n",
         VPHYSICS_INTERFACE_VERSION, (void *)g_pPhys,
         VPHYSICS_COLLISION_INTERFACE_VERSION, (void *)g_pColl,
         VPHYSICS_SURFACEPROPS_INTERFACE_VERSION, (void *)g_pProps );
    if ( !g_pPhys || !g_pColl || !g_pProps )
        return;

    if ( !g_bSurfacePropsParsed )
    {
        ParseSurfaceProps( pFileSystem );
        g_bSurfacePropsParsed = true;
    }

    wiiu::reportMemory( "phys: before world collide" );

    // The prop collides first: the smallest thing that exercises the swap.
    const char *kCrate = "models/props_junk/wood_crate001a.mdl";
    const char *kDrum = "models/props_c17/oildrum001.mdl";
    {
        double t0 = Plat_FloatTime();
        ModelCollide_t *pCrate = LoadModelCollide( pFileSystem, kCrate );
        double t1 = Plat_FloatTime();
        Msg( "HL2U: phys: %s: ByteswapPHY + VCollideLoad %s in %.2f ms\n", kCrate,
             pCrate ? "ok" : "FAILED", ( t1 - t0 ) * 1000.0 );
        if ( pCrate )
            ProbeCollide( "wood_crate001a solid 0", pCrate->m_Collide.solids[0], NULL );
        ModelCollide_t *pDrum = LoadModelCollide( pFileSystem, kDrum );
        if ( pDrum )
            ProbeCollide( "oildrum001 solid 0", pDrum->m_Collide.solids[0], NULL );
    }

    if ( !LoadWorldCollide( pFileSystem, pszMapName ) )
    {
        Warning( "HL2U: phys: no world collide, stopping\n" );
        return;
    }

    // CPhysicsHook::LevelInitPreEntity, physics.cpp:220.
    g_pEnv = g_pPhys->CreateEnvironment();
    physics_performanceparams_t perf;
    perf.Defaults();
    perf.maxCollisionsPerObjectPerTimestep = 10;
    g_pEnv->SetPerformanceSettings( &perf );
    g_pEnv->SetSimulationTimestep( kTick );
    g_pEnv->SetGravity( Vector( 0, 0, -kGravity ) );
    CreateWorld();

    // Where the floor is, two independent ways.
    g_vSite.z = 64.0f;
    g_flSiteFloor = BspFloorBelow( g_vSite, 1024.0f );
    TraceCompare( "site", g_vSite );
    TraceCompare( "player_start", Vector( -4690.0f, -1186.0f, 0.0f ) );
    TraceCompare( "drum_room", Vector( -3200.0f, -104.0f, 0.0f ) );
    TraceCompare( "crate1_spot", Vector( -4084.5f, -3059.23f, 40.0f ) );

    // The scenario. A: a crate a metre above the floor. B: a second crate
    // dropped onto A, slightly off-centre and yawed. C: an oil drum a metre
    // up. D: a crate tumbling in from an angle.
    const float flCrateHalf = 20.0f;
    AddBody( pFileSystem, "A", kCrate, FindUnusedEntity( kCrate ),
             Vector( g_vSite.x, g_vSite.y, g_flSiteFloor + flCrateHalf + kMetre ),
             QAngle( 0, 0, 0 ), true );
    AddBody( pFileSystem, "B", kCrate, FindUnusedEntity( kCrate ),
             Vector( g_vSite.x + 6.0f, g_vSite.y + 4.0f,
                     g_flSiteFloor + flCrateHalf + kMetre + 100.0f ),
             QAngle( 0, 20, 0 ), false );
    AddBody( pFileSystem, "C", kDrum, FindUnusedEntity( kDrum ),
             Vector( g_vSite.x + 80.0f, g_vSite.y, g_flSiteFloor + kMetre ),
             QAngle( 0, 0, 0 ), true );
    AddBody( pFileSystem, "D", kCrate, FindUnusedEntity( kCrate ),
             Vector( g_vSite.x - 80.0f, g_vSite.y + 10.0f, g_flSiteFloor + 90.0f ),
             QAngle( 35, 20, 25 ), true );

    if ( g_bAllProps )
    {
        // Static props are collision the server gets from the engine's static
        // prop manager, not from the world collide: shelves, carts, benches.
        // Without them every prop the map rests on one falls to the floor.
        int nStatics = 0, nNoCollide = 0;
        for ( int i = 0; i < world::StaticPropCount(); ++i )
        {
            const world::StaticProp_t *pProp = world::StaticProp( i );
            const char *pszModel = pProp ? world::StaticPropModelName( pProp->m_nModelIndex ) : NULL;
            ModelCollide_t *pMC = pszModel ? LoadModelCollide( pFileSystem, pszModel ) : NULL;
            if ( !pMC )
            {
                ++nNoCollide;
                continue;
            }
            if ( CreateProp( pMC, pProp->m_vOrigin, pProp->m_angAngles, NULL, true ) )
                ++nStatics;
        }
        Msg( "HL2U: phys: static props: %d static objects created, %d without "
             "a .phy (non-solid detail, or SOLID_BBOX - not modelled here)\n",
             nStatics, nNoCollide );

        int nTried = 0, nAsleep = 0, nFrozen = 0;
        for ( int e = 0; e < world::EntityCount(); ++e )
        {
            const MapEntity_t *pEnt = world::Entity( e );
            if ( !pEnt || V_strnicmp( pEnt->m_Classname.Get(), "prop_physics", 12 ) ||
                 !pEnt->m_Model.Get()[0] )
                continue;
            bool bUsed = false;
            for ( int b = 0; b < g_Bodies.Count(); ++b )
                bUsed = bUsed || g_Bodies[b].m_nEntity == e;
            if ( bUsed )
                continue;
            ++nTried;
            const int nBefore = g_Bodies.Count();
            AddBody( pFileSystem, NULL, pEnt->m_Model.Get(), e, pEnt->m_vOrigin,
                     pEnt->m_angAngles, false );
            if ( g_Bodies.Count() == nBefore )
                continue;
            // What CPhysicsProp does with the two flags that matter here.
            const int nFlags = PropSpawnflags( pEnt->m_Model.Get(), pEnt->m_vOrigin );
            Body_t &b = g_Bodies.Tail();
            b.m_nSpawnflags = nFlags;
            if ( nFlags > 0 && ( nFlags & 8 ) )
            {
                b.m_pObj->EnableMotion( false );
                ++nFrozen;
            }
            else if ( nFlags > 0 && ( nFlags & 1 ) )
            {
                b.m_pObj->Sleep();
                ++nAsleep;
            }
        }
        Msg( "HL2U: phys: all props: %d prop_physics tried, %d bodies in total, "
             "%d model collides loaded; %d motion-disabled (spawnflag 8), %d "
             "start asleep (spawnflag 1)\n", nTried, g_Bodies.Count(),
             g_ModelCollides.Count(), nFrozen, nAsleep );
    }

    wiiu::reportMemory( "phys: after environment + bodies" );

    // Look at the site from the south-west, a little above.
    {
        const Vector vEye( g_vSite.x - 170.0f, g_vSite.y - 150.0f, g_flSiteFloor + 90.0f );
        const Vector vAt( g_vSite.x, g_vSite.y, g_flSiteFloor + 20.0f );
        QAngle ang;
        VectorAngles( vAt - vEye, ang );
        world::SetCamera( vEye, ang );
    }

    g_nFrame = 0;
    g_nTick = 0;
    g_nCycle = 1;
    g_flStepTotal = g_flStepMax = 0.0;
    g_nSteps = 0;
    g_bActive = true;
    ResetBodies();
    SyncDrawPoses();
    LogBodies( "start" );
}

//-----------------------------------------------------------------------------
void SmokeTestFrame()
{
    if ( !g_bActive || !g_pEnv )
        return;

    ++g_nFrame;
    if ( g_nFrame <= kHoldBeforeFrames )
        return;

    const int nRun = g_nFrame - kHoldBeforeFrames;
    if ( g_nTick < kTicksPerCycle )
    {
        if ( ( nRun % g_nFramesPerTick ) != 0 )
            return;

        const double t0 = Plat_FloatTime();
        g_pEnv->Simulate( kTick );
        const double dt = Plat_FloatTime() - t0;
        ++g_nTick;
        if ( g_nCycle == 1 && g_nTick <= 3 )
            Msg( "HL2U: phys: Simulate tick %d: %.3f ms, %d active\n", g_nTick,
                 dt * 1000.0, g_pEnv->GetActiveObjectCount() );
        g_flStepTotal += dt;
        if ( dt > g_flStepMax ) g_flStepMax = dt;
        ++g_nSteps;

        for ( int i = 0; i < g_Bodies.Count(); ++i )
        {
            Body_t &b = g_Bodies[i];
            Vector pos, vel;
            b.m_pObj->GetPosition( &pos, NULL );
            b.m_pObj->GetVelocity( &vel, NULL );
            if ( pos.z < b.m_flMinZ ) b.m_flMinZ = pos.z;
            if ( vel.Length() > b.m_flMaxSpeed ) b.m_flMaxSpeed = vel.Length();
        }
        SyncDrawPoses();

        // Dense through the falls and first contacts, sparse after.
        const bool bLog = ( g_nCycle == 1 ) &&
            ( ( g_nTick <= 60 && ( g_nTick % 5 ) == 0 ) || ( g_nTick % 25 ) == 0 );
        if ( bLog )
            LogBodies( "tick" );
        if ( g_nTick == kTicksPerCycle )
        {
            if ( g_nCycle > 1 )
                LogBodies( "end" );
            Verdict();
        }
        return;
    }

    // Held at rest; then replay the drop.
    if ( nRun >= kTicksPerCycle * g_nFramesPerTick + kHoldAfterFrames )
    {
        ++g_nCycle;
        g_nFrame = 0;
        g_nTick = 0;
        g_flStepTotal = g_flStepMax = 0.0;
        g_nSteps = 0;
        ResetBodies();
        SyncDrawPoses();
    }
}

//-----------------------------------------------------------------------------
// bRestorePoses is false when the entity list may already be another map's.
//-----------------------------------------------------------------------------
static void Teardown( bool bRestorePoses )
{
    g_bActive = false;

    // Give the borrowed entities back their map placement.
    for ( int i = 0; bRestorePoses && i < g_Bodies.Count(); ++i )
    {
        Body_t &b = g_Bodies[i];
        if ( b.m_nEntity >= 0 && b.m_nEntity < world::EntityCount() )
        {
            MapEntity_t *pEnt = MutableEntity( b.m_nEntity );
            if ( pEnt )
            {
                pEnt->m_vOrigin = b.m_vMapOrigin;
                pEnt->m_angAngles = b.m_angMapAngles;
            }
        }
    }
    g_Bodies.RemoveAll();

    if ( g_pEnv )
    {
        g_pPhys->DestroyEnvironment( g_pEnv );   // destroys every object in it
        g_pEnv = NULL;
        g_pWorldObject = NULL;
    }
    if ( g_bWorldLoaded )
    {
        g_pColl->VCollideUnload( &g_WorldCollide );
        g_bWorldLoaded = false;
    }
    for ( int i = 0; i < g_ModelCollides.Count(); ++i )
    {
        if ( g_ModelCollides[i]->m_Collide.solidCount )
            g_pColl->VCollideUnload( &g_ModelCollides[i]->m_Collide );
        delete g_ModelCollides[i];
    }
    g_ModelCollides.RemoveAll();
}

void SmokeTestShutdown()
{
    Teardown( true );
}

} // namespace physics
