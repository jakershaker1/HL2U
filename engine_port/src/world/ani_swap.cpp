//=============================================================================
// ani_swap.cpp - see ani_swap.h.
//
// Moved here from src/world/studio_glue.cpp when that file was retired
// (docs/ENGINE_BRINGUP.md 9.8): SwapAnimationData and its helpers are
// verbatim; what changed is the caller. The flat cache kept each .ani whole
// and swapped a block the first time studiohdr_t::GetAnimBlock asked for it,
// with a per-block "already swapped" flag. CMDLCache reads one block at a time
// ([datastart, dataend)) and calls SwapAnimBlock on it once, before caching
// it, so the walk below is bounded by the block and needs no flag.
//=============================================================================

#include "ani_swap.h"

#include "studio.h"

#include "tier0/dbg.h"
#include "tier0/platform.h"

#include <string.h>

namespace
{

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

} // anonymous namespace

namespace world
{

//-----------------------------------------------------------------------------
int SwapAnimBlock( const studiohdr_t *pHdr, int iBlock,
                   unsigned char *pBlock, int nBlockSize )
{
    if ( !pHdr || !pBlock || nBlockSize <= 0 || iBlock <= 0 )
        return 0;

    int nSwapped = 0, nRejected = 0;

    for ( int a = 0; a < pHdr->numlocalanim; ++a )
    {
        const mstudioanimdesc_t *pDesc = pHdr->pLocalAnimdesc( a );

        if ( pDesc->sectionframes == 0 )
        {
            if ( pDesc->animblock != iBlock )
                continue;
            if ( SwapAnimationData( pDesc, 0, pBlock, nBlockSize,
                                    pDesc->animindex ) )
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
                if ( pDesc->pSection( s )->animblock != iBlock )
                    continue;
                if ( SwapAnimationData( pDesc, s, pBlock, nBlockSize,
                                        pDesc->pSection( s )->animindex ) )
                    ++nSwapped;
                else
                    ++nRejected;
            }
        }
    }

    if ( nRejected )
    {
        Warning( "HL2U: studio: %s (%s) block %d - %d animation(s) swapped, "
                 "%d refused as malformed\n", pHdr->pszName(),
                 pHdr->pszAnimBlockName(), iBlock, nSwapped, nRejected );
    }

    return nRejected;
}

} // namespace world
