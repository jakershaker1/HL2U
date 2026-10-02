//=============================================================================
// bsp_load.cpp - BSP file -> worldbrushdata_t.
//
// Follows CModelLoader::Map_LoadModel (modelloader.cpp) function by function.
// Where a comment here says "mirrors X", the intent is that a reader can put
// the two side by side; where this deviates, it says so and why.
//
// See docs/WORLD.md section 3.
//=============================================================================

#include "bsp_load.h"
#include "bsp_swap.h"

#include "gl_model_private.h"
#include "bspfile.h"
#include "gamebspfile.h"
#include "filesystem.h"
#include "tier0/dbg.h"
#include "tier1/strtools.h"
#include "tier1/utlvector.h"
#include "mathlib/mathlib.h"
#include "materialsystem/imaterial.h"
#include "materialsystem/imaterialsystem.h"

#include <stdlib.h>
#include <string.h>

//-----------------------------------------------------------------------------
// host_state, which the engine defines in host.cpp.
//
// Every MSurf_* accessor in gl_model_private.h takes
// "worldbrushdata_t *pData = host_state.worldbrush" as a default argument, so
// this global is not incidental - it is the interface those accessors are
// written against, and populating it is what lets Valve's own surface code be
// dropped in later unmodified.
//
// host.cpp is compiled by nilusr_engine_bootstrap but that target is
// compile-only and is not on hl2u's link line, so there is no duplicate here
// today. If it is ever linked, this definition is the one to delete - keep the
// vendored engine unpatched where there is a choice. Same rule as the
// dheader_t datadesc in bsp_swap.cpp.
//-----------------------------------------------------------------------------
CCommonHostState host_state;

//-----------------------------------------------------------------------------
// materialSortInfoArray, which the engine defines in matsys_interface.cpp:201.
//
// Same reasoning as host_state: this is the global gl_rsurf.cpp,
// gl_lightmap.cpp and gl_matsysiface.cpp read to turn a surface's sort id into
// a lightmap page, so populating it is part of being a drop-in replacement for
// the loader rather than an implementation detail. AllocateLightmaps fills it.
//-----------------------------------------------------------------------------
MaterialSystem_SortInfo_t *materialSortInfoArray = NULL;

void CCommonHostState::SetWorldModel( model_t *pModel )
{
    // The port has no model_t for the world yet; nothing calls this. Defined
    // rather than left out because host.h declares it and a caller appearing
    // later should fail to link loudly rather than silently pick up something
    // else.
    worldmodel = pModel;
}

namespace
{

//=============================================================================
// A bump arena.
//
// The engine allocates all of this out of the hunk (Hunk_AllocName) and frees
// it wholesale at map unload; nothing is ever individually freed, which is the
// entire reason a hunk is used. zone.cpp is compiled by
// nilusr_engine_bootstrap but that target is not linked into hl2u, so rather
// than pull the hunk in for one allocator this does the same job in 60 lines
// with no dependencies.
//
// Chunked rather than one big block because the total is not known up front
// and a single reserve would either waste memory on credits.bsp or be too
// small for a real level.
//=============================================================================
class CWorldArena
{
public:
    CWorldArena() : m_nTotal( 0 ) {}
    ~CWorldArena() { FreeAll(); }

    void *Alloc( int nBytes, int nAlignment = 4 )
    {
        if ( nBytes <= 0 )
            return NULL;

        // Round the cursor up, then take the block. Alignment matters here:
        // Mod_LoadFaces aligns msurface1_t to 16 and msurface2_t to 32
        // because they are indexed constantly, and asserts the sizes to catch
        // a struct that drifted.
        for ( int i = 0; i < m_Chunks.Count(); ++i )
        {
            Chunk_t &c = m_Chunks[i];
            const int nStart = AlignUp( c.m_nUsed, nAlignment );
            if ( nStart + nBytes <= c.m_nSize )
            {
                void *p = c.m_pBase + nStart;
                c.m_nUsed = nStart + nBytes;
                memset( p, 0, nBytes );
                return p;
            }
        }

        // New chunk. Large allocations get their own exactly-sized one so a
        // 1.4 MB lighting lump does not force a 2 MB chunk and then waste most
        // of the next.
        const int kDefaultChunk = 256 * 1024;
        const int nChunkSize = ( nBytes + nAlignment > kDefaultChunk )
                                   ? ( nBytes + nAlignment )
                                   : kDefaultChunk;

        Chunk_t chunk;
        chunk.m_pBase = (unsigned char *)malloc( nChunkSize );
        if ( !chunk.m_pBase )
        {
            Warning( "HL2U: world arena out of memory (%d bytes)\n", nChunkSize );
            return NULL;
        }
        chunk.m_nSize = nChunkSize;
        chunk.m_nUsed = 0;
        m_Chunks.AddToTail( chunk );
        m_nTotal += nChunkSize;

        return Alloc( nBytes, nAlignment );
    }

    template < typename T >
    T *AllocArray( int nCount, int nAlignment = 4 )
    {
        return (T *)Alloc( nCount * (int)sizeof( T ), nAlignment );
    }

    void FreeAll()
    {
        for ( int i = 0; i < m_Chunks.Count(); ++i )
            free( m_Chunks[i].m_pBase );
        m_Chunks.Purge();
        m_nTotal = 0;
    }

    int BytesAllocated() const { return m_nTotal; }

private:
    static int AlignUp( int n, int a ) { return ( n + a - 1 ) & ~( a - 1 ); }

    struct Chunk_t
    {
        unsigned char *m_pBase;
        int            m_nSize;
        int            m_nUsed;
    };

    CUtlVector< Chunk_t > m_Chunks;
    int                   m_nTotal;
};

//=============================================================================
// Reading and swapping one lump.
//
// Stands in for CMapLoadHelper, which needs the engine's filesystem globals
// and Host_Error. The difference that matters: this swaps, and CMapLoadHelper
// does not (see docs/WORLD.md section 2.1).
//=============================================================================
class CLumpReader
{
public:
    CLumpReader() : m_pFileSystem( NULL ), m_hFile( FILESYSTEM_INVALID_HANDLE ) {}
    ~CLumpReader() { Close(); }

    bool Open( IFileSystem *pFileSystem, const char *pszPath )
    {
        m_pFileSystem = pFileSystem;
        m_hFile = pFileSystem->Open( pszPath, "rb", "GAME" );
        if ( m_hFile == FILESYSTEM_INVALID_HANDLE )
        {
            Warning( "HL2U: bsp: could not open %s\n", pszPath );
            return false;
        }

        m_nFileSize = (int)pFileSystem->Size( m_hFile );

        memset( &m_Header, 0, sizeof( m_Header ) );
        if ( pFileSystem->Read( &m_Header, sizeof( m_Header ), m_hFile )
             != (int)sizeof( m_Header ) )
        {
            Warning( "HL2U: bsp: %s is too short to hold a header\n", pszPath );
            Close();
            return false;
        }

        if ( !world::SwapBspHeader( &m_Header ) )
        {
            Close();
            return false;
        }

        return true;
    }

    void Close()
    {
        if ( m_pFileSystem && m_hFile != FILESYSTEM_INVALID_HANDLE )
            m_pFileSystem->Close( m_hFile );
        m_hFile = FILESYSTEM_INVALID_HANDLE;
    }

    const dheader_t &Header() const { return m_Header; }
    int LumpSize( int nLumpId ) const { return m_Header.lumps[nLumpId].filelen; }
    int LumpVersion( int nLumpId ) const { return m_Header.lumps[nLumpId].version; }
    int LumpOffset( int nLumpId ) const { return m_Header.lumps[nLumpId].fileofs; }

    //-------------------------------------------------------------------------
    // Read a lump WITHOUT swapping it.
    //
    // For lumps whose contents are versioned or sub-structured - the game lump
    // is both - where the caller has to interpret the layout before it knows
    // what to swap. Returns the byte count, or -1.
    //-------------------------------------------------------------------------
    int ReadRaw( int nLumpId, CUtlVector< unsigned char > &buf )
    {
        buf.RemoveAll();

        const lump_t &lump = m_Header.lumps[nLumpId];
        if ( lump.filelen <= 0 )
            return 0;

        if ( lump.fileofs < 0 ||
             (int64)lump.fileofs + lump.filelen > m_nFileSize )
        {
            Warning( "HL2U: bsp: %s lies outside the file\n",
                     world::BspLumpName( nLumpId ) );
            return -1;
        }

        buf.SetCount( lump.filelen );
        m_pFileSystem->Seek( m_hFile, lump.fileofs, FILESYSTEM_SEEK_HEAD );
        if ( m_pFileSystem->Read( buf.Base(), lump.filelen, m_hFile ) != lump.filelen )
        {
            Warning( "HL2U: bsp: short read on %s\n",
                     world::BspLumpName( nLumpId ) );
            return -1;
        }
        return lump.filelen;
    }

    //-------------------------------------------------------------------------
    // Read a lump into buf and swap it into native order.
    //
    // Returns the ELEMENT count, or -1 on any failure. A lump that is absent
    // reads as 0 elements rather than an error - most are optional.
    //
    // Elements, not bytes. buf.Count() is the byte count. Confusing the two
    // costs a quarter of the lighting lump and reads off the end of the
    // allocation without crashing; if a lump is being memcpy'd wholesale,
    // size it from buf.Count().
    //-------------------------------------------------------------------------
    int Read( int nLumpId, CUtlVector< unsigned char > &buf )
    {
        buf.RemoveAll();

        const lump_t &lump = m_Header.lumps[nLumpId];
        if ( lump.filelen <= 0 )
            return 0;

        // A lump that does not lie inside the file means the header is wrong,
        // and reading it would give plausible-looking garbage.
        if ( lump.fileofs < 0 ||
             (int64)lump.fileofs + lump.filelen > m_nFileSize )
        {
            Warning( "HL2U: bsp: %s lies outside the file (%d+%d > %d)\n",
                     world::BspLumpName( nLumpId ), lump.fileofs, lump.filelen,
                     m_nFileSize );
            return -1;
        }

        buf.SetCount( lump.filelen );
        m_pFileSystem->Seek( m_hFile, lump.fileofs, FILESYSTEM_SEEK_HEAD );
        if ( m_pFileSystem->Read( buf.Base(), lump.filelen, m_hFile ) != lump.filelen )
        {
            Warning( "HL2U: bsp: short read on %s\n", world::BspLumpName( nLumpId ) );
            return -1;
        }

        const world::SwapResult_t res =
            world::SwapBspLump( nLumpId, buf.Base(), lump.filelen, lump.version );
        if ( res == world::SWAP_MALFORMED )
            return -1;

        const int nElementSize = world::BspLumpElementSize( nLumpId, lump.version );
        return nElementSize ? ( lump.filelen / nElementSize ) : lump.filelen;
    }

private:
    IFileSystem  *m_pFileSystem;
    FileHandle_t  m_hFile;
    int           m_nFileSize;
    dheader_t     m_Header;
};

//=============================================================================
// Module state.
//=============================================================================
CWorldArena         g_Arena;
worldbrushdata_t    g_World;
bool                g_bLoaded = false;
char                g_szMapName[64] = { 0 };

// The brush models (submodels). Index 0 is the world; 1..n are what the map's
// brush entities reference as "*N". Kept here rather than on worldbrushdata_t
// because upstream it lives on model_t, which this port does not build.
CUtlVector< world::Submodel_t > g_Submodels;

// The worldlights lump, kept as read. See the note in bsp_load.h.
CUtlVector< dworldlight_t > g_WorldLights;

// Per-texinfo texdata index. See the note in bsp_load.h - mtexinfo_t has
// nowhere to keep this and the engine throws it away after resolving the
// material.
CUtlVector< short > g_TexinfoTexdata;

// The texdata name table, kept alive because csurface_t::name points into it.
char               *g_pTexdataNames = NULL;
int                 g_nTexdataNamesSize = 0;
int                 g_nLightDataBytes = 0;

// The sort-id -> lightmap-page mapping, owned here and published through the
// engine's global below.
MaterialSystem_SortInfo_t *g_pSortInfo = NULL;
int                        g_nSortIDs = 0;

// The entity lump, as text. See LoadEntities.
char                      *g_pEntityText = NULL;

ddispinfo_t               *g_pDispInfo = NULL;
int                        g_nDispInfos = 0;
CDispVert                 *g_pDispVerts = NULL;
int                        g_nDispVerts = 0;

// Static props.
CUtlVector< CUtlString >   g_PropModels;
CUtlVector< world::StaticProp_t > g_Props;

// The visibility lump, compressed, and the cluster count from its header.
unsigned char             *g_pVis = NULL;
int                        g_nVisBytes = 0;
int                        g_nClusters = 0;

//-----------------------------------------------------------------------------
// Mirrors LightmapLess (gl_matsysiface.cpp:263), as a qsort comparator.
//
// Transcribed rather than paraphrased, including the `#if 1` branch - the
// `#else` there is a superseded heuristic Valve left in place and measured
// against, and the comment says greatest-area produced fewer material splits
// on d1_trainstation_05.
//
// The four keys, in order:
//   1. lightmapped before unlightmapped
//   2. material enumeration id
//   3. lightstyled before not
//   4. descending lightmap area
//
// Keys 1 and 2 are what make a material's surfaces land in a contiguous run of
// sort ids. Key 4 is packing efficiency.
//-----------------------------------------------------------------------------
int LightmapOrderCompare( const void *pA, const void *pB )
{
    worldbrushdata_t *pWorld = &g_World;
    SurfaceHandle_t s1 = SurfaceHandleFromIndex( *(const int *)pA, pWorld );
    SurfaceHandle_t s2 = SurfaceHandleFromIndex( *(const int *)pB, pWorld );

    const bool bHasLightmap1 = ( MSurf_Flags( s1 ) & SURFDRAW_NOLIGHT ) == 0;
    const bool bHasLightmap2 = ( MSurf_Flags( s2 ) & SURFDRAW_NOLIGHT ) == 0;
    if ( bHasLightmap1 != bHasLightmap2 )
        return bHasLightmap1 ? -1 : 1;

    IMaterial *pMat1 = MSurf_TexInfo( s1, pWorld )->material;
    IMaterial *pMat2 = MSurf_TexInfo( s2, pWorld )->material;
    const int nEnum1 = pMat1 ? pMat1->GetEnumerationID() : 0;
    const int nEnum2 = pMat2 ? pMat2->GetEnumerationID() : 0;
    if ( nEnum1 != nEnum2 )
        return ( nEnum1 < nEnum2 ) ? -1 : 1;

    const bool bStyle1 = ( MSurf_Flags( s1 ) & SURFDRAW_HASLIGHTSYTLES ) == 0;
    const bool bStyle2 = ( MSurf_Flags( s2 ) & SURFDRAW_HASLIGHTSYTLES ) == 0;
    if ( bStyle1 != bStyle2 )
        return bStyle1 ? -1 : 1;

    // Biggest area first.
    const int nArea1 = MSurf_LightmapExtents( s1, pWorld )[0] *
                       MSurf_LightmapExtents( s1, pWorld )[1];
    const int nArea2 = MSurf_LightmapExtents( s2, pWorld )[0] *
                       MSurf_LightmapExtents( s2, pWorld )[1];
    if ( nArea1 != nArea2 )
        return ( nArea2 < nArea1 ) ? -1 : 1;

    // qsort is not stable, so break the tie on index. Without this the sort
    // id a surface gets could differ between runs, and two logs of the same
    // map would stop being comparable.
    return ( *(const int *)pA < *(const int *)pB ) ? -1 : 1;
}

//-----------------------------------------------------------------------------
// Mirrors RadiusFromBounds (modelloader.cpp:1279). Unused for now - submodels
// are loaded but nothing consumes their radius until brush models render - but
// kept because Mod_LoadSubmodels computes it and dropping it would make the
// two harder to compare.
//-----------------------------------------------------------------------------
float RadiusFromBounds( const Vector &mins, const Vector &maxs )
{
    Vector corner;
    for ( int i = 0; i < 3; ++i )
        corner[i] = fabs( mins[i] ) > fabs( maxs[i] ) ? fabs( mins[i] ) : fabs( maxs[i] );
    return VectorLength( corner );
}

//-----------------------------------------------------------------------------
// Mirrors Mod_SetParent (modelloader.cpp:2055).
//-----------------------------------------------------------------------------
void SetParent( mnode_t *pNode, mnode_t *pParent )
{
    pNode->parent = pParent;
    if ( pNode->contents >= 0 )
        return;
    SetParent( pNode->children[0], pNode );
    SetParent( pNode->children[1], pNode );
}

//-----------------------------------------------------------------------------
// Mirrors MarkSmallNode / CheckSmallVolumeDifferences (modelloader.cpp:2073).
//
// These write contents -2 and -3 into nodes, which the traversal in
// gl_rsurf.cpp reads as "do not bother testing visibility below here". Not
// needed to draw, but they are part of the structure Valve's traversal
// expects, and computing them at load is where they belong.
//-----------------------------------------------------------------------------
void MarkSmallNode( mnode_t *pNode )
{
    if ( pNode->contents >= 0 )
        return;
    pNode->contents = -2;
    MarkSmallNode( pNode->children[0] );
    MarkSmallNode( pNode->children[1] );
}

void CheckSmallVolumeDifferences( mnode_t *pNode, const Vector &parentSize )
{
    if ( pNode->contents >= 0 )
        return;

    Vector delta;
    VectorSubtract( parentSize, pNode->m_vecHalfDiagonal, delta );

    if ( ( delta.x < 5 ) && ( delta.y < 5 ) && ( delta.z < 5 ) )
    {
        pNode->contents = -3;
        CheckSmallVolumeDifferences( pNode->children[0], parentSize );
        CheckSmallVolumeDifferences( pNode->children[1], parentSize );
    }
}

} // anonymous namespace

//=============================================================================
// The loaders, in Map_LoadModel order.
//=============================================================================
namespace
{

//-----------------------------------------------------------------------------
// Mirrors Mod_LoadVertices (modelloader.cpp:1249).
//-----------------------------------------------------------------------------
bool LoadVertices( CLumpReader &lump )
{
    CUtlVector< unsigned char > buf;
    const int nCount = lump.Read( LUMP_VERTEXES, buf );
    if ( nCount <= 0 )
    {
        Warning( "HL2U: bsp: map has no vertices\n" );
        return false;
    }

    const dvertex_t *in = (const dvertex_t *)buf.Base();
    mvertex_t *out = g_Arena.AllocArray< mvertex_t >( nCount );
    if ( !out )
        return false;

    for ( int i = 0; i < nCount; ++i )
        out[i].position = in[i].point;

    g_World.vertexes = out;
    g_World.numvertexes = nCount;
    return true;
}

//-----------------------------------------------------------------------------
// Mirrors Mod_LoadEdges + Mod_LoadSurfedges (modelloader.cpp:1330, 2647),
// fused because the edge array exists only to be consumed by the surfedges
// pass - upstream allocates it with new[] and deletes it at the bottom of
// Mod_LoadSurfedges for exactly that reason.
//
// This is where the single most common transcription error in the whole phase
// lives: a *negative* surfedge means traverse that edge backwards, so it
// selects v[1] rather than v[0]. Get it wrong and every surface comes out with
// its vertices in a non-planar zig-zag.
//-----------------------------------------------------------------------------
bool LoadSurfedges( CLumpReader &lump )
{
    CUtlVector< unsigned char > edgeBuf;
    const int nEdges = lump.Read( LUMP_EDGES, edgeBuf );
    if ( nEdges <= 0 )
    {
        Warning( "HL2U: bsp: map has no edges\n" );
        return false;
    }
    const dedge_t *pEdges = (const dedge_t *)edgeBuf.Base();

    CUtlVector< unsigned char > surfedgeBuf;
    const int nCount = lump.Read( LUMP_SURFEDGES, surfedgeBuf );
    if ( nCount <= 0 || nCount >= MAX_MAP_SURFEDGES )
    {
        Warning( "HL2U: bsp: bad surfedge count %d\n", nCount );
        return false;
    }

    const int *in = (const int *)surfedgeBuf.Base();
    unsigned short *out = g_Arena.AllocArray< unsigned short >( nCount );
    if ( !out )
        return false;

    for ( int i = 0; i < nCount; ++i )
    {
        int nEdge = in[i];
        int nIndex = 0;
        if ( nEdge < 0 )
        {
            nEdge = -nEdge;
            nIndex = 1;
        }

        if ( nEdge >= nEdges )
        {
            Warning( "HL2U: bsp: surfedge %d references edge %d of %d\n",
                     i, nEdge, nEdges );
            return false;
        }

        out[i] = pEdges[nEdge].v[nIndex];
    }

    g_World.vertindices = out;
    g_World.numvertindices = nCount;
    return true;
}

//-----------------------------------------------------------------------------
// Mirrors CollisionBSPData_LoadPlanes (cmodel_bsp.cpp).
//
// modelloader.cpp's Mod_LoadPlanes is a two-line alias of the collision BSP's
// copy, because by then the collision model has already loaded and swapped
// them. Nothing has, here.
//-----------------------------------------------------------------------------
bool LoadPlanes( CLumpReader &lump )
{
    CUtlVector< unsigned char > buf;
    const int nCount = lump.Read( LUMP_PLANES, buf );
    if ( nCount <= 0 )
    {
        Warning( "HL2U: bsp: map has no planes\n" );
        return false;
    }

    const dplane_t *in = (const dplane_t *)buf.Base();
    cplane_t *out = g_Arena.AllocArray< cplane_t >( nCount );
    if ( !out )
        return false;

    for ( int i = 0; i < nCount; ++i )
    {
        int bits = 0;
        for ( int j = 0; j < 3; ++j )
        {
            out[i].normal[j] = in[i].normal[j];
            if ( out[i].normal[j] < 0 )
                bits |= 1 << j;
        }
        out[i].dist = in[i].dist;
        out[i].type = (byte)in[i].type;
        out[i].signbits = (byte)bits;
    }

    g_World.planes = out;
    g_World.numplanes = nCount;
    return true;
}

//-----------------------------------------------------------------------------
// Mirrors CollisionBSPData_LoadTextures (cmodel_bsp.cpp:297).
//
// Three lumps: dtexdata_t, an int table of offsets, and one big block of
// concatenated names. csurface_t::name points into the block, so the block has
// to outlive the load - hence g_pTexdataNames.
//
// Materials are deliberately NOT resolved here. That is Phase 2, and
// mtexinfo_t has nowhere to keep the texdata index once the load has run, so
// the mapping is kept in g_TexinfoTexdata instead.
//-----------------------------------------------------------------------------
bool LoadTexdata( CLumpReader &lump )
{
    CUtlVector< unsigned char > stringData;
    const int nStringBytes = lump.Read( LUMP_TEXDATA_STRING_DATA, stringData );
    if ( nStringBytes <= 0 )
    {
        Warning( "HL2U: bsp: map has no texdata string data\n" );
        return false;
    }

    CUtlVector< unsigned char > stringTable;
    const int nTableEntries = lump.Read( LUMP_TEXDATA_STRING_TABLE, stringTable );
    if ( nTableEntries <= 0 )
    {
        Warning( "HL2U: bsp: map has no texdata string table\n" );
        return false;
    }

    CUtlVector< unsigned char > texdataBuf;
    const int nCount = lump.Read( LUMP_TEXDATA, texdataBuf );
    if ( nCount <= 0 )
    {
        Warning( "HL2U: bsp: map has no textures\n" );
        return false;
    }
    if ( nCount > MAX_MAP_TEXDATA )
    {
        Warning( "HL2U: bsp: map has too many textures (%d)\n", nCount );
        return false;
    }

    // Keep the name block alive; csurface_t::name points into it.
    g_pTexdataNames = (char *)g_Arena.Alloc( nStringBytes );
    if ( !g_pTexdataNames )
        return false;
    memcpy( g_pTexdataNames, stringData.Base(), nStringBytes );
    g_nTexdataNamesSize = nStringBytes;

    const int *pStringTable = (const int *)stringTable.Base();
    const dtexdata_t *in = (const dtexdata_t *)texdataBuf.Base();

    csurface_t *out = g_Arena.AllocArray< csurface_t >( nCount );
    if ( !out )
        return false;

    for ( int i = 0; i < nCount; ++i )
    {
        const int nNameID = in[i].nameStringTableID;
        if ( nNameID < 0 || nNameID >= nTableEntries )
        {
            Warning( "HL2U: bsp: texdata %d has string id %d of %d\n",
                     i, nNameID, nTableEntries );
            return false;
        }

        const int nOffset = pStringTable[nNameID];
        if ( nOffset < 0 || nOffset >= nStringBytes )
        {
            Warning( "HL2U: bsp: texdata %d name offset %d outside %d bytes\n",
                     i, nOffset, nStringBytes );
            return false;
        }

        out[i].name = g_pTexdataNames + nOffset;
        out[i].surfaceProps = 0;
        out[i].flags = 0;
    }

    g_World.texdata = out;
    g_World.numtexdata = nCount;
    return true;
}

//-----------------------------------------------------------------------------
// Mirrors Mod_LoadTexinfo (modelloader.cpp:1477), minus material resolution.
//
// Also mirrors the one line of CollisionBSPData_LoadTexinfo that matters
// outside collision: the texinfo's SURF_ flags get OR'd into the *texdata* it
// names. Valve does that in the collision loader and the render path then
// reads the result, so leaving it out would quietly drop SURF_SKY and friends
// from the texdata flags.
//-----------------------------------------------------------------------------
bool LoadTexinfo( CLumpReader &lump )
{
    CUtlVector< unsigned char > buf;
    const int nCount = lump.Read( LUMP_TEXINFO, buf );
    if ( nCount <= 0 )
    {
        Warning( "HL2U: bsp: map has no texinfo\n" );
        return false;
    }

    const texinfo_t *in = (const texinfo_t *)buf.Base();
    mtexinfo_t *out = g_Arena.AllocArray< mtexinfo_t >( nCount );
    if ( !out )
        return false;

    g_TexinfoTexdata.SetCount( nCount );

    for ( int i = 0; i < nCount; ++i )
    {
        for ( int j = 0; j < 2; ++j )
        {
            for ( int k = 0; k < 4; ++k )
            {
                out[i].textureVecsTexelsPerWorldUnits[j][k] =
                    in[i].textureVecsTexelsPerWorldUnits[j][k];
                out[i].lightmapVecsLuxelsPerWorldUnits[j][k] =
                    in[i].lightmapVecsLuxelsPerWorldUnits[j][k];
            }
        }

        // Assumes the scale is the same on s and t, as upstream does.
        out[i].luxelsPerWorldUnit =
            VectorLength( out[i].lightmapVecsLuxelsPerWorldUnits[0].AsVector3D() );
        out[i].worldUnitsPerLuxel =
            ( out[i].luxelsPerWorldUnit != 0.0f ) ? ( 1.0f / out[i].luxelsPerWorldUnit )
                                                  : 0.0f;

        out[i].flags = (unsigned short)in[i].flags;
        out[i].texinfoFlags = 0;

        // Phase 2 fills this in. Mod_LoadFaces already tolerates NULL here -
        // it substitutes the empty material with a comment reading
        // "big hack!" - so this is a state the structure supports.
        out[i].material = NULL;

        int nTexdata = in[i].texdata;
        if ( nTexdata < 0 || nTexdata >= g_World.numtexdata )
            nTexdata = ( g_World.numtexdata > 0 ) ? 0 : -1;

        g_TexinfoTexdata[i] = (short)nTexdata;

        if ( nTexdata >= 0 )
            g_World.texdata[nTexdata].flags |= (unsigned short)in[i].flags;
    }

    g_World.texinfo = out;
    g_World.numtexinfo = nCount;
    return true;
}

//-----------------------------------------------------------------------------
// Mirrors Mod_LoadLighting (modelloader.cpp:1118).
//
// The lump is copied verbatim: ColorRGBExp32 is three bytes and a signed char,
// so there is nothing to swap (docs/WORLD.md section 2.4).
//-----------------------------------------------------------------------------
bool LoadLighting( CLumpReader &lump )
{
    CUtlVector< unsigned char > buf;

    // Read returns an ELEMENT count, not a byte count. For this lump an
    // element is a 4-byte ColorRGBExp32, so treating the return as bytes
    // allocates and copies a quarter of the lump - and then every surface
    // whose lightofs lands past that quarter reads off the end of the
    // allocation into whatever the arena put there next. It does not crash,
    // because the arena chunk is far larger than the short allocation; it just
    // returns the wrong light.
    //
    // buf.Count() is the byte count and is unambiguous. Use it.
    if ( lump.Read( LUMP_LIGHTING, buf ) < 0 )
        return false;

    const int nBytes = buf.Count();
    if ( nBytes == 0 )
    {
        g_World.lightdata = NULL;
        g_nLightDataBytes = 0;
        return true;
    }

    ColorRGBExp32 *out = (ColorRGBExp32 *)g_Arena.Alloc( nBytes );
    if ( !out )
        return false;
    memcpy( out, buf.Base(), nBytes );

    g_World.lightdata = out;
    g_nLightDataBytes = nBytes;
    return true;
}

//-----------------------------------------------------------------------------
// Mirrors Mod_LoadPrimitives / PrimVerts / PrimIndices
// (modelloader.cpp:1736, 1769, 1798).
//
// Faces with primitives are strips and lists rather than fans, and
// Shader_DrawSurfaceDynamic branches on them. Rare in HL2 but not absent, and
// loading them is cheap.
//-----------------------------------------------------------------------------
bool LoadPrimitives( CLumpReader &lump )
{
    CUtlVector< unsigned char > buf;

    const int nPrims = lump.Read( LUMP_PRIMITIVES, buf );
    if ( nPrims < 0 )
        return false;
    if ( nPrims > 0 )
    {
        const dprimitive_t *in = (const dprimitive_t *)buf.Base();
        mprimitive_t *out = g_Arena.AllocArray< mprimitive_t >( nPrims );
        if ( !out )
            return false;
        for ( int i = 0; i < nPrims; ++i )
        {
            out[i].type       = in[i].type;
            out[i].firstIndex = in[i].firstIndex;
            out[i].indexCount = in[i].indexCount;
            out[i].firstVert  = in[i].firstVert;
            out[i].vertCount  = in[i].vertCount;
        }
        g_World.primitives = out;
    }
    g_World.numprimitives = nPrims;

    const int nPrimVerts = lump.Read( LUMP_PRIMVERTS, buf );
    if ( nPrimVerts < 0 )
        return false;
    if ( nPrimVerts > 0 )
    {
        const dprimvert_t *in = (const dprimvert_t *)buf.Base();
        mprimvert_t *out = g_Arena.AllocArray< mprimvert_t >( nPrimVerts );
        if ( !out )
            return false;
        for ( int i = 0; i < nPrimVerts; ++i )
            out[i].pos = in[i].pos;
        g_World.primverts = out;
    }
    g_World.numprimverts = nPrimVerts;

    const int nPrimIndices = lump.Read( LUMP_PRIMINDICES, buf );
    if ( nPrimIndices < 0 )
        return false;
    if ( nPrimIndices > 0 )
    {
        unsigned short *out = g_Arena.AllocArray< unsigned short >( nPrimIndices );
        if ( !out )
            return false;
        memcpy( out, buf.Base(), nPrimIndices * sizeof( unsigned short ) );
        g_World.primindices = out;
    }
    g_World.numprimindices = nPrimIndices;

    return true;
}

//-----------------------------------------------------------------------------
// Mirrors Mod_LoadSurfaceLightingV1 (modelloader.cpp:1846).
//
// Returns true if the surface has animated lightstyles.
//-----------------------------------------------------------------------------
bool LoadSurfaceLighting( msurfacelighting_t *pLighting, const dface_t *in,
                          ColorRGBExp32 *pBaseLightData, int nLightDataBytes )
{
    pLighting->m_LightmapExtents[0] = in->m_LightmapTextureSizeInLuxels[0];
    pLighting->m_LightmapExtents[1] = in->m_LightmapTextureSizeInLuxels[1];
    pLighting->m_LightmapMins[0] = in->m_LightmapTextureMinsInLuxels[0];
    pLighting->m_LightmapMins[1] = in->m_LightmapTextureMinsInLuxels[1];

    const int nOffset = in->lightofs;

    // The bounds check is ours. Upstream trusts lightofs; a corrupt or
    // truncated lighting lump would otherwise hand every later reader a
    // pointer past the end of the allocation, and the first symptom would be
    // a crash somewhere else entirely.
    const bool bHasSamples = ( nOffset != -1 ) && pBaseLightData &&
                             ( nOffset >= 0 ) && ( nOffset < nLightDataBytes );

    if ( !bHasSamples )
    {
        pLighting->m_pSamples = NULL;
        for ( int i = 0; i < MAXLIGHTMAPS; ++i )
            pLighting->m_nStyles[i] = 255;
    }
    else
    {
        pLighting->m_pSamples =
            (ColorRGBExp32 *)( ( (byte *)pBaseLightData ) + nOffset );
        for ( int i = 0; i < MAXLIGHTMAPS; ++i )
            pLighting->m_nStyles[i] = in->styles[i];
    }

    return ( ( pLighting->m_nStyles[0] != 0 ) && ( pLighting->m_nStyles[0] != 255 ) ) ||
           ( pLighting->m_nStyles[1] != 255 );
}

//-----------------------------------------------------------------------------
// Mirrors CalcSurfaceExtents (modelloader.cpp:1624).
//
// Computes the surface's texture-space bounds from its vertices, which is what
// sizes its lightmap. An error here does not fail the load; it shows up later
// as garbled lighting, which is why the bad-extents case is reported.
//-----------------------------------------------------------------------------
void CalcSurfaceExtents( SurfaceHandle_t surfID, int &nBadExtents )
{
    float textureMins[2], textureMaxs[2];
    textureMins[0] = textureMins[1] = 999999.0f;
    textureMaxs[0] = textureMaxs[1] = -99999.0f;

    worldbrushdata_t *pBrushData = &g_World;
    mtexinfo_t *tex = MSurf_TexInfo( surfID, pBrushData );

    const int nVertCount = MSurf_VertCount( surfID );
    for ( int i = 0; i < nVertCount; ++i )
    {
        const int e = pBrushData->vertindices[MSurf_FirstVertIndex( surfID ) + i];
        const mvertex_t *v = &pBrushData->vertexes[e];

        for ( int j = 0; j < 2; ++j )
        {
            const float val =
                v->position[0] * tex->textureVecsTexelsPerWorldUnits[j][0] +
                v->position[1] * tex->textureVecsTexelsPerWorldUnits[j][1] +
                v->position[2] * tex->textureVecsTexelsPerWorldUnits[j][2] +
                tex->textureVecsTexelsPerWorldUnits[j][3];
            if ( val < textureMins[j] )
                textureMins[j] = val;
            if ( val > textureMaxs[j] )
                textureMaxs[j] = val;
        }
    }

    for ( int i = 0; i < 2; ++i )
    {
        if ( MSurf_LightmapExtents( surfID, pBrushData )[i] == 0 &&
             !MSurf_Samples( surfID, pBrushData ) )
        {
            MSurf_Flags( surfID ) |= SURFDRAW_NOLIGHT;
        }

        const int bmin = Float2Int( textureMins[i] );
        const int bmax = Ceil2Int( textureMaxs[i] );
        MSurf_TextureMins( surfID, pBrushData )[i] = bmin;
        MSurf_TextureExtents( surfID, pBrushData )[i] = (short)( bmax - bmin );

        // Upstream calls Sys_Error here. Counting instead: a single bad
        // surface should not take the whole map down while the loader is
        // still being brought up, and the count is more useful than the first
        // offender's name.
        if ( !( tex->flags & SURF_NOLIGHT ) &&
             MSurf_LightmapExtents( surfID, pBrushData )[i] >
                 MSurf_MaxLightmapSizeWithBorder( surfID ) )
        {
            ++nBadExtents;
        }
    }
}

//-----------------------------------------------------------------------------
// Mirrors Mod_LoadFaces (modelloader.cpp:1902).
//
// dface_t splits into four parallel arrays. Source keeps them apart for cache
// reasons and every MSurf_* accessor assumes that split, so this is a
// transcription rather than a copy.
//-----------------------------------------------------------------------------
bool LoadFaces( CLumpReader &lump, int nLightDataBytes )
{
    CUtlVector< unsigned char > buf;
    const int nCount = lump.Read( LUMP_FACES, buf );
    if ( nCount <= 0 )
    {
        Warning( "HL2U: bsp: map has no faces\n" );
        return false;
    }

    // Upstream asserts these; a mismatch means a struct drifted and every
    // accessor that indexes the parallel arrays would be reading the wrong
    // element.
    COMPILE_TIME_ASSERT( sizeof( msurface1_t ) == 16 );
    COMPILE_TIME_ASSERT( sizeof( msurface2_t ) == 32 );
    COMPILE_TIME_ASSERT( sizeof( msurfacelighting_t ) == 32 );

    msurface1_t *out1 = g_Arena.AllocArray< msurface1_t >( nCount, 16 );
    msurface2_t *out2 = g_Arena.AllocArray< msurface2_t >( nCount, 32 );
    msurfacelighting_t *pLighting =
        g_Arena.AllocArray< msurfacelighting_t >( nCount, 32 );
    msurfacenormal_t *pNormals = g_Arena.AllocArray< msurfacenormal_t >( nCount, 2 );

    if ( !out1 || !out2 || !pLighting || !pNormals )
        return false;

    g_World.surfaces1 = out1;
    g_World.surfaces2 = out2;
    g_World.surfacelighting = pLighting;
    g_World.surfacenormals = pNormals;
    g_World.numsurfaces = nCount;

    const dface_t *in = (const dface_t *)buf.Base();
    int nBadExtents = 0;
    int nBadTexinfo = 0;

    for ( int surfnum = 0; surfnum < nCount; ++surfnum )
    {
        SurfaceHandle_t surfID = SurfaceHandleFromIndex( surfnum, &g_World );
        const dface_t *pIn = &in[surfnum];

        MSurf_Flags( surfID ) = 0;
        MSurf_FirstVertIndex( surfID ) = pIn->firstedge;

        const int nVertCount = pIn->numedges;
        if ( nVertCount < 0 || nVertCount > 255 ||
             pIn->firstedge < 0 ||
             pIn->firstedge + nVertCount > g_World.numvertindices )
        {
            Warning( "HL2U: bsp: face %d has bad vertex range %d+%d of %d\n",
                     surfnum, pIn->firstedge, nVertCount, g_World.numvertindices );
            return false;
        }
        MSurf_SetVertCount( surfID, nVertCount );

        if ( pIn->planenum < 0 || pIn->planenum >= g_World.numplanes )
        {
            Warning( "HL2U: bsp: face %d has bad plane %d\n", surfnum, pIn->planenum );
            return false;
        }

        if ( pIn->onNode )
            MSurf_Flags( surfID ) |= SURFDRAW_NODE;
        if ( pIn->side )
            MSurf_Flags( surfID ) |= SURFDRAW_PLANEBACK;

        out2[surfnum].plane = g_World.planes + pIn->planenum;

        const int ti = pIn->texinfo;
        if ( ti < 0 || ti >= g_World.numtexinfo )
        {
            ++nBadTexinfo;
            Warning( "HL2U: bsp: face %d has bad texinfo %d\n", surfnum, ti );
            return false;
        }
        surfID->texinfo = ti;
        surfID->m_bDynamicShadowsEnabled =
            const_cast< dface_t * >( pIn )->AreDynamicShadowsEnabled();

        mtexinfo_t *pTex = g_World.texinfo + ti;

        if ( LoadSurfaceLighting( &pLighting[surfnum], pIn, g_World.lightdata,
                                  nLightDataBytes ) )
        {
            MSurf_Flags( surfID ) |= SURFDRAW_HASLIGHTSYTLES;
        }

        if ( pTex->flags & SURF_NOLIGHT )
            MSurf_Flags( surfID ) |= SURFDRAW_NOLIGHT;
        if ( pTex->flags & SURF_NOSHADOWS )
            MSurf_Flags( surfID ) |= SURFDRAW_NOSHADOWS;
        if ( pTex->flags & SURF_WARP )
            MSurf_Flags( surfID ) |= SURFDRAW_WATERSURFACE;
        if ( pTex->flags & SURF_SKY )
            MSurf_Flags( surfID ) |= SURFDRAW_SKY;

        // SURF_NODRAW, which the draw paths have always checked and nothing
        // ever set.
        //
        // vbsp puts this on every face that exists for the compiler's benefit
        // rather than the player's: trigger volumes, hint and skip brushes,
        // areaportals, the backs of things. It never mattered for the world
        // pass because those faces sit inside solid brushes and the leaf walk
        // does not reach them - which is exactly why it went unnoticed. Brush
        // entities are different: DrawBrushEntities draws a submodel's whole
        // face run with no tree between it and the geometry, so a
        // trigger_multiple drew its `tools/toolstrigger` box at full size in
        // the middle of the level. On background01 that is six trigger volumes
        // filling the sky with tiled "TRIGGER" text.
        //
        // SKIP and HINT get the same treatment. vbsp normally sets NODRAW on
        // them too, but they mean the same thing to a renderer either way and
        // the cost of checking is a bitwise or.
        if ( pTex->flags & ( SURF_NODRAW | SURF_SKIP | SURF_HINT ) )
            MSurf_Flags( surfID ) |= SURFDRAW_NODRAW;

        out2[surfnum].pDispInfo = NULL;
        if ( pIn->dispinfo != -1 )
        {
            // Displacements are Phase 7. The flag is still set, because
            // everything downstream - the marksurface compaction below
            // included - keys off it to leave these surfaces alone.
            MSurf_Flags( surfID ) |= SURFDRAW_HAS_DISP;
        }
        else
        {
            out1[surfnum].prims.numPrims = const_cast< dface_t * >( pIn )->GetNumPrims();
            out1[surfnum].prims.firstPrimID = pIn->firstPrimID;
            if ( out1[surfnum].prims.numPrims )
            {
                MSurf_Flags( surfID ) |= SURFDRAW_HAS_PRIMS;
                if ( pIn->firstPrimID < g_World.numprimitives )
                {
                    const mprimitive_t *pPrim = &g_World.primitives[pIn->firstPrimID];
                    if ( pPrim->vertCount > 0 )
                        MSurf_Flags( surfID ) |= SURFDRAW_DYNAMIC;
                }
            }
        }

        out2[surfnum].m_ShadowDecals = SHADOW_DECAL_HANDLE_INVALID;
        out2[surfnum].decals = WORLD_DECAL_HANDLE_INVALID;
        out2[surfnum].m_nFirstOverlayFragment = OVERLAY_FRAGMENT_INVALID;

        CalcSurfaceExtents( surfID, nBadExtents );
    }

    if ( nBadExtents )
    {
        Warning( "HL2U: bsp: %d surface(s) have lightmap extents over the "
                 "maximum; their lighting will be wrong\n", nBadExtents );
    }

    return true;
}

//-----------------------------------------------------------------------------
// Mirrors Mod_LoadVertNormals + Mod_LoadVertNormalIndices
// (modelloader.cpp:1681, 1706).
//
// Must run after faces: the second pass walks every surface assigning each a
// run of normal indices as long as its vertex count.
//-----------------------------------------------------------------------------
bool LoadVertNormals( CLumpReader &lump )
{
    CUtlVector< unsigned char > buf;

    const int nNormals = lump.Read( LUMP_VERTNORMALS, buf );
    if ( nNormals < 0 )
        return false;
    if ( nNormals > 0 )
    {
        Vector *out = g_Arena.AllocArray< Vector >( nNormals );
        if ( !out )
            return false;
        memcpy( out, buf.Base(), nNormals * sizeof( Vector ) );
        g_World.vertnormals = out;
    }
    g_World.numvertnormals = nNormals;

    const int nIndices = lump.Read( LUMP_VERTNORMALINDICES, buf );
    if ( nIndices < 0 )
        return false;
    if ( nIndices > 0 )
    {
        unsigned short *out = g_Arena.AllocArray< unsigned short >( nIndices );
        if ( !out )
            return false;
        memcpy( out, buf.Base(), nIndices * sizeof( unsigned short ) );
        g_World.vertnormalindices = out;
    }
    g_World.numvertnormalindices = nIndices;

    int nNormalIndex = 0;
    for ( int i = 0; i < g_World.numsurfaces; ++i )
    {
        SurfaceHandle_t surfID = SurfaceHandleFromIndex( i, &g_World );
        MSurf_FirstVertNormal( surfID, &g_World ) = nNormalIndex;
        nNormalIndex += MSurf_VertCount( surfID );
    }

    if ( nNormalIndex > nIndices )
    {
        Warning( "HL2U: bsp: surfaces want %d vertex normals but the lump has "
                 "%d\n", nNormalIndex, nIndices );
    }

    return true;
}

//-----------------------------------------------------------------------------
// Mirrors Mod_LoadLeafs_Version_0 / _Version_1 (modelloader.cpp:2178, 2244).
//
// Version 0 carries the ambient light cube inline; version 1 moved it out to
// its own lump. Stock HL2 is version 0 - see docs/WORLD.md section 2.4, where
// this same split bites the byteswap.
//-----------------------------------------------------------------------------
//-----------------------------------------------------------------------------
// The three displacement lumps.
//
// A displacement is a subdivided quad: a base face with four corners, plus a
// grid of per-vertex offsets that push each grid point off that quad. Terrain,
// cliffs and most outdoor surfaces in HL2 are displacements, so a map without
// them rendered has holes exactly where the ground should be.
//
// Nothing is tessellated here. This reads the three arrays and stops - the
// geometry is built later, once there is a material system, for the same
// reason surface materials are resolved separately from loading them.
//
// Byteswapping is already covered: bsp_swap carries datadescs for all three
// (ddispinfo_t, CDispVert, CDispTri) from Phase 0, which did the whole lump
// table rather than only the lumps then in use.
//-----------------------------------------------------------------------------
bool LoadDisplacements( CLumpReader &lump )
{
    g_pDispInfo = NULL;
    g_nDispInfos = 0;
    g_pDispVerts = NULL;
    g_nDispVerts = 0;

    CUtlVector< unsigned char > infoBuf;
    const int nInfos = lump.Read( LUMP_DISPINFO, infoBuf );
    if ( nInfos <= 0 )
    {
        // Not an error. Indoor maps legitimately have none - background01 has
        // zero, d1_trainstation_01 has three, d2_coast_01 has 179.
        return true;
    }

    CUtlVector< unsigned char > vertBuf;
    const int nVerts = lump.Read( LUMP_DISP_VERTS, vertBuf );
    if ( nVerts <= 0 )
    {
        Warning( "HL2U: bsp: %d displacement(s) but no displacement vertices\n",
                 nInfos );
        return true;
    }

    ddispinfo_t *pInfos = g_Arena.AllocArray< ddispinfo_t >( nInfos );
    CDispVert *pVerts = g_Arena.AllocArray< CDispVert >( nVerts );
    if ( !pInfos || !pVerts )
        return false;

    memcpy( pInfos, infoBuf.Base(), (size_t)nInfos * sizeof( ddispinfo_t ) );
    memcpy( pVerts, vertBuf.Base(), (size_t)nVerts * sizeof( CDispVert ) );

    g_pDispInfo = pInfos;
    g_nDispInfos = nInfos;
    g_pDispVerts = pVerts;
    g_nDispVerts = nVerts;

    // Cross-check the vertex count against what the powers say they need. A
    // power is 2, 3 or 4, giving a (2^power + 1) square grid, so the totals are
    // strongly constrained - a mismatch means the swap or the element size is
    // wrong, and that is much easier to see here than as bent terrain.
    int nExpected = 0;
    for ( int i = 0; i < nInfos; ++i )
    {
        const int nPower = pInfos[i].power;
        if ( nPower < 2 || nPower > 4 )
        {
            Warning( "HL2U: bsp: displacement %d has implausible power %d - "
                     "the lump is probably mis-swapped\n", i, nPower );
            return true;
        }
        const int nSide = ( 1 << nPower ) + 1;
        nExpected += nSide * nSide;
    }

    Msg( "HL2U: bsp: %d displacement(s), %d vert(s) (%d expected from powers)\n",
         nInfos, nVerts, nExpected );

    if ( nExpected != nVerts )
    {
        Warning( "HL2U: bsp: displacement vertex count disagrees with the "
                 "powers - tessellation would read the wrong rows\n" );
    }

    return true;
}

//-----------------------------------------------------------------------------
bool LoadLeafs( CLumpReader &lump )
{
    CUtlVector< unsigned char > buf;
    const int nCount = lump.Read( LUMP_LEAFS, buf );
    if ( nCount <= 0 )
    {
        Warning( "HL2U: bsp: map has no leafs\n" );
        return false;
    }

    const int nVersion = lump.LumpVersion( LUMP_LEAFS );
    if ( nVersion != 0 && nVersion != 1 )
    {
        Warning( "HL2U: bsp: unknown LUMP_LEAFS version %d\n", nVersion );
        return false;
    }

    mleaf_t *out = g_Arena.AllocArray< mleaf_t >( nCount );
    if ( !out )
        return false;

    //-------------------------------------------------------------------------
    // The ambient cube(s). Mirrors Mod_LoadLeafs_Version_1 (modelloader.cpp:
    // 2244): a v1 leaf lump keeps its ambient data in a separate lump PAIR -
    // LUMP_LEAF_AMBIENT_INDEX, one dleafambientindex_t per leaf, and
    // LUMP_LEAF_AMBIENT_LIGHTING, the dleafambientlighting_t samples it
    // indexes into. A leaf can own several samples spread through its volume,
    // or none at all if vrad decided it was solid - see SampleAmbientCube
    // (bsp_render.cpp), which is what follows a zero-count leaf's
    // firstAmbientSample to the neighbour vrad picked for it and does the
    // weighted average over however many samples a leaf really has.
    //
    // Where that pair is not there - no index lump, or the lighting lump's
    // own version tag is not LUMP_LEAF_AMBIENT_LIGHTING_VERSION - Valve
    // reinterprets LUMP_LEAF_AMBIENT_LIGHTING as one CompressedLightCube per
    // leaf, no positions, from an older compiler. This port has never needed
    // that: every v1 map docs/WORLD.md has seen either carries the real index
    // lump or, before this change, was read as one dleafambientlighting_t per
    // leaf (see the second branch below), and nothing here targets pre-v1
    // compiler output. So the fallback below is that existing behaviour, not
    // Valve's older-format conversion - a deliberate, minimal divergence,
    // not an attempt at full 1:1 for a format this codebase has no content
    // for.
    //-------------------------------------------------------------------------
    mleafambientindex_t    *pTable   = NULL;
    mleafambientlighting_t *pSamples = NULL;
    bool bMultiSample = false;

    CUtlVector< unsigned char > indexBuf;
    CUtlVector< unsigned char > ambientBuf;
    const dleafambientlighting_t *pInCubes = NULL;

    if ( nVersion == 1 )
    {
        const int nIndexCount = lump.Read( LUMP_LEAF_AMBIENT_INDEX, indexBuf );
        const int nRawSamples = lump.Read( LUMP_LEAF_AMBIENT_LIGHTING, ambientBuf );
        const int nLightingVersion = lump.LumpVersion( LUMP_LEAF_AMBIENT_LIGHTING );

        if ( nIndexCount == nCount && nIndexCount > 0 && nRawSamples > 0 &&
             nLightingVersion == LUMP_LEAF_AMBIENT_LIGHTING_VERSION )
        {
            const mleafambientindex_t *pDiskIndex =
                (const mleafambientindex_t *)indexBuf.Base();

            // Every sample a leaf's index claims has to actually lie inside
            // the lighting lump, and every zero-count leaf's redirect has to
            // name a real leaf, or a short/corrupt lump reads off the end of
            // the array later in SampleAmbientCube. Valve's own loader trusts
            // its compiler here (it Q_memcpy's straight in); this one does
            // not, the same as the marksurface range check above.
            bool bRangeOK = true;
            for ( int i = 0; i < nCount && bRangeOK; ++i )
            {
                const mleafambientindex_t &e = pDiskIndex[i];
                if ( e.ambientSampleCount > 0 )
                {
                    if ( (int)e.firstAmbientSample + (int)e.ambientSampleCount > nRawSamples )
                        bRangeOK = false;
                }
                else if ( (int)e.firstAmbientSample >= nCount )
                {
                    bRangeOK = false;
                }
            }

            if ( bRangeOK )
            {
                pTable = g_Arena.AllocArray< mleafambientindex_t >( nCount );
                pSamples = g_Arena.AllocArray< mleafambientlighting_t >( nRawSamples );
                if ( pTable && pSamples )
                {
                    // Same layout on both sides - mleafambientindex_t and
                    // mleafambientlighting_t are typedefs of the disk structs
                    // (gl_model_private.h) - and lump.Read() already swapped
                    // both into native order, so this is the same straight
                    // copy Mod_LoadLeafs_Version_1 does.
                    memcpy( pTable, pDiskIndex, nCount * sizeof( mleafambientindex_t ) );
                    memcpy( pSamples, ambientBuf.Base(),
                            (size_t)nRawSamples * sizeof( mleafambientlighting_t ) );
                    bMultiSample = true;

                    Msg( "HL2U: bsp: leaf ambient - %d leaf(s), %d sample(s) "
                         "(multi-sample)\n", nCount, nRawSamples );
                }
                else
                {
                    pTable = NULL;
                    pSamples = NULL;
                }
            }
            else
            {
                Warning( "HL2U: bsp: leaf ambient index out of range - "
                         "falling back to one sample per leaf\n" );
            }
        }

        if ( !bMultiSample && nRawSamples == nCount )
        {
            // The collapsed fallback this loader used before: a lighting
            // lump with exactly one dleafambientlighting_t per leaf and no
            // usable index lump. As dleafambientlighting_t, NOT as
            // CompressedLightCube. The lump's element is the cube plus the
            // sample's x/y/z position inside its leaf and a pad byte - 28
            // bytes, not 24 - and reading it at the cube's stride walks four
            // bytes further out of step with every entry.
            pInCubes = (const dleafambientlighting_t *)ambientBuf.Base();
        }
    }

    if ( !bMultiSample )
    {
        pTable = g_Arena.AllocArray< mleafambientindex_t >( nCount );
        pSamples = g_Arena.AllocArray< mleafambientlighting_t >( nCount );
    }

    if ( !pTable || !pSamples )
        return false;

    ColorRGBExp32 grayColor;
    Vector gray( 0.5f, 0.5f, 0.5f );
    VectorToColorRGBExp32( gray, grayColor );

    for ( int i = 0; i < nCount; ++i )
    {
        // Read the two leaf layouts through their own struct; everything after
        // this point is common.
        int   contents, cluster, area, flags;
        int   firstleafface, numleaffaces, leafWaterDataID;
        short mins[3], maxs[3];
        const CompressedLightCube *pCube = NULL;

        if ( nVersion == 0 )
        {
            const dleaf_version_0_t *in = ( (const dleaf_version_0_t *)buf.Base() ) + i;
            contents = in->contents;   cluster = in->cluster;
            area = in->area;           flags = in->flags;
            firstleafface = in->firstleafface;
            numleaffaces = in->numleaffaces;
            leafWaterDataID = in->leafWaterDataID;
            for ( int j = 0; j < 3; ++j ) { mins[j] = in->mins[j]; maxs[j] = in->maxs[j]; }
            pCube = &in->m_AmbientLighting;
        }
        else
        {
            const dleaf_t *in = ( (const dleaf_t *)buf.Base() ) + i;
            contents = in->contents;   cluster = in->cluster;
            area = in->area;           flags = in->flags;
            firstleafface = in->firstleafface;
            numleaffaces = in->numleaffaces;
            leafWaterDataID = in->leafWaterDataID;
            for ( int j = 0; j < 3; ++j ) { mins[j] = in->mins[j]; maxs[j] = in->maxs[j]; }
            pCube = pInCubes ? &pInCubes[i].cube : NULL;
        }

        Vector vMins( mins[0], mins[1], mins[2] );
        Vector vMaxs( maxs[0], maxs[1], maxs[2] );
        VectorAdd( vMins, vMaxs, out[i].m_vecCenter );
        out[i].m_vecCenter *= 0.5f;
        VectorSubtract( vMaxs, out[i].m_vecCenter, out[i].m_vecHalfDiagonal );

        out[i].contents = contents;
        out[i].cluster = (short)cluster;
        out[i].area = (short)area;
        out[i].flags = (short)flags;
        out[i].firstmarksurface = (unsigned short)firstleafface;
        out[i].nummarksurfaces = (unsigned short)numleaffaces;
        out[i].parent = NULL;
        out[i].dispCount = 0;
        out[i].dispListStart = 0;
        out[i].leafWaterDataID = (short)leafWaterDataID;

        // In the multi-sample case pTable/pSamples were already filled
        // wholesale, straight from the index and lighting lumps, above.
        if ( !bMultiSample )
        {
            pTable[i].ambientSampleCount = 1;
            pTable[i].firstAmbientSample = i;
            pSamples[i].x = pSamples[i].y = pSamples[i].z = 128;
            pSamples[i].pad = 0;
            if ( pCube )
            {
                memcpy( &pSamples[i].cube, pCube, sizeof( pSamples[i].cube ) );
            }
            else
            {
                for ( int j = 0; j < 6; ++j )
                    pSamples[i].cube.m_Color[j] = grayColor;
            }
        }
    }

    g_World.leafs = out;
    g_World.numleafs = nCount;
    g_World.m_pLeafAmbient = pTable;
    g_World.m_pAmbientSamples = pSamples;
    return true;
}

//-----------------------------------------------------------------------------
// Mirrors Mod_LoadMarksurfaces (modelloader.cpp:2560).
//
// Two passes on purpose. The first reads the disk list; the second writes a
// compacted per-leaf list with displacement and nodraw surfaces stripped out,
// rewriting each leaf's first/count to point into it. Doing it in one pass
// would leave the leaves pointing at the uncompacted array.
//
// nummarknodesurfaces counts the SURFDRAW_NODE surfaces at the *front* of each
// leaf's run; upstream asserts they are contiguous. They are, because vbsp
// emits them that way, and the traversal relies on it.
//-----------------------------------------------------------------------------
bool LoadMarksurfaces( CLumpReader &lump )
{
    CUtlVector< unsigned char > buf;
    const int nCount = lump.Read( LUMP_LEAFFACES, buf );
    if ( nCount < 0 )
        return false;

    const unsigned short *in = (const unsigned short *)buf.Base();

    CUtlVector< SurfaceHandle_t > diskData;
    diskData.SetCount( nCount );

    int nRealCount = 0;
    for ( int i = 0; i < nCount; ++i )
    {
        const int j = in[i];
        if ( j >= g_World.numsurfaces )
        {
            Warning( "HL2U: bsp: marksurface %d references surface %d of %d\n",
                     i, j, g_World.numsurfaces );
            return false;
        }
        SurfaceHandle_t surfID = SurfaceHandleFromIndex( j, &g_World );
        diskData[i] = surfID;
        if ( !SurfaceHasDispInfo( surfID ) &&
             !( MSurf_Flags( surfID ) & SURFDRAW_NODRAW ) )
        {
            ++nRealCount;
        }
    }

    SurfaceHandle_t *pList = g_Arena.AllocArray< SurfaceHandle_t >( nRealCount );
    if ( nRealCount > 0 && !pList )
        return false;

    int nOutCount = 0;
    for ( int i = 0; i < g_World.numleafs; ++i )
    {
        mleaf_t *pLeaf = &g_World.leafs[i];
        const int nFirstMark = nOutCount;
        int nNumMark = 0;
        int nNumMarkNode = 0;
        bool bFoundDetail = false;

        for ( int j = 0; j < pLeaf->nummarksurfaces; ++j )
        {
            const int nDiskIndex = pLeaf->firstmarksurface + j;
            if ( nDiskIndex < 0 || nDiskIndex >= nCount )
                continue;

            SurfaceHandle_t surfID = diskData[nDiskIndex];
            if ( SurfaceHasDispInfo( surfID ) ||
                 ( MSurf_Flags( surfID ) & SURFDRAW_NODRAW ) )
                continue;

            pList[nOutCount++] = surfID;
            ++nNumMark;

            if ( MSurf_Flags( surfID ) & SURFDRAW_NODE )
            {
                if ( bFoundDetail )
                {
                    // Upstream asserts this cannot happen. Reported rather
                    // than asserted: it would mean vbsp emitted a leaf whose
                    // node surfaces are not contiguous, and the traversal
                    // would silently skip the stragglers.
                    static bool bWarned = false;
                    if ( !bWarned )
                    {
                        Warning( "HL2U: bsp: leaf %d has non-contiguous node "
                                 "surfaces\n", i );
                        bWarned = true;
                    }
                }
                ++nNumMarkNode;
            }
            else
            {
                bFoundDetail = true;
            }
        }

        pLeaf->firstmarksurface = (unsigned short)nFirstMark;
        pLeaf->nummarksurfaces = (unsigned short)nNumMark;
        pLeaf->nummarknodesurfaces = (short)nNumMarkNode;
    }

    g_World.marksurfaces = pList;
    g_World.nummarksurfaces = nRealCount;
    return true;
}

//-----------------------------------------------------------------------------
// Mirrors Mod_LoadNodes (modelloader.cpp:2100).
//
// Must run after leafs: a negative child index is -(leaf+1), so the leaf array
// has to exist to point at.
//-----------------------------------------------------------------------------
bool LoadNodes( CLumpReader &lump )
{
    CUtlVector< unsigned char > buf;
    const int nCount = lump.Read( LUMP_NODES, buf );
    if ( nCount <= 0 )
    {
        Warning( "HL2U: bsp: map has no nodes\n" );
        return false;
    }

    const dnode_t *in = (const dnode_t *)buf.Base();
    mnode_t *out = g_Arena.AllocArray< mnode_t >( nCount );
    if ( !out )
        return false;

    g_World.nodes = out;
    g_World.numnodes = nCount;

    for ( int i = 0; i < nCount; ++i )
    {
        Vector vMins( in[i].mins[0], in[i].mins[1], in[i].mins[2] );
        Vector vMaxs( in[i].maxs[0], in[i].maxs[1], in[i].maxs[2] );
        VectorAdd( vMins, vMaxs, out[i].m_vecCenter );
        out[i].m_vecCenter *= 0.5f;
        VectorSubtract( vMaxs, out[i].m_vecCenter, out[i].m_vecHalfDiagonal );

        if ( in[i].planenum < 0 || in[i].planenum >= g_World.numplanes )
        {
            Warning( "HL2U: bsp: node %d has bad plane %d\n", i, in[i].planenum );
            return false;
        }
        out[i].plane = g_World.planes + in[i].planenum;

        out[i].firstsurface = in[i].firstface;
        out[i].numsurfaces = in[i].numfaces;
        out[i].area = in[i].area;
        out[i].contents = -1;   // differentiates a node from a leaf

        for ( int j = 0; j < 2; ++j )
        {
            const int p = in[i].children[j];
            if ( p >= 0 )
            {
                if ( p >= nCount )
                {
                    Warning( "HL2U: bsp: node %d child %d is node %d of %d\n",
                             i, j, p, nCount );
                    return false;
                }
                out[i].children[j] = g_World.nodes + p;
            }
            else
            {
                const int nLeaf = -1 - p;
                if ( nLeaf < 0 || nLeaf >= g_World.numleafs )
                {
                    Warning( "HL2U: bsp: node %d child %d is leaf %d of %d\n",
                             i, j, nLeaf, g_World.numleafs );
                    return false;
                }
                out[i].children[j] = (mnode_t *)( g_World.leafs + nLeaf );
            }
        }
    }

    SetParent( g_World.nodes, NULL );

    // Small-area parents: no culling below them.
    for ( int i = 0; i < nCount; ++i )
    {
        mnode_t *pNode = &g_World.nodes[i];
        if ( pNode->contents != -1 )
            continue;

        if ( ( pNode->m_vecHalfDiagonal.x <= 50 ) &&
             ( pNode->m_vecHalfDiagonal.y <= 50 ) &&
             ( pNode->m_vecHalfDiagonal.z <= 50 ) )
        {
            MarkSmallNode( pNode->children[0] );
            MarkSmallNode( pNode->children[1] );
        }
        else
        {
            CheckSmallVolumeDifferences( pNode->children[0], pNode->m_vecHalfDiagonal );
            CheckSmallVolumeDifferences( pNode->children[1], pNode->m_vecHalfDiagonal );
        }
    }

    return true;
}

//-----------------------------------------------------------------------------
// The visibility lump, kept compressed.
//
// Not part of worldbrushdata_t: upstream this lives on the *collision* BSP
// (CCollisionBSPData::map_vis) because both client and server need it, and the
// render path reaches it through CM_Vis. Nothing here has a collision BSP, so
// it is kept module-side and handed out through DecompressVis.
//
// Stored compressed and expanded per query, exactly as the engine does. The
// expanded form is one bit per cluster; a big map has thousands, so decompressing
// all of them up front would cost megabytes to save a few microseconds on a
// query that happens once a frame.
//-----------------------------------------------------------------------------
bool LoadVisibility( CLumpReader &lump )
{
    CUtlVector< unsigned char > buf;
    if ( lump.Read( LUMP_VISIBILITY, buf ) < 0 )
        return false;

    const int nBytes = buf.Count();
    if ( nBytes < (int)sizeof( int ) )
    {
        g_pVis = NULL;
        g_nVisBytes = 0;
        g_nClusters = 0;
        return true;
    }

    g_pVis = (unsigned char *)g_Arena.Alloc( nBytes );
    if ( !g_pVis )
        return false;
    memcpy( g_pVis, buf.Base(), nBytes );
    g_nVisBytes = nBytes;

    // The header was swapped by SwapBspLump; numclusters is the first int.
    g_nClusters = *(const int *)g_pVis;

    // A cluster count that does not fit the lump means the header swap or the
    // bespoke visibility swap is wrong, and every later query would index off
    // the end of the allocation.
    const int nHeaderBytes = (int)( ( g_nClusters * 2 + 1 ) * sizeof( int ) );
    if ( g_nClusters < 0 || nHeaderBytes > nBytes )
    {
        Warning( "HL2U: bsp: visibility claims %d clusters, which needs %d of "
                 "%d bytes - ignoring vis\n", g_nClusters, nHeaderBytes, nBytes );
        g_pVis = NULL;
        g_nVisBytes = 0;
        g_nClusters = 0;
    }

    return true;
}

//-----------------------------------------------------------------------------
// Static props, from the 'sprp' game lump.
//
// Geometry only: a model name, a placement, and which leaves it touches. The
// models themselves are MDL/VVD/VTX and are loaded separately - this is the
// list of what to load and where to put it.
//
// The one structural trap: dgamelump_t::fileofs is absolute within the BSP
// file, not relative to LUMP_GAME_LUMP. In practice every sub-lump lies inside
// the game lump anyway, so the data is indexed by (fileofs - gameLumpOfs) -
// but reading it as relative would land in the wrong place on any map where
// that stops being true.
//-----------------------------------------------------------------------------
bool LoadStaticProps( CLumpReader &lump )
{
    CUtlVector< unsigned char > buf;
    // Read raw: SwapBspLump reports LUMP_GAME_LUMP as unsupported by design,
    // because its contents are per-sub-lump and versioned.
    if ( lump.ReadRaw( LUMP_GAME_LUMP, buf ) < 0 )
        return false;

    const int nBytes = buf.Count();
    if ( nBytes <= 0 )
        return true;

    const int nGameLumpOfs = lump.LumpOffset( LUMP_GAME_LUMP );

    const int nEntries = world::SwapGameLumpDirectory( buf.Base(), nBytes );
    if ( nEntries < 0 )
        return true;    // not fatal; the map just has no usable game lumps

    const dgamelumpheader_t *pHeader = (const dgamelumpheader_t *)buf.Base();
    const dgamelump_t *pLumps = (const dgamelump_t *)( pHeader + 1 );

    for ( int i = 0; i < nEntries; ++i )
    {
        if ( pLumps[i].id != GAMELUMP_STATIC_PROPS )
            continue;

        const int nRel = pLumps[i].fileofs - nGameLumpOfs;
        const int nLen = pLumps[i].filelen;
        if ( nRel < 0 || nLen <= 0 || nRel + nLen > nBytes )
        {
            Warning( "HL2U: bsp: sprp at %d+%d lies outside the game lump "
                     "(%d bytes)\n", nRel, nLen, nBytes );
            return true;
        }

        unsigned char *pProps = (unsigned char *)buf.Base() + nRel;
        if ( !world::SwapStaticPropLump( pProps, nLen, pLumps[i].version ) )
            return true;

        // Model dictionary.
        const int nDict = *(const int *)pProps;
        const StaticPropDictLump_t *pDict =
            (const StaticPropDictLump_t *)( pProps + sizeof( int ) );

        g_PropModels.SetCount( nDict );
        for ( int d = 0; d < nDict; ++d )
        {
            // The name is a fixed 128-byte field and is not guaranteed to be
            // terminated when it fills the field.
            char szName[STATIC_PROP_NAME_LENGTH + 1];
            memcpy( szName, pDict[d].m_Name, STATIC_PROP_NAME_LENGTH );
            szName[STATIC_PROP_NAME_LENGTH] = '\0';
            g_PropModels[d].Set( szName );
        }

        // Leaf list, then the instances.
        const unsigned char *q =
            pProps + sizeof( int ) + nDict * sizeof( StaticPropDictLump_t );
        const int nLeaf = *(const int *)q;
        q += sizeof( int ) + nLeaf * sizeof( StaticPropLeafLump_t );

        const int nProps = *(const int *)q;
        q += sizeof( int );

        const int nStride = ( pLumps[i].version == 4 )
                                ? (int)sizeof( StaticPropLumpV4_t )
                                : (int)sizeof( StaticPropLumpV5_t );

        g_Props.SetCount( nProps );
        for ( int n = 0; n < nProps; ++n )
        {
            // V5 only appends a field, so the V4 prefix reads identically out
            // of either - which is why one cast covers both.
            const StaticPropLumpV4_t *in =
                (const StaticPropLumpV4_t *)( q + n * nStride );

            world::StaticProp_t &out = g_Props[n];
            out.m_vOrigin = in->m_Origin;
            out.m_angAngles = in->m_Angles;
            out.m_nModelIndex = in->m_PropType;
            out.m_nFirstLeaf = in->m_FirstLeaf;
            out.m_nLeafCount = in->m_LeafCount;
            out.m_nSkin = in->m_Skin;
            out.m_nFlags = in->m_Flags;
            out.m_flFadeMinDist = in->m_FadeMinDist;
            out.m_flFadeMaxDist = in->m_FadeMaxDist;
            out.m_vLightingOrigin = in->m_LightingOrigin;
        }

        Msg( "HL2U: world: static props v%d - %d model(s), %d instance(s)\n",
             pLumps[i].version, nDict, nProps );
        return true;
    }

    return true;
}

//-----------------------------------------------------------------------------
// The entity lump, kept as text.
//
// Not a Mod_Load* - the engine hands this to the server, which spawns from it.
// Nothing here spawns anything; it is loaded so the camera can start at the
// map's own player start rather than at the middle of the world bounding box,
// which on a real map is usually inside solid geometry.
//-----------------------------------------------------------------------------
bool LoadEntities( CLumpReader &lump )
{
    CUtlVector< unsigned char > buf;
    if ( lump.Read( LUMP_ENTITIES, buf ) < 0 )
        return false;

    const int nBytes = buf.Count();
    if ( nBytes <= 0 )
        return true;

    g_pEntityText = (char *)g_Arena.Alloc( nBytes + 1 );
    if ( !g_pEntityText )
        return false;
    memcpy( g_pEntityText, buf.Base(), nBytes );
    g_pEntityText[nBytes] = '\0';
    return true;
}

//-----------------------------------------------------------------------------
// ComputeLightRadius, transcribed from engine/gl_drawlights.cpp:43 (LDR: the
// port has no HDR, so minLightValue is LIGHT_MIN_LIGHT_VALUE unhalved).
// Used by the Mod_LoadWorldlights fixup below.
//-----------------------------------------------------------------------------
#define LIGHT_MIN_LIGHT_VALUE 0.03f

float ComputeLightRadius( const dworldlight_t &light )
{
    float flLightRadius = light.radius;
    if ( flLightRadius == 0.0f )
    {
        const float minLightValue = LIGHT_MIN_LIGHT_VALUE;

        // Compute the light range based on attenuation factors
        const float flIntensity = sqrtf( DotProduct( light.intensity, light.intensity ) );
        if ( light.quadratic_attn == 0.0f )
        {
            if ( light.linear_attn == 0.0f )
            {
                // Infinite, but we're not going to draw it as such
                flLightRadius = 2000;
            }
            else
            {
                flLightRadius = ( flIntensity / minLightValue - light.constant_attn ) /
                                light.linear_attn;
            }
        }
        else
        {
            const float a = light.quadratic_attn;
            const float b = light.linear_attn;
            const float c = light.constant_attn - flIntensity / minLightValue;
            const float discrim = b * b - 4 * a * c;
            if ( discrim < 0.0f )
            {
                // Infinite, but we're not going to draw it as such
                flLightRadius = 2000;
            }
            else
            {
                flLightRadius = ( -b + sqrtf( discrim ) ) / ( 2.0f * a );
                if ( flLightRadius < 0 )
                    flLightRadius = 0;
            }
        }
    }

    return flLightRadius;
}

//-----------------------------------------------------------------------------
// Mirrors Mod_LoadSubmodels (modelloader.cpp:1298).
//
// The list itself used to be thrown away, with a note saying brush models need
// it and the world does not. That was true only for as long as nothing drew
// brush models - and nothing did, which is why every door, lift and func_brush
// in every map was invisible. Index 0 is the world; 1..n are the entities.
//-----------------------------------------------------------------------------
bool LoadWorldLights( CLumpReader &lump )
{
    g_WorldLights.RemoveAll();

    CUtlVector< unsigned char > buf;
    const int nCount = lump.Read( LUMP_WORLDLIGHTS, buf );

    // A map with no lights is legal - a fullbright test map has none - so this
    // is not a failure, only an absence.
    if ( nCount <= 0 )
    {
        Msg( "HL2U: bsp:   worldlights 0\n" );
        return true;
    }

    // Version 0 is a different struct, not a different meaning: it predates
    // shadow_cast_offset and is 88 bytes where version 1 is 100. Reading one
    // at the other's stride puts every field after `normal` twelve bytes out
    // of step, which shows up as light types that are not in the enum - and
    // this map is version 0, as most HL2 maps are. bsp_swap already dispatches
    // on the version for the byteswap; this is the same dispatch for the read.
    const int nVersion = lump.LumpVersion( LUMP_WORLDLIGHTS );

    g_WorldLights.EnsureCapacity( nCount );

    for ( int i = 0; i < nCount; ++i )
    {
        dworldlight_t out;
        memset( &out, 0, sizeof( out ) );

        if ( nVersion == 0 )
        {
            const dworldlight_version0_t &in =
                ( (const dworldlight_version0_t *)buf.Base() )[i];

            out.origin          = in.origin;
            out.intensity       = in.intensity;
            out.normal          = in.normal;
            out.shadow_cast_offset.Init( 0.0f, 0.0f, 0.0f );
            out.cluster         = in.cluster;
            out.type            = in.type;
            out.style           = in.style;
            out.stopdot         = in.stopdot;
            out.stopdot2        = in.stopdot2;
            out.exponent        = in.exponent;
            out.radius          = in.radius;
            out.constant_attn   = in.constant_attn;
            out.linear_attn     = in.linear_attn;
            out.quadratic_attn  = in.quadratic_attn;
            out.flags           = in.flags;
            out.texinfo         = in.texinfo;
            out.owner           = in.owner;
        }
        else
        {
            out = ( (const dworldlight_t *)buf.Base() )[i];
        }

        g_WorldLights.AddToTail( out );
    }

    //-------------------------------------------------------------------------
    // Transcribed from the end of Mod_LoadWorldlights (engine/modelloader.cpp
    // :1209, "Fixup for backward compatability"), which the port's loader had
    // skipped. It is not cosmetic. Every light on d1_trainstation_01 is stored
    // with radius 0, and Valve's model-light selection
    // (LightIntensityAndDirectionInBox, engine/lightcache.cpp:1076) rejects a
    // point light whose radius does not reach the model, a spot or surface
    // light by a sphere test against the same radius - so with radius 0 almost
    // nothing would reach anything. The engine never sees a 0: this replaces
    // it at load with ComputeLightRadius.
    //-------------------------------------------------------------------------
    for ( int i = 0; i < g_WorldLights.Count(); ++i )
    {
        dworldlight_t &wl = g_WorldLights[i];
        if ( wl.type == emit_spotlight )
        {
            if ( ( wl.constant_attn == 0.0 ) &&
                 ( wl.linear_attn == 0.0 ) &&
                 ( wl.quadratic_attn == 0.0 ) )
            {
                wl.quadratic_attn = 1.0;
            }

            if ( wl.exponent == 0.0 )
                wl.exponent = 1.0;
        }
        else if ( wl.type == emit_point )
        {
            // To match earlier lighting, use quadratic...
            if ( ( wl.constant_attn == 0.0 ) &&
                 ( wl.linear_attn == 0.0 ) &&
                 ( wl.quadratic_attn == 0.0 ) )
            {
                wl.quadratic_attn = 1.0;
            }
        }

        // "I replaced the cuttoff_dot field (which took a value from 0 to 1)
        // with a max light radius. Radius of less than 1 will never happen,
        // so I can get away with this. When I set radius to 0, it'll run the
        // old code which computed a radius"
        if ( wl.radius < 1 )
            wl.radius = ComputeLightRadius( wl );
    }

    int nByType[8] = { 0 };
    int nBadType = 0;
    for ( int i = 0; i < g_WorldLights.Count(); ++i )
    {
        const int nType = (int)g_WorldLights[i].type;
        if ( nType >= 0 && nType < 8 )
            ++nByType[nType];
        else
            ++nBadType;
    }

    // A type outside the enum means the stride is wrong, which is silent
    // otherwise - the lights simply contribute nothing and every model stays
    // lit by its ambient cube alone.
    if ( nBadType > 0 )
    {
        Warning( "HL2U: bsp: %d of %d worldlight(s) have a type outside the "
                 "enum - the lump stride is wrong for version %d\n",
                 nBadType, nCount, nVersion );
    }

    Msg( "HL2U: bsp:   worldlights %d v%d (%d surface, %d point, %d spot, "
         "%d sky, %d sky-ambient)\n",
         nCount, nVersion, nByType[emit_surface], nByType[emit_point],
         nByType[emit_spotlight], nByType[emit_skylight],
         nByType[emit_skyambient] );
    return true;
}

bool LoadSubmodels( CLumpReader &lump )
{
    CUtlVector< unsigned char > buf;
    const int nCount = lump.Read( LUMP_MODELS, buf );
    if ( nCount <= 0 )
    {
        Warning( "HL2U: bsp: map has no models\n" );
        return false;
    }

    const dmodel_t *in = (const dmodel_t *)buf.Base();

    g_Submodels.RemoveAll();
    g_Submodels.EnsureCapacity( nCount );

    int nRejected = 0;
    for ( int i = 0; i < nCount; ++i )
    {
        world::Submodel_t m;
        m.m_vMins      = in[i].mins;
        m.m_vMaxs      = in[i].maxs;
        m.m_vOrigin    = in[i].origin;
        m.m_nFirstFace = in[i].firstface;
        m.m_nFaceCount = in[i].numfaces;

        // A submodel naming faces outside LUMP_FACES would walk off the end of
        // the surface array at draw time. Keep the entry so the "*N" indices of
        // everything after it still line up, but give it no faces.
        if ( m.m_nFirstFace < 0 || m.m_nFaceCount < 0 ||
             m.m_nFirstFace + m.m_nFaceCount > g_World.numsurfaces )
        {
            Warning( "HL2U: bsp: submodel %d names faces %d..%d of %d\n",
                     i, m.m_nFirstFace, m.m_nFirstFace + m.m_nFaceCount,
                     g_World.numsurfaces );
            m.m_nFirstFace = 0;
            m.m_nFaceCount = 0;
            ++nRejected;
        }

        g_Submodels.AddToTail( m );
    }

    g_World.numsubmodels = nCount;

    // Faces belonging to a brush entity rather than to the world. The world is
    // submodel 0, so this counts exactly what the tree walk cannot reach.
    int nBrushFaces = 0;
    for ( int i = 1; i < g_Submodels.Count(); ++i )
        nBrushFaces += g_Submodels[i].m_nFaceCount;

    Msg( "HL2U: bsp:   submodels %d (%d brush-entity face(s), %d rejected)\n",
         nCount, nBrushFaces, nRejected );
    return true;
}

} // anonymous namespace

//=============================================================================
namespace world
{

//-----------------------------------------------------------------------------
bool ResolveMaterials()
{
    if ( !g_bLoaded )
    {
        Warning( "HL2U: world: no map loaded, nothing to resolve\n" );
        return false;
    }
    if ( !materials )
    {
        Warning( "HL2U: world: no material system\n" );
        return false;
    }

    // A tally by resolved shader name. Small and linear on purpose: a map has
    // a handful of distinct shaders, and keeping insertion order makes the
    // output stable between runs so two logs can be diffed.
    struct ShaderTally_t
    {
        const char *m_pszName;
        int         m_nCount;
    };
    CUtlVector< ShaderTally_t > tally;

    int nResolved = 0;
    int nErrorMaterial = 0;
    int nErrorShader = 0;

    // One material per texdata, not per texinfo: many texinfos share a texdata
    // and FindMaterial would otherwise be called thousands of times for the
    // same name. Resolve once, then fan out.
    CUtlVector< IMaterial * > texdataMaterials;
    texdataMaterials.SetCount( g_World.numtexdata );

    for ( int i = 0; i < g_World.numtexdata; ++i )
    {
        const char *pszName = g_World.texdata[i].name;
        texdataMaterials[i] = NULL;

        if ( !pszName || !pszName[0] )
        {
            ++nErrorMaterial;
            continue;
        }

        // complain=false: a map with a few missing materials should produce
        // this function's summary, not several hundred lines of spew that push
        // it off the top of the log.
        IMaterial *pMaterial =
            materials->FindMaterial( pszName, TEXTURE_GROUP_WORLD, false );

        if ( IsErrorMaterial( pMaterial ) )
        {
            ++nErrorMaterial;
            if ( nErrorMaterial <= 8 )
                Warning( "HL2U: world:   no material for '%s'\n", pszName );
            continue;
        }

        // GL_LoadMaterial's increment. Without it Bind substitutes the error
        // material and nothing says why.
        pMaterial->IncrementReferenceCount();
        texdataMaterials[i] = pMaterial;
        ++nResolved;

        // THE trap this phase exists to catch, from RENDERER.md's note before
        // M4: a VMT naming a shader the port does not register still produces
        // a material, and that material answers IsErrorMaterial() with FALSE.
        // Only the shader was substituted, with shader_error, which sets no
        // render state at all - so depth and culling appear broken while the
        // actual fault is material resolution. Every brush face in HL2 is
        // LightmappedGeneric, so one missing registration turns the whole
        // world into untested state.
        //
        // Check GetShaderName(), not IsErrorMaterial().
        const char *pszShader = pMaterial->GetShaderName();
        if ( !pszShader )
            pszShader = "(none)";

        if ( Q_stristr( pszShader, "error" ) )
        {
            ++nErrorShader;
            if ( nErrorShader <= 8 )
            {
                Warning( "HL2U: world:   '%s' resolved but its shader did not "
                         "(-> %s)\n", pszName, pszShader );
            }
        }

        bool bFound = false;
        for ( int t = 0; t < tally.Count(); ++t )
        {
            if ( !Q_stricmp( tally[t].m_pszName, pszShader ) )
            {
                ++tally[t].m_nCount;
                bFound = true;
                break;
            }
        }
        if ( !bFound )
        {
            ShaderTally_t entry;
            entry.m_pszName = pszShader;
            entry.m_nCount = 1;
            tally.AddToTail( entry );
        }
    }

    // Fan out to the texinfos.
    int nTexinfoResolved = 0;
    for ( int i = 0; i < g_World.numtexinfo; ++i )
    {
        const int nTexdata = ( i < g_TexinfoTexdata.Count() ) ? g_TexinfoTexdata[i] : -1;
        if ( nTexdata >= 0 && nTexdata < texdataMaterials.Count() &&
             texdataMaterials[nTexdata] )
        {
            g_World.texinfo[i].material = texdataMaterials[nTexdata];
            ++nTexinfoResolved;
        }
        else
        {
            // Mod_LoadFaces tolerates NULL and substitutes the empty material;
            // leaving it NULL is a supported state and is more honest than
            // pointing at something that will draw.
            g_World.texinfo[i].material = NULL;
        }
    }

    Msg( "HL2U: world: materials %d/%d texdata resolved, %d/%d texinfo bound\n",
         nResolved, g_World.numtexdata, nTexinfoResolved, g_World.numtexinfo );

    for ( int t = 0; t < tally.Count(); ++t )
    {
        Msg( "HL2U: world:   shader %-28s %4d (%d%%)\n",
             tally[t].m_pszName, tally[t].m_nCount,
             nResolved ? ( tally[t].m_nCount * 100 / nResolved ) : 0 );
    }

    if ( nErrorMaterial )
    {
        Warning( "HL2U: world: %d texdata had no material at all (content "
                 "missing or not mounted)\n", nErrorMaterial );
    }
    if ( nErrorShader )
    {
        Warning( "HL2U: world: %d material(s) fell back to shader_error. Their "
                 "render state is NOT what the VMT asked for - expect depth and "
                 "culling to look broken. Register the shader they name.\n",
                 nErrorShader );
    }

    return true;
}

//-----------------------------------------------------------------------------
bool AllocateLightmaps()
{
    if ( !g_bLoaded || !materials )
    {
        Warning( "HL2U: world: no map or no material system\n" );
        return false;
    }

    // BEFORE the sort, not after.
    //
    // CMatLightmaps::BeginLightmapAllocation calls EnumerateMaterials
    // (cmatlightmaps.cpp:291), which is what assigns every material its
    // enumeration id - and the sort's second key is that id. Sorting first
    // means sorting on ids that have not been handed out yet.
    //
    // The consequence is not subtle once you know to look for it, but it is
    // entirely silent: AllocateLightmap increments m_numSortIDs every time the
    // material *changes* between consecutive calls, on the assumption that the
    // caller grouped them. Feed it an ungrouped run and it hands out a sort id
    // per surface instead of per material - 1134 instead of 229 on
    // background01 - while GetSortInfo, which walks the material dictionary
    // once, fills only the first 238 entries. Everything after that is an
    // uninitialised page id. The Assert that would have caught it is compiled
    // out in release.
    //
    // MaterialSystem_RegisterLightmapSurfaces has the calls in this order for
    // exactly this reason.
    materials->BeginLightmapAllocation();

    // Now sort. This is the algorithm, not tidiness: AllocateLightmap returns
    // sort ids in call order, and surfaces sharing a material must land in one
    // contiguous run of them or the world cannot be batched by material; the
    // area sort is what stops the packer fragmenting pages.
    CUtlVector< int > order;
    order.SetCount( g_World.numsurfaces );
    for ( int i = 0; i < g_World.numsurfaces; ++i )
    {
        SurfaceHandle_t surfID = SurfaceHandleFromIndex( i, &g_World );

        // Mirrors the SURF_NOLIGHT / SURFDRAW_NOLIGHT reconciliation at the
        // top of MaterialSystem_RegisterLightmapSurfaces.
        if ( ( MSurf_TexInfo( surfID, &g_World )->flags & SURF_NOLIGHT ) ||
             ( MSurf_Flags( surfID ) & SURFDRAW_NOLIGHT ) )
        {
            MSurf_Flags( surfID ) |= SURFDRAW_NOLIGHT;
        }
        else
        {
            MSurf_Flags( surfID ) &= ~SURFDRAW_NOLIGHT;
        }

        order[i] = i;
    }

    // qsort rather than CUtlRBTree: same order, and a comparator that returns
    // -1/0/1 is harder to get subtly wrong than a strict-weak "less" predicate
    // when it is being transcribed rather than written.
    qsort( order.Base(), order.Count(), sizeof( int ), LightmapOrderCompare );

    int nLightmapped = 0;
    int nWhite = 0;

    for ( int i = 0; i < order.Count(); ++i )
    {
        SurfaceHandle_t surfID = SurfaceHandleFromIndex( order[i], &g_World );
        mtexinfo_t *pTex = MSurf_TexInfo( surfID, &g_World );
        IMaterial *pMaterial = pTex->material;

        if ( MSurf_Flags( surfID ) & SURFDRAW_NOLIGHT )
        {
            // Mirrors RegisterUnlightmappedSurface.
            MSurf_MaterialSortID( surfID, &g_World ) =
                (short)materials->AllocateWhiteLightmap( pMaterial );
            MSurf_OffsetIntoLightmapPage( surfID, &g_World )[0] = 0;
            MSurf_OffsetIntoLightmapPage( surfID, &g_World )[1] = 0;
            ++nWhite;
            continue;
        }

        // Mirrors RegisterLightmappedSurface.
        int nSize[2];
        nSize[0] = MSurf_LightmapExtents( surfID, &g_World )[0] + 1;
        nSize[1] = MSurf_LightmapExtents( surfID, &g_World )[1] + 1;

        // Bumped surfaces allocate all four maps side by side so the shader
        // can walk them by adding a constant s offset. Note this asks the
        // MATERIAL what it needs, not the texinfo what the BSP has - see
        // docs/WORLD.md section 5.3 for why those differ and why this
        // direction is the safe one.
        const bool bNeedsBump =
            pMaterial &&
            pMaterial->GetPropertyFlag( MATERIAL_PROPERTY_NEEDS_BUMPED_LIGHTMAPS );

        int nAllocWidth = nSize[0];
        if ( bNeedsBump )
        {
            MSurf_Flags( surfID ) |= SURFDRAW_BUMPLIGHT;
            nAllocWidth = nSize[0] * ( NUM_BUMP_VECTS + 1 );
        }
        else
        {
            MSurf_Flags( surfID ) &= ~SURFDRAW_BUMPLIGHT;
        }

        int nOffset[2] = { 0, 0 };
        MSurf_MaterialSortID( surfID, &g_World ) = (short)materials->AllocateLightmap(
            nAllocWidth, nSize[1], nOffset, pMaterial );
        MSurf_OffsetIntoLightmapPage( surfID, &g_World )[0] = (short)nOffset[0];
        MSurf_OffsetIntoLightmapPage( surfID, &g_World )[1] = (short)nOffset[1];
        ++nLightmapped;
    }

    materials->EndLightmapAllocation();

    // The sort-id -> page mapping. Every later phase reads this; the engine
    // keeps it in the same global (matsys_interface.cpp:201).
    const int nSortIDs = materials->GetNumSortIDs();
    delete[] g_pSortInfo;
    const int nAlloc = ( nSortIDs > 0 ) ? nSortIDs : 1;
    g_pSortInfo = new MaterialSystem_SortInfo_t[ nAlloc ];

    // Zeroed before GetSortInfo runs, and it matters.
    //
    // CMatLightmaps::GetSortInfo fills one entry per *material* that is
    // lightmapped and referenced, then asserts that count equals
    // GetNumSortIDs(). The assert is compiled out in release, and when the two
    // disagree the tail of the array keeps whatever new[] left there - which
    // is then read as a lightmap page id. That produced a reported page count
    // of 404050505 on the first run of this, and worse, UploadLightmaps would
    // have handed the garbage straight to UpdateLightmap as a page index.
    //
    // Poisoned with a value distinct from the real sentinels rather than just
    // zeroed: zero is a valid page id, so an unfilled entry would be
    // indistinguishable from "page 0" and would quietly write one surface's
    // lightmap over another's. -100 is not any of
    // MATERIAL_SYSTEM_LIGHTMAP_PAGE_WHITE (-1), _WHITE_BUMP (-2) or
    // _USER_DEFINED (-3), so unfilled entries can be counted separately.
    static const int kPageUnfilled = -100;
    memset( g_pSortInfo, 0, nAlloc * sizeof( MaterialSystem_SortInfo_t ) );
    for ( int i = 0; i < nAlloc; ++i )
        g_pSortInfo[i].lightmapPageID = kPageUnfilled;

    materialSortInfoArray = g_pSortInfo;
    g_nSortIDs = nSortIDs;
    if ( nSortIDs > 0 )
        materials->GetSortInfo( g_pSortInfo );

    // Page census.
    //
    // The white sort ids map to negative sentinels rather than real pages
    // (MATERIAL_SYSTEM_LIGHTMAP_PAGE_WHITE is -1, _WHITE_BUMP is -2), so a max
    // over raw ids would be meaningless. Count what each sort id actually got.
    int nMaxPage = -1;
    int nRealPages = 0;
    int nWhitePages = 0;
    int nUnfilled = 0;
    for ( int i = 0; i < nSortIDs; ++i )
    {
        const int nPage = g_pSortInfo[i].lightmapPageID;
        if ( nPage >= 0 )
        {
            ++nRealPages;
            if ( nPage > nMaxPage )
                nMaxPage = nPage;
        }
        else if ( nPage == MATERIAL_SYSTEM_LIGHTMAP_PAGE_WHITE ||
                  nPage == MATERIAL_SYSTEM_LIGHTMAP_PAGE_WHITE_BUMP )
        {
            ++nWhitePages;
        }
        else
        {
            ++nUnfilled;
        }
    }

    int nPageW = 0, nPageH = 0;
    if ( nSortIDs > 0 )
        materials->GetLightmapPageSize( 0, &nPageW, &nPageH );

    Msg( "HL2U: world: lightmaps %d allocated, %d white, %d sort id(s) "
         "(%d paged, %d white, %d unfilled), %d page(s) of %dx%d\n",
         nLightmapped, nWhite, nSortIDs, nRealPages, nWhitePages, nUnfilled,
         nMaxPage + 1, nPageW, nPageH );

    if ( nUnfilled )
    {
        Warning( "HL2U: world: %d sort id(s) were not filled by GetSortInfo. "
                 "Surfaces using them will not have their lightmaps uploaded.\n",
                 nUnfilled );
    }

    return true;
}

//-----------------------------------------------------------------------------
bool UploadLightmaps( bool bFullbright )
{
    if ( !g_bLoaded || !materials || !g_pSortInfo )
    {
        Warning( "HL2U: world: lightmaps not allocated\n" );
        return false;
    }

    // One surface's worth of linear RGBA. Brush surfaces cap at
    // MAX_BRUSH_LIGHTMAP_DIM_INCLUDING_BORDER (35) per side, displacements at
    // MAX_DISP_LIGHTMAP_DIM_INCLUDING_BORDER (128) - MAX_LIGHTMAP_DIM_INCLUDING_
    // BORDER is the larger. This was the brush cap while displacements were
    // still Phase 7, and it outlived them: every displacement with a lightmap
    // wider than 35 luxels was skipped here and drew black (d1_trainstation_01's
    // ground between the tracks - "2 surface(s) skipped", docs/WORLD.md 9.14.7).
    static const int kMaxDim = MAX_LIGHTMAP_DIM_INCLUDING_BORDER;
    CUtlVector< float > image;
    image.SetCount( kMaxDim * kMaxDim * 4 );

    int nUploaded = 0;
    int nSkippedTooBig = 0;
    int nBadSortID = 0;
    int nBadPage = 0;

    materials->BeginUpdateLightmaps();

    for ( int i = 0; i < g_World.numsurfaces; ++i )
    {
        SurfaceHandle_t surfID = SurfaceHandleFromIndex( i, &g_World );

        // A white lightmap is written by the material system once, for the
        // whole page; UpdateLightmap must never be called for one.
        if ( MSurf_Flags( surfID ) & SURFDRAW_NOLIGHT )
            continue;

        const int nSortID = MSurf_MaterialSortID( surfID, &g_World );
        if ( nSortID < 0 || nSortID >= g_nSortIDs )
        {
            ++nBadSortID;
            continue;
        }

        // Negative is a white-lightmap sentinel or an entry GetSortInfo never
        // filled; the header is explicit that UpdateLightmap must never be
        // called for a white lightmap, and an unfilled entry is not a page
        // index at all.
        const int nPageID = g_pSortInfo[nSortID].lightmapPageID;
        if ( nPageID < 0 )
        {
            ++nBadPage;
            continue;
        }

        int nSize[2];
        nSize[0] = MSurf_LightmapExtents( surfID, &g_World )[0] + 1;
        nSize[1] = MSurf_LightmapExtents( surfID, &g_World )[1] + 1;

        if ( nSize[0] > kMaxDim || nSize[1] > kMaxDim )
        {
            ++nSkippedTooBig;
            continue;
        }

        const int nTexels = nSize[0] * nSize[1];
        float *pOut = image.Base();

        const ColorRGBExp32 *pSamples = MSurf_Samples( surfID, &g_World );

        if ( bFullbright || !pSamples )
        {
            for ( int t = 0; t < nTexels; ++t )
            {
                pOut[t * 4 + 0] = 1.0f;
                pOut[t * 4 + 1] = 1.0f;
                pOut[t * 4 + 2] = 1.0f;
                pOut[t * 4 + 3] = 1.0f;
            }
        }
        else
        {
            // Style 0 only. The remaining styles are animated lights, which
            // need the engine's lightstyle table ticking every frame; a static
            // map does not have one and does not need it.
            //
            // TexLightToLinear is the exact conversion AccumulateLightstyles
            // uses (gl_lightmap.cpp:544) - c * power2_n[exponent+128], where
            // power2_n is a statically initialised table, so nothing has to
            // have been called first. The scale is LightStyleValue(style 0),
            // which is 1.0 for an unanimated light.
            for ( int t = 0; t < nTexels; ++t )
            {
                const ColorRGBExp32 &c = pSamples[t];
                pOut[t * 4 + 0] = TexLightToLinear( c.r, c.exponent );
                pOut[t * 4 + 1] = TexLightToLinear( c.g, c.exponent );
                pOut[t * 4 + 2] = TexLightToLinear( c.b, c.exponent );
                pOut[t * 4 + 3] = 1.0f;
            }
        }

        int nOffset[2];
        nOffset[0] = MSurf_OffsetIntoLightmapPage( surfID, &g_World )[0];
        nOffset[1] = MSurf_OffsetIntoLightmapPage( surfID, &g_World )[1];

        // Bump maps are not written. The page layout is
        // [base][bump1][bump2][bump3] with the base first, so a surface that
        // was allocated four rects and given only the base reads correct flat
        // lighting from it - the graceful degradation RENDERER.md section 10.1
        // describes. Passing NULL is how UpdateLightmap is told that.
        materials->UpdateLightmap( nPageID, nSize, nOffset,
                                   image.Base(), NULL, NULL, NULL );
        ++nUploaded;
    }

    materials->EndUpdateLightmaps();

    Msg( "HL2U: world: lightmaps %d surface(s) uploaded%s\n",
         nUploaded, bFullbright ? " (FULLBRIGHT)" : "" );

    if ( nSkippedTooBig )
    {
        Warning( "HL2U: world: %d surface(s) skipped, lightmap larger than "
                 "%dx%d (displacement?)\n", nSkippedTooBig, kMaxDim, kMaxDim );
    }
    if ( nBadSortID || nBadPage )
    {
        Warning( "HL2U: world: %d surface(s) had an out-of-range sort id and "
                 "%d had no real lightmap page; those surfaces will render "
                 "unlit\n", nBadSortID, nBadPage );
    }

    return true;
}

//-----------------------------------------------------------------------------
void UnloadBsp()
{
    g_Arena.FreeAll();
    g_TexinfoTexdata.Purge();
    memset( &g_World, 0, sizeof( g_World ) );
    g_pTexdataNames = NULL;
    g_nTexdataNamesSize = 0;
    g_nLightDataBytes = 0;

    g_PropModels.Purge();
    g_Props.Purge();
    g_Submodels.Purge();
    g_WorldLights.Purge();

    g_pEntityText = NULL;
    g_pDispInfo = NULL;
    g_nDispInfos = 0;
    g_pDispVerts = NULL;
    g_nDispVerts = 0;
    g_pVis = NULL;
    g_nVisBytes = 0;
    g_nClusters = 0;

    delete[] g_pSortInfo;
    g_pSortInfo = NULL;
    g_nSortIDs = 0;
    materialSortInfoArray = NULL;

    g_szMapName[0] = '\0';
    g_bLoaded = false;
    host_state.worldbrush = NULL;
}

//-----------------------------------------------------------------------------
worldbrushdata_t *WorldBrush()
{
    return g_bLoaded ? &g_World : NULL;
}

//-----------------------------------------------------------------------------
const char *LoadedMapName()
{
    return g_szMapName;
}

//-----------------------------------------------------------------------------
int TexdataForTexinfo( int nTexinfo )
{
    if ( nTexinfo < 0 || nTexinfo >= g_TexinfoTexdata.Count() )
        return -1;
    return g_TexinfoTexdata[nTexinfo];
}

//-----------------------------------------------------------------------------
const char *TexdataName( int nTexdata )
{
    if ( !g_bLoaded || nTexdata < 0 || nTexdata >= g_World.numtexdata )
        return NULL;
    return g_World.texdata[nTexdata].name;
}

//-----------------------------------------------------------------------------
int DispInfoCount()
{
    return g_bLoaded ? g_nDispInfos : 0;
}

const ddispinfo_t *DispInfo( int nIndex )
{
    if ( !g_bLoaded || nIndex < 0 || nIndex >= g_nDispInfos )
        return NULL;
    return &g_pDispInfo[nIndex];
}

const CDispVert *DispVert( int nIndex )
{
    if ( !g_bLoaded || nIndex < 0 || nIndex >= g_nDispVerts )
        return NULL;
    return &g_pDispVerts[nIndex];
}

//-----------------------------------------------------------------------------
const char *EntityText()
{
    return g_bLoaded ? g_pEntityText : NULL;
}

//-----------------------------------------------------------------------------
int StaticPropModelCount()
{
    return g_bLoaded ? g_PropModels.Count() : 0;
}

const char *StaticPropModelName( int nIndex )
{
    if ( !g_bLoaded || nIndex < 0 || nIndex >= g_PropModels.Count() )
        return NULL;
    return g_PropModels[nIndex].Get();
}

int WorldLightCount()
{
    return g_bLoaded ? g_WorldLights.Count() : 0;
}

const dworldlight_t *WorldLight( int nIndex )
{
    if ( !g_bLoaded || nIndex < 0 || nIndex >= g_WorldLights.Count() )
        return NULL;
    return &g_WorldLights[nIndex];
}

int SubmodelCount()
{
    return g_bLoaded ? g_Submodels.Count() : 0;
}

const Submodel_t *Submodel( int nIndex )
{
    if ( !g_bLoaded || nIndex < 0 || nIndex >= g_Submodels.Count() )
        return NULL;
    return &g_Submodels[nIndex];
}

int StaticPropCount()
{
    return g_bLoaded ? g_Props.Count() : 0;
}

const StaticProp_t *StaticProp( int nIndex )
{
    if ( !g_bLoaded || nIndex < 0 || nIndex >= g_Props.Count() )
        return NULL;
    return &g_Props[nIndex];
}

//-----------------------------------------------------------------------------
int NumClusters()
{
    return g_bLoaded ? g_nClusters : 0;
}

//-----------------------------------------------------------------------------
// Mirrors CM_DecompressVis (cmodel.cpp:2324).
//
// The encoding is run-length on zero bytes only: a non-zero byte is literal, a
// zero byte is followed by a count of zeros to emit.
//
// Every failure path writes "all visible" rather than returning an error. A map
// with no vis, or a camera in an invalid cluster, has to draw everything - the
// alternative is drawing nothing, which looks like the renderer broke rather
// than like visibility was unavailable.
//-----------------------------------------------------------------------------
void DecompressVis( int nCluster, unsigned char *pOut, int nOutBytes )
{
    if ( nOutBytes <= 0 )
        return;

    const int nClusterBytes = ( g_nClusters + 7 ) >> 3;
    const int nWrite = ( nClusterBytes < nOutBytes ) ? nClusterBytes : nOutBytes;

    if ( !g_pVis || !g_nClusters || nCluster < 0 || nCluster >= g_nClusters )
    {
        memset( pOut, 0xFF, nOutBytes );
        return;
    }

    const int *pBitOfs = (const int *)( g_pVis + sizeof( int ) );
    const int nOffset = pBitOfs[nCluster * 2 + DVIS_PVS];
    if ( nOffset <= 0 || nOffset >= g_nVisBytes )
    {
        memset( pOut, 0xFF, nOutBytes );
        return;
    }

    const unsigned char *in = g_pVis + nOffset;
    const unsigned char *pEnd = g_pVis + g_nVisBytes;
    unsigned char *out_p = pOut;

    memset( pOut, 0, nOutBytes );

    while ( ( out_p - pOut ) < nWrite && in < pEnd )
    {
        if ( *in )
        {
            *out_p++ = *in++;
            continue;
        }

        if ( in + 1 >= pEnd )
            break;

        int c = in[1];
        in += 2;
        if ( ( out_p - pOut ) + c > nWrite )
            c = nWrite - (int)( out_p - pOut );
        while ( c-- > 0 )
            *out_p++ = 0;
    }
}

//-----------------------------------------------------------------------------
int WorldBytesAllocated()
{
    return g_Arena.BytesAllocated();
}

//-----------------------------------------------------------------------------
int LightDataBytes()
{
    return g_nLightDataBytes;
}

//-----------------------------------------------------------------------------
bool LoadBsp( IFileSystem *pFileSystem, const char *pszMapName )
{
    if ( !pFileSystem || !pszMapName || !pszMapName[0] )
        return false;

    UnloadBsp();

    char szPath[MAX_PATH];
    V_snprintf( szPath, sizeof( szPath ), "maps/%s.bsp", pszMapName );

    // The map's own pak, at the head, before anything looks a material up.
    // Mirrors sv_main.cpp:2581. See docs/WORLD.md section 2.2 for why this
    // silently did nothing before the header swap was fixed.
    pFileSystem->AddSearchPath( szPath, "GAME", PATH_ADD_TO_HEAD );

    CLumpReader lump;
    if ( !lump.Open( pFileSystem, szPath ) )
        return false;

    Msg( "HL2U: world: loading %s (version %d)\n", szPath,
         lump.Header().version );

    const int nLightDataBytes = lump.LumpSize( LUMP_LIGHTING );

    // The order is load-bearing. Each comment says what depends on what;
    // it follows CModelLoader::Map_LoadModel.
    const bool bOk =
        LoadVertices( lump ) &&          // -
        LoadSurfedges( lump ) &&         // needs edges, consumed inline
        LoadPlanes( lump ) &&            // -
        LoadTexdata( lump ) &&           // must precede texinfo (names)
        LoadTexinfo( lump ) &&           // must precede lighting and faces
        LoadLighting( lump ) &&          // must precede faces (sample pointers)
        LoadPrimitives( lump ) &&        // must precede faces (prim flags)
        LoadFaces( lump, nLightDataBytes ) &&  // must precede vertnormals
        LoadVertNormals( lump ) &&       // walks surfaces
        LoadDisplacements( lump ) &&     // needs nothing; built later
        LoadLeafs( lump ) &&             // must precede marksurfaces and nodes
        LoadMarksurfaces( lump ) &&      // rewrites leaf first/count
        LoadNodes( lump ) &&             // needs leafs to point at
        LoadSubmodels( lump ) &&
        LoadWorldLights( lump ) &&   // models are lit from these; nothing else uses them
        LoadVisibility( lump ) &&        // PVS; nothing depends on it
        LoadStaticProps( lump ) &&       // game lump; nothing depends on it
        LoadEntities( lump );            // text; nothing depends on it

    if ( !bOk )
    {
        Warning( "HL2U: world: load of %s FAILED\n", szPath );
        UnloadBsp();
        return false;
    }

    V_strncpy( g_szMapName, pszMapName, sizeof( g_szMapName ) );
    g_bLoaded = true;

    // Publish. Every MSurf_* accessor defaults to this.
    host_state.worldbrush = &g_World;

    Msg( "HL2U: world: %d verts, %d surfaces, %d leafs, %d nodes, "
         "%d texinfo, %d texdata, %d KiB\n",
         g_World.numvertexes, g_World.numsurfaces, g_World.numleafs,
         g_World.numnodes, g_World.numtexinfo, g_World.numtexdata,
         g_Arena.BytesAllocated() / 1024 );

    return true;
}

//-----------------------------------------------------------------------------
int ReadPhysCollideLump( IFileSystem *pFileSystem, const char *pszMapName,
                         CUtlVector< unsigned char > &buf )
{
    buf.RemoveAll();
    if ( !pFileSystem || !pszMapName || !pszMapName[0] )
        return -1;

    char szPath[MAX_PATH];
    V_snprintf( szPath, sizeof( szPath ), "maps/%s.bsp", pszMapName );

    CLumpReader lump;
    if ( !lump.Open( pFileSystem, szPath ) )
        return -1;

    // Read() swaps through SwapBspLump, which for this lump is
    // SwapPhysCollide; a malformed lump comes back as -1.
    if ( lump.Read( LUMP_PHYSCOLLIDE, buf ) < 0 )
        return -1;
    return buf.Count();
}

} // namespace world
