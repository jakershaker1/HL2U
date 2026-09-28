//=============================================================================
// mdl_load.cpp - studiomodel loading for static props.
//
// What this file is NOT, any more: a byteswapper, or a file cache. The .mdl
// and .vvd come from the engine's own model cache, g_pMDLCache (datacache's
// CMDLCache), which swaps them whole with StudioByteSwap on read; the .vtx is
// read here and swapped by the same StudioByteSwap, configured by the cache.
// So every struct read below is native and reads like the PC code it came
// from. See docs/WORLD.md sections 9.10.8 and 9.19, and
// docs/ENGINE_BRINGUP.md 9.8.
//
// What remains here is the genuinely port-specific half: turning Valve's
// bodypart -> model -> mesh -> stripgroup -> strip tree into GX2 meshes, and
// resolving materials.
//
// The three-file dance, and the two indirections that make it awkward:
//
//   1. The VTX addresses vertices per *mesh*, not globally. A strip group's
//      Vertex_t::origMeshVertID is relative to the mesh's own vertex run,
//      which starts at (model->vertexindex/sizeof + mesh->vertexoffset) in the
//      VVD. Treating it as a global index produces geometry that is subtly
//      wrong on every mesh after the first - which looks like a corrupt model
//      rather than an indexing bug.
//
//   2. The VVD may carry a fixup table. When it does, the vertices on disk are
//      NOT in LOD order and have to be reassembled through the fixups before
//      any index means anything. The cache does that now - GetVertexData hands
//      back the output of Valve's Studio_LoadVertexes, already in LOD order,
//      with numFixups cleared - so this file no longer walks the table itself.
//
// See docs/WORLD.md section 8.5.
//=============================================================================

#include "mdl_load.h"

#include "studio.h"
#include "optimize.h"
#include "studiobyteswap.h"
#include "filesystem.h"
#include "datacache/imdlcache.h"
#include "tier3/tier3.h"
#include "materialsystem/imaterial.h"
#include "materialsystem/imaterialsystem.h"
#include "materialsystem/imesh.h"
#include "tier0/dbg.h"
#include "tier1/strtools.h"

#include <string.h>

namespace
{

// Diagnostics for the two ways a model used to come out shredded. Both
// were silent - the geometry was wrong, not absent - so they are counted
// and reported rather than left to be noticed by eye.
int g_nTriStripsSeen = 0;
int g_nTrianglesRejected = 0;

CUtlVector< world::CStudioModel * > g_Models;

// What the vertex shader constant file holds: VERTEX_SHADER_MODEL is register
// 58 and VERTEX_SHADER_SHADER_SPECIFIC_CONST_13 is 217, so 159 registers at
// three each. studiomdl compiled every .dx90.vtx against the same number -
// maxBonesPerStrip reads 53 in all of them - so a strip is guaranteed to fit.
const int kMaxBonesPerBatch = 53;

// Group vertex -> emitted vertex, reused across strips rather than allocated
// per strip. Loading is single-threaded.
CUtlVector< int > g_VertRemap;

// Strips whose distinct bone count exceeded the batch limit. Should stay
// zero for any file studiomdl produced.
int g_nBoneTableOverflow = 0;

// `dumpskin` also turns on the per-batch skin census below. Defined here
// rather than beside its setter because the census prints at load time, which
// is earlier in this file than the diagnostic setters are.
bool g_bSkinCensus = false;

} // anonymous namespace

namespace world
{

//-----------------------------------------------------------------------------
const CStudioModel *LoadModel( IFileSystem *pFileSystem, const char *pszPath )
{
    if ( !pszPath || !pszPath[0] )
        return NULL;

    // Cache first, and deliberately before the filesystem is required.
    //
    // A map places the same prop hundreds of times, so this is the hot path -
    // but more importantly the render path calls in with a NULL filesystem
    // precisely because it only ever wants an already-loaded model. Checking
    // the filesystem first turned every one of those into a miss, and the
    // symptom was every prop silently not drawing while loading reported
    // complete success.
    for ( int i = 0; i < g_Models.Count(); ++i )
    {
        if ( !Q_stricmp( g_Models[i]->m_Name.Get(), pszPath ) )
            return g_Models[i]->m_bValid ? g_Models[i] : NULL;
    }

    if ( !pFileSystem )
        return NULL;

    // The engine's model cache, Connected and Init'd by the main app system
    // group. Without it there is no model path at all, so say so once per
    // model rather than crash.
    if ( !g_pMDLCache )
    {
        Warning( "HL2U: mdl: %s - no model cache (g_pMDLCache is NULL)\n", pszPath );
        return NULL;
    }

    CStudioModel *pModel = new CStudioModel;
    pModel->m_Name.Set( pszPath );
    g_Models.AddToTail( pModel );

    //-------------------------------------------------------------------------
    // The MDL, through the cache: FindMDL for a handle (one reference, dropped
    // in UnloadModels), then GetStudioHdr, which reads the file, swaps it
    // whole with StudioByteSwap::ByteswapMDL (mdlcache.cpp, // HL2U:), gives an
    // HL2-era header its studiohdr2 so it has somewhere to keep the handle,
    // and keeps it RESIDENT in the cache's model section.
    //
    // Resident is the point, as it was with the flat cache this replaces:
    // Valve's decoder (bone_setup.cpp) reads the studiohdr at pose time, long
    // after loading. And loading it this way is what the engine does, so the
    // header also carries its MDLHandle_t - which is how studiohdr_t's
    // GetVirtualModel / GetAnimBlock find the $includemodel skeletons and .ani
    // blocks (datacache's own definitions of those methods).
    //
    // Verified against the mounted content before relying on it: HL2 ships MDL
    // version 44 for 96% of its models against this tree's STUDIO_VERSION 49,
    // but every struct the swapper strides through is size-stable across that
    // range (mstudiobone_t 216, mstudioanimdesc_t 100, mstudioseqdesc_t 212 -
    // the same numbers the hand-rolled reader had derived from v44 files), and
    // the studiohdr2 block that v44 lacks is guarded by studiohdr2index.
    //-------------------------------------------------------------------------
    pModel->m_hMDL = g_pMDLCache->FindMDL( pszPath );

    const studiohdr_t *pStudio = g_pMDLCache->GetStudioHdr( pModel->m_hMDL );
    if ( !pStudio || g_pMDLCache->IsErrorModel( pModel->m_hMDL ) )
    {
        // A missing or unreadable .mdl is not NULL from the cache: it hands
        // back models/error.mdl and flags the handle. For this loader that is
        // still a failure - the old one returned NULL here, and the census
        // counts it as one.
        Warning( "HL2U: mdl: %s would not load%s\n", pszPath,
                 pStudio ? " (the cache substituted models/error.mdl)" : "" );
        return NULL;
    }

    // The VVD, through the same cache. Swapped with ByteswapVVD on read
    // (mdlcache.cpp, // HL2U:), checked against the MDL's checksum and version
    // there, then run through Studio_LoadVertexes: the fixup table applied for
    // LOD 0 and the vertices laid out in LOD order, which is what this file
    // used to do by hand.
    //
    // This loader copies every vertex it needs into CStudioModel, and nothing
    // else in the port reads the cache's copy - so it is flushed on the way
    // out (the guard below) rather than kept resident alongside ours. That is
    // what the old loader did with its transient buffer. When studiorender
    // draws models, it will want the cache's copy kept; drop the flush then.
    struct FlushVertexesOnExit
    {
        MDLHandle_t m_h;
        ~FlushVertexesOnExit() { g_pMDLCache->Flush( m_h, MDLCACHE_FLUSH_VERTEXES ); }
    } flushVertexes = { pModel->m_hMDL };

    const vertexFileHeader_t *pVvd = g_pMDLCache->GetVertexData( pModel->m_hMDL );
    if ( !pVvd )
    {
        // The cache has already said which of missing / bad id / wrong
        // version / checksum mismatch it was.
        Warning( "HL2U: mdl: %s has no usable .vvd\n", pszPath );
        return NULL;
    }

    // The VTX. Not through the cache: its only .vtx consumer is
    // GetHardwareData, which hands the file to studiorender's LoadModel and
    // keeps studiorender's meshes, not the file - and the port draws through
    // its own GX2 path, from the strips below. So this reads it directly and
    // swaps it with the same vendored ByteswapVTX the cache's own .vtx path
    // uses. The swapper is configured by CMDLCache::Init (source foreign on
    // this host), which has necessarily run: GetStudioHdr above succeeded.
    //
    // ByteswapVTX keeps the file's own offsets (it memcpys first, then swaps
    // in place at the same positions), so the buffer is walked exactly as the
    // file is laid out.
    char szVtx[MAX_PATH];
    V_strncpy( szVtx, pszPath, sizeof( szVtx ) );
    V_SetExtension( szVtx, ".dx90.vtx", sizeof( szVtx ) );

    CUtlVector< unsigned char > vtxBuf;
    {
        CUtlBuffer raw;
        if ( !pFileSystem->ReadFile( szVtx, "GAME", raw ) || raw.TellMaxPut() <= 0 )
        {
            Warning( "HL2U: studio: could not open %s\n", szVtx );
            return NULL;
        }

        const int nRaw = raw.TellMaxPut();
        vtxBuf.SetCount( nRaw );
        if ( IsByteswappedAssetPlatform() )
        {
            if ( StudioByteSwap::ByteswapVTX( vtxBuf.Base(), raw.Base(), nRaw ) <= 0 )
            {
                Warning( "HL2U: studio: ByteswapVTX failed on %s\n", szVtx );
                return NULL;
            }
        }
        else
        {
            memcpy( vtxBuf.Base(), raw.Base(), nRaw );
        }
    }

    const int nStudioVer = pStudio->version;
    const int nChecksum  = pStudio->checksum;

    const int nVvdVer = pVvd->version;
    const int nVvdSum = pVvd->checksum;

    // What the cache holds for LOD 0: the header block up to vertexDataStart,
    // one more vertex than LOD 0 needs (Studio_VertexDataSize's prefetch pad),
    // and the tangents after them if there are any. This is what the bounds
    // checks below measure against, where they used to use the file size.
    const int nVvdBytes = Studio_VertexDataSize( pVvd, 0, pVvd->tangentDataStart != 0 );

    const OptimizedModel::FileHeader_t *pVtx =
        (const OptimizedModel::FileHeader_t *)vtxBuf.Base();
    const int nVtxVer = pVtx->version;
    const int nVtxSum = pVtx->checkSum;

    // The checksum is the only thing tying the three files together. A
    // mismatch means they came from different compiles of the model, and the
    // indices will address vertices that moved - which produces geometry that
    // is plausibly shaped and completely wrong. (The cache checks the VVD
    // against the MDL itself; the VTX is only checked here.)
    if ( nVvdSum != nChecksum || nVtxSum != nChecksum )
    {
        Warning( "HL2U: mdl: %s checksum mismatch (mdl %08x, vvd %08x, "
                 "vtx %08x) - the three files are from different compiles\n",
                 pszPath, nChecksum, nVvdSum, nVtxSum );
        return NULL;
    }

    if ( nVtxVer != OPTIMIZED_MODEL_FILE_VERSION || nVvdVer != MODEL_VERTEX_FILE_VERSION )
    {
        Warning( "HL2U: mdl: %s version mismatch (mdl %d, vvd %d, vtx %d)\n",
                 pszPath, nStudioVer, nVvdVer, nVtxVer );
        return NULL;
    }

    //-------------------------------------------------------------------------
    // Materials.
    //
    // A model names its textures and, separately, a list of directories to
    // look for them in. The full material name is one of those directories
    // plus the texture name, and which directory is not recorded - the engine
    // tries each in turn. This keeps the assembled candidates and resolves
    // them later, when there is a material system to ask.
    //-------------------------------------------------------------------------
    //-------------------------------------------------------------------------
    // The skeleton.
    //
    // Parsed for every model, including one-bone props, because the bind-pose
    // check below is cheap and a prop's single bone is the case where a
    // convention error is most obvious.
    //-------------------------------------------------------------------------
    {
        const int nBones = pStudio->numbones;

        if ( nBones > 0 && nBones <= 256 &&
             pStudio->boneindex + nBones * (int)sizeof( mstudiobone_t ) <=
                 pStudio->length )
        {
            pModel->m_Bones.SetCount( nBones );

            for ( int b = 0; b < nBones; ++b )
            {
                const mstudiobone_t *pSrc = pStudio->pBone( b );
                ModelBone_t &dst = pModel->m_Bones[b];

                dst.m_nParent = pSrc->parent;
                dst.m_vPos = pSrc->pos;
                dst.m_Quat = pSrc->quat;

                if ( pSrc->sznameindex != 0 )
                    dst.m_Name.Set( pSrc->pszName() );

                dst.m_vRot.Init( pSrc->rot.x, pSrc->rot.y, pSrc->rot.z );
                dst.m_vPosScale = pSrc->posscale;
                dst.m_vRotScale = pSrc->rotscale;

                for ( int r = 0; r < 3; ++r )
                {
                    for ( int col = 0; col < 4; ++col )
                        dst.m_PoseToBone[r][col] = pSrc->poseToBone[r][col];
                }
            }

            // Build the bind pose, parent before child.
            //
            // Bones are stored parent-first in every Valve MDL, so a single
            // forward pass is enough - but a child whose parent index points
            // forward would silently read an uninitialised matrix, so it is
            // checked rather than trusted.
            bool bOrderOk = true;
            for ( int b = 0; b < nBones; ++b )
            {
                ModelBone_t &bone = pModel->m_Bones[b];

                matrix3x4_t local;
                QuaternionMatrix( bone.m_Quat, bone.m_vPos, local );

                if ( bone.m_nParent < 0 )
                {
                    bone.m_BindToModel = local;
                }
                else if ( bone.m_nParent < b )
                {
                    ConcatTransforms( pModel->m_Bones[bone.m_nParent].m_BindToModel,
                                      local, bone.m_BindToModel );
                }
                else
                {
                    bOrderOk = false;
                    bone.m_BindToModel = local;
                }

                // Until something poses the skeleton, the posed transform IS
                // the bind transform. That makes the skinned draw correct, and
                // identical to the rigid one, before any animation exists.
                bone.m_PosedToModel = bone.m_BindToModel;
            }

            if ( !bOrderOk )
            {
                Warning( "HL2U: mdl: %s has bones stored child-before-parent\n",
                         pszPath );
            }

            // THE check. bind * poseToBone must be the identity, because
            // poseToBone is by definition the inverse of the bind transform.
            // If the quaternion handedness, the multiplication order or the
            // hierarchy walk is wrong, this is where it shows - at load, as a
            // number, rather than as a mangled character later.
            float flWorst = 0.0f;
            for ( int b = 0; b < nBones; ++b )
            {
                matrix3x4_t check;
                ConcatTransforms( pModel->m_Bones[b].m_BindToModel,
                                  pModel->m_Bones[b].m_PoseToBone, check );

                for ( int r = 0; r < 3; ++r )
                {
                    for ( int col = 0; col < 4; ++col )
                    {
                        const float flWant = ( r == col ) ? 1.0f : 0.0f;
                        const float flErr = fabsf( check[r][col] - flWant );
                        if ( flErr > flWorst )
                            flWorst = flErr;
                    }
                }
            }
            pModel->m_flBindError = flWorst;
        }
    }

    // $includemodel, captured for the log and the pose report. (The header
    // itself stays resident in the model cache; this is a copy of the names.)
    {
        const int nInc = pStudio->numincludemodels;

        if ( nInc > 0 && nInc < 64 &&
             pStudio->includemodelindex +
                 nInc * (int)sizeof( mstudiomodelgroup_t ) <= pStudio->length )
        {
            for ( int i = 0; i < nInc; ++i )
            {
                const mstudiomodelgroup_t *pGroup = pStudio->pModelGroup( i );
                if ( pGroup->sznameindex == 0 )
                    continue;

                pModel->m_IncludeModels.AddToTail(
                    CUtlString( pGroup->pszName() ) );
            }
        }
    }

    const int nTextures = pStudio->numtextures;
    const int nCdTextures = pStudio->numcdtextures;

    // The search directories, all of them.
    //
    // The comment above says the engine tries each in turn, and for a long
    // time the code below took only index 0 and moved on - which is a comment
    // describing behaviour the code did not have. Every model whose textures
    // are spread across two directories lost the ones outside the first, and
    // the female citizen heads are exactly that shape: group01/ holds the face
    // maps, and the eyes, mouth and glint sit one level up.
    for ( int c = 0; c < nCdTextures; ++c )
        pModel->m_TextureDirs.AddToTail( CUtlString( pStudio->pCdtexture( c ) ) );

    for ( int t = 0; t < nTextures; ++t )
    {
        const char *pszTexName = pStudio->pTexture( t )->pszName();

        pModel->m_TextureNames.AddToTail( CUtlString( pszTexName ) );

        // A provisional name so anything reading m_MaterialNames before
        // resolution sees something sensible. Replaced by the directory that
        // actually wins, in ResolveModelMaterials.
        char szFull[MAX_PATH];
        if ( pModel->m_TextureDirs.Count() > 0 )
        {
            V_snprintf( szFull, sizeof( szFull ), "%s%s",
                        pModel->m_TextureDirs[0].Get(), pszTexName );
        }
        else
        {
            V_strncpy( szFull, pszTexName, sizeof( szFull ) );
        }

        pModel->m_MaterialNames.AddToTail( CUtlString( szFull ) );
    }

    //-------------------------------------------------------------------------
    // Vertices.
    //
    // LOD 0 only - but that does NOT mean the fixup table can be skipped, and
    // assuming it could was a real bug here: several props came out as dark
    // spiky masses while simple ones (a bollard, a bench) looked perfect,
    // because only models carrying fixups were affected.
    //
    // A fixup table means the vertices on disk are not in LOD order. To
    // assemble LOD n you walk the table and copy every run whose lod >= n. For
    // LOD 0 that is *every* run - so the vertices are a permutation of the
    // block, not a prefix of it. Reading the first numLODVertexes[0] straight
    // through gets the right COUNT and the wrong vertices.
    //
    // That walk is now Valve's: the cache ran Studio_LoadVertexes (studio.h)
    // with rootLOD 0 before handing the data over, which copies exactly those
    // runs, in table order, and clears numFixups. So what arrives here is
    // already LOD 0 in order, and reading it straight through is correct. A
    // non-zero numFixups would mean that did not happen, and is refused rather
    // than read as the wrong permutation.
    //-------------------------------------------------------------------------
    const int nVertDataStart = pVvd->vertexDataStart;
    const int nNumLODVerts = pVvd->numLODVertexes[0];

    if ( pVvd->numFixups != 0 )
    {
        Warning( "HL2U: mdl: %s - the cached .vvd still has %d fixup(s); "
                 "Studio_LoadVertexes did not run\n", pszPath, pVvd->numFixups );
        return NULL;
    }

    if ( nNumLODVerts <= 0 ||
         nVertDataStart + nNumLODVerts * (int)sizeof( mstudiovertex_t ) > nVvdBytes )
    {
        Warning( "HL2U: mdl: %s has %d LOD0 vertices which do not fit\n",
                 pszPath, nNumLODVerts );
        return NULL;
    }

    const mstudiovertex_t *pSrcVerts =
        (const mstudiovertex_t *)( (const unsigned char *)pVvd + nVertDataStart );

    pModel->m_Vertices.EnsureCapacity( nNumLODVerts );
    pModel->m_vMins.Init( 1e9f, 1e9f, 1e9f );
    pModel->m_vMaxs.Init( -1e9f, -1e9f, -1e9f );

    // Copy one source vertex to the tail of the output.
    struct Local
    {
        static void Append( CStudioModel *pM, const mstudiovertex_t *pSrc )
        {
            ModelVertex_t out;
            out.m_vPos = pSrc->m_vecPosition;
            out.m_vNormal = pSrc->m_vecNormal;
            out.m_vTexCoord.x = pSrc->m_vecTexCoord.x;
            out.m_vTexCoord.y = pSrc->m_vecTexCoord.y;

            // Up to three bones, ordered by descending weight.
            //
            // This used to keep only the dominant one, which is what a rigid
            // one-bone shader can use, and the comment here said so and called
            // it "a real quality loss with a real fix (the weighted combo,
            // which exists)". That is what the loss looks like on screen: at
            // every joint the surface belongs partly to two bones, and
            // snapping each vertex wholly to one tears the two halves apart as
            // the joint bends. Elbows, shoulders, hips and waists stretch.
            //
            // Ordering by weight matters twice. The shader derives the third
            // weight as 1 - w0 - w1, so the two it is handed have to be the
            // two that carry the most; and slot 0 stays the dominant bone,
            // which is what the load-time checks and the rigid fallback below
            // still read.
            out.m_nBone[0] = 0;
            out.m_nBone[1] = 0;
            out.m_nBone[2] = 0;
            out.m_flWeight[0] = 1.0f;
            out.m_flWeight[1] = 0.0f;
            out.m_nBoneCount = 1;
            {
                const mstudioboneweight_t &w = pSrc->m_BoneWeights;
                const int nCount = ( w.numbones > 0 && w.numbones <= 3 )
                                       ? w.numbones : 1;

                // Insertion sort over at most three entries, weight
                // descending. A zero-weight bone is dropped rather than
                // carried: it would consume a slot in the batch's bone table
                // and contribute nothing.
                int   nBone[3] = { 0, 0, 0 };
                float flWeight[3] = { 0.0f, 0.0f, 0.0f };
                int   nKept = 0;

                for ( int i = 0; i < nCount; ++i )
                {
                    const float flW = w.weight[i];
                    if ( flW <= 0.0f )
                        continue;

                    int nAt = nKept;
                    while ( nAt > 0 && flWeight[nAt - 1] < flW )
                    {
                        flWeight[nAt] = flWeight[nAt - 1];
                        nBone[nAt] = nBone[nAt - 1];
                        --nAt;
                    }
                    flWeight[nAt] = flW;
                    nBone[nAt] = w.bone[i] & 0xFF;
                    ++nKept;
                }

                if ( nKept > 0 )
                {
                    out.m_nBoneCount = (unsigned char)nKept;
                    for ( int i = 0; i < nKept; ++i )
                        out.m_nBone[i] = (unsigned char)nBone[i];

                    // Renormalise. studiomdl's weights sum to 1 already, but a
                    // dropped zero cannot change that and a rounded one can:
                    // a sum slightly under 1 makes the derived w2 slightly
                    // positive on a two-bone vertex, which pulls it a little
                    // towards a bone it does not belong to.
                    float flSum = 0.0f;
                    for ( int i = 0; i < nKept; ++i )
                        flSum += flWeight[i];

                    if ( flSum > 0.0f )
                    {
                        const float flInv = 1.0f / flSum;
                        out.m_flWeight[0] = flWeight[0] * flInv;
                        out.m_flWeight[1] = ( nKept > 1 )
                                                ? flWeight[1] * flInv : 0.0f;
                    }
                }
            }

            pM->m_vMins = pM->m_vMins.Min( out.m_vPos );
            pM->m_vMaxs = pM->m_vMaxs.Max( out.m_vPos );
            pM->m_Vertices.AddToTail( out );
        }
    };

    for ( int v = 0; v < nNumLODVerts; ++v )
        Local::Append( pModel, &pSrcVerts[v] );

    if ( pModel->m_Vertices.Count() < nNumLODVerts )
    {
        Warning( "HL2U: mdl: %s assembled %d of %d LOD0 vertices\n",
                 pszPath, pModel->m_Vertices.Count(), nNumLODVerts );
    }

    //-------------------------------------------------------------------------
    // Indices, from the VTX.
    //
    // The tree is bodypart -> model -> LOD -> mesh -> stripgroup -> strip, and
    // it has to be walked in lockstep with the MDL's bodypart -> model -> mesh
    // tree, because the material comes from the MDL side and the indices from
    // the VTX side. They agree on counts by construction; where they do not,
    // the files are mismatched and this bails rather than guessing.
    //-------------------------------------------------------------------------
    // A model with one bone is rigid: the model matrix does everything a
    // single bone matrix could, for less. Every static prop is this.
    const bool bSkinned = ( pModel->m_Bones.Count() > 1 );

    // Every field below is native: all three files were swapped whole at load
    // (the .mdl and .vvd by the cache, the .vtx above).
    const unsigned char *pVtxBase = vtxBuf.Base();
    const int nVtxBodyParts = pVtx->numBodyParts;
    const int nVtxBodyOfs = pVtx->bodyPartOffset;
    const int nMdlBodyParts = pStudio->numbodyparts;

    if ( nVtxBodyParts != nMdlBodyParts )
    {
        Warning( "HL2U: mdl: %s bodypart count differs (mdl %d, vtx %d)\n",
                 pszPath, nMdlBodyParts, nVtxBodyParts );
        return NULL;
    }

    for ( int b = 0; b < nMdlBodyParts; ++b )
    {
        const mstudiobodyparts_t *pMdlBody = pStudio->pBodypart( b );
        const OptimizedModel::BodyPartHeader_t *pVtxBody =
            (const OptimizedModel::BodyPartHeader_t *)( pVtxBase + nVtxBodyOfs ) + b;

        const int nMdlModels = pMdlBody->nummodels;
        const int nVtxModels = pVtxBody->numModels;
        const int nVtxModelOfs = pVtxBody->modelOffset;

        for ( int m = 0; m < nMdlModels && m < nVtxModels; ++m )
        {
            const mstudiomodel_t *pMdlModel = pMdlBody->pModel( m );
            const OptimizedModel::ModelHeader_t *pVtxModel =
                (const OptimizedModel::ModelHeader_t *)( (const unsigned char *)pVtxBody + nVtxModelOfs ) + m;

            // LOD 0.
            const int nVtxLods = pVtxModel->numLODs;
            if ( nVtxLods <= 0 )
                continue;
            const int nLodOfs = pVtxModel->lodOffset;
            const OptimizedModel::ModelLODHeader_t *pLod =
                (const OptimizedModel::ModelLODHeader_t *)( (const unsigned char *)pVtxModel + nLodOfs );

            const int nMdlMeshes = pMdlModel->nummeshes;
            const int nVtxMeshes = pLod->numMeshes;
            const int nVtxMeshOfs = pLod->meshOffset;

            // Where this model's vertices start inside the VVD's flat array.
            const int nModelVertexBase =
                pMdlModel->vertexindex / (int)sizeof( mstudiovertex_t );

            for ( int e = 0; e < nMdlMeshes && e < nVtxMeshes; ++e )
            {
                const mstudiomesh_t *pMdlMesh = pMdlModel->pMesh( e );
                const OptimizedModel::MeshHeader_t *pVtxMesh =
                    (const OptimizedModel::MeshHeader_t *)( (const unsigned char *)pLod + nVtxMeshOfs ) + e;

                const int nMaterial = pMdlMesh->material;

                // THE indirection. origMeshVertID is relative to this mesh's
                // own run of vertices, which begins at the model's base plus
                // the mesh's own offset. Using it as a global index gives
                // every mesh after the first the wrong geometry.
                const int nMeshVertBase =
                    nModelVertexBase + pMdlMesh->vertexoffset;

                ModelMesh_t out;
                out.m_nFirstBone = 0;
                out.m_nBoneCount = 0;
                out.m_nMaxBoneWeights = 1;
                out.m_nMaterial = nMaterial;
                out.m_nFirstIndex = pModel->m_Indices.Count();
                out.m_nIndexCount = 0;
                out.m_nFirstVertex = nMeshVertBase;
                out.m_nVertexCount = pMdlMesh->numvertices;

                const int nGroups = pVtxMesh->numStripGroups;
                const int nGroupOfs = pVtxMesh->stripGroupHeaderOffset;

                for ( int g = 0; g < nGroups; ++g )
                {
                    const OptimizedModel::StripGroupHeader_t *pGroup =
                        (const OptimizedModel::StripGroupHeader_t *)
                            ( (const unsigned char *)pVtxMesh + nGroupOfs ) + g;

                    const int nGroupVerts = pGroup->numVerts;
                    const int nGroupVertOfs = pGroup->vertOffset;
                    const int nGroupIndices = pGroup->numIndices;
                    const int nGroupIndexOfs = pGroup->indexOffset;
                    const int nStrips = pGroup->numStrips;
                    const int nStripOfs = pGroup->stripOffset;

                    const OptimizedModel::Vertex_t *pGroupVerts =
                        (const OptimizedModel::Vertex_t *)
                            ( (const unsigned char *)pGroup + nGroupVertOfs );
                    const unsigned short *pGroupIndices =
                        (const unsigned short *)
                            ( (const unsigned char *)pGroup + nGroupIndexOfs );

                    // A strip header is not always the same size. The
                    // STRIPGROUP_IS_MDL49 flag selects a wider
                    // StripHeader_v49_t, and walking the array with the wrong
                    // stride yields plausible-looking garbage rather than an
                    // obvious fault: every field after the first strip is
                    // misaligned. optimize.h's own pStrip() makes exactly this
                    // choice, and this has to make it too.
                    const bool bMdl49 =
                        ( pGroup->flags & OptimizedModel::STRIPGROUP_IS_MDL49 ) != 0;
                    const int nStripStride =
                        bMdl49 ? (int)sizeof( OptimizedModel::StripHeader_v49_t )
                               : (int)sizeof( OptimizedModel::StripHeader_t );

                    for ( int t = 0; t < nStrips; ++t )
                    {
                        const OptimizedModel::StripHeader_t *pStrip =
                            (const OptimizedModel::StripHeader_t *)
                                ( (const unsigned char *)pGroup + nStripOfs
                                  + t * nStripStride );

                        const int nStripIndices = pStrip->numIndices;
                        const int nStripFirst = pStrip->indexOffset;
                        const unsigned char nStripFlags = pStrip->flags;

                        const bool bTriStrip =
                            ( nStripFlags & OptimizedModel::STRIP_IS_TRISTRIP ) != 0;
                        if ( bTriStrip )
                            ++g_nTriStripsSeen;

                        //-----------------------------------------------------
                        // Skinned models take a different route entirely.
                        //
                        // A rigid model can index the VVD vertices directly,
                        // because every vertex means the same thing to every
                        // batch. A skinned one cannot: a vertex carries a SLOT
                        // into its batch bone table, and two batches holding
                        // different tables need the same mesh vertex to carry
                        // two different slots. One byte cannot.
                        //
                        // The format already solved this - Vertex_t stores
                        // boneID per STRIP-GROUP vertex, and studiomdl
                        // duplicates group vertices wherever a mesh vertex
                        // needs two mappings. So the skinned buffer is built
                        // from group vertices, one batch per strip, and the
                        // rigid path below is left exactly as it was rather
                        // than generalised - static props are almost all of
                        // what is drawn, and there is nothing to gain by
                        // putting them through a path built for characters.
                        //-----------------------------------------------------
                        if ( bSkinned )
                        {
                            ModelMesh_t stripOut;
                            stripOut.m_nMaterial = out.m_nMaterial;
                            stripOut.m_nFirstIndex = pModel->m_Indices.Count();
                            stripOut.m_nIndexCount = 0;
                            stripOut.m_nFirstVertex = pModel->m_Vertices.Count();
                            stripOut.m_nVertexCount = 0;
                            stripOut.m_nFirstBone = pModel->m_BoneTable.Count();
                            stripOut.m_nBoneCount = 0;
                            stripOut.m_nMaxBoneWeights = 1;

                            // The strip's bone table, built from the REAL
                            // bone indices its vertices carry, filled in as
                            // they are emitted.
                            //
                            // NOT from the strip's boneStateChanges, which was
                            // the first attempt and is wrong for a strip group
                            // that is not hardware-skinned. Vertex_t::boneID
                            // means two different things depending on
                            // STRIPGROUP_IS_HWSKINNED: hardware slots when it
                            // is set, GLOBAL bone indices when it is not. Of
                            // female_07's eight strip groups, seven are
                            // hardware-skinned and one is not - and reading
                            // that one's global indices as slots pulled its
                            // vertices onto whatever bone happened to sit at
                            // that table entry. On screen: arms stretched away
                            // from the body to a point on the floor.
                            //
                            // Deriving the table from the vertices sidesteps
                            // the distinction entirely, and cannot overflow:
                            // studiomdl guarantees at most 53 bones per strip,
                            // and the dominant bones are a subset of those.
                            unsigned char slotToBone[kMaxBonesPerBatch];
                            int nSlots = 0;

                            // The most bones any one vertex in this strip
                            // blends. Picks the shader combo at draw time.
                            int nMaxVertBones = 1;

                            // Group vertex -> our vertex, built as it goes so a
                            // strip carries only the vertices it uses.
                            g_VertRemap.SetCount( nGroupVerts );
                            for ( int r = 0; r < nGroupVerts; ++r )
                                g_VertRemap[r] = -1;

                            const int nSkinStep = bTriStrip ? 1 : 3;
                            for ( int i = 0; i + 2 < nStripIndices; i += nSkinStep )
                            {
                                int nTri[3];
                                bool bOk = true;

                                for ( int k = 0; k < 3; ++k )
                                {
                                    nTri[k] = -1;

                                    const int nIdx = nStripFirst + i + k;
                                    if ( nIdx < 0 || nIdx >= nGroupIndices )
                                    {
                                        bOk = false;
                                        break;
                                    }

                                    const int nGroupVert =
                                        pGroupIndices[nIdx];
                                    if ( nGroupVert < 0 || nGroupVert >= nGroupVerts )
                                    {
                                        bOk = false;
                                        break;
                                    }

                                    if ( g_VertRemap[nGroupVert] >= 0 )
                                    {
                                        nTri[k] = g_VertRemap[nGroupVert];
                                        continue;
                                    }

                                    const OptimizedModel::Vertex_t &gv =
                                        pGroupVerts[nGroupVert];

                                    const int nMeshVert =
                                        gv.origMeshVertID;
                                    if ( nMeshVert < 0 ||
                                         nMeshVert >= out.m_nVertexCount ||
                                         nMeshVertBase + nMeshVert >=
                                             pModel->m_Vertices.Count() )
                                    {
                                        bOk = false;
                                        break;
                                    }

                                    // Copy the VVD vertex, then replace each
                                    // real bone index it carries with the slot
                                    // this strip gives that bone.
                                    //
                                    // All three, not just the dominant one:
                                    // the batch's bone table has to name every
                                    // bone any of its vertices blends, or a
                                    // weighted vertex indexes a slot holding
                                    // some other bone's matrix. The set is
                                    // still bounded - studiomdl's
                                    // maxBonesPerStrip is the count of bones
                                    // the whole strip references, which is
                                    // exactly what this collects.
                                    ModelVertex_t v =
                                        pModel->m_Vertices[nMeshVertBase + nMeshVert];

                                    const int nVertBones =
                                        ( v.m_nBoneCount >= 1 && v.m_nBoneCount <= 3 )
                                            ? v.m_nBoneCount : 1;

                                    for ( int nb = 0; nb < nVertBones && bOk; ++nb )
                                    {
                                        int nSlot = -1;
                                        for ( int sc = 0; sc < nSlots; ++sc )
                                        {
                                            if ( slotToBone[sc] == v.m_nBone[nb] )
                                            {
                                                nSlot = sc;
                                                break;
                                            }
                                        }

                                        if ( nSlot < 0 )
                                        {
                                            if ( nSlots >= kMaxBonesPerBatch )
                                            {
                                                // Cannot happen for a file
                                                // studiomdl produced, and is a
                                                // dropped triangle rather than
                                                // a silently wrong one if it
                                                // does.
                                                ++g_nBoneTableOverflow;
                                                bOk = false;
                                                break;
                                            }
                                            nSlot = nSlots;
                                            slotToBone[nSlots++] = v.m_nBone[nb];
                                        }

                                        v.m_nBone[nb] = (unsigned char)nSlot;
                                    }

                                    if ( !bOk )
                                        break;

                                    // Unused slots point at the dominant bone
                                    // rather than at whatever byte was there.
                                    // Their weight is zero so they contribute
                                    // nothing either way, but a stray index is
                                    // still an index the shader will clamp and
                                    // address with.
                                    for ( int nb = nVertBones; nb < 3; ++nb )
                                        v.m_nBone[nb] = v.m_nBone[0];

                                    if ( nVertBones > nMaxVertBones )
                                        nMaxVertBones = nVertBones;

                                    const int nNew = pModel->m_Vertices.Count() -
                                                     stripOut.m_nFirstVertex;
                                    pModel->m_Vertices.AddToTail( v );
                                    g_VertRemap[nGroupVert] = nNew;
                                    nTri[k] = nNew;
                                }

                                if ( !bOk )
                                {
                                    ++g_nTrianglesRejected;
                                    continue;
                                }

                                if ( bTriStrip && ( i & 1 ) )
                                {
                                    const int nSwap = nTri[1];
                                    nTri[1] = nTri[2];
                                    nTri[2] = nSwap;
                                }

                                if ( nTri[0] == nTri[1] || nTri[1] == nTri[2] ||
                                     nTri[0] == nTri[2] )
                                    continue;

                                pModel->m_Indices.AddToTail( (unsigned short)nTri[0] );
                                pModel->m_Indices.AddToTail( (unsigned short)nTri[1] );
                                pModel->m_Indices.AddToTail( (unsigned short)nTri[2] );
                                stripOut.m_nIndexCount += 3;
                            }

                            stripOut.m_nVertexCount =
                                pModel->m_Vertices.Count() - stripOut.m_nFirstVertex;

                            // The table is only complete once every vertex has
                            // been seen, so it is committed here rather than
                            // up front.
                            for ( int sc = 0; sc < nSlots; ++sc )
                                pModel->m_BoneTable.AddToTail( slotToBone[sc] );
                            stripOut.m_nBoneCount = nSlots;
                            stripOut.m_nMaxBoneWeights = nMaxVertBones;

                            if ( stripOut.m_nIndexCount > 0 && nSlots > 0 )
                                pModel->m_Meshes.AddToTail( stripOut );

                            continue;
                        }

                        // Emit whole triangles or none of them.
                        //
                        // The previous version bounds-checked each index on its
                        // own and skipped past a bad one individually. Indices
                        // come in threes, so dropping exactly one shifts every
                        // triangle after it by a vertex - a single bad index
                        // turned the remainder of the strip group into shredded
                        // geometry. A model either drew correctly or was
                        // unrecognisable, with nothing logged either way.
                        const int nStep = bTriStrip ? 1 : 3;
                        for ( int i = 0; i + 2 < nStripIndices; i += nStep )
                        {
                            int nTri[3];
                            bool bOk = true;

                            for ( int k = 0; k < 3; ++k )
                            {
                                nTri[k] = -1;

                                const int nIdx = nStripFirst + i + k;
                                if ( nIdx < 0 || nIdx >= nGroupIndices )
                                {
                                    bOk = false;
                                    break;
                                }

                                const int nGroupVert = pGroupIndices[nIdx];
                                if ( nGroupVert < 0 || nGroupVert >= nGroupVerts )
                                {
                                    bOk = false;
                                    break;
                                }

                                // THE indirection: origMeshVertID is relative
                                // to this mesh's own run of vertices.
                                const int nMeshVert =
                                    pGroupVerts[nGroupVert].origMeshVertID;
                                if ( nMeshVert < 0 || nMeshVert >= out.m_nVertexCount ||
                                     nMeshVertBase + nMeshVert >= pModel->m_Vertices.Count() )
                                {
                                    bOk = false;
                                    break;
                                }

                                nTri[k] = nMeshVert;
                            }

                            if ( !bOk )
                            {
                                ++g_nTrianglesRejected;
                                continue;
                            }

                            // A tristrip is a sliding window whose winding
                            // alternates every step. Treating one as a triangle
                            // list - which is what ignoring the strip headers
                            // did - is the other way a model comes out
                            // shredded, and it is silent in the same way.
                            if ( bTriStrip && ( i & 1 ) )
                            {
                                const int nSwap = nTri[1];
                                nTri[1] = nTri[2];
                                nTri[2] = nSwap;
                            }

                            // Strips carry degenerate triangles to stitch
                            // separate runs together. They draw nothing and are
                            // not an error, so they are not counted as one.
                            if ( nTri[0] == nTri[1] || nTri[1] == nTri[2] ||
                                 nTri[0] == nTri[2] )
                                continue;

                            pModel->m_Indices.AddToTail( (unsigned short)nTri[0] );
                            pModel->m_Indices.AddToTail( (unsigned short)nTri[1] );
                            pModel->m_Indices.AddToTail( (unsigned short)nTri[2] );
                            out.m_nIndexCount += 3;
                        }
                    }
                }

                if ( out.m_nIndexCount > 0 )
                    pModel->m_Meshes.AddToTail( out );
            }
        }
    }

    pModel->m_bValid = ( pModel->m_Indices.Count() > 0 );

    // Until a sequence is chosen the model does not move, so the bind bounds
    // are the right thing to cull against. ApplyIdlePose widens these for
    // anything it animates.
    pModel->m_vCullMins = pModel->m_vMins;
    pModel->m_vCullMaxs = pModel->m_vMaxs;

    if ( !pModel->m_bValid )
    {
        Warning( "HL2U: mdl: %s produced no geometry\n", pszPath );
        return NULL;
    }

    return pModel;
}

//-----------------------------------------------------------------------------
void ReportModelGeometry()
{
    Msg( "HL2U: mdl: %d tristrip(s), %d triangle(s) rejected\n",
         g_nTriStripsSeen, g_nTrianglesRejected );

    // The skeleton, and the one number that says whether the bone math is
    // right. bind * poseToBone must be the identity; anything meaningfully
    // above zero means every skinned vertex would be placed by broken
    // matrices, and it is far easier to read one figure here than to work it
    // out from a mangled character on screen.
    int nSkeletal = 0, nMaxBones = 0;
    float flWorst = 0.0f;
    const CStudioModel *pWorst = NULL;

    for ( int i = 0; i < g_Models.Count(); ++i )
    {
        const CStudioModel *pModel = g_Models[i];
        if ( !pModel || pModel->m_Bones.Count() <= 1 )
            continue;

        ++nSkeletal;
        if ( pModel->m_Bones.Count() > nMaxBones )
            nMaxBones = pModel->m_Bones.Count();
        if ( pModel->m_flBindError > flWorst )
        {
            flWorst = pModel->m_flBindError;
            pWorst = pModel;
        }
    }

    Msg( "HL2U: mdl: %d model(s) with a skeleton, most bones %d (limit %d)\n",
         nSkeletal, nMaxBones, 53 );

    // What the skinned vertices actually carry.
    //
    // Every check above this one is about the SKELETON. None looks at the two
    // numbers the shader blends with, and a `nopose` render - where all 53
    // slots hold the same matrix, so the bone INDEX cannot matter - still came
    // out torn. That leaves the weights, and leaves them unmeasured: the
    // shader derives w2 = 1 - w0 - w1, which is a convex combination only
    // while w0 + w1 <= 1. Past that w2 goes negative and the blend
    // extrapolates instead of interpolating - the vertex leaves the model.
    {
        int nVerts = 0, nOverOne = 0, nSlotOver = 0;
        float flMaxSum = 0.0f, flMinSum = 2.0f;
        const CStudioModel *pWorstSum = NULL;

        for ( int i = 0; i < g_Models.Count(); ++i )
        {
            const CStudioModel *pModel = g_Models[i];
            if ( !pModel || pModel->m_Bones.Count() <= 1 )
                continue;

            for ( int m = 0; m < pModel->m_Meshes.Count(); ++m )
            {
                const ModelMesh_t &mesh = pModel->m_Meshes[m];
                if ( mesh.m_nBoneCount <= 0 )
                    continue;

                for ( int v = 0; v < mesh.m_nVertexCount; ++v )
                {
                    const int nVert = mesh.m_nFirstVertex + v;
                    if ( !pModel->m_Vertices.IsValidIndex( nVert ) )
                        break;

                    const ModelVertex_t &vert = pModel->m_Vertices[nVert];
                    const float flSum = vert.m_flWeight[0] + vert.m_flWeight[1];

                    ++nVerts;
                    if ( flSum > 1.001f )
                    {
                        ++nOverOne;
                        if ( flSum > flMaxSum )
                            pWorstSum = pModel;
                    }
                    if ( flSum > flMaxSum ) flMaxSum = flSum;
                    if ( flSum < flMinSum ) flMinSum = flSum;

                    for ( int k = 0; k < 3; ++k )
                    {
                        if ( vert.m_nBone[k] >= mesh.m_nBoneCount ||
                             vert.m_nBone[k] >= 53 )
                            ++nSlotOver;
                    }
                }
            }
        }

        Msg( "HL2U: mdl: skin weights - %d vertex(es), w0+w1 in %.4f..%.4f, "
             "%d over 1.0 (%s); %d slot(s) out of range\n",
             nVerts, flMinSum, flMaxSum, nOverOne,
             pWorstSum ? pWorstSum->m_Name.Get() : "-", nSlotOver );
    }

    // Per batch, under `dumpskin`. The aggregate above says every index is in
    // range and says nothing about WHICH indices exist - and "how high does a
    // slot number go on this model" is the question a `nopose` tear turns on,
    // because every slot holds the same matrix and only the number can differ.
    // `mw` is the shader combo the batch selects: 1 is the rigid one, 2 and 3
    // the weighted one.
    if ( g_bSkinCensus )
    {
        for ( int i = 0; i < g_Models.Count(); ++i )
        {
            const CStudioModel *pModel = g_Models[i];
            if ( !pModel || pModel->m_Bones.Count() <= 1 )
                continue;

            for ( int m = 0; m < pModel->m_Meshes.Count(); ++m )
            {
                const ModelMesh_t &mesh = pModel->m_Meshes[m];
                if ( mesh.m_nBoneCount <= 0 )
                    continue;

                int nLo = 255, nHi = -1;
                for ( int v = 0; v < mesh.m_nVertexCount; ++v )
                {
                    const int nVert = mesh.m_nFirstVertex + v;
                    if ( !pModel->m_Vertices.IsValidIndex( nVert ) )
                        break;
                    const ModelVertex_t &vert = pModel->m_Vertices[nVert];
                    for ( int k = 0; k < 3; ++k )
                    {
                        const int s = (int)vert.m_nBone[k];
                        if ( s < nLo ) nLo = s;
                        if ( s > nHi ) nHi = s;
                    }
                }

                Msg( "HL2U: mdl: skinmesh %s m%d - %d slot(s) from %d, mw %d, "
                     "%d vert(s), idx %d..%d\n",
                     pModel->m_Name.Get(), m, mesh.m_nBoneCount,
                     mesh.m_nFirstBone, mesh.m_nMaxBoneWeights,
                     mesh.m_nVertexCount, nLo, nHi );
            }
        }
    }

    if ( g_nBoneTableOverflow )
    {
        Warning( "HL2U: mdl: %d strip(s) needed more than %d bones\n",
                 g_nBoneTableOverflow, kMaxBonesPerBatch );
    }

    //-------------------------------------------------------------------------
    // Is every vertex assigned to a bone that is anywhere near it?
    //
    // A vertex is authored in the bind pose, and so is its bone, so the two
    // are within a limb's thickness of each other - a few tens of units at
    // most. A vertex assigned to the WRONG bone is usually metres away, and in
    // the bind pose that is completely invisible, because every skinning
    // matrix is the identity and the vertex lands correctly regardless. It
    // only appears once a pose exists, as geometry stretched between where it
    // is and where its bone went.
    //
    // Which is exactly how it appeared: arms streaming away from two of three
    // citizens toward a point on the floor.
    //-------------------------------------------------------------------------
    // Measured as a FRACTION of the model's own size, not in absolute units.
    // The first version used a flat 40-unit threshold and named
    // Citadel_pods.mdl, where a single bone legitimately spans a whole pod 154
    // units across. A threshold tuned to a human says nothing useful about a
    // building.
    float flWorstReach = 0.0f;
    const CStudioModel *pReachModel = NULL;
    int nSlotOutOfRange = 0;
    int nSingleBoneSkipped = 0;

    for ( int i = 0; i < g_Models.Count(); ++i )
    {
        const CStudioModel *pModel = g_Models[i];
        if ( !pModel || pModel->m_Bones.Count() <= 1 )
            continue;

        float flModelWorst = 0.0f;
        int nModelWorstBone = -1;

        // Count how many DISTINCT dominant bones this model's vertices reference.
        // See docs/WORLD.md section 9.12.3: some props (doors, brooms) have a
        // hinge-mounted skeleton where every vertex belongs to a single bone, so
        // the far edge is legitimately far from the bone's origin. Skip the
        // distance check for such single-bone models.
        CUtlVector< int > distinctBones;
        for ( int m = 0; m < pModel->m_Meshes.Count(); ++m )
        {
            const ModelMesh_t &mesh = pModel->m_Meshes[m];
            if ( mesh.m_nBoneCount <= 0 )
                continue;

            for ( int v = 0; v < mesh.m_nVertexCount; ++v )
            {
                const int nVert = mesh.m_nFirstVertex + v;
                if ( !pModel->m_Vertices.IsValidIndex( nVert ) )
                    break;

                const int nSlot = pModel->m_Vertices[nVert].m_nBone[0];
                if ( nSlot >= mesh.m_nBoneCount )
                    continue;

                const int nBone = pModel->m_BoneTable[ mesh.m_nFirstBone + nSlot ];
                if ( distinctBones.Find( nBone ) < 0 )
                {
                    distinctBones.AddToTail( nBone );
                }
            }
        }

        bool bSingleBoneSkeleton = ( distinctBones.Count() == 1 );
        if ( bSingleBoneSkeleton )
        {
            ++nSingleBoneSkipped;
        }

        // Do the assembled batch vertices still lie inside the bounds the VVD
        // produced?
        //
        // m_vMins/m_vMaxs come from the raw VVD read, before any of the strip
        // assembly. If a batch vertex is outside them, the assembly copied
        // from the wrong source vertex - which is a different fault from a
        // wrong bone, and looks identical on screen.
        Vector vAsmMins( 1e9f, 1e9f, 1e9f );
        Vector vAsmMaxs( -1e9f, -1e9f, -1e9f );
        bool bAnyAsm = false;

        for ( int m = 0; m < pModel->m_Meshes.Count(); ++m )
        {
            const ModelMesh_t &mesh = pModel->m_Meshes[m];
            if ( mesh.m_nBoneCount <= 0 )
                continue;

            for ( int v = 0; v < mesh.m_nVertexCount; ++v )
            {
                const int nVert = mesh.m_nFirstVertex + v;
                if ( !pModel->m_Vertices.IsValidIndex( nVert ) )
                    break;

                const int nSlot = pModel->m_Vertices[nVert].m_nBone[0];
                if ( nSlot >= mesh.m_nBoneCount )
                {
                    ++nSlotOutOfRange;
                    continue;
                }

                const int nBone =
                    pModel->m_BoneTable[ mesh.m_nFirstBone + nSlot ];
                if ( !pModel->m_Bones.IsValidIndex( nBone ) )
                    continue;

                const matrix3x4_t &bind = pModel->m_Bones[nBone].m_BindToModel;
                const Vector vBone( bind[0][3], bind[1][3], bind[2][3] );
                const float flDist =
                    pModel->m_Vertices[nVert].m_vPos.DistTo( vBone );

                vAsmMins = vAsmMins.Min( pModel->m_Vertices[nVert].m_vPos );
                vAsmMaxs = vAsmMaxs.Max( pModel->m_Vertices[nVert].m_vPos );
                bAnyAsm = true;

                const float flSize = pModel->m_vMaxs.DistTo( pModel->m_vMins );
                const float flFrac = ( flSize > 1.0f ) ? ( flDist / flSize ) : 0.0f;

                if ( flFrac > flModelWorst )
                {
                    flModelWorst = flFrac;
                    nModelWorstBone = nBone;
                }

                if ( !bSingleBoneSkeleton && flFrac > flWorstReach )
                {
                    flWorstReach = flFrac;
                    pReachModel = pModel;
                }
            }
        }

        // Per model, not just the worst overall. The single-worst figure kept
        // naming large multi-part props - a Citadel pod, a two-panel blast
        // window - where one bone legitimately spans most of the model, and
        // said nothing about the characters that were actually broken.
        if ( bAnyAsm )
        {
            const float flOut = MAX(
                ( pModel->m_vMins - vAsmMins ).Length(),
                ( vAsmMaxs - pModel->m_vMaxs ).Length() );
            const float flSize = pModel->m_vMaxs.DistTo( pModel->m_vMins );
            if ( flSize > 1.0f && flOut > flSize * 0.02f )
            {
                Warning( "HL2U: mdl:   %-42s batch verts escape the VVD bounds "
                         "by %.1f units\n", pModel->m_Name.Get(), flOut );
            }
        }

        if ( flModelWorst > 0.35f && !bSingleBoneSkeleton )
        {
            Warning( "HL2U: mdl:   %-42s %3.0f%% (bone %d %s)\n",
                     pModel->m_Name.Get(), flModelWorst * 100.0f,
                     nModelWorstBone,
                     pModel->m_Bones.IsValidIndex( nModelWorstBone )
                         ? pModel->m_Bones[nModelWorstBone].m_Name.Get() : "?" );
        }
    }

    if ( nSkeletal > 0 )
    {
        char szSummary[256];
        const char *pszStatus = ( flWorstReach < 0.5f ) ? " - OK" : " - MISASSIGNED";
        if ( nSingleBoneSkipped > 0 )
        {
            V_snprintf( szSummary, sizeof( szSummary ),
                       ", %d single-bone model(s) skipped", nSingleBoneSkipped );
        }
        else
        {
            szSummary[0] = '\0';
        }
        Msg( "HL2U: mdl: furthest vertex from its own bone %.0f%% of the "
             "model's size%s%s\n",
             flWorstReach * 100.0f,
             pszStatus,
             szSummary );
        if ( flWorstReach >= 0.5f && pReachModel )
        {
            Warning( "HL2U: mdl:   worst is '%s'\n", pReachModel->m_Name.Get() );
        }
        if ( nSlotOutOfRange )
        {
            Warning( "HL2U: mdl: %d vertex slot(s) outside their bone table\n",
                     nSlotOutOfRange );
        }
    }

    if ( nSkeletal > 0 )
    {
        Msg( "HL2U: mdl: bind pose x poseToBone worst deviation from identity "
             "%.6f%s\n",
             flWorst,
             ( flWorst < 0.01f ) ? " - OK" : " - BONE MATH IS WRONG" );
        if ( flWorst >= 0.01f && pWorst )
        {
            Warning( "HL2U: mdl:   worst is '%s'\n", pWorst->m_Name.Get() );
        }
    }
}

//-----------------------------------------------------------------------------
void ResolveModelMaterials()
{
    if ( !materials )
        return;

    int nResolved = 0, nFailed = 0, nErrorShader = 0, nSecondaryDir = 0;

    for ( int i = 0; i < g_Models.Count(); ++i )
    {
        CStudioModel *pModel = g_Models[i];
        pModel->m_Materials.SetCount( pModel->m_MaterialNames.Count() );

        for ( int m = 0; m < pModel->m_MaterialNames.Count(); ++m )
        {
            // Try every search directory, not just the first. The material
            // name is the cross product of the texture name and this list, and
            // which directory holds a given texture is not recorded anywhere -
            // asking is the only way to find out.
            IMaterial *pMat = NULL;
            const int nDirs = pModel->m_TextureDirs.Count();

            for ( int d = 0; d < nDirs && m < pModel->m_TextureNames.Count(); ++d )
            {
                char szTry[MAX_PATH];
                V_snprintf( szTry, sizeof( szTry ), "%s%s",
                            pModel->m_TextureDirs[d].Get(),
                            pModel->m_TextureNames[m].Get() );

                IMaterial *pTry = materials->FindMaterial(
                    szTry, TEXTURE_GROUP_MODEL, false );

                if ( !IsErrorMaterial( pTry ) )
                {
                    pMat = pTry;
                    pModel->m_MaterialNames[m].Set( szTry );
                    if ( d > 0 )
                        ++nSecondaryDir;
                    break;
                }
            }

            if ( !pMat )
            {
                // No directory worked, or the model carries none at all.
                pMat = materials->FindMaterial(
                    pModel->m_MaterialNames[m].Get(), TEXTURE_GROUP_MODEL,
                    false );
            }

            if ( IsErrorMaterial( pMat ) )
            {
                pModel->m_Materials[m] = NULL;
                ++nFailed;
                if ( nFailed <= 6 )
                {
                    Warning( "HL2U: mdl:   no material '%s'\n",
                             pModel->m_MaterialNames[m].Get() );
                }
                continue;
            }

            // Same rule as the world: FindMaterial hands back refcount zero
            // and Bind substitutes the error material for anything at zero.
            pMat->IncrementReferenceCount();
            pModel->m_Materials[m] = pMat;
            ++nResolved;

            // The check bsp_load.cpp carries and this path never did - which
            // is why the problem it catches went unseen for so long, because
            // the materials that hit it are all on models.
            //
            // A VMT naming a shader the port does not register still produces
            // a material, and that material answers IsErrorMaterial() with
            // FALSE. Only the shader is substituted, with shader_error, which
            // sets NO render state: no depth test, no depth write, no cull, no
            // blend. The mesh then draws with whatever the previous draw left
            // in those registers, so the symptom moves with draw order and
            // looks like model corruption rather than like a missing shader.
            const char *pszShader = pMat->GetShaderName();
            if ( pszShader && Q_stristr( pszShader, "error" ) )
            {
                ++nErrorShader;
                if ( nErrorShader <= 8 )
                {
                    Warning( "HL2U: mdl:   '%s' resolved but its shader did "
                             "not (-> %s)\n",
                             pModel->m_MaterialNames[m].Get(), pszShader );
                }
            }
        }
    }

    Msg( "HL2U: mdl: %d model(s), %d material(s) resolved, %d unresolved\n",
         g_Models.Count(), nResolved, nFailed );

    if ( nSecondaryDir )
    {
        Msg( "HL2U: mdl: %d material(s) found outside the model's FIRST "
             "texture directory\n", nSecondaryDir );
    }

    if ( nErrorShader )
    {
        Warning( "HL2U: mdl: %d model material(s) fell back to shader_error. "
                 "Their render state is undefined - eyes through the back of "
                 "a head, teeth z-fighting a face. Register the shader they "
                 "name; tools/map_shader_census.py lists them per map.\n",
                 nErrorShader );
    }
    else
    {
        Msg( "HL2U: mdl: every model material resolved to a real shader\n" );
    }
}

//-----------------------------------------------------------------------------
void UnloadModels()
{
    // The resident MDLs, .ani blocks and virtualmodel_t's live in the model
    // cache, not here. Each CStudioModel holds one reference (FindMDL's), and
    // dropping it here is what frees them: at zero the cache flushes the
    // model, and FreeVirtualModel releases its $includemodel handles in turn.
    // Same call as the models themselves, so a map change frees both halves -
    // a studiohdr_t outliving the CStudioModel that referenced it would be a
    // dangling read at the next pose.
    //
    // After the app system group's Shutdown the cache has already freed
    // everything; IMDLCache::Release is a no-op then (it checks its own
    // initialised flag), so the order of the two at exit does not matter.
    for ( int i = 0; i < g_Models.Count(); ++i )
    {
        if ( g_pMDLCache && g_Models[i]->m_hMDL != MDLHANDLE_INVALID )
            g_pMDLCache->Release( g_Models[i]->m_hMDL );
        delete g_Models[i];
    }
    g_Models.Purge();
}

bool g_bFlatBones = false;
bool g_bFlatWeights = false;
int  g_nForceSlot = -1;

void SetFlatSkin( bool bBones, bool bWeights )
{
    g_bFlatBones = bBones;
    g_bFlatWeights = bWeights;
}

void SetForceSlot( int nSlot )
{
    g_nForceSlot = nSlot;
}

void SetSkinCensus( bool bVerbose )
{
    g_bSkinCensus = bVerbose;
}

int ForcedSlot()
{
    return g_nForceSlot;
}

void BuildStaticMeshes( IMatRenderContext *pRenderContext )
{
    if ( !pRenderContext )
        return;

    int nBuilt = 0, nTooBig = 0, nAlready = 0;

    for ( int i = 0; i < g_Models.Count(); ++i )
    {
        CStudioModel *pModel = g_Models[i];
        if ( !pModel || !pModel->m_bValid )
            continue;

        if ( pModel->m_pStaticMesh )
        {
            ++nAlready;
            continue;
        }

        const int nVerts = pModel->m_Vertices.Count();
        const int nIndices = pModel->m_Indices.Count();
        if ( nVerts <= 0 || nIndices <= 0 )
            continue;

        // 16-bit indices address 65536 vertices. A model past that cannot be
        // drawn from one buffer and keeps the dynamic path rather than being
        // drawn wrong - 32-bit index support is docs/WORLD.md section 10's row.
        if ( nVerts > 65535 )
        {
            ++nTooBig;
            continue;
        }

        IMesh *pMesh = pRenderContext->CreateStaticMesh(
            VERTEX_POSITION | VERTEX_NORMAL | VERTEX_COLOR |
            VERTEX_TEXCOORD_SIZE( 0, 2 ),
            "HL2U_models" );
        if ( !pMesh )
            continue;

        CMeshBuilder builder;
        builder.Begin( pMesh, MATERIAL_TRIANGLES, nVerts, nIndices );

        for ( int v = 0; v < nVerts; ++v )
        {
            const ModelVertex_t &src = pModel->m_Vertices[v];
            builder.Position3fv( src.m_vPos.Base() );
            builder.Normal3fv( src.m_vNormal.Base() );
            builder.TexCoord2fv( 0, src.m_vTexCoord.Base() );
            builder.Color4ub( 255, 255, 255, 255 );

            // The bone slot. Written for every model, rigid or not: a rigid
            // model's vertices all carry slot 0 and the skinned combo is never
            // selected for them, so it costs one byte that is already in the
            // stride and removes a branch from the hot loop.
            //
            // Easy to leave out and impossible to notice: while every skinning
            // matrix is the identity, a vertex reading the wrong slot lands in
            // exactly the right place. It only matters once a pose exists,
            // which is the worst time to discover the attribute never reached
            // the buffer.
            // All three bone slots and the two stored weights.
            //
            // The third weight is not written: the shader derives it as
            // 1 - w0 - w1 (vertexlitweighted.vsh), which is also why the two
            // written here have to be the two largest - mdl_load sorts them.
            // A single-bone vertex carries w0 = 1, which makes the weighted
            // shader agree exactly with the rigid one for that vertex.
            // `flatskin` writes slot 0 at full weight for every vertex,
            // which makes the skinned shader a restatement of the rigid one:
            // it blends three copies of one matrix. Combined with `nopose`,
            // where every slot holds the instance matrix, the skinned draw is
            // then obliged to be pixel-identical to `noskin`. Anything left
            // over is in the shader or the attribute fetch rather than in the
            // per-vertex data, which is the one link none of the CPU-side
            // censuses can see.
            if ( g_nForceSlot >= 0 )
            {
                // `forceslot k` - every vertex reads slot k. `flatbones` is
                // this with k pinned at 0, which is exactly the value that
                // cannot distinguish a working relative read from a broken
                // one.
                builder.BoneMatrix( 0, g_nForceSlot );
                builder.BoneMatrix( 1, g_nForceSlot );
                builder.BoneMatrix( 2, g_nForceSlot );
            }
            else if ( g_bFlatBones )
            {
                builder.BoneMatrix( 0, 0 );
                builder.BoneMatrix( 1, 0 );
                builder.BoneMatrix( 2, 0 );
            }
            else
            {
                builder.BoneMatrix( 0, src.m_nBone[0] );
                builder.BoneMatrix( 1, src.m_nBone[1] );
                builder.BoneMatrix( 2, src.m_nBone[2] );
            }

            if ( g_bFlatWeights )
            {
                builder.BoneWeight( 0, 1.0f );
                builder.BoneWeight( 1, 0.0f );
            }
            else
            {
                builder.BoneWeight( 0, src.m_flWeight[0] );
                builder.BoneWeight( 1, src.m_flWeight[1] );
            }
            builder.AdvanceVertex();
        }

        // Indices are stored per mesh and RELATIVE to that mesh's first
        // vertex, because the dynamic path uploads one mesh's range at a time.
        // A single buffer holds the whole model, so they have to be rebased.
        //
        // Written mesh by mesh in order, which keeps each mesh's existing
        // m_nFirstIndex valid as an offset into this buffer - the draw then
        // needs no second index table.
        for ( int m = 0; m < pModel->m_Meshes.Count(); ++m )
        {
            const ModelMesh_t &mesh = pModel->m_Meshes[m];
            for ( int k = 0; k < mesh.m_nIndexCount; ++k )
            {
                const int nRel = pModel->m_Indices[ mesh.m_nFirstIndex + k ];
                builder.FastIndex( (unsigned short)( mesh.m_nFirstVertex + nRel ) );
            }
        }

        builder.End();

        pModel->m_pStaticMesh = pMesh;
        ++nBuilt;
    }

    Msg( "HL2U: mdl: static meshes %d built, %d already, %d too big for 16-bit\n",
         nBuilt, nAlready, nTooBig );
}

//-----------------------------------------------------------------------------
int ModelCacheCount()
{
    return g_Models.Count();
}

const CStudioModel *CachedModel( int nIndex )
{
    if ( nIndex < 0 || nIndex >= g_Models.Count() )
        return NULL;
    return g_Models[nIndex];
}

//-----------------------------------------------------------------------------
CStudioModel *MutableCachedModel( int nIndex )
{
    if ( nIndex < 0 || nIndex >= g_Models.Count() )
        return NULL;
    return g_Models[nIndex];
}

} // namespace world
