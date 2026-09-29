//=============================================================================
// mdl_anim.cpp - pose a skeleton from a Half-Life 2 animation.
//
// This file used to be 695 lines: a hand-rolled Quaternion48/64 and Vector48
// unpacker, a frame-0 RLE extractor, an animation-block walker, and a
// match-bones-by-name remapper for $includemodel skeletons. Every one of those
// is a worse copy of something the vendored tree already ships - see
// docs/WORLD.md section 9.10.6.
//
// What replaced them:
//
//   Quaternion48 / Quaternion64 / Vector48   mathlib/compressed_vector.h
//   the frame-0 RLE extractor                ExtractAnimValue (bone_setup.cpp)
//   the animation-block walk                 studiohdr_t::GetAnimBlock
//   bone remap by name across $includemodel  virtualmodel_t (studio.cpp)
//   the decode itself                        InitPose / AccumulatePose
//
// So this is now what it should always have been: pick a sequence, ask
// bone_setup for the pose, bake the result. What that buys over the hand-rolled
// version is the procedural bones it left at bind, every compression format
// rather than the three that happened to appear, and a path that can decode any
// frame rather than only frame 0.
//
// Still deliberately one frame, baked once at load. Nothing here plays or
// blends - there is no game DLL, no AI and no think, so a character stands in an
// idle rather than performing one. Same scope as before; only the decoder
// underneath it changed.
//=============================================================================

#include "mdl_anim.h"
#include "mdl_load.h"

#include "studio.h"
#include "bone_setup.h"
#include "datacache/imdlcache.h"
#include "tier3/tier3.h"

#include "mathlib/mathlib.h"
#include "tier0/dbg.h"
#include "tier1/strtools.h"

#include <string.h>

namespace world
{

namespace
{

bool g_bPoseEnabled = true;
int  g_nModelsPosed = 0;
int  g_nModelsUnposed = 0;

//-----------------------------------------------------------------------------
// Which models were declined, and why.
//
// A bare count ("1 left in the bind pose") says something is wrong and nothing
// about what, which is the failure mode this port spends most of its debugging
// on. A skeletal model that never gets posed is usually one of three specific
// things, and they want different responses: a header that would not load is a
// content or path fault, no sequences means the $includemodel chain did not
// resolve, and no idle means the preference list needs a name adding. Naming
// the model and the reason turns all three into one-line answers.
//-----------------------------------------------------------------------------
struct Unposed_t
{
    CUtlString m_Name;
    const char *m_pszWhy;
};

CUtlVector< Unposed_t > g_Unposed;

//-----------------------------------------------------------------------------
// One model that is being animated, with everything the per-frame decode needs
// already resolved.
//
// Kept because almost none of the work in ApplyIdlePose is per-frame work.
// Finding the header, building the CStudioHdr - which pulls the $includemodel
// chain through virtualmodel_t and merges 597 sequences on a citizen - and
// choosing the idle are all answers that do not change while the map is
// loaded. What changes each frame is the cycle, and what has to be redone is
// the decode and the matrix build.
//
// The CStudioHdr is heap-allocated and kept rather than constructed per frame
// for exactly that reason; the headers it points into are resident in the
// engine's model cache (g_pMDLCache) for the life of the map - each
// CStudioModel holds a reference until UnloadModels.
//-----------------------------------------------------------------------------
struct PosedModel_t
{
    CStudioModel *m_pModel;
    CStudioHdr   *m_pStudio;
    int           m_nSeq;
    float         m_flCycle;        // 0..1
    float         m_flCyclesPerSec; // 1 / duration
    float         m_flPoseChecksum;
};

CUtlVector< PosedModel_t > g_Posed;

// Wall-clock seconds at the last advance, so a frame hitch does not teleport
// the animation and a paused frame does not rewind it.
double g_flLastAdvance = 0.0;

// Whether the idle actually plays, as opposed to standing at cycle 0.
bool g_bAnimateEnabled = true;

double g_flAnimMs = 0.0;
int g_nPoseChanges = 0;
float g_flMaxBoneStep = 0.0f;

// The same step, for the MOST RECENT decode pass only.
//
// Every census in this file is a running maximum, which answers "did this ever
// happen" and cannot answer "is it happening now" - and the two readings differ
// by the whole bug. One bone that jumps 32 units on the first decode and then
// stands still reports exactly the same peak as a skeleton that moves 32 units
// every frame, and the run peak was read as the second when it was the first.
// A per-pass number separates them, and the bone count beside it separates
// "one bone twitches" from "the skeleton moves".
float g_flLastStep = 0.0f;
int   g_nLastMovingBones = 0;

// Per-instance phase (BuildInstancePose): what the draw spent on it. Summed
// from one AdvancePoses to the next - one frame's draws - then latched there,
// because the draw that follows the report would otherwise have reset it.
int    g_nInstancePoses = 0;
double g_flInstanceMs = 0.0;
int    g_nLastInstancePoses = 0;
double g_flLastInstanceMs = 0.0;

// BuildInstancePose's output. Scratch, like g_BoneToModel below.
matrix3x4_t g_InstanceBones[MAXSTUDIOBONES];
bool  g_bDumpPose = false;
float g_flWorstBoneDrift = 0.0f;
int   g_nWorstBone = -1;
const CStudioModel *g_pWorstBoneModel = NULL;

//-----------------------------------------------------------------------------
// The decoded pose in LOCAL space, against the bone's own bind local.
//
// Every measurement above this one is in model space, where a wrong bone drags
// everything below it in the hierarchy and the census names a fingertip when
// the fault is at the shoulder. These two compare what AccumulatePose actually
// wrote - g_Pos[b] and g_Q[b] - against the bind values the same bone carries
// in the studiohdr, which isolates the decode from everything it feeds.
//
// A bone's local translation is a fixed limb length: it is the same in every
// frame of every animation unless the animator scaled the skeleton. So a local
// position delta of more than a unit or two is not a pose, it is garbage out
// of ExtractAnimValue - and that is a different bug from a local rotation that
// is merely large.
//-----------------------------------------------------------------------------
float g_flWorstLocalPos = 0.0f;
int   g_nWorstLocalPosBone = -1;
const CStudioModel *g_pWorstLocalPosModel = NULL;

float g_flWorstLocalRot = 0.0f;
int   g_nWorstLocalRotBone = -1;
const CStudioModel *g_pWorstLocalRotModel = NULL;

int g_nPoseRepeats = 0;

void NoteUnposed( const CStudioModel *pModel, const char *pszWhy )
{
    ++g_nModelsUnposed;

    Unposed_t entry;
    entry.m_Name.Set( pModel->m_Name.Get() );
    entry.m_pszWhy = pszWhy;
    g_Unposed.AddToTail( entry );
}

//-----------------------------------------------------------------------------
// Scratch for one model's pose.
//
// File scope rather than stack: MAXSTUDIOBONES is 128, so the three arrays are
// about 10 KB together, and posing runs one model at a time on the loading
// thread. Nothing here is re-entrant and nothing needs it to be.
//-----------------------------------------------------------------------------
Vector      g_Pos[MAXSTUDIOBONES];
Quaternion  g_Q[MAXSTUDIOBONES];
matrix3x4_t g_BoneToModel[MAXSTUDIOBONES];

void NoteLocalPose( const CStudioHdr &studio, const CStudioModel *pModel, int nBones )
{
    for ( int b = 0; b < nBones; ++b )
    {
        const mstudiobone_t *pBone = studio.pBone( b );
        if ( !pBone )
            continue;

        const float flPos = g_Pos[b].DistTo( pBone->pos );
        if ( flPos > g_flWorstLocalPos )
        {
            g_flWorstLocalPos = flPos;
            g_nWorstLocalPosBone = b;
            g_pWorstLocalPosModel = pModel;
        }

        // Angle between the decoded quaternion and the bind one. Quaternions
        // double-cover, so -q is the same rotation as q: the absolute value of
        // the dot is what carries the angle.
        float flDot = g_Q[b].x * pBone->quat.x + g_Q[b].y * pBone->quat.y +
                      g_Q[b].z * pBone->quat.z + g_Q[b].w * pBone->quat.w;
        flDot = clamp( fabsf( flDot ), 0.0f, 1.0f );
        const float flAngle = RAD2DEG( 2.0f * acosf( flDot ) );

        if ( flAngle > g_flWorstLocalRot )
        {
            g_flWorstLocalRot = flAngle;
            g_nWorstLocalRotBone = b;
            g_pWorstLocalRotModel = pModel;
        }
    }
}
float       g_PoseParameter[MAXSTUDIOPOSEPARAM];

//-----------------------------------------------------------------------------
// The sequences worth standing in, most preferred first.
//
// Unchanged from the hand-rolled version on purpose: it keeps *which* animation
// gets picked comparable across the change, so a difference in how a character
// stands is a difference in the decoder rather than in the choice of what to
// decode.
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
// Pick a sequence to stand in, or -1.
//
// Never falls back to "just take sequence 0". A character MDL's only *local*
// sequence is @ragdoll - two frames of ragdoll reference - and posing from it
// puts a citizen on the floor in a heap, which is a worse answer than the bind
// pose and a much more confusing one to look at.
//-----------------------------------------------------------------------------
int FindIdleSequence( CStudioHdr &studio )
{
    const int nSeq = studio.GetNumSeq();

    for ( int p = 0; p < (int)( sizeof( kPreferredSequences ) /
                                sizeof( kPreferredSequences[0] ) ); ++p )
    {
        for ( int s = 0; s < nSeq; ++s )
        {
            if ( !V_stricmp( studio.pSeqdesc( s ).pszLabel(),
                             kPreferredSequences[p] ) )
                return s;
        }
    }

    for ( int s = 0; s < nSeq; ++s )
    {
        if ( V_stristr( studio.pSeqdesc( s ).pszLabel(), "idle" ) )
            return s;
    }

    return -1;
}

} // anonymous namespace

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
    g_Unposed.Purge();

    for ( int i = 0; i < g_Posed.Count(); ++i )
        delete g_Posed[i].m_pStudio;
    g_Posed.Purge();
    g_flLastAdvance = 0.0;

    // The three "worst ..." censuses hold a CStudioModel pointer, and on a map
    // change UnloadModels has just deleted every model they can point at. Kept
    // as run peaks, they outlived their models: ReportAnimation then read a
    // freed CStudioModel's bone table and name, and the title died a few
    // seconds into the new map whenever the new map's peak had not yet beaten
    // the old one (docs/ENGINE_BRINGUP.md 9.8, found exercising the uitest map
    // change; the pre-2b image froze the same way). So they are per map now.
    // A first map is unaffected: they start at these values.
    g_flWorstBoneDrift = 0.0f;
    g_nWorstBone = -1;
    g_pWorstBoneModel = NULL;
    g_flWorstLocalPos = 0.0f;
    g_nWorstLocalPosBone = -1;
    g_pWorstLocalPosModel = NULL;
    g_flWorstLocalRot = 0.0f;
    g_nWorstLocalRotBone = -1;
    g_pWorstLocalRotModel = NULL;

    if ( !pFileSystem || !g_bPoseEnabled )
        return;

    memset( g_PoseParameter, 0, sizeof( g_PoseParameter ) );

    for ( int i = 0; i < ModelCacheCount(); ++i )
    {
        CStudioModel *pModel = MutableCachedModel( i );
        if ( !pModel || pModel->m_Bones.Count() <= 1 )
            continue;

        // The same resident, byte-swapped header mdl_load.cpp built the model
        // from - a cache hit, not a second read.
        studiohdr_t *pHdr = ( g_pMDLCache && pModel->m_hMDL != MDLHANDLE_INVALID )
                                ? g_pMDLCache->GetStudioHdr( pModel->m_hMDL )
                                : NULL;
        if ( !pHdr )
        {
            NoteUnposed( pModel, "header would not load" );
            continue;
        }

        // Constructing this pulls in the $includemodel skeletons, the way the
        // engine's own consumers do it (given the cache, for its frame-unlock
        // counter): CStudioHdr calls studiohdr_t::GetVirtualModel(), which is
        // datacache's (mdlcache.cpp), which asks the cache with the handle the
        // header carries. The cache loads each include model and lets
        // virtualmodel_t merge the sequence and bone tables by name - the
        // thing the hand-rolled version reimplemented. (Usually the cache has
        // built it already: mod_forcedata, on by default, makes every model
        // load build its virtual model and pull in every anim block.)
        CStudioHdr *pStudio = new CStudioHdr( pHdr, g_pMDLCache );
        CStudioHdr &studio = *pStudio;
        if ( !studio.SequencesAvailable() || studio.GetNumSeq() <= 0 )
        {
            delete pStudio;
            // Almost always the $includemodel chain: a character MDL carries
            // one local sequence (@ragdoll) and nothing else, so no sequences
            // here means virtualmodel_t found no include models to merge.
            NoteUnposed( pModel, "no sequences (include chain unresolved?)" );
            continue;
        }

        const int nSeq = FindIdleSequence( studio );
        if ( nSeq < 0 )
        {
            delete pStudio;
            // Sequences exist but none is recognisably an idle. Deliberate:
            // posing from whatever happens to be sequence 0 puts a character
            // on the floor in a ragdoll reference. Fixable by adding the name
            // to kPreferredSequences, which is why the count is reported.
            NoteUnposed( pModel, "no idle among its sequences" );
            continue;
        }

        // Cycle 0: the first frame of the idle. Same frame the hand-rolled
        // decoder took, so the two are comparable.
        IBoneSetup setup( &studio, BONE_USED_BY_ANYTHING, g_PoseParameter );
        setup.InitPose( g_Pos, g_Q );
        setup.AccumulatePose( g_Pos, g_Q, nSeq, 0.0f, 1.0f, 0.0f, NULL );

        const int nSeed = MIN( pModel->m_Bones.Count(), studio.numbones() );

        // Do the two bone tables agree, index for index?
        //
        // Studio_BuildMatrices indexes bones through the CStudioHdr - which,
        // for a model with $includemodel, is a VIRTUAL model whose bone table
        // virtualmodel_t merged by name from several files. The port's own
        // m_Bones[] came from the raw MDL. Copying g_BoneToModel[b] into
        // m_Bones[b] assumes those are the same bone, and pairing a posed
        // matrix with the WRONG bone's m_PoseToBone is exactly the transform
        // that drags a finger across the model.
        //
        // Checked by name, once per model, because the assumption is silent
        // either way and the symptom (stretching) names no index.
        {
            int nMismatch = 0, nFirst = -1;
            for ( int b = 0; b < nSeed; ++b )
            {
                const char *pszVirtual = studio.pBone( b )->pszName();
                const char *pszOwn = pModel->m_Bones[b].m_Name.Get();
                if ( !pszVirtual || !pszOwn || Q_stricmp( pszVirtual, pszOwn ) )
                {
                    if ( nFirst < 0 )
                        nFirst = b;
                    ++nMismatch;
                }
            }

            if ( nMismatch > 0 )
            {
                Warning( "HL2U: anim: %s - %d of %d bone(s) differ between the "
                         "virtual model and the MDL, first at %d ('%s' vs '%s')\n",
                         pModel->m_Name.Get(), nMismatch, nSeed, nFirst,
                         studio.pBone( nFirst )->pszName(),
                         pModel->m_Bones[nFirst].m_Name.Get() );
            }
            else
            {
                Msg( "HL2U: anim:   %s - bone tables agree on all %d name(s)\n",
                     pModel->m_Name.Get(), nSeed );
            }
        }
        // Seed with the bind pose before the matrices are built.
        //
        // Studio_BuildMatrices only writes bones that pass the bone mask -
        // "if (pStudioHdr->boneFlags(i) & boneMask)" and no else - so a bone
        // the mask rejects is left holding whatever was in the array. That
        // array is a shared global reused across every model and every frame,
        // so "whatever was there" is the previous model's matrix for that
        // slot, or on the very first call the zeroed BSS: a bone collapsed
        // onto the model origin.
        //
        // Any vertex weighted to such a bone is then transformed by a matrix
        // belonging to a different skeleton, which drags its triangles across
        // the model. That is the stretching - fingers and leg geometry pulled
        // off to a point - and it is invisible in the counters because the
        // decode ran, the pose changed and the bone count matched.
        //
        // Bind is the right seed, not identity: an unused bone belongs where
        // the bind pose put it, and m_BindToModel is that transform in exactly
        // the model space Studio_BuildMatrices writes.
        for ( int b = 0; b < nSeed; ++b )
            MatrixCopy( pModel->m_Bones[b].m_BindToModel, g_BoneToModel[b] );

        // Local pos/q -> model space. Identity transform because the pose is
        // baked into the model; the instance matrix is applied per draw.
        Studio_BuildMatrices( &studio, vec3_angle, vec3_origin, g_Pos, g_Q,
                              -1, 1.0f, g_BoneToModel, BONE_USED_BY_ANYTHING );

        const int nBones = MIN( pModel->m_Bones.Count(), studio.numbones() );
        for ( int b = 0; b < nBones; ++b )
            MatrixCopy( g_BoneToModel[b], pModel->m_Bones[b].m_PosedToModel );

        // One-shot dump of the decoded cycle-0 skeleton, for diffing against a
        // decode of the same animation done on the host. Every census up to
        // here reports a worst case and a name; none of them can say whether a
        // number is WRONG, because there was nothing to compare it against.
        // 56 lines once, off by default, is cheaper than another guess.
        if ( g_bDumpPose && g_nModelsPosed == 1 )
        {
            Msg( "HL2U: dump: %s cycle 0, %d bone(s)\n",
                 pModel->m_Name.Get(), nBones );
            for ( int b = 0; b < nBones; ++b )
            {
                Msg( "HL2U: dump: %2d %-34s m %9.3f %9.3f %9.3f  "
                     "l %8.3f %8.3f %8.3f  q %7.4f %7.4f %7.4f %7.4f\n",
                     b, studio.pBone( b )->pszName(),
                     g_BoneToModel[b][0][3], g_BoneToModel[b][1][3],
                     g_BoneToModel[b][2][3],
                     g_Pos[b].x, g_Pos[b].y, g_Pos[b].z,
                     g_Q[b].x, g_Q[b].y, g_Q[b].z, g_Q[b].w );
            }
        }

        // Reported in the same shape the hand-rolled decoder used, because the
        // number is the point of the change. That one matched bones by name
        // against the include model's smaller skeleton and left every miss at
        // bind - 50 of female_07's 72. virtualmodel_t does the remap properly.
        char szPose[96];
        V_snprintf( szPose, sizeof( szPose ), "%s (%d/%d bones)",
                    studio.pSeqdesc( nSeq ).pszLabel(),
                    nBones, pModel->m_Bones.Count() );
        pModel->m_PoseName.Set( szPose );
        ++g_nModelsPosed;

        // Remember everything the per-frame decode needs.
        //
        // Duration comes from the sequence itself, so a fidgety idle and a
        // slow breathing one play at their own speeds rather than a shared
        // guess. A zero or negative duration would divide by zero and is
        // treated as "do not animate this one" rather than clamped to some
        // arbitrary rate.
        PosedModel_t posed;
        posed.m_pModel = pModel;
        posed.m_pStudio = pStudio;
        posed.m_nSeq = nSeq;
        posed.m_flCycle = 0.0f;
        posed.m_flPoseChecksum = 0.0f;

        // Cull against the SEQUENCE's bounds from here on, not the bind
        // pose's. studiomdl records where the animation actually takes the
        // geometry; the bind box is where it was authored, and an idle leaves
        // that box by a quarter of the model on a citizen. Merged rather than
        // replaced, because a sequence box is about the animated bones and a
        // model can carry geometry no bone moves.
        {
            const mstudioseqdesc_t &seqdesc = studio.pSeqdesc( nSeq );
            const Vector vSeqMins = seqdesc.bbmin;
            const Vector vSeqMaxs = seqdesc.bbmax;

            // A sequence with no recorded bounds writes zeroes; taking those
            // would shrink the box to a point at the origin.
            if ( vSeqMins.x < vSeqMaxs.x || vSeqMins.y < vSeqMaxs.y ||
                 vSeqMins.z < vSeqMaxs.z )
            {
                pModel->m_vCullMins = pModel->m_vMins.Min( vSeqMins );
                pModel->m_vCullMaxs = pModel->m_vMaxs.Max( vSeqMaxs );
            }
        }

        // The animation's own structure, which is what decides whether the
        // decode reads one contiguous run or eleven separately-addressed
        // sections out of a 62-block library.
        {
            const mstudioseqdesc_t &sd = studio.pSeqdesc( nSeq );
            const int nBase = studio.iRelativeAnim( nSeq, sd.anim( 0, 0 ) );
            const mstudioanimdesc_t &ad = studio.pAnimdesc( nBase );
            const int nSections = ( ad.sectionframes > 0 )
                                      ? ( ad.numframes / ad.sectionframes + 2 )
                                      : 0;
            Msg( "HL2U: anim:     anim %d: %d frame(s) @ %.1f fps, block %d, "
                 "sectionframes %d -> %d section(s)\n",
                 nBase, ad.numframes, ad.fps, ad.animblock,
                 ad.sectionframes, nSections );

            // Which block each section actually lives in.
            //
            // Cheap, once per posed model, and it is what section 9.18 was
            // missing: a section table truncated by the byteswap reads
            // "block 0 index 0" from the first truncated entry onward, which
            // is visible here and invisible in every other counter - the
            // decode still runs, the cycle still advances, and the pose is
            // silently the bind pose for the second half of the animation.
            int nZeroSections = 0;
            for ( int s = 0; s < nSections; ++s )
            {
                if ( ad.pSection( s )->animblock == 0 &&
                     ad.pSection( s )->animindex == 0 && s > 0 )
                    ++nZeroSections;
            }
            if ( nZeroSections > 0 )
            {
                Warning( "HL2U: anim:     %d of %d section(s) read block 0 "
                         "index 0 - the section table is truncated, and every "
                         "frame in them will decode as the bind pose\n",
                         nZeroSections, nSections );
            }
        }

        // Does the REFERENCE pose survive the round trip?
        //
        // InitPose with no AccumulatePose after it fills g_Pos/g_Q from the
        // studiohdr's own bone defaults, so the matrices built from it are the
        // bind pose - the same skeleton m_BindToModel came from, only reached
        // through the VIRTUAL model's merged bone table instead of the raw MDL.
        //
        // The two must agree. If they do not, no amount of looking at the .ani
        // will help: the bone mapping is wrong, and every posed matrix is then
        // paired with a different bone's poseToBone - which is exactly the
        // transform that drags geometry across a model. If they do agree, the
        // bind side is sound and the fault is in what AccumulatePose decodes.
        {
            IBoneSetup ref( &studio, BONE_USED_BY_ANYTHING, g_PoseParameter );
            ref.InitPose( g_Pos, g_Q );

            for ( int b = 0; b < nSeed; ++b )
                MatrixCopy( pModel->m_Bones[b].m_BindToModel, g_BoneToModel[b] );

            Studio_BuildMatrices( &studio, vec3_angle, vec3_origin, g_Pos, g_Q,
                                  -1, 1.0f, g_BoneToModel, BONE_USED_BY_ANYTHING );

            const Vector vSize = pModel->m_vMaxs - pModel->m_vMins;
            const float flModelSize = MAX( vSize.Length(), 1.0f );

            float flWorst = 0.0f;
            int nWorst = -1;
            for ( int b = 0; b < nSeed; ++b )
            {
                const matrix3x4_t &bind = pModel->m_Bones[b].m_BindToModel;
                const float dx = g_BoneToModel[b][0][3] - bind[0][3];
                const float dy = g_BoneToModel[b][1][3] - bind[1][3];
                const float dz = g_BoneToModel[b][2][3] - bind[2][3];
                const float d = FastSqrt( dx * dx + dy * dy + dz * dz );
                if ( d > flWorst )
                {
                    flWorst = d;
                    nWorst = b;
                }
            }

            Msg( "HL2U: anim:     reference pose vs bind: worst %.3f units "
                 "(%.0f%% of model) at bone %d '%s'\n",
                 flWorst, ( flWorst / flModelSize ) * 100.0f, nWorst,
                 ( nWorst >= 0 ) ? studio.pBone( nWorst )->pszName() : "?" );
        }

        const float flDuration = Studio_Duration( pStudio, nSeq, g_PoseParameter );
        posed.m_flCyclesPerSec = ( flDuration > 0.001f ) ? ( 1.0f / flDuration ) : 0.0f;

        g_Posed.AddToTail( posed );
    }
}

//-----------------------------------------------------------------------------
void SetAnimateEnabled( bool bEnabled )
{
    g_bAnimateEnabled = bEnabled;
}

//-----------------------------------------------------------------------------
void SetDumpPose( bool bEnabled )
{
    g_bDumpPose = bEnabled;
}

//-----------------------------------------------------------------------------
// One instance's pose, at the shared cycle plus its own phase.
//
// The same decode AdvancePoses does - InitPose, AccumulatePose, bind-seeded
// Studio_BuildMatrices - into a scratch array instead of the shared model, and
// without any of AdvancePoses' census: those numbers are about the shared
// pose, and one frame draws the same model several times over.
//
// Once per instance, not per skinned batch: the caller builds it before its
// batch loop. A citizen is one batch today, but a model's batch count is a
// property of its strips, not of how many skeletons it has.
//-----------------------------------------------------------------------------
const matrix3x4_t *BuildInstancePose( const CStudioModel *pModel,
                                      float flPhaseOffset )
{
    if ( !pModel || !g_bPoseEnabled || !g_bAnimateEnabled )
        return NULL;

    const int nModelBones = pModel->m_Bones.Count();
    if ( nModelBones <= 1 || nModelBones > MAXSTUDIOBONES )
        return NULL;

    const PosedModel_t *pPosed = NULL;
    for ( int i = 0; i < g_Posed.Count(); ++i )
    {
        if ( g_Posed[i].m_pModel == pModel )
        {
            pPosed = &g_Posed[i];
            break;
        }
    }

    // Not animated: a model with no idle keeps its bind pose, and one whose
    // idle has no duration keeps the frame ApplyIdlePose baked. Either way the
    // shared matrices are already the answer, and replacing them with the bind
    // pose would undo a load-time pose that AdvancePoses never revisits.
    if ( !pPosed || !pPosed->m_pStudio || pPosed->m_flCyclesPerSec <= 0.0f )
        return NULL;

    const double flStart = Plat_FloatTime();

    float flCycle = pPosed->m_flCycle + flPhaseOffset;
    flCycle -= floorf( flCycle );
    if ( flCycle >= 1.0f )
        flCycle = 0.0f;

    CStudioHdr &studio = *pPosed->m_pStudio;

    IBoneSetup setup( &studio, BONE_USED_BY_ANYTHING, g_PoseParameter );
    setup.InitPose( g_Pos, g_Q );
    setup.AccumulatePose( g_Pos, g_Q, pPosed->m_nSeq, flCycle, 1.0f, 0.0f, NULL );

    // Bind seed, for the reason ApplyIdlePose gives: a bone the mask skips
    // would otherwise keep another model's matrix.
    const int nBones = MIN( nModelBones, studio.numbones() );
    for ( int b = 0; b < nBones; ++b )
        MatrixCopy( pModel->m_Bones[b].m_BindToModel, g_BoneToModel[b] );

    Studio_BuildMatrices( &studio, vec3_angle, vec3_origin, g_Pos, g_Q,
                          -1, 1.0f, g_BoneToModel, BONE_USED_BY_ANYTHING );

    for ( int b = 0; b < nBones; ++b )
        MatrixCopy( g_BoneToModel[b], g_InstanceBones[b] );

    // Bones the animation's skeleton does not reach keep what the shared pose
    // gives them, exactly as AdvancePoses leaves them.
    for ( int b = nBones; b < nModelBones; ++b )
        MatrixCopy( pModel->m_Bones[b].m_PosedToModel, g_InstanceBones[b] );

    ++g_nInstancePoses;
    g_flInstanceMs += ( Plat_FloatTime() - flStart ) * 1000.0;

    return g_InstanceBones;
}

//-----------------------------------------------------------------------------
// Step every posed model's idle forward and rebuild its bone matrices.
//
// This is what turns the characters from statues into people. ApplyIdlePose
// has always decoded exactly one frame - cycle 0 - and done it once, at map
// load; a citizen stood in the first frame of idle_subtle forever. All the
// machinery to do better was already here: Valve's AccumulatePose takes the
// cycle as an argument and this port was passing a literal 0.
//
// Only the decode and the matrix build run per frame. Finding the header,
// building the CStudioHdr with its merged sequence table and choosing the idle
// are done once and kept (PosedModel_t), because none of those answers change
// while the map is loaded.
//
// The pose is baked into the SHARED model, so every instance of male_01
// animates in lockstep. Giving each its own phase needs per-instance bone
// matrices, which needs a per-instance place to put them; that is an entity
// animation state, and this port has no entities in that sense. Two citizens
// breathing in time is a much smaller lie than two citizens not breathing.
//-----------------------------------------------------------------------------
void AdvancePoses( double flCurrentTime )
{
    g_flAnimMs = 0.0;

    g_nLastInstancePoses = g_nInstancePoses;
    g_flLastInstanceMs = g_flInstanceMs;
    g_nInstancePoses = 0;
    g_flInstanceMs = 0.0;

    if ( !g_bPoseEnabled || !g_bAnimateEnabled || g_Posed.Count() <= 0 )
        return;

    // First call after a load establishes the clock rather than stepping by
    // however long the level took to load.
    if ( g_flLastAdvance <= 0.0 )
    {
        g_flLastAdvance = flCurrentTime;
        return;
    }

    float flDelta = (float)( flCurrentTime - g_flLastAdvance );
    g_flLastAdvance = flCurrentTime;

    // A hitch - a map load, a texture upload storm - must not fast-forward the
    // idle by a second. Clamped to a couple of frames' worth.
    if ( flDelta < 0.0f )
        flDelta = 0.0f;
    if ( flDelta > 0.1f )
        flDelta = 0.1f;

    const double flStart = Plat_FloatTime();

    // Per-pass, not per-run: see g_flLastStep.
    float flPassStep = 0.0f;
    int   nPassMoving = 0;

    for ( int i = 0; i < g_Posed.Count(); ++i )
    {
        PosedModel_t &posed = g_Posed[i];
        if ( !posed.m_pModel || !posed.m_pStudio || posed.m_flCyclesPerSec <= 0.0f )
            continue;

        posed.m_flCycle += flDelta * posed.m_flCyclesPerSec;

        // Wrap rather than clamp: an idle loops. fmod would do, but the cycle
        // advances by well under 1 per frame, so a subtract is enough and
        // cheaper.
        while ( posed.m_flCycle >= 1.0f )
            posed.m_flCycle -= 1.0f;

        CStudioHdr &studio = *posed.m_pStudio;

        IBoneSetup setup( &studio, BONE_USED_BY_ANYTHING, g_PoseParameter );
        setup.InitPose( g_Pos, g_Q );
        setup.AccumulatePose( g_Pos, g_Q, posed.m_nSeq, posed.m_flCycle,
                              1.0f, 0.0f, NULL );

        NoteLocalPose( studio, posed.m_pModel,
                       MIN( posed.m_pModel->m_Bones.Count(), studio.numbones() ) );

        // Same seeding as ApplyIdlePose, and it matters more here: this runs
        // every frame over every model, so a slot the mask skips would carry
        // the PREVIOUS model's bone across, every frame.
        const int nSeed = MIN( posed.m_pModel->m_Bones.Count(), studio.numbones() );
        for ( int b = 0; b < nSeed; ++b )
            MatrixCopy( posed.m_pModel->m_Bones[b].m_BindToModel, g_BoneToModel[b] );

        Studio_BuildMatrices( &studio, vec3_angle, vec3_origin, g_Pos, g_Q,
                              -1, 1.0f, g_BoneToModel, BONE_USED_BY_ANYTHING );

        const int nBones = MIN( posed.m_pModel->m_Bones.Count(), studio.numbones() );

        // How far the fastest bone moved since the previous decode, in world
        // units. This is the number that says whether the animation is
        // VISIBLE, as opposed to merely running: "the pose changed" is true of
        // a micrometre, and a citizen who breathes by a micrometre looks
        // exactly like a statue.
        float flMaxStep = 0.0f;
        for ( int b = 0; b < nBones; ++b )
        {
            const matrix3x4_t &now = g_BoneToModel[b];
            const matrix3x4_t &was = posed.m_pModel->m_Bones[b].m_PosedToModel;
            const float dx = now[0][3] - was[0][3];
            const float dy = now[1][3] - was[1][3];
            const float dz = now[2][3] - was[2][3];
            const float d = FastSqrt( dx * dx + dy * dy + dz * dz );
            if ( d > flMaxStep )
                flMaxStep = d;
            // A hundredth of a unit is well under a pixel at any camera this
            // port has used, so a bone below it did not move for rendering
            // purposes whatever the pose checksum says.
            if ( d > 0.01f )
                ++nPassMoving;
        }
        if ( flMaxStep > g_flMaxBoneStep )
            g_flMaxBoneStep = flMaxStep;
        if ( flMaxStep > flPassStep )
            flPassStep = flMaxStep;

        for ( int b = 0; b < nBones; ++b )
            MatrixCopy( g_BoneToModel[b], posed.m_pModel->m_Bones[b].m_PosedToModel );

        // A checksum of the pose, so the report can say whether the decode is
        // producing a DIFFERENT answer each frame rather than merely running.
        // "N models animating, 0.10 ms" says the loop ran; it says nothing
        // about whether the bones moved, and two captures 4 s apart came out
        // pixel-identical with that line looking healthy.
        float flSum = 0.0f;
        for ( int b = 0; b < nBones; ++b )
        {
            flSum += g_BoneToModel[b][0][3] +
                     g_BoneToModel[b][1][3] * 3.0f +
                     g_BoneToModel[b][2][3] * 7.0f;
        }
        // Which bone has wandered furthest from where the bind pose put it,
        // as a fraction of the model's size.
        //
        // A subtle idle moves a wrist by a few percent. A bone at 100%+ is not
        // animating, it is broken, and naming it is the difference between
        // "the character stretches" and a line of code to look at.
        {
            const Vector vSize = posed.m_pModel->m_vMaxs - posed.m_pModel->m_vMins;
            const float flModelSize = vSize.Length();
            if ( flModelSize > 1.0f )
            {
                for ( int b = 0; b < nBones; ++b )
                {
                    const matrix3x4_t &bind = posed.m_pModel->m_Bones[b].m_BindToModel;
                    const float dx = g_BoneToModel[b][0][3] - bind[0][3];
                    const float dy = g_BoneToModel[b][1][3] - bind[1][3];
                    const float dz = g_BoneToModel[b][2][3] - bind[2][3];
                    const float flFrac =
                        FastSqrt( dx * dx + dy * dy + dz * dz ) / flModelSize;

                    if ( flFrac > g_flWorstBoneDrift )
                    {
                        g_flWorstBoneDrift = flFrac;
                        g_nWorstBone = b;
                        g_pWorstBoneModel = posed.m_pModel;
                    }
                }
            }
        }

        // Did this frame's decode actually produce a different pose?
        //
        // "N models animating, 0.10 ms" only says the loop ran. A cycle that
        // advances and a pose that does not is the failure this counts, and
        // the two are indistinguishable from outside without it.
        if ( fabs( flSum - posed.m_flPoseChecksum ) > 0.0001f )
            ++g_nPoseChanges;
        else
            ++g_nPoseRepeats;

        posed.m_flPoseChecksum = flSum;
    }

    g_flLastStep = flPassStep;
    g_nLastMovingBones = nPassMoving;

    g_flAnimMs = ( Plat_FloatTime() - flStart ) * 1000.0;
}

//-----------------------------------------------------------------------------
void ReportAnimation()
{
    Msg( "HL2U: anim: %s - %d model(s) animating, %.2f ms\n",
         g_bAnimateEnabled ? "playing" : "FROZEN at cycle 0",
         g_Posed.Count(), g_flAnimMs );

    // What per-instance phase costs on top of that, in the draw. Separate,
    // because the line above is the shared decode and this one scales with
    // how many animated instances are on screen, not with how many models.
    Msg( "HL2U: anim:   instance phase: %d instance pose(s) built last frame, "
         "%.2f ms\n", g_nLastInstancePoses, g_flLastInstanceMs );

    // The cycle itself, for the first few. "N models animating" only says the
    // loop ran; a cycle that is not moving says it ran and did nothing, and
    // those look identical from outside. Two frames of this port came out
    // pixel-identical with the loop reporting 0.10 ms of work.
    const int nShow = MIN( 3, g_Posed.Count() );
    for ( int i = 0; i < nShow; ++i )
    {
        Msg( "HL2U: anim:   %-46s cycle %.3f rate %.3f/s pose %.4f\n",
             g_Posed[i].m_pModel ? g_Posed[i].m_pModel->m_Name.Get() : "?",
             g_Posed[i].m_flCycle, g_Posed[i].m_flCyclesPerSec,
             g_Posed[i].m_flPoseChecksum );
    }

    Msg( "HL2U: anim:   clock %.3f, last advance %.3f; pose changed on %d "
         "decode(s), repeated on %d; fastest bone %.3f units/frame\n",
         Plat_FloatTime(), g_flLastAdvance, g_nPoseChanges, g_nPoseRepeats,
         g_flMaxBoneStep );

    // The line above is a run peak, reached once and kept. This one is the
    // decode that just ran, and it is the one that says whether anything is
    // moving on screen now.
    Msg( "HL2U: anim:   last decode: %d bone(s) moved over 0.01 units, "
         "fastest %.4f units\n", g_nLastMovingBones, g_flLastStep );

    if ( g_pWorstLocalPosModel &&
         g_pWorstLocalPosModel->m_Bones.IsValidIndex( g_nWorstLocalPosBone ) )
    {
        Msg( "HL2U: anim:   worst LOCAL pos delta: %s bone %d '%s' %.2f units "
             "from its bind local\n",
             g_pWorstLocalPosModel->m_Name.Get(), g_nWorstLocalPosBone,
             g_pWorstLocalPosModel->m_Bones[g_nWorstLocalPosBone].m_Name.Get(),
             g_flWorstLocalPos );
    }

    if ( g_pWorstLocalRotModel &&
         g_pWorstLocalRotModel->m_Bones.IsValidIndex( g_nWorstLocalRotBone ) )
    {
        Msg( "HL2U: anim:   worst LOCAL rot delta: %s bone %d '%s' %.1f deg "
             "from its bind local\n",
             g_pWorstLocalRotModel->m_Name.Get(), g_nWorstLocalRotBone,
             g_pWorstLocalRotModel->m_Bones[g_nWorstLocalRotBone].m_Name.Get(),
             g_flWorstLocalRot );
    }

    if ( g_nWorstBone >= 0 && g_pWorstBoneModel &&
         g_pWorstBoneModel->m_Bones.IsValidIndex( g_nWorstBone ) )
    {
        Msg( "HL2U: anim:   worst drift from bind: %s bone %d '%s' at %.0f%% "
             "of the model\n",
             g_pWorstBoneModel->m_Name.Get(), g_nWorstBone,
             g_pWorstBoneModel->m_Bones[g_nWorstBone].m_Name.Get(),
             g_flWorstBoneDrift * 100.0f );
    }
}

//-----------------------------------------------------------------------------
// Does the posed geometry stay inside the model?
//
// The reported stretching of multi-bone props (docs/WORLD.md 9.10.7) is a
// visual symptom, and the frame dump cannot see it - requestFrameDump reads
// zeroes under Cemu, which keeps render targets in host GPU memory. So measure
// it instead: run every vertex through the skinning matrix the draw will use,
// and compare the result against the bounds the VVD gave.
//
//   skin = posedToModel * poseToBone
//
// which is the identity in the bind pose (that is 9.10.2's check) and is a real
// transform once posed. A vertex landing far outside the model's own bind
// bounds is stretched, and this names which model, which bone, and by how much -
// none of which a screenshot would give even if one were available.
//
// Reported as a multiple of the model's own size so it means the same thing for
// a pushbroom and a Citadel pod - the same mistake 9.10.5 records making with a
// flat 40-unit threshold.
//-----------------------------------------------------------------------------
void ReportPosedBounds()
{
    int nChecked = 0, nStretched = 0;
    float flWorst = 0.0f;
    const CStudioModel *pWorst = NULL;

    for ( int i = 0; i < ModelCacheCount(); ++i )
    {
        const CStudioModel *pModel = CachedModel( i );
        if ( !pModel || pModel->m_Bones.Count() <= 1 || !pModel->m_bValid )
            continue;

        const float flSize = pModel->m_vMaxs.DistTo( pModel->m_vMins );
        if ( flSize <= 1.0f )
            continue;

        ++nChecked;

        float flModelWorst = 0.0f;
        int nWorstBone = -1;

        for ( int m = 0; m < pModel->m_Meshes.Count(); ++m )
        {
            const ModelMesh_t &mesh = pModel->m_Meshes[m];
            if ( mesh.m_nBoneCount <= 0 )
                continue;               // rigid mesh: model matrix does it all

            for ( int v = 0; v < mesh.m_nVertexCount; ++v )
            {
                const int nVert = mesh.m_nFirstVertex + v;
                if ( !pModel->m_Vertices.IsValidIndex( nVert ) )
                    break;

                // The dominant bone. This bound is about where a vertex
                // ends up, and the bone carrying most of its weight is
                // what decides that; the other two pull it a little.
                const int nSlot = pModel->m_Vertices[nVert].m_nBone[0];
                if ( nSlot < 0 || nSlot >= mesh.m_nBoneCount )
                    continue;           // 9.10.5 already counts these

                const int nBone =
                    pModel->m_BoneTable[ mesh.m_nFirstBone + nSlot ];
                if ( !pModel->m_Bones.IsValidIndex( nBone ) )
                    continue;

                matrix3x4_t skin;
                ConcatTransforms( pModel->m_Bones[nBone].m_PosedToModel,
                                  pModel->m_Bones[nBone].m_PoseToBone, skin );

                Vector vPosed;
                VectorTransform( pModel->m_Vertices[nVert].m_vPos, skin, vPosed );

                // How far outside the bind bounds did it land?
                float flOut = 0.0f;
                for ( int a = 0; a < 3; ++a )
                {
                    flOut = MAX( flOut, pModel->m_vMins[a] - vPosed[a] );
                    flOut = MAX( flOut, vPosed[a] - pModel->m_vMaxs[a] );
                }

                const float flFrac = flOut / flSize;
                if ( flFrac > flModelWorst )
                {
                    flModelWorst = flFrac;
                    nWorstBone = nBone;
                }
            }
        }

        // A pose legitimately moves geometry - an arm swings outside the bind
        // box - so this is not "any excursion is a bug". Half the model's own
        // size is far more than an idle displaces and well short of the
        // limb-across-the-room signature of a wrong bone.
        if ( flModelWorst > 0.5f )
        {
            ++nStretched;
            Warning( "HL2U: anim:   %-46s posed %3.0f%% outside its bind bounds "
                     "(bone %d %s)\n",
                     pModel->m_Name.Get(), flModelWorst * 100.0f, nWorstBone,
                     pModel->m_Bones.IsValidIndex( nWorstBone )
                         ? pModel->m_Bones[nWorstBone].m_Name.Get() : "?" );

            // Whole-model displacement, or geometry pulled apart? Two different
            // faults that this metric alone cannot tell apart.
            //
            // The animation's ROOT bone is what carries placement - 9.9.6 notes
            // it is what turns a character to face their entity yaw - so baking
            // it moves the model away from where the mapper put it, which reads
            // as "the prop is wrong" without anything being stretched at all.
            // The root's own translation delta separates the two: large here
            // means moved, ~0 here means genuinely deformed.
            const matrix3x4_t &bind0  = pModel->m_Bones[0].m_BindToModel;
            const matrix3x4_t &posed0 = pModel->m_Bones[0].m_PosedToModel;

            const Vector vBind ( bind0[0][3],  bind0[1][3],  bind0[2][3] );
            const Vector vPosed( posed0[0][3], posed0[1][3], posed0[2][3] );
            const float flRootMove = vBind.DistTo( vPosed ) / flSize;

            // Rotation as well as translation. Measuring only the translation
            // column says "the root is still" for a root that merely turns -
            // and a turn throws every vertex of a wide flat object outside its
            // AXIS-ALIGNED bind box without deforming anything at all. Reported
            // as the largest angle any basis axis swings through.
            float flRootTurn = 0.0f;
            for ( int a = 0; a < 3; ++a )
            {
                const Vector vB( bind0[0][a],  bind0[1][a],  bind0[2][a] );
                const Vector vP( posed0[0][a], posed0[1][a], posed0[2][a] );
                const float flDot = clamp( DotProduct( vB, vP ), -1.0f, 1.0f );
                flRootTurn = MAX( flRootTurn, RAD2DEG( acosf( flDot ) ) );
            }

            const bool bMoved = ( flRootMove > 0.25f ) || ( flRootTurn > 15.0f );

            Warning( "HL2U: anim:     root '%s' moved %3.0f%% / turned %3.0f deg "
                     "-> %s\n",
                     pModel->m_Bones[0].m_Name.Get(),
                     flRootMove * 100.0f, flRootTurn,
                     bMoved ? "DISPLACED by baked root motion, not deformed"
                            : "root is still AND unturned - real deformation" );
        }

        if ( flModelWorst > flWorst )
        {
            flWorst = flModelWorst;
            pWorst = pModel;
        }
    }

    if ( nChecked > 0 )
    {
        Msg( "HL2U: anim: posed bounds - %d skinned model(s), worst %3.0f%% "
             "outside bind%s\n", nChecked, flWorst * 100.0f,
             ( nStretched == 0 ) ? " - OK" : "" );
        if ( nStretched > 0 && pWorst )
        {
            Warning( "HL2U: anim: %d model(s) exceed half their own size - "
                     "worst '%s'\n", nStretched, pWorst->m_Name.Get() );
        }
    }
}

//-----------------------------------------------------------------------------
void ReportPoses()
{
    Msg( "HL2U: anim: posing %s - %d model(s) posed, %d left in the bind pose\n",
         g_bPoseEnabled ? "ON" : "off", g_nModelsPosed, g_nModelsUnposed );

    // Name them. A count alone says something is wrong and nothing about what.
    for ( int i = 0; i < g_Unposed.Count(); ++i )
    {
        Msg( "HL2U: anim:   NOT posed: %-44s %s\n",
             g_Unposed[i].m_Name.Get(), g_Unposed[i].m_pszWhy );
    }

    int nShown = 0;
    for ( int i = 0; i < ModelCacheCount() && nShown < 8; ++i )
    {
        const CStudioModel *pModel = CachedModel( i );
        if ( !pModel || pModel->m_PoseName.IsEmpty() )
            continue;

        Msg( "HL2U: anim:   %s -> %s\n", pModel->m_Name.Get(),
             pModel->m_PoseName.Get() );
        ++nShown;
    }

    ReportPosedBounds();
}

} // namespace world
