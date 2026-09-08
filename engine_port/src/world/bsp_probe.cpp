//=============================================================================
// bsp_probe.cpp - the Phase 0 diagnostic.
//
// Everything here exists to answer one question before anything is built on
// top of it: did the byteswap work? On this target a wrong answer is silent
// by default, so the probe is written so that wrong looks different from
// right rather than merely worse:
//
//   - Lump offsets are checked against the file size. A swap that did not
//     happen produces offsets in the hundreds of millions, which is
//     immediately distinguishable from a plausible one.
//   - Element counts are derived from lump length / element size and must
//     come out whole. A remainder means the struct layout here disagrees
//     with the file, which is a different fault from a byte order one.
//   - The world bounding box is read from LUMP_MODELS[0]. HL2 maps live in a
//     +/-16384 world, so a real one is a few thousand units across. This is
//     the strongest single check available, because it exercises the lump
//     swap path rather than only the header, and because "a few thousand" and
//     "1.4 billion" are not easy to confuse.
//
// See docs/WORLD.md section 2.5.
//=============================================================================

#include "bsp_probe.h"
#include "bsp_swap.h"
#include "bsp_load.h"

#include "gl_model_private.h"

#include "bspfile.h"
#include "filesystem.h"
#include "tier0/dbg.h"
#include "tier1/strtools.h"
#include "tier1/utlvector.h"

#include <stdlib.h>
#include <string.h>

namespace
{

//-----------------------------------------------------------------------------
// Read one lump into a caller-owned buffer and swap it.
//
// Returns the number of elements, or -1 if the lump could not be read or
// swapped. A lump this port does not swap yet reports 0 rather than failing:
// the probe should still be able to describe a map containing one.
//-----------------------------------------------------------------------------
int ReadAndSwapLump( IFileSystem *pFS, FileHandle_t hFile, const lump_t &lump,
                     int nLumpId, CUtlVector< unsigned char > &buf )
{
    if ( lump.filelen <= 0 )
        return 0;

    buf.SetCount( lump.filelen );

    pFS->Seek( hFile, lump.fileofs, FILESYSTEM_SEEK_HEAD );
    if ( pFS->Read( buf.Base(), lump.filelen, hFile ) != lump.filelen )
    {
        Warning( "HL2U: bsp: short read on %s\n", world::BspLumpName( nLumpId ) );
        return -1;
    }

    const world::SwapResult_t res =
        world::SwapBspLump( nLumpId, buf.Base(), lump.filelen, lump.version );

    if ( res == world::SWAP_MALFORMED )
        return -1;

    const int nElementSize = world::BspLumpElementSize( nLumpId, lump.version );
    return nElementSize ? ( lump.filelen / nElementSize ) : 0;
}

} // anonymous namespace

namespace world
{

//-----------------------------------------------------------------------------
bool BspProbe( IFileSystem *pFileSystem, const char *pszMapName )
{
    if ( !pFileSystem || !pszMapName || !pszMapName[0] )
        return false;

    char szPath[ MAX_PATH ];
    V_snprintf( szPath, sizeof( szPath ), "maps/%s.bsp", pszMapName );

    FileHandle_t hFile = pFileSystem->Open( szPath, "rb", "GAME" );
    if ( hFile == FILESYSTEM_INVALID_HANDLE )
    {
        Warning( "HL2U: bsp: could not open %s\n", szPath );
        return false;
    }

    const int nFileSize = pFileSystem->Size( hFile );

    dheader_t header;
    memset( &header, 0, sizeof( header ) );
    if ( pFileSystem->Read( &header, sizeof( header ), hFile ) != (int)sizeof( header ) )
    {
        Warning( "HL2U: bsp: %s is too short to hold a header\n", szPath );
        pFileSystem->Close( hFile );
        return false;
    }

    if ( !SwapBspHeader( &header ) )
    {
        pFileSystem->Close( hFile );
        return false;
    }

    Msg( "HL2U: bsp: %s\n", szPath );
    Msg( "HL2U: bsp:   version %d, revision %d, %d bytes on disk\n",
         header.version, header.mapRevision, nFileSize );

    // ---------------------------------------------------------------------
    // The lump table.
    // ---------------------------------------------------------------------
    Msg( "HL2U: bsp:   id  %-36s %10s %10s %3s %9s\n",
         "lump", "offset", "length", "ver", "count" );

    int nBadOffsets = 0;
    for ( int i = 0; i < HEADER_LUMPS; ++i )
    {
        const lump_t &lump = header.lumps[i];
        if ( lump.filelen == 0 )
            continue;

        // A lump that does not fit inside the file is the signature of a
        // header that was not swapped, and it is worth calling out by name
        // rather than leaving the reader to compare columns.
        const bool bFits = ( lump.fileofs >= 0 ) && ( lump.filelen > 0 ) &&
                           ( (int64)lump.fileofs + lump.filelen <= nFileSize );
        if ( !bFits )
            ++nBadOffsets;

        const int nElementSize = BspLumpElementSize( i, lump.version );
        char szCount[32];
        if ( nElementSize == 0 )
        {
            V_strncpy( szCount, "-", sizeof( szCount ) );
        }
        else if ( lump.filelen % nElementSize )
        {
            V_snprintf( szCount, sizeof( szCount ), "%d+%d?",
                        lump.filelen / nElementSize, lump.filelen % nElementSize );
        }
        else
        {
            V_snprintf( szCount, sizeof( szCount ), "%d", lump.filelen / nElementSize );
        }

        Msg( "HL2U: bsp:   %2d  %-36s %10d %10d %3d %9s%s\n",
             i, BspLumpName( i ), lump.fileofs, lump.filelen, lump.version,
             szCount, bFits ? "" : "   <- OUTSIDE FILE" );
    }

    if ( nBadOffsets )
    {
        Warning( "HL2U: bsp: %d lump(s) fall outside the file. The header did "
                 "not swap; nothing below this line is meaningful.\n", nBadOffsets );
        pFileSystem->Close( hFile );
        return false;
    }

    // ---------------------------------------------------------------------
    // The counts the loader will care about, named rather than looked up.
    // ---------------------------------------------------------------------
    struct { int m_nLump; const char *m_pszLabel; } kCounts[] =
    {
        { LUMP_VERTEXES,  "vertexes"  },
        { LUMP_EDGES,     "edges"     },
        { LUMP_SURFEDGES, "surfedges" },
        { LUMP_PLANES,    "planes"    },
        { LUMP_FACES,     "faces"     },
        { LUMP_TEXINFO,   "texinfo"   },
        { LUMP_TEXDATA,   "texdata"   },
        { LUMP_LEAFS,     "leafs"     },
        { LUMP_NODES,     "nodes"     },
        { LUMP_MODELS,    "models"    },
        { LUMP_DISPINFO,  "dispinfo"  },
    };

    for ( int i = 0; i < (int)( sizeof( kCounts ) / sizeof( kCounts[0] ) ); ++i )
    {
        const lump_t &lump = header.lumps[ kCounts[i].m_nLump ];
        const int nElementSize =
            BspLumpElementSize( kCounts[i].m_nLump, lump.version );
        Msg( "HL2U: bsp:   %-10s %d\n", kCounts[i].m_pszLabel,
             nElementSize ? lump.filelen / nElementSize : 0 );
    }

    // Lighting is reported in luxels rather than bytes, because that is the
    // number that has to match the surfaces' extents later.
    {
        const lump_t &lump = header.lumps[ LUMP_LIGHTING ];
        const lump_t &lumpHDR = header.lumps[ LUMP_LIGHTING_HDR ];
        Msg( "HL2U: bsp:   %-10s %d luxels LDR, %d luxels HDR\n", "lighting",
             (int)( lump.filelen / sizeof( ColorRGBExp32 ) ),
             (int)( lumpHDR.filelen / sizeof( ColorRGBExp32 ) ) );
    }

    // ---------------------------------------------------------------------
    // The world bounding box. This is the check that matters: it is the first
    // thing here that reads a swapped *lump* rather than the header.
    // ---------------------------------------------------------------------
    {
        CUtlVector< unsigned char > buf;
        const int nModels =
            ReadAndSwapLump( pFileSystem, hFile, header.lumps[LUMP_MODELS],
                             LUMP_MODELS, buf );
        if ( nModels > 0 )
        {
            const dmodel_t *pWorld = (const dmodel_t *)buf.Base();
            const Vector vSize = pWorld->maxs - pWorld->mins;

            Msg( "HL2U: bsp:   world bounds  (%.1f %.1f %.1f) .. (%.1f %.1f %.1f)\n",
                 pWorld->mins.x, pWorld->mins.y, pWorld->mins.z,
                 pWorld->maxs.x, pWorld->maxs.y, pWorld->maxs.z );
            Msg( "HL2U: bsp:   world size    %.1f x %.1f x %.1f, %d submodels, "
                 "%d faces in the world model\n",
                 vSize.x, vSize.y, vSize.z, nModels, pWorld->numfaces );

            // MAX_COORD_INTEGER is 16384; anything wider than the whole world
            // is not a map, it is an unswapped float.
            const float flMaxReasonable = 2.0f * 16384.0f;
            if ( vSize.x <= 0.0f || vSize.x > flMaxReasonable ||
                 vSize.y <= 0.0f || vSize.y > flMaxReasonable ||
                 vSize.z <= 0.0f || vSize.z > flMaxReasonable )
            {
                Warning( "HL2U: bsp: world bounds are not a plausible map. "
                         "The LUMP_MODELS swap is wrong.\n" );
                pFileSystem->Close( hFile );
                return false;
            }
        }
    }

    pFileSystem->Close( hFile );

    // ---------------------------------------------------------------------
    // The map's own pak lump.
    //
    // This is the half of Phase 0 that the lump table does not exercise.
    // CBaseFileSystem::AddMapPackFile reads a dheader_t and compares
    // header.ident before swapping anything; on a big-endian host that test
    // never matched and the function returned with no diagnostic at all, so
    // the map's embedded content silently was not there.
    //
    // Every map's built cubemaps live in its pak under materials/maps/<name>/,
    // and nowhere else - so finding one is proof the mount worked, and is a
    // general test rather than one tuned to a particular map.
    //
    // Tagged "[pak]" because there is no host equivalent - bsp_lumps.py reads a
    // file, it does not mount one - so the diff recipe in docs/WORLD.md filters
    // these lines out rather than expecting them on both sides.
    // ---------------------------------------------------------------------
    if ( header.lumps[ LUMP_PAKFILE ].filelen > 0 )
    {
        // Mount it under GAME, which is what sv_main.cpp:2581 does, and under
        // BSP as well - only that path ID may be *enumerated*.
        // CBaseFileSystem::FindFirstHelper skips pack search paths outright
        // unless the caller asked for "BSP" by name (basefilesystem.cpp:4062),
        // a deliberate guard against arbitrary lookups finding things inside an
        // untrusted map. So "no files found under GAME" would say nothing about
        // whether the mount worked, which is what the first attempt at this
        // check got wrong.
        pFileSystem->AddSearchPath( szPath, "GAME", PATH_ADD_TO_HEAD );
        pFileSystem->AddSearchPath( szPath, "BSP", PATH_ADD_TO_HEAD );

        // The decisive test, and one that needs no knowledge of what the map
        // happens to contain: the .bsp itself has to appear in the GAME search
        // path list. If AddMapPackFile declined the file it returns without a
        // word, and the list is simply unchanged.
        CUtlVector< char > paths;
        paths.SetCount( 8192 );
        paths[0] = '\0';
        pFileSystem->GetSearchPath( "GAME", true, paths.Base(), paths.Count() );

        const bool bMounted = ( V_stristr( paths.Base(), ".bsp" ) != NULL );
        Msg( "HL2U: bsp: [pak] %d bytes, mounted=%s\n",
             header.lumps[ LUMP_PAKFILE ].filelen, bMounted ? "yes" : "NO" );

        if ( !bMounted )
        {
            Warning( "HL2U: bsp: the map has a pak lump but the .bsp is not in "
                     "the GAME search path. AddMapPackFile declined it - on this "
                     "target that is the unswapped header test "
                     "(basefilesystem.cpp).\n" );
        }
        else
        {
            // Content-level confirmation: list what is actually in there.
            int nFound = 0;
            FileFindHandle_t hFind;
            const char *pszFile = pFileSystem->FindFirstEx( "*", "BSP", &hFind );
            while ( pszFile )
            {
                if ( nFound < 6 )
                    Msg( "HL2U: bsp: [pak]   %s\n", pszFile );
                ++nFound;
                pszFile = pFileSystem->FindNext( hFind );
            }
            pFileSystem->FindClose( hFind );
            Msg( "HL2U: bsp: [pak] %d entr(ies) at the pak root\n", nFound );
        }
    }

    Msg( "HL2U: bsp: probe ok\n" );
    return true;
}

//-----------------------------------------------------------------------------
bool BspValidateWorld()
{
    worldbrushdata_t *pWorld = WorldBrush();
    if ( !pWorld )
    {
        Warning( "HL2U: world: nothing loaded to validate\n" );
        return false;
    }

    int nBadVertIndex = 0;
    int nBadTexinfo = 0;
    int nNonPlanar = 0;
    float flMaxDeviation = 0.0f;
    int nWorstSurface = -1;

    // Surface flag tallies, so the shape of the map is visible at a glance and
    // a later phase can be told what it is about to be handed.
    int nSky = 0, nNoLight = 0, nDisp = 0, nWater = 0, nPrims = 0, nLightStyles = 0;

    // Total luxels the surfaces claim. Cross-checks CalcSurfaceExtents and the
    // lightmap extents against the size of the lighting lump: every lit
    // surface's samples have to fit inside it.
    int nTotalLuxels = 0;
    int nAvgColors = 0;
    int nLitSurfaces = 0;
    int nBumped = 0;

    for ( int i = 0; i < pWorld->numsurfaces; ++i )
    {
        SurfaceHandle_t surfID = SurfaceHandleFromIndex( i, pWorld );

        const unsigned int nFlags = MSurf_Flags( surfID );
        if ( nFlags & SURFDRAW_SKY )           ++nSky;
        if ( nFlags & SURFDRAW_NOLIGHT )       ++nNoLight;
        if ( nFlags & SURFDRAW_HAS_DISP )      ++nDisp;
        if ( nFlags & SURFDRAW_WATERSURFACE )  ++nWater;
        if ( nFlags & SURFDRAW_HAS_PRIMS )     ++nPrims;
        if ( nFlags & SURFDRAW_HASLIGHTSYTLES )++nLightStyles;

        if ( surfID->texinfo < 0 || surfID->texinfo >= pWorld->numtexinfo )
        {
            ++nBadTexinfo;
            continue;
        }

        if ( !( nFlags & SURFDRAW_NOLIGHT ) && MSurf_Samples( surfID, pWorld ) )
        {
            const int smax = MSurf_LightmapExtents( surfID, pWorld )[0] + 1;
            const int tmax = MSurf_LightmapExtents( surfID, pWorld )[1] + 1;

            // One set of samples per lightstyle, and one average light colour
            // stored *before* the samples for each. See the comment on
            // msurfacelighting_t::m_pSamples - that reverse-order prefix is
            // the reason a naive sample count comes up short.
            int nStyles = 0;
            for ( int s = 0; s < MAXLIGHTMAPS; ++s )
            {
                if ( pWorld->surfacelighting[i].m_nStyles[s] != 255 )
                    ++nStyles;
            }
            if ( nStyles < 1 )
                nStyles = 1;

            // A bumped surface stores four sets of samples, not one: the flat
            // lightmap plus one per bump basis vector. SURF_BUMPLIGHT on the
            // texinfo is how vrad recorded that, and it is readable now -
            // before any material has been resolved, which matters because
            // Phase 3 has to allocate (NUM_BUMP_VECTS+1) times the width for
            // these surfaces (RegisterLightmappedSurface, gl_matsysiface.cpp).
            const int nMaps =
                ( MSurf_TexInfo( surfID, pWorld )->flags & SURF_BUMPLIGHT )
                    ? ( NUM_BUMP_VECTS + 1 ) : 1;
            if ( nMaps > 1 )
                ++nBumped;

            nTotalLuxels += smax * tmax * nStyles * nMaps;
            nAvgColors += nStyles;
            ++nLitSurfaces;
        }

        // The planarity test.
        //
        // A surface's plane is stored, not derived, so comparing its own
        // vertices against it tests the two things that could have gone wrong
        // independently: the surfedge indirection that produced the vertices,
        // and the plane index that came off the face.
        const cplane_t *pPlane = surfID->plane;
        const int nVertCount = MSurf_VertCount( surfID );
        const int nFirst = MSurf_FirstVertIndex( surfID );

        if ( nFirst < 0 || nFirst + nVertCount > pWorld->numvertindices )
        {
            ++nBadVertIndex;
            continue;
        }

        float flSurfaceMax = 0.0f;
        for ( int v = 0; v < nVertCount; ++v )
        {
            const int nVert = pWorld->vertindices[nFirst + v];
            if ( nVert < 0 || nVert >= pWorld->numvertexes )
            {
                ++nBadVertIndex;
                break;
            }

            const Vector &pos = pWorld->vertexes[nVert].position;
            const float flDist = fabsf( DotProduct( pos, pPlane->normal ) - pPlane->dist );
            if ( flDist > flSurfaceMax )
                flSurfaceMax = flDist;
        }

        // Four units.
        //
        // Measured rather than guessed: credits.bsp comes out at exactly 0 and
        // background01 at 0.23. vbsp stores one shared plane per face and the
        // vertices are welded floats, so sub-unit slop is normal on a large
        // map. A surface whose edge traversal is wrong is not off by a
        // fraction - it zig-zags across the brush and lands hundreds of units
        // out. The gap between those two regimes is what makes this test
        // useful; a tighter bound would only make it flaky.
        if ( flSurfaceMax > 4.0f )
            ++nNonPlanar;

        if ( flSurfaceMax > flMaxDeviation )
        {
            flMaxDeviation = flSurfaceMax;
            nWorstSurface = i;
        }
    }

    Msg( "HL2U: world: flags  sky=%d nolight=%d disp=%d water=%d prims=%d "
         "lightstyles=%d bumped=%d\n",
         nSky, nNoLight, nDisp, nWater, nPrims, nLightStyles, nBumped );
    // The lighting lump, accounted for exactly.
    //
    // This is the strongest check available on the lightmap extents, and they
    // are what Phase 3 packs pages from. Every byte of LUMP_LIGHTING belongs
    // to some surface: (smax * tmax) samples per lightstyle, plus one average
    // colour per lightstyle sitting in front of them.
    const int nLightBytes = LightDataBytes();
    const int nClaimedBytes =
        ( nTotalLuxels + nAvgColors ) * (int)sizeof( ColorRGBExp32 );

    Msg( "HL2U: world: %d lit surface(s) claim %d luxels + %d avg colour(s) "
         "= %d of %d lighting bytes\n",
         nLitSurfaces, nTotalLuxels, nAvgColors, nClaimedBytes, nLightBytes );

    if ( nWorstSurface < 0 )
        Msg( "HL2U: world: every vertex lies exactly on its surface plane\n" );
    else
        Msg( "HL2U: world: max vertex-to-plane deviation %.4f (surface %d)\n",
             flMaxDeviation, nWorstSurface );

    bool bOk = true;

    if ( nLightBytes > 0 && nClaimedBytes != nLightBytes )
    {
        // Not fatal. A map can carry lighting for surfaces this loader skips -
        // displacements have their own samples - so a shortfall is expected
        // exactly when the map has them. Named rather than guessed at.
        Warning( "HL2U: world: lighting accounting is off by %d bytes "
                 "(%d luxels); expected when the map has displacements, "
                 "suspicious otherwise\n",
                 nLightBytes - nClaimedBytes,
                 ( nLightBytes - nClaimedBytes ) / (int)sizeof( ColorRGBExp32 ) );
    }

    if ( nBadVertIndex )
    {
        Warning( "HL2U: world: %d surface(s) have out-of-range vertex indices\n",
                 nBadVertIndex );
        bOk = false;
    }
    if ( nBadTexinfo )
    {
        Warning( "HL2U: world: %d surface(s) have out-of-range texinfo\n",
                 nBadTexinfo );
        bOk = false;
    }
    if ( nNonPlanar )
    {
        Warning( "HL2U: world: %d of %d surface(s) are not planar. The surfedge "
                 "sign handling is wrong - a negative surfedge selects v[1], not "
                 "v[0].\n", nNonPlanar, pWorld->numsurfaces );
        bOk = false;
    }

    // Every leaf's marksurface run has to lie inside the compacted array.
    int nBadLeaf = 0;
    for ( int i = 0; i < pWorld->numleafs; ++i )
    {
        const mleaf_t &leaf = pWorld->leafs[i];
        if ( (int)leaf.firstmarksurface + (int)leaf.nummarksurfaces >
             pWorld->nummarksurfaces )
        {
            ++nBadLeaf;
        }
    }
    if ( nBadLeaf )
    {
        Warning( "HL2U: world: %d leaf/leaves point outside the marksurface "
                 "array\n", nBadLeaf );
        bOk = false;
    }

    Msg( "HL2U: world: validate %s\n", bOk ? "ok" : "FAILED" );
    return bOk;
}

//-----------------------------------------------------------------------------
namespace
{

struct MapEntry_t
{
    char m_szName[64];
    int  m_nSize;
};

// A file too small to hold a header is not a map. Cards accumulate these from
// interrupted copies - a stock install has a zero-byte d2_coast_02.bsp often
// enough to be worth naming - and anything that picks a map on the user's
// behalf would otherwise pick one of these every time.
inline int MinPlausibleMapBytes()
{
    return (int)sizeof( dheader_t );
}

//-----------------------------------------------------------------------------
// Every .bsp under maps/, smallest first.
//
// Shared by the printed listing and by the list the menu enumerates, so what
// the log says and what the menu offers cannot drift apart.
//-----------------------------------------------------------------------------
void GatherMaps( IFileSystem *pFileSystem, CUtlVector< MapEntry_t > &maps )
{
    if ( !pFileSystem )
        return;

    FileFindHandle_t hFind;
    const char *pszFile = pFileSystem->FindFirstEx( "maps/*.bsp", "GAME", &hFind );
    while ( pszFile )
    {
        char szPath[ MAX_PATH ];
        V_snprintf( szPath, sizeof( szPath ), "maps/%s", pszFile );

        MapEntry_t entry;
        V_strncpy( entry.m_szName, pszFile, sizeof( entry.m_szName ) );
        entry.m_nSize = pFileSystem->Size( szPath, "GAME" );
        maps.AddToTail( entry );

        pszFile = pFileSystem->FindNext( hFind );
    }
    pFileSystem->FindClose( hFind );

    // Smallest first: docs/WORLD.md section 11 says start from the smallest
    // lit map rather than a story level, and this is how you find it.
    qsort( maps.Base(), maps.Count(), sizeof( MapEntry_t ),
           []( const void *a, const void *b ) -> int
           {
               const int nA = ( (const MapEntry_t *)a )->m_nSize;
               const int nB = ( (const MapEntry_t *)b )->m_nSize;
               return ( nA > nB ) - ( nA < nB );
           } );
}

} // namespace

//-----------------------------------------------------------------------------
int BspListMaps( IFileSystem *pFileSystem, int nMaxToPrint,
                 char *pszSmallestOut, int nSmallestOutLen )
{
    if ( pszSmallestOut && nSmallestOutLen > 0 )
        pszSmallestOut[0] = '\0';

    CUtlVector< MapEntry_t > maps;
    GatherMaps( pFileSystem, maps );

    if ( maps.Count() == 0 )
    {
        Warning( "HL2U: bsp: no maps found under maps/. Check that the SD card "
                 "carries the contents of Steam's hl2/ directory.\n" );
        return 0;
    }

    const int nMinPlausible = MinPlausibleMapBytes();

    Msg( "HL2U: bsp: %d map(s), smallest first:\n", maps.Count() );
    const int nPrint = ( nMaxToPrint > 0 && nMaxToPrint < maps.Count() )
                           ? nMaxToPrint : maps.Count();
    for ( int i = 0; i < nPrint; ++i )
    {
        Msg( "HL2U: bsp:   %8d KiB  %s%s\n", maps[i].m_nSize / 1024,
             maps[i].m_szName,
             ( maps[i].m_nSize < nMinPlausible ) ? "   <- truncated, skipped" : "" );
    }

    if ( pszSmallestOut && nSmallestOutLen > 0 )
    {
        for ( int i = 0; i < maps.Count(); ++i )
        {
            if ( maps[i].m_nSize < nMinPlausible )
                continue;

            V_strncpy( pszSmallestOut, maps[i].m_szName, nSmallestOutLen );
            V_StripExtension( pszSmallestOut, pszSmallestOut, nSmallestOutLen );
            break;
        }
    }

    return maps.Count();
}

//-----------------------------------------------------------------------------
int BspCollectMapNames( IFileSystem *pFileSystem, CUtlVector< CUtlString > &names )
{
    CUtlVector< MapEntry_t > maps;
    GatherMaps( pFileSystem, maps );

    const int nMinPlausible = MinPlausibleMapBytes();

    int nAdded = 0;
    for ( int i = 0; i < maps.Count(); ++i )
    {
        if ( maps[i].m_nSize < nMinPlausible )
            continue;

        char szBare[ 64 ];
        V_strncpy( szBare, maps[i].m_szName, sizeof( szBare ) );
        V_StripExtension( szBare, szBare, sizeof( szBare ) );

        names.AddToTail( CUtlString( szBare ) );
        ++nAdded;
    }

    return nAdded;
}

} // namespace world
