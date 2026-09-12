//=============================================================================
// mdl_anim.cpp - decode one frame of a Half-Life 2 animation and bake it.
//
// Ported from scratchpad/anim_probe.py, which decoded the same frame on the
// host and checked the result against what a standing human has to look like:
// pelvis near z=37, head near z=62, feet near z=4. Getting those numbers there
// first is what made this a transcription rather than an investigation.
//=============================================================================

#include "mdl_anim.h"
#include "mdl_load.h"

#include "studio.h"
#include "filesystem.h"
#include "mathlib/mathlib.h"
#include "tier0/dbg.h"
#include "tier1/strtools.h"
#include "tier1/byteswap.h"
#include "tier1/utlbuffer.h"

#include <math.h>
#include <string.h>

namespace world
{

namespace
{

//-----------------------------------------------------------------------------
// Everything on disk is little-endian, as always.
//-----------------------------------------------------------------------------
CByteswap &AnimSwapper()
{
    static CByteswap s_Swap;
    static bool s_bInit = false;
    if ( !s_bInit )
    {
        s_Swap.SetTargetBigEndian( false );
        s_bInit = true;
    }
    return s_Swap;
}

int AnimInt( const void *p )
{
    int v;
    memcpy( &v, p, sizeof( v ) );
    AnimSwapper().SwapBufferToTargetEndian< int >( &v );
    return v;
}

short AnimShort( const void *p )
{
    short v;
    memcpy( &v, p, sizeof( v ) );
    AnimSwapper().SwapBufferToTargetEndian< short >( &v );
    return v;
}

unsigned short AnimUShort( const void *p )
{
    return (unsigned short)AnimShort( p );
}

float AnimFloat( const void *p )
{
    float v;
    memcpy( &v, p, sizeof( v ) );
    AnimSwapper().SwapBufferToTargetEndian< float >( &v );
    return v;
}

//-----------------------------------------------------------------------------
// The compressed value types, unpacked by hand rather than by struct.
//
// Valve declares Quaternion48 and Quaternion64 as bitfields. Bitfield layout
// is implementation-defined and differs between the little-endian compiler
// that wrote these files and the big-endian one reading them, so casting a
// struct over the bytes would produce plausible nonsense. Reading the bytes
// and shifting is the only portable way.
//-----------------------------------------------------------------------------
float HalfToFloat( unsigned short h )
{
    const int nSign = ( h >> 15 ) & 1;
    const int nExp = ( h >> 10 ) & 0x1F;
    const int nMant = h & 0x3FF;

    float flValue;
    if ( nExp == 0 )
    {
        flValue = ( nMant / 1024.0f ) * 6.103515625e-05f;   // 2^-14
    }
    else if ( nExp == 31 )
    {
        flValue = 0.0f;    // inf/nan: no sane value, and none appears in HL2
    }
    else
    {
        flValue = ( 1.0f + nMant / 1024.0f ) * powf( 2.0f, (float)( nExp - 15 ) );
    }

    return nSign ? -flValue : flValue;
}

Quaternion Quat48( const unsigned char *p )
{
    const unsigned short x = AnimUShort( p );
    const unsigned short y = AnimUShort( p + 2 );
    const unsigned short zw = AnimUShort( p + 4 );

    const int nWNeg = ( zw >> 15 ) & 1;
    const int z = zw & 0x7FFF;

    Quaternion q;
    q.x = ( (int)x - 32768 ) * ( 1.0f / 32768.0f );
    q.y = ( (int)y - 32768 ) * ( 1.0f / 32768.0f );
    q.z = ( z - 16384 ) * ( 1.0f / 16384.0f );

    float flW = 1.0f - q.x * q.x - q.y * q.y - q.z * q.z;
    flW = ( flW > 0.0f ) ? sqrtf( flW ) : 0.0f;
    q.w = nWNeg ? -flW : flW;
    return q;
}

Quaternion Quat64( const unsigned char *p )
{
    // 21 bits each for x, y, z and one sign bit for w, packed little-endian.
    unsigned int lo = (unsigned int)( p[0] ) | ( (unsigned int)p[1] << 8 ) |
                      ( (unsigned int)p[2] << 16 ) | ( (unsigned int)p[3] << 24 );
    unsigned int hi = (unsigned int)( p[4] ) | ( (unsigned int)p[5] << 8 ) |
                      ( (unsigned int)p[6] << 16 ) | ( (unsigned int)p[7] << 24 );

    const unsigned int x = lo & 0x1FFFFF;
    const unsigned int y = ( ( lo >> 21 ) | ( hi << 11 ) ) & 0x1FFFFF;
    const unsigned int z = ( hi >> 10 ) & 0x1FFFFF;
    const unsigned int nWNeg = ( hi >> 31 ) & 1;

    Quaternion q;
    q.x = ( (int)x - 1048576 ) * ( 1.0f / 1048576.5f );
    q.y = ( (int)y - 1048576 ) * ( 1.0f / 1048576.5f );
    q.z = ( (int)z - 1048576 ) * ( 1.0f / 1048576.5f );

    float flW = 1.0f - q.x * q.x - q.y * q.y - q.z * q.z;
    flW = ( flW > 0.0f ) ? sqrtf( flW ) : 0.0f;
    q.w = nWNeg ? -flW : flW;
    return q;
}

Vector Vec48( const unsigned char *p )
{
    return Vector( HalfToFloat( AnimUShort( p ) ),
                   HalfToFloat( AnimUShort( p + 2 ) ),
                   HalfToFloat( AnimUShort( p + 4 ) ) );
}

//-----------------------------------------------------------------------------
// ExtractAnimValue, at frame 0 only.
//
// The general form walks run-length spans to reach a frame. Frame 0 is always
// inside the first span, so the walk collapses to reading its first value -
// which is the whole reason this only bakes one frame.
//-----------------------------------------------------------------------------
float ExtractFrame0( const unsigned char *pBase, int nOffset, int nLimit )
{
    if ( nOffset <= 0 || nOffset + 4 > nLimit )
        return 0.0f;

    const unsigned char *p = pBase + nOffset;
    const int nValid = p[0];
    const int nTotal = p[1];
    if ( nTotal == 0 )
        return 0.0f;

    const int nIndex = ( nValid > 0 ) ? 1 : nValid;
    return (float)AnimShort( p + nIndex * 2 );
}

//-----------------------------------------------------------------------------
// Per-bone animation flags. From studio.h:660 - read, not recalled. The host
// probe had three of these wrong on the first attempt, which decoded the
// pelvis to the origin and made a working decoder look broken.
//-----------------------------------------------------------------------------
enum
{
    ANIM_RAWPOS  = 0x01,
    ANIM_RAWROT  = 0x02,
    ANIM_ANIMPOS = 0x04,
    ANIM_ANIMROT = 0x08,
    ANIM_DELTA   = 0x10,
    ANIM_RAWROT2 = 0x20,
};

// Sizes of the studio structures walked here. Named rather than sizeof'd
// because the on-disk layout is what matters, not what this compiler packs.
const int kSeqDescSize  = 212;
const int kAnimDescSize = 100;
const int kBoneSize     = 216;

// studiohdr_t field offsets, all verified against studio.h rather than
// assumed. numincludemodels was guessed wrong once at 260, which is
// numflexdesc, and produced a list of plausible-looking garbage names.
const int kHdrNumBones       = 156;
const int kHdrNumLocalAnim   = 180;
const int kHdrNumLocalSeq    = 188;
const int kHdrNumAnimBlocks  = 352;

//-----------------------------------------------------------------------------
// One decoded local transform.
//-----------------------------------------------------------------------------
struct LocalPose_t
{
    Quaternion m_Quat;
    Vector     m_vPos;
    bool       m_bSet;
};

//-----------------------------------------------------------------------------
// The sequences worth standing in, most preferred first.
//
// Deliberately a short list of generic idles rather than anything clever. A
// character in a queue at a checkpoint and a character standing in a room want
// the same thing from this port, which has no notion of either.
//-----------------------------------------------------------------------------
const char *kPreferredSequences[] =
{
    "idle_subtle",
    "idle_all_01",
    "Idle01",
    "idle_angry",
    "idle",
};

//-----------------------------------------------------------------------------
// A loaded include model, kept only for the duration of ApplyIdlePose.
//
// Cached by path because every female citizen includes the same
// female_shared.mdl, and its .ani is 1.4 MB - loading it fifteen times would
// be the whole saving of this feature spent on nothing.
//-----------------------------------------------------------------------------
struct AnimFile_t
{
    CUtlString  m_Path;
    CUtlBuffer  m_Mdl;
    CUtlBuffer  m_Ani;
    bool        m_bHaveAni;
};

CUtlVector< AnimFile_t * > g_AnimCache;

int g_nModelsPosed = 0;
int g_nModelsUnposed = 0;

// Posing off, leaving every skeleton in its bind pose.
//
// The third leg of the A/B. "noskin" answers whether the picture changes when
// the bone path is used at all; this answers whether it changes when the bones
// are MOVED. Without both, a fault anywhere between the animation decoder and
// the vertex shader looks identical.
bool g_bPoseEnabled = true;

//-----------------------------------------------------------------------------
AnimFile_t *LoadAnimFile( IFileSystem *pFileSystem, const char *pszPath )
{
    for ( int i = 0; i < g_AnimCache.Count(); ++i )
    {
        if ( !Q_stricmp( g_AnimCache[i]->m_Path.Get(), pszPath ) )
            return g_AnimCache[i];
    }

    AnimFile_t *pFile = new AnimFile_t;
    pFile->m_Path.Set( pszPath );
    pFile->m_bHaveAni = false;

    if ( !pFileSystem->ReadFile( pszPath, "GAME", pFile->m_Mdl ) )
    {
        delete pFile;
        return NULL;
    }

    // The .ani sits beside the .mdl under the same stem. Its absence is not
    // fatal - a model whose animations are all in blocks simply cannot be
    // posed, and says so.
    char szAni[MAX_PATH];
    V_strncpy( szAni, pszPath, sizeof( szAni ) );
    V_SetExtension( szAni, ".ani", sizeof( szAni ) );
    pFile->m_bHaveAni = pFileSystem->ReadFile( szAni, "GAME", pFile->m_Ani );

    g_AnimCache.AddToTail( pFile );
    return pFile;
}

void FreeAnimCache()
{
    for ( int i = 0; i < g_AnimCache.Count(); ++i )
        delete g_AnimCache[i];
    g_AnimCache.Purge();
}

//-----------------------------------------------------------------------------
// Find a sequence by name and return the animation it points at, or -1.
//-----------------------------------------------------------------------------
int FindSequenceAnim( const unsigned char *pMdl, int nSize, const char *pszName,
                      const char **ppszFound )
{
    const int nSeqs = AnimInt( pMdl + kHdrNumLocalSeq );
    const int nSeqIdx = AnimInt( pMdl + kHdrNumLocalSeq + 4 );

    if ( nSeqs <= 0 || nSeqIdx <= 0 ||
         nSeqIdx + nSeqs * kSeqDescSize > nSize )
        return -1;

    for ( int i = 0; i < nSeqs; ++i )
    {
        const unsigned char *pSeq = pMdl + nSeqIdx + i * kSeqDescSize;
        const int nLabel = AnimInt( pSeq + 4 );
        if ( nLabel == 0 )
            continue;

        const char *pszLabel = (const char *)( pSeq + nLabel );
        if ( Q_stricmp( pszLabel, pszName ) )
            continue;

        // animindexindex points at an array of shorts, one per blend. Only
        // the first is wanted: a blend is a function of pose parameters this
        // port does not have.
        const int nAnimIdxIdx = AnimInt( pSeq + 60 );
        if ( nAnimIdxIdx == 0 )
            continue;

        if ( ppszFound )
            *ppszFound = pszLabel;
        return AnimShort( pSeq + nAnimIdxIdx );
    }

    return -1;
}

//-----------------------------------------------------------------------------
// Decode frame 0 of one animation into the animation model's own bone space.
//
// Returns the number of bones the animation actually carried. Bones it does
// not mention keep their bind transform, which is correct - an animation only
// stores what it changes.
//-----------------------------------------------------------------------------
int DecodeFrameZero( const AnimFile_t *pFile, int nAnim,
                     const CUtlVector< ModelBone_t > &animBones,
                     CUtlVector< LocalPose_t > &out )
{
    const unsigned char *pMdl = (const unsigned char *)pFile->m_Mdl.Base();
    const int nMdlSize = pFile->m_Mdl.TellMaxPut();

    const int nAnims = AnimInt( pMdl + kHdrNumLocalAnim );
    const int nAnimIdx = AnimInt( pMdl + kHdrNumLocalAnim + 4 );
    if ( nAnim < 0 || nAnim >= nAnims )
        return 0;

    const unsigned char *pDesc = pMdl + nAnimIdx + nAnim * kAnimDescSize;
    int nBlock = AnimInt( pDesc + 52 );
    int nIndex = AnimInt( pDesc + 56 );
    const int nSectionIdx = AnimInt( pDesc + 80 );
    const int nSectionFrames = AnimInt( pDesc + 84 );

    // A sectioned animation keeps its frame data in per-section blocks, and
    // the section's block and offset REPLACE the description's own. Frame 0
    // is in section 0. Missing this reads the animation description's stale
    // fields, which on idle_subtle are a negative offset into nothing.
    if ( nSectionFrames != 0 && nSectionIdx != 0 )
    {
        nBlock = AnimInt( pDesc + nSectionIdx );
        nIndex = AnimInt( pDesc + nSectionIdx + 4 );
    }

    const unsigned char *pSrc = NULL;
    int nSrcSize = 0;
    int nBase = 0;

    if ( nBlock == 0 )
    {
        pSrc = pDesc;
        nSrcSize = nMdlSize - (int)( pDesc - pMdl );
        nBase = nIndex;
    }
    else
    {
        if ( !pFile->m_bHaveAni )
            return 0;

        const int nBlocks = AnimInt( pMdl + kHdrNumAnimBlocks );
        const int nBlockIdx = AnimInt( pMdl + kHdrNumAnimBlocks + 4 );
        if ( nBlock < 0 || nBlock >= nBlocks || nBlockIdx <= 0 )
            return 0;

        const int nStart = AnimInt( pMdl + nBlockIdx + nBlock * 8 );
        const int nEnd = AnimInt( pMdl + nBlockIdx + nBlock * 8 + 4 );

        pSrc = (const unsigned char *)pFile->m_Ani.Base();
        nSrcSize = pFile->m_Ani.TellMaxPut();
        if ( nStart < 0 || nEnd > nSrcSize || nStart >= nEnd )
            return 0;

        nBase = nStart + nIndex;
    }

    if ( nBase < 0 || nBase + 4 > nSrcSize )
        return 0;

    out.SetCount( animBones.Count() );
    for ( int i = 0; i < out.Count(); ++i )
        out[i].m_bSet = false;

    // The per-bone chain: each entry names its bone and the byte offset of the
    // next, ending at offset zero.
    int nWalked = 0;
    int nPos = nBase;

    while ( nWalked < animBones.Count() + 4 && nPos + 4 <= nSrcSize )
    {
        const unsigned char *p = pSrc + nPos;
        const int nBone = p[0];
        const int nFlags = p[1];
        const int nNext = AnimShort( p + 2 );

        if ( nBone >= animBones.Count() )
            break;

        const ModelBone_t &bd = animBones[nBone];
        const unsigned char *pData = p + 4;
        const int nDataOfs = nPos + 4;

        //---------------------------------------------------------------------
        // Rotation.
        //---------------------------------------------------------------------
        Quaternion q = bd.m_Quat;

        if ( ( nFlags & ANIM_RAWROT ) && nDataOfs + 6 <= nSrcSize )
        {
            q = Quat48( pData );
        }
        else if ( ( nFlags & ANIM_RAWROT2 ) && nDataOfs + 8 <= nSrcSize )
        {
            q = Quat64( pData );
        }
        else if ( ( nFlags & ANIM_ANIMROT ) && nDataOfs + 6 <= nSrcSize )
        {
            RadianEuler ang;
            for ( int a = 0; a < 3; ++a )
            {
                const int nOfs = AnimShort( pData + a * 2 );
                ang[a] = ExtractFrame0( pData, nOfs, nSrcSize - nDataOfs ) *
                         bd.m_vRotScale[a];
                if ( !( nFlags & ANIM_DELTA ) )
                    ang[a] += bd.m_vRot[a];
            }
            AngleQuaternion( ang, q );
        }

        //---------------------------------------------------------------------
        // Position. The raw form sits after whichever raw rotation preceded
        // it, which is why the two offsets are computed and not assumed.
        //---------------------------------------------------------------------
        Vector vPos = bd.m_vPos;

        int nPosOfs = nDataOfs;
        if ( nFlags & ANIM_RAWROT )
            nPosOfs += 6;
        if ( nFlags & ANIM_RAWROT2 )
            nPosOfs += 8;

        if ( ( nFlags & ANIM_RAWPOS ) && nPosOfs + 6 <= nSrcSize )
        {
            vPos = Vec48( pSrc + nPosOfs );
        }
        else if ( nFlags & ANIM_ANIMPOS )
        {
            const int nPvOfs = nDataOfs + ( ( nFlags & ANIM_ANIMROT ) ? 6 : 0 );
            if ( nPvOfs + 6 <= nSrcSize )
            {
                const unsigned char *pPv = pSrc + nPvOfs;
                for ( int a = 0; a < 3; ++a )
                {
                    const int nOfs = AnimShort( pPv + a * 2 );
                    vPos[a] = ExtractFrame0( pPv, nOfs, nSrcSize - nPvOfs ) *
                              bd.m_vPosScale[a];
                    if ( !( nFlags & ANIM_DELTA ) )
                        vPos[a] += bd.m_vPos[a];
                }
            }
        }

        out[nBone].m_Quat = q;
        out[nBone].m_vPos = vPos;
        out[nBone].m_bSet = true;
        ++nWalked;

        if ( nNext == 0 )
            break;
        nPos += nNext;
    }

    return nWalked;
}

//-----------------------------------------------------------------------------
// Read a model's bone list out of a raw MDL buffer.
//-----------------------------------------------------------------------------
void ReadBones( const unsigned char *pMdl, int nSize,
                CUtlVector< ModelBone_t > &out )
{
    out.RemoveAll();

    const int nBones = AnimInt( pMdl + kHdrNumBones );
    const int nBoneIdx = AnimInt( pMdl + kHdrNumBones + 4 );
    if ( nBones <= 0 || nBones > 256 ||
         nBoneIdx + nBones * kBoneSize > nSize )
        return;

    out.SetCount( nBones );
    for ( int i = 0; i < nBones; ++i )
    {
        const unsigned char *p = pMdl + nBoneIdx + i * kBoneSize;
        ModelBone_t &b = out[i];

        const int nName = AnimInt( p );
        if ( nName != 0 )
            b.m_Name.Set( (const char *)( p + nName ) );

        b.m_nParent = AnimInt( p + 4 );
        b.m_vPos.Init( AnimFloat( p + 32 ), AnimFloat( p + 36 ), AnimFloat( p + 40 ) );
        b.m_Quat.Init( AnimFloat( p + 44 ), AnimFloat( p + 48 ),
                       AnimFloat( p + 52 ), AnimFloat( p + 56 ) );
        b.m_vRot.Init( AnimFloat( p + 60 ), AnimFloat( p + 64 ), AnimFloat( p + 68 ) );
        b.m_vPosScale.Init( AnimFloat( p + 72 ), AnimFloat( p + 76 ), AnimFloat( p + 80 ) );
        b.m_vRotScale.Init( AnimFloat( p + 84 ), AnimFloat( p + 88 ), AnimFloat( p + 92 ) );
    }
}

//-----------------------------------------------------------------------------
// Try one include model against one base model. Returns true if it posed it.
//-----------------------------------------------------------------------------
bool TryPose( IFileSystem *pFileSystem, CStudioModel *pModel,
              const char *pszAnimPath )
{
    AnimFile_t *pFile = LoadAnimFile( pFileSystem, pszAnimPath );
    if ( !pFile )
        return false;

    const unsigned char *pMdl = (const unsigned char *)pFile->m_Mdl.Base();
    const int nSize = pFile->m_Mdl.TellMaxPut();
    if ( !pMdl || nSize < 512 )
        return false;

    CUtlVector< ModelBone_t > animBones;
    ReadBones( pMdl, nSize, animBones );
    if ( animBones.Count() == 0 )
        return false;

    int nAnim = -1;
    const char *pszSeq = NULL;
    for ( int i = 0;
          i < (int)( sizeof( kPreferredSequences ) / sizeof( kPreferredSequences[0] ) );
          ++i )
    {
        nAnim = FindSequenceAnim( pMdl, nSize, kPreferredSequences[i], &pszSeq );
        if ( nAnim >= 0 )
            break;
    }

    if ( nAnim < 0 )
        return false;

    CUtlVector< LocalPose_t > pose;
    const int nPosed = DecodeFrameZero( pFile, nAnim, animBones, pose );
    if ( nPosed == 0 )
        return false;

    //-------------------------------------------------------------------------
    // Map the animation's skeleton onto this model's, by name.
    //
    // The two are not the same size and never were: female_07 has 72 bones,
    // female_shared has 56. The 16 extra are procedural helpers - Trapezius,
    // Ulna, Bicep, Pectoral - driven by rules rather than animation data, so
    // they keep their bind transform and stay attached because they are
    // children of bones that did move.
    //-------------------------------------------------------------------------
    int nApplied = 0;
    for ( int a = 0; a < animBones.Count(); ++a )
    {
        if ( !pose[a].m_bSet || animBones[a].m_Name.IsEmpty() )
            continue;

        for ( int b = 0; b < pModel->m_Bones.Count(); ++b )
        {
            if ( Q_stricmp( pModel->m_Bones[b].m_Name.Get(),
                            animBones[a].m_Name.Get() ) )
                continue;

            pModel->m_Bones[b].m_vPos = pose[a].m_vPos;
            pModel->m_Bones[b].m_Quat = pose[a].m_Quat;
            ++nApplied;
            break;
        }
    }

    if ( nApplied == 0 )
        return false;

    // Rebuild model space from the new locals, parent before child.
    for ( int b = 0; b < pModel->m_Bones.Count(); ++b )
    {
        ModelBone_t &bone = pModel->m_Bones[b];

        matrix3x4_t local;
        QuaternionMatrix( bone.m_Quat, bone.m_vPos, local );

        if ( bone.m_nParent < 0 || bone.m_nParent >= b )
        {
            bone.m_PosedToModel = local;
        }
        else
        {
            ConcatTransforms( pModel->m_Bones[bone.m_nParent].m_PosedToModel,
                              local, bone.m_PosedToModel );
        }
    }

    char szWhat[128];
    V_snprintf( szWhat, sizeof( szWhat ), "%s (%d/%d bones)",
                pszSeq ? pszSeq : "?", nApplied, pModel->m_Bones.Count() );
    pModel->m_PoseName.Set( szWhat );
    return true;
}

} // namespace

//-----------------------------------------------------------------------------
void SetPoseEnabled( bool bEnabled )
{
    g_bPoseEnabled = bEnabled;
}

//-----------------------------------------------------------------------------
void ApplyIdlePose( IFileSystem *pFileSystem )
{
    g_nModelsPosed = 0;
    g_nModelsUnposed = 0;

    if ( !pFileSystem || !g_bPoseEnabled )
        return;

    for ( int i = 0; i < ModelCacheCount(); ++i )
    {
        CStudioModel *pModel = MutableCachedModel( i );
        if ( !pModel || pModel->m_Bones.Count() <= 1 )
            continue;

        bool bPosed = false;
        for ( int inc = 0; inc < pModel->m_IncludeModels.Count() && !bPosed; ++inc )
        {
            bPosed = TryPose( pFileSystem, pModel,
                              pModel->m_IncludeModels[inc].Get() );
        }

        if ( bPosed )
            ++g_nModelsPosed;
        else
            ++g_nModelsUnposed;
    }

    // The include models are only needed while decoding. Holding
    // female_shared.ani at 1.4 MB for the rest of the session would spend the
    // memory this port does not have on data already baked into 72 matrices.
    FreeAnimCache();
}

//-----------------------------------------------------------------------------
void ReportPoses()
{
    Msg( "HL2U: anim: posing %s - %d model(s) posed, %d left in the bind pose\n",
         g_bPoseEnabled ? "ON" : "off", g_nModelsPosed, g_nModelsUnposed );

    int nShown = 0;
    for ( int i = 0; i < ModelCacheCount() && nShown < 6; ++i )
    {
        const CStudioModel *pModel = CachedModel( i );
        if ( !pModel || pModel->m_PoseName.IsEmpty() )
            continue;

        Msg( "HL2U: anim:   %s -> %s\n", pModel->m_Name.Get(),
             pModel->m_PoseName.Get() );
        ++nShown;
    }
}

} // namespace world
