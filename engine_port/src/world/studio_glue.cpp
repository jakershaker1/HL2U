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
// One .ani animation library, swapped a block at a time.
//
// Per block rather than per file because that is the granularity
// studiohdr_t::GetAnimBlock is asked for, and because a character reaches only a
// handful of the 47 blocks in female_shared.ani for one idle. Swapping the whole
// library up front is what the vendored path does, and it is both unnecessary
// and - for the reason in docs/WORLD.md 9.10.11 - impossible here.
//
// The data is swapped IN PLACE in m_Data, so the raw copy is not kept. That is
// safe only because every field is read once and written back to its own
// address, never re-read afterwards - hence m_BlockSwapped, since swapping a
// block twice would undo it.
//-----------------------------------------------------------------------------
struct AniFile_t
{
    CUtlString                  m_Path;
    CUtlVector< unsigned char > m_Data;          // native order, lazily
    CUtlVector< bool >          m_BlockSwapped;
};

CUtlVector< AniFile_t * > g_AniFiles;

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

//=============================================================================
// Animation data: read little-endian, store native, in place.
//
// Deliberately not CByteswap or StudioByteSwap. Both carry module state that
// says "the source is/is not this machine's byte order", and the whole reason
// this code exists is that an .ani swap has TWO sources with different answers -
// the payload (foreign) and the animdesc describing it (already native). These
// read a known-little-endian field and store it in native order at the same
// address, which needs no state and no platform gate: on a little-endian host
// they are the identity, on Espresso they swap. Same construction as
// bsp_swap.cpp's reasoning, expressed per field instead of per file.
//=============================================================================
inline unsigned short ReadLE16( const unsigned char *p )
{
    return (unsigned short)( (unsigned short)p[0] | ( (unsigned short)p[1] << 8 ) );
}

inline void SwapInPlace16( unsigned char *p )
{
    const unsigned short v = ReadLE16( p );
    memcpy( p, &v, sizeof( v ) );
}

inline unsigned long long ReadLE64( const unsigned char *p )
{
    unsigned long long v = 0;
    for ( int i = 7; i >= 0; --i )
        v = ( v << 8 ) | (unsigned long long)p[i];
    return v;
}

//-----------------------------------------------------------------------------
// Quaternion48 and Quaternion64 are BITFIELDS, and a byteswap is not a
// conversion for a bitfield.
//
// Both are declared over an integer storage unit - 64 bits for one, three
// shorts for the other - and where the compiler puts each field inside that
// unit is an ABI decision, not a property of the file. x86 and MSVC allocate
// from the least significant bit; the PowerPC ELF ABI allocates from the MOST
// significant one, which is what GCC does here. So the same eight bytes that
// spell x=5 on the machine that wrote them spell part of z and wneg on this
// one, and reversing their order does not help: it moves the bytes, and the
// fields do not live in bytes.
//
// Quaternion64 is 21+21+21+1 and every field straddles a byte boundary, so all
// four come out wrong. Quaternion48 is quieter and worse for it - x:16 and
// y:16 each fill a whole storage unit and survive a plain swap, so two thirds
// of the rotation is right and only z and wneg are garbage.
//
// Valve's own swapper does the plain thing (WriteBuffer<int64>, studiobyteswap
// .cpp:832) and is correct on its target: the Xbox 360 is big-endian but
// compiles with MSVC, which allocates bitfields from the low end on both
// endiannesses. The bug is not in that code. It is an ABI this port is the
// first to bring to it.
//
// The fix does not encode a layout. It takes the three or four field VALUES
// out of the little-endian word arithmetically - which needs no ABI, only the
// format - and then writes them through a struct declared exactly as Valve
// declares it, leaving where the bits go to this compiler, which is the only
// authority on the question. Correct on either ABI, with nothing to keep in
// step if the target changes.
//
// The declarations are copied rather than reused because Valve's members are
// private and the class has no accessor for them.
//-----------------------------------------------------------------------------
struct Quat64Bits_t
{
    uint64 x:21;
    uint64 y:21;
    uint64 z:21;
    uint64 wneg:1;
};

struct Quat48Bits_t
{
    unsigned short x:16;
    unsigned short y:16;
    unsigned short z:15;
    unsigned short wneg:1;
};

inline void ConvertQuaternion64InPlace( unsigned char *p )
{
    COMPILE_TIME_ASSERT( sizeof( Quat64Bits_t ) == 8 );

    const unsigned long long v = ReadLE64( p );

    Quat64Bits_t out;
    out.x    = (uint64)(   v         & 0x1FFFFFull );
    out.y    = (uint64)( ( v >> 21 ) & 0x1FFFFFull );
    out.z    = (uint64)( ( v >> 42 ) & 0x1FFFFFull );
    out.wneg = (uint64)( ( v >> 63 ) & 1ull );

    memcpy( p, &out, sizeof( out ) );
}

inline void ConvertQuaternion48InPlace( unsigned char *p )
{
    COMPILE_TIME_ASSERT( sizeof( Quat48Bits_t ) == 6 );

    const unsigned short v0 = ReadLE16( p );
    const unsigned short v1 = ReadLE16( p + 2 );
    const unsigned short v2 = ReadLE16( p + 4 );

    Quat48Bits_t out;
    out.x    = v0;
    out.y    = v1;
    out.z    = (unsigned short)( v2 & 0x7FFF );
    out.wneg = (unsigned short)( v2 >> 15 );

    memcpy( p, &out, sizeof( out ) );
}

//-----------------------------------------------------------------------------
// Swap one animation's payload, in place, inside a native-order copy of a .ani.
//
// A transcription of ByteswapAnimData (studiobyteswap.cpp) with the one change
// that makes it usable here: pAnimDesc is read directly, because it lives in the
// .mdl this port already swapped, while every byte reached through pData is
// treated as little-endian. See docs/WORLD.md 9.10.11.
//
// nDataOffset is the animation's start within the file. Returns false if the
// data is malformed - never loops on it, which is exactly the failure the
// vendored version has here.
//-----------------------------------------------------------------------------
bool SwapAnimationData( const mstudioanimdesc_t *pAnimDesc, int nSection,
                        unsigned char *pBase, int nSize, int nDataOffset )
{
    // Frames this section covers. Straight from the native animdesc.
    int nTotalFrames = pAnimDesc->numframes;
    const int nSectionFrames = pAnimDesc->sectionframes;
    if ( nSectionFrames )
    {
        int nStart = nSection * nSectionFrames;
        int nEnd   = ( nSection + 1 ) * nSectionFrames;
        nStart = MIN( nStart, nTotalFrames - 1 );
        nEnd   = MIN( nEnd,   nTotalFrames - 1 );
        nTotalFrames = nEnd - nStart + 1;
    }
    if ( nTotalFrames <= 0 )
        return false;

    int nOffset = nDataOffset;

    // Termination has to be guaranteed by construction, not by the data being
    // well formed. nextoffset is a SIGNED short read out of the file, so a
    // negative or oscillating one walks the chain back and forth forever while
    // never leaving the buffer - a bounds check alone does not catch that, and
    // it is precisely the failure mode that hangs the vendored ByteswapANI
    // (docs/WORLD.md 9.10.11). Two constraints close it:
    //
    //   - the chain is laid out FORWARD, so a non-zero nextoffset must advance
    //   - it carries at most one mstudioanim_t per bone, since `bone` is what
    //     indexes them; the longest chain in stock content measures 53
    //
    // Anything else is malformed and gets refused rather than followed.
    for ( int nGuard = 0; ; ++nGuard )
    {
        if ( nGuard > MAXSTUDIOBONES )
            return false;

        if ( nOffset < 0 || nOffset + 4 > nSize )
            return false;

        unsigned char *pAnim = pBase + nOffset;
        const unsigned char nFlags = pAnim[1];

        // mstudioanim_t: bone, flags, nextoffset. The first two are bytes.
        const short nNextOffset = (short)ReadLE16( pAnim + 2 );
        SwapInPlace16( pAnim + 2 );

        if ( pAnim[0] == 255 )      // no animation data
            return true;

        int p = nOffset + 4;        // sizeof( mstudioanim_t )

        if ( nFlags & ( STUDIO_ANIM_RAWROT | STUDIO_ANIM_RAWROT2 | STUDIO_ANIM_RAWPOS ) )
        {
            if ( nFlags & STUDIO_ANIM_RAWROT )      // Quaternion48
            {
                if ( p + 6 > nSize ) return false;
                ConvertQuaternion48InPlace( pBase + p );
                p += 6;
            }
            if ( nFlags & STUDIO_ANIM_RAWROT2 )     // Quaternion64
            {
                if ( p + 8 > nSize ) return false;
                ConvertQuaternion64InPlace( pBase + p );
                p += 8;
            }
            // Vector48 is three float16, and a float16 holds its bits in a
            // plain unsigned short that Convert16bitFloatTo32bits picks apart
            // arithmetically. No bitfield, so a byteswap IS the conversion -
            // unlike the two above.
            if ( nFlags & STUDIO_ANIM_RAWPOS )      // Vector48: 3 float16
            {
                if ( p + 6 > nSize ) return false;
                for ( int k = 0; k < 3; ++k ) SwapInPlace16( pBase + p + k * 2 );
                p += 6;
            }
        }
        else
        {
            // The valueptr path. rotV is always read; posV sits one valueptr
            // further along only when ANIMROT is set - mirroring
            // mstudioanim_t::pPosV(), which indexes past pRotV() by exactly that
            // predicate. Getting this wrong shifts every RLE group after it.
            int nGroups = 0;

            const int nRotV = p;
            if ( nRotV + 6 > nSize ) return false;
            for ( int k = 0; k < 3; ++k )
            {
                if ( ReadLE16( pBase + nRotV + k * 2 ) != 0 ) ++nGroups;
                SwapInPlace16( pBase + nRotV + k * 2 );
            }
            int nRle = nRotV + 6;

            if ( nFlags & STUDIO_ANIM_ANIMPOS )
            {
                const int nPosV = nRotV +
                    ( ( nFlags & STUDIO_ANIM_ANIMROT ) ? 6 : 0 );
                if ( nPosV + 6 > nSize ) return false;
                for ( int k = 0; k < 3; ++k )
                {
                    if ( ReadLE16( pBase + nPosV + k * 2 ) != 0 ) ++nGroups;
                    SwapInPlace16( pBase + nPosV + k * 2 );
                }
                nRle = nPosV + 6;
            }

            // The RLE spans. Each group is a run of chunks: a two-byte header
            // (valid, total) then `valid` shorts, until `total` has accounted
            // for every frame.
            p = nRle;
            for ( int g = 0; g < nGroups; ++g )
            {
                int nEncoded = 0;
                while ( nEncoded < nTotalFrames )
                {
                    if ( p + 2 > nSize )
                        return false;

                    const unsigned char nValid = pBase[p];
                    const unsigned char nTotal = pBase[p + 1];
                    p += 2;

                    if ( p + nValid * 2 > nSize )
                        return false;
                    for ( int v = 0; v < nValid; ++v )
                        SwapInPlace16( pBase + p + v * 2 );
                    p += nValid * 2;

                    // total == 0 encodes no frames, so the vendored
                    // "encodedFrames += total" spins forever on it. Refuse
                    // instead - this is the shape of the original hang.
                    if ( nTotal == 0 )
                        return false;

                    nEncoded += nTotal;
                }
            }
        }

        if ( nNextOffset == 0 )
            return true;

        // Forward progress or nothing - see the guard note above.
        if ( nNextOffset < 0 )
            return false;

        nOffset += nNextOffset;
    }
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

    for ( int i = 0; i < g_AniFiles.Count(); ++i )
        delete g_AniFiles[i];
    g_AniFiles.Purge();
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
// Autoplay sequences - the ones a model plays with no one asking.
//
// Answered from the virtual model, which is where AppendModels accumulates them
// across the include chain, and 0 otherwise. The tools' version keeps a side
// table so a model without includes can still report its own autoplays; this
// port never calls CalcAutoplaySequences, so the honest answer for that case is
// "none" rather than machinery nothing exercises.
//
// It exists at all because removing tier3's studiohdrstub.cpp to resolve the
// duplicate definitions took this one with it, and studio.cpp declares it.
//-----------------------------------------------------------------------------
int studiohdr_t::GetAutoplayList( unsigned short **pAutoplayList ) const
{
    virtualmodel_t *pVModel = GetVirtualModel();
    if ( !pVModel )
        return 0;

    if ( pAutoplayList && pVModel->m_autoplaySequences.Count() )
        *pAutoplayList = pVModel->m_autoplaySequences.Base();

    return pVModel->m_autoplaySequences.Count();
}

//-----------------------------------------------------------------------------
// Map an external .ani animation block. i is 1-based; block 0 means the data is
// inline in the .mdl and this is not called for it.
//
// This is the one place the "swap the whole file with StudioByteSwap" approach
// does not reach, so the body below is port-owned: read the .ani once, cache it
// whole, and swap one block's animations in place the first time that block is
// asked for. See docs/WORLD.md 9.10.11. The rest of this note is why
// StudioByteSwap could not do it, which is worth keeping because the obvious
// call is the wrong one and fails slowly rather than loudly.
//
// The obvious body is the same shape as FindOrLoadGroupFile: read the .ani,
// hand it to StudioByteSwap::ByteswapANI, cache it. Measured on device, that
// call never returned - 75 seconds of silence on female_shared.ani, with the
// model's own load having taken 12 ms.
//
// WHY, established by instrumenting the swapper on device: ByteswapANI is the
// only entry point that takes an EXTERNAL studiohdr_t, and in this port that
// header is native while the .ani payload beside it is still foreign.
// StudioByteSwap has one flag for both (g_bNativeSrc, via SourceIsNative), so
// neither setting is correct:
//
//   false - SrcNative() swaps pAnimDesc->numframes, which is already native.
//           numframes 1 reads as 0x01000000 and the RLE loop runs 16M times.
//   true  - numframes is then right, but SrcNative() stops swapping the .ani's
//           own mstudioanim_t::nextoffset, so the chain walk advances by a
//           byte-swapped offset and wanders. Traced: RLE headers decay from
//           valid=15 total=17 to valid=249 total=229 as it drifts.
//
// The same ByteswapAnimData works correctly when ByteswapMDLFile calls it for
// animations inline in a .mdl, where both operands are foreign and agree
// (traced: valid=1 total=101, terminating). So this is not a bug in Valve's
// code - it is an assumption. The offline pipeline runs little-endian reading
// little-endian files, where everything is host-native and the question never
// comes up. Passing a foreign header instead does not help either:
// ByteswapANIFile reads numlocalanim/animblock/datastart RAW, without
// SrcNative, so those need it native.
//
// So the fix was a port-owned swap of the animations in one block, with the two
// operands treated separately - SwapAnimationData above. Valve's decode
// (ExtractAnimValue, CalcBoneQuaternion, InitPose/CalcPose) applies unchanged.
//
// Returning NULL is still a supported answer for a block that will not open:
// mstudioanimdesc_t::pAnim treats a missing block as "not resident" and walks
// back to an earlier section. That fallback is quiet, which is worth knowing -
// a section whose block never arrives does not fail, it decodes as the bind
// pose, and nothing in the anim census says so. See docs/WORLD.md 9.18.
//-----------------------------------------------------------------------------
byte *studiohdr_t::GetAnimBlock( int i ) const
{
    if ( i <= 0 || i >= numanimblocks || szanimblocknameindex == 0 )
        return NULL;

    const char *pszAni = pszAnimBlockName();
    if ( !pszAni || !pszAni[0] )
        return NULL;

    // Block names carry both separators and mixed case - female_shared's reads
    // "models/Humans\female_shared.ani" - so normalise before the cache lookup.
    char szPath[MAX_PATH];
    V_strncpy( szPath, pszAni, sizeof( szPath ) );
    V_FixSlashes( szPath, '/' );
    V_strlower( szPath );

    AniFile_t *pAni = NULL;
    for ( int a = 0; a < g_AniFiles.Count(); ++a )
    {
        if ( !V_stricmp( g_AniFiles[a]->m_Path.Get(), szPath ) )
        {
            pAni = g_AniFiles[a];
            break;
        }
    }

    if ( !pAni )
    {
        // Cached even on failure, so a missing library is reported once rather
        // than retried for every bone of every sequence.
        pAni = new AniFile_t;
        pAni->m_Path.Set( szPath );
        g_AniFiles.AddToTail( pAni );

        if ( !ReadWholeFile( szPath, pAni->m_Data ) )
        {
            Warning( "HL2U: studio: could not open anim block file %s\n", szPath );
            pAni->m_Data.RemoveAll();
            return NULL;
        }

        pAni->m_BlockSwapped.SetCount( numanimblocks );
        for ( int b = 0; b < numanimblocks; ++b )
            pAni->m_BlockSwapped[b] = false;

        Msg( "HL2U: studio: anim library %s (%d KiB, %d block(s))\n",
             szPath, pAni->m_Data.Count() / 1024, numanimblocks );
    }

    if ( pAni->m_Data.Count() == 0 )
        return NULL;

    // Swap this block, once. Everything addressing the animation - the animdesc,
    // its sections, the block's datastart - is read from the native .mdl; only
    // the payload inside m_Data is treated as little-endian.
    if ( pAni->m_BlockSwapped.IsValidIndex( i ) && !pAni->m_BlockSwapped[i] )
    {
        pAni->m_BlockSwapped[i] = true;

        const int nStart = pAnimBlock( i )->datastart;
        const int nSize  = pAni->m_Data.Count();
        unsigned char *pBase = pAni->m_Data.Base();

        int nSwapped = 0, nRejected = 0;

        for ( int a = 0; a < numlocalanim; ++a )
        {
            const mstudioanimdesc_t *pDesc = pLocalAnimdesc( a );

            if ( pDesc->sectionframes == 0 )
            {
                if ( pDesc->animblock != i )
                    continue;
                if ( SwapAnimationData( pDesc, 0, pBase, nSize,
                                        nStart + pDesc->animindex ) )
                    ++nSwapped;
                else
                    ++nRejected;
            }
            else
            {
                // A sectioned animation stores each section's block and offset
                // separately, so only the sections landing in this block are
                // swapped now. @idle_subtle has 11 of them.
                const int nSections =
                    pDesc->numframes / pDesc->sectionframes + 2;
                for ( int s = 0; s < nSections; ++s )
                {
                    if ( pDesc->pSection( s )->animblock != i )
                        continue;
                    if ( SwapAnimationData( pDesc, s, pBase, nSize,
                                            nStart + pDesc->pSection( s )->animindex ) )
                        ++nSwapped;
                    else
                        ++nRejected;
                }
            }
        }

        if ( nRejected )
        {
            Warning( "HL2U: studio: %s block %d - %d animation(s) swapped, "
                     "%d refused as malformed\n", szPath, i, nSwapped, nRejected );
        }
    }

    return pAni->m_Data.Base() + pAnimBlock( i )->datastart;
}
