//=============================================================================
// studio_glue.cpp - see studio_glue.h.
//
// The four studiohdr_t / virtualgroup_t methods that studio.cpp leaves for its
// host to define, done the way the Source tools do it (a flat cache keyed by
// path) rather than the way the engine does it (g_pMDLCache), because this port
// has no datacache.
//=============================================================================

#include "studio_glue.h"

#include "studio.h"
#include "studiobyteswap.h"
#include "filesystem.h"

#include "tier0/dbg.h"
#include "tier0/platform.h"
#include "tier1/strtools.h"
#include "tier1/utlstring.h"
#include "tier1/utlvector.h"

#include <stdlib.h>
#include <string.h>

// 'IDST' read little-endian. studio.h names MODEL_VERTEX_FILE_ID for the VVD
// but no constant for the MDL itself; mdl_load.cpp spells it the same way.
#define HL2U_STUDIO_FILE_ID  ( ( 'T' << 24 ) + ( 'S' << 16 ) + ( 'D' << 8 ) + 'I' )

namespace
{

IFileSystem *g_pStudioFS = NULL;

//-----------------------------------------------------------------------------
// One resident, byte-swapped studio file (an .mdl or an .ani block).
//-----------------------------------------------------------------------------
struct GroupFile_t
{
    CUtlString              m_Path;      // lookup key, normalised
    CUtlVector< unsigned char > m_Data;  // native-order, ByteswapMDL/ANI output
};

CUtlVector< GroupFile_t * > g_GroupFiles;

//-----------------------------------------------------------------------------
// studiohdr_t* (a base model) -> its merged virtualmodel_t.
//
// Keyed by pointer rather than stored in studiohdr_t::virtualModel: that slot
// lives in studiohdr2_t, and studiohdr2index is 0 on the HL2-era MDLs this port
// reads, so SetVirtualModel() would assert and drop the pointer.
//-----------------------------------------------------------------------------
struct VModelEntry_t
{
    const studiohdr_t *m_pHdr;
    virtualmodel_t    *m_pVModel;
};

CUtlVector< VModelEntry_t > g_VModels;

//-----------------------------------------------------------------------------
// StudioByteSwap is coarser than bsp_swap.cpp's CByteswap: it has no "target is
// little-endian, host is whatever" auto-noop, so it is gated the same way the
// rest of the port's asset loading is - on IsByteswappedAssetPlatform(), which
// is true on Espresso and false on a little-endian host.
//-----------------------------------------------------------------------------
void EnsureStudioSwapConfigured()
{
    static bool s_bDone = false;
    if ( s_bDone )
        return;
    s_bDone = true;

    const bool bSwap = IsByteswappedAssetPlatform();
    StudioByteSwap::ActivateByteSwapping( bSwap );
    // ActivateByteSwapping() calls SourceIsNative( IsPC() ), and IsPC() is true
    // on Wii U - which is wrong, the file is little-endian and the machine is
    // not. Override it after.
    StudioByteSwap::SourceIsNative( !bSwap );
    StudioByteSwap::SetVerbose( false );
}

//-----------------------------------------------------------------------------
// "models/foo" / "models\\Foo.MDL" -> "models/foo.mdl", lowercased separators.
//-----------------------------------------------------------------------------
void NormaliseModelPath( const char *pszIn, char *pszOut, int nOut )
{
    V_strncpy( pszOut, pszIn, nOut );
    V_FixSlashes( pszOut, '/' );
    V_strlower( pszOut );

    const char *pExt = V_GetFileExtension( pszOut );
    if ( !pExt || ( V_stricmp( pExt, "mdl" ) != 0 && V_stricmp( pExt, "ani" ) != 0 ) )
    {
        V_strncat( pszOut, ".mdl", nOut );
    }
}

GroupFile_t *FindCachedGroupFile( const char *pszNormPath )
{
    for ( int i = 0; i < g_GroupFiles.Count(); ++i )
    {
        if ( !V_stricmp( g_GroupFiles[i]->m_Path.Get(), pszNormPath ) )
            return g_GroupFiles[i];
    }
    return NULL;
}

//-----------------------------------------------------------------------------
// Read a whole file under the GAME search path.
//-----------------------------------------------------------------------------
bool ReadWholeFileFS( IFileSystem *pFS, const char *pszPath,
                      CUtlVector< unsigned char > &buf )
{
    buf.RemoveAll();
    if ( !pFS )
        return false;

    FileHandle_t h = pFS->Open( pszPath, "rb", "GAME" );
    if ( h == FILESYSTEM_INVALID_HANDLE )
        return false;

    const int nSize = (int)pFS->Size( h );
    if ( nSize <= 0 )
    {
        pFS->Close( h );
        return false;
    }

    buf.SetCount( nSize );
    const bool bOk = ( pFS->Read( buf.Base(), nSize, h ) == nSize );
    pFS->Close( h );
    return bOk;
}

bool ReadWholeFile( const char *pszPath, CUtlVector< unsigned char > &buf )
{
    return ReadWholeFileFS( g_pStudioFS, pszPath, buf );
}

//-----------------------------------------------------------------------------
// Shared body of ReadAndSwapVVD / ReadAndSwapVTX.
//
// pfnSwap is ByteswapVVD or ByteswapVTX - identical shape, and neither does
// alignment fixups, so the destination keeps the file's own offsets and can be
// sized to the file exactly.
//-----------------------------------------------------------------------------
typedef int ( *StudioSwapFn_t )( void *, const void *, int );

bool ReadAndSwapSibling( IFileSystem *pFS, const char *pszPath,
                         StudioSwapFn_t pfnSwap, const char *pszWhat,
                         CUtlVector< unsigned char > &out )
{
    out.RemoveAll();

    CUtlVector< unsigned char > raw;
    if ( !ReadWholeFileFS( pFS, pszPath, raw ) )
    {
        Warning( "HL2U: studio: could not open %s\n", pszPath );
        return false;
    }

    EnsureStudioSwapConfigured();

    out.SetCount( raw.Count() );
    if ( pfnSwap( out.Base(), raw.Base(), raw.Count() ) <= 0 )
    {
        Warning( "HL2U: studio: Byteswap%s failed on %s\n", pszWhat, pszPath );
        out.RemoveAll();
        return false;
    }

    return true;
}

} // anonymous namespace

namespace world
{

//-----------------------------------------------------------------------------
void SetStudioFileSystem( IFileSystem *pFileSystem )
{
    g_pStudioFS = pFileSystem;
}

//-----------------------------------------------------------------------------
studiohdr_t *FindOrLoadGroupFile( const char *pszModelName )
{
    if ( !pszModelName || !pszModelName[0] )
        return NULL;

    char szPath[MAX_PATH];
    NormaliseModelPath( pszModelName, szPath, sizeof( szPath ) );

    if ( GroupFile_t *pHit = FindCachedGroupFile( szPath ) )
    {
        return pHit->m_Data.Count() > 0
                   ? (studiohdr_t *)pHit->m_Data.Base()
                   : NULL;
    }

    // A cache entry is created even on failure, so a missing include model is
    // read (and warned about) once rather than every frame a pose is built.
    GroupFile_t *pEntry = new GroupFile_t;
    pEntry->m_Path.Set( szPath );
    g_GroupFiles.AddToTail( pEntry );

    CUtlVector< unsigned char > raw;
    if ( !ReadWholeFile( szPath, raw ) )
    {
        Warning( "HL2U: studio: could not open %s\n", szPath );
        return NULL;
    }

    EnsureStudioSwapConfigured();

    // ByteswapMDL needs a distinct destination and may grow the file for
    // alignment; BYTESWAP_ALIGNMENT_PADDING is the upstream headroom.
    pEntry->m_Data.SetCount( raw.Count() + BYTESWAP_ALIGNMENT_PADDING );
    const int nFinal = StudioByteSwap::ByteswapMDL(
        pEntry->m_Data.Base(), raw.Base(), raw.Count() );

    if ( nFinal <= 0 )
    {
        Warning( "HL2U: studio: ByteswapMDL failed on %s\n", szPath );
        pEntry->m_Data.RemoveAll();
        return NULL;
    }
    pEntry->m_Data.SetCountNonDestructively( nFinal );

    studiohdr_t *pHdr = (studiohdr_t *)pEntry->m_Data.Base();
    if ( pHdr->id != HL2U_STUDIO_FILE_ID )
    {
        Warning( "HL2U: studio: %s is not a studiomodel after swap (id 0x%08x)\n",
                 szPath, pHdr->id );
        pEntry->m_Data.RemoveAll();
        return NULL;
    }

    return pHdr;
}

//-----------------------------------------------------------------------------
bool ReadAndSwapVVD( IFileSystem *pFileSystem, const char *pszPath,
                     CUtlVector< unsigned char > &out )
{
    return ReadAndSwapSibling( pFileSystem, pszPath,
                               StudioByteSwap::ByteswapVVD, "VVD", out );
}

bool ReadAndSwapVTX( IFileSystem *pFileSystem, const char *pszPath,
                     CUtlVector< unsigned char > &out )
{
    return ReadAndSwapSibling( pFileSystem, pszPath,
                               StudioByteSwap::ByteswapVTX, "VTX", out );
}

//-----------------------------------------------------------------------------
void UnloadStudioGlue()
{
    for ( int i = 0; i < g_VModels.Count(); ++i )
        delete g_VModels[i].m_pVModel;
    g_VModels.Purge();

    for ( int i = 0; i < g_GroupFiles.Count(); ++i )
        delete g_GroupFiles[i];
    g_GroupFiles.Purge();
}

} // namespace world

//=============================================================================
// The studiohdr_t / virtualgroup_t methods studio.cpp expects its host to
// define. Global scope, matching the declarations in studio.h.
//=============================================================================

//-----------------------------------------------------------------------------
// Resolve an $includemodel path. cache is an opaque handle the caller stashes
// in virtualgroup_t::cache and hands back through GetStudioHdr(); the flat
// cache can use the studiohdr_t* itself.
//-----------------------------------------------------------------------------
const studiohdr_t *studiohdr_t::FindModel( void **cache, char const *pszModelName ) const
{
    studiohdr_t *pHdr = world::FindOrLoadGroupFile( pszModelName );
    *cache = pHdr;
    return pHdr;
}

const studiohdr_t *virtualgroup_t::GetStudioHdr( void ) const
{
    return (const studiohdr_t *)cache;
}

//-----------------------------------------------------------------------------
// Build (once) and return the merged skeleton/sequence/animation table across
// this model and its $includemodel files.
//-----------------------------------------------------------------------------
virtualmodel_t *studiohdr_t::GetVirtualModel( void ) const
{
    if ( numincludemodels == 0 )
        return NULL;

    for ( int i = 0; i < g_VModels.Count(); ++i )
    {
        if ( g_VModels[i].m_pHdr == this )
            return g_VModels[i].m_pVModel;
    }

    virtualmodel_t *pVModel = new virtualmodel_t;

    VModelEntry_t entry;
    entry.m_pHdr = this;
    entry.m_pVModel = pVModel;
    g_VModels.AddToTail( entry );

    // group 0 is this model; AppendModels recurses into the includes via
    // FindModel above.
    int group = pVModel->m_group.AddToTail();
    pVModel->m_group[group].cache = (void *)this;
    pVModel->AppendModels( 0, this );

    return pVModel;
}

//-----------------------------------------------------------------------------
// Map an external .ani animation block. i is 1-based; block 0 means the data is
// inline in the .mdl and this is not called for it.
//-----------------------------------------------------------------------------
byte *studiohdr_t::GetAnimBlock( int i ) const
{
    if ( i <= 0 || i >= numanimblocks )
        return NULL;

    const char *pszAni = pszAnimBlockName();
    if ( !pszAni || !pszAni[0] )
        return NULL;

    char szPath[MAX_PATH];
    V_strncpy( szPath, pszAni, sizeof( szPath ) );
    V_FixSlashes( szPath, '/' );
    V_strlower( szPath );

    GroupFile_t *pEntry = FindCachedGroupFile( szPath );
    if ( !pEntry )
    {
        pEntry = new GroupFile_t;
        pEntry->m_Path.Set( szPath );
        g_GroupFiles.AddToTail( pEntry );

        CUtlVector< unsigned char > raw;
        if ( !ReadWholeFile( szPath, raw ) )
        {
            Warning( "HL2U: studio: could not open anim block %s\n", szPath );
            return NULL;
        }

        EnsureStudioSwapConfigured();

        pEntry->m_Data.SetCount( raw.Count() + BYTESWAP_ALIGNMENT_PADDING );
        const int nFinal = StudioByteSwap::ByteswapANI(
            const_cast< studiohdr_t * >( this ),
            pEntry->m_Data.Base(), raw.Base(), raw.Count() );
        if ( nFinal <= 0 )
        {
            Warning( "HL2U: studio: ByteswapANI failed on %s\n", szPath );
            pEntry->m_Data.RemoveAll();
            return NULL;
        }
        pEntry->m_Data.SetCountNonDestructively( nFinal );
    }

    if ( pEntry->m_Data.Count() == 0 )
        return NULL;

    return pEntry->m_Data.Base() + pAnimBlock( i )->datastart;
}
