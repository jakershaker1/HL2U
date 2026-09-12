//=============================================================================
// mdl_load.cpp - studiomodel loading for static props.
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
//      any index means anything. Models without fixups read straight through,
//      which is why ignoring the table appears to work until it does not.
//
// See docs/WORLD.md section 8.5.
//=============================================================================

#include "mdl_load.h"

#include "studio.h"
#include "optimize.h"
#include "filesystem.h"
#include "materialsystem/imaterial.h"
#include "materialsystem/imaterialsystem.h"
#include "materialsystem/imesh.h"
#include "tier0/dbg.h"
#include "tier1/strtools.h"
#include "tier1/byteswap.h"

#include <string.h>

// The MDL magic. studio.h defines MODEL_VERTEX_FILE_ID for the VVD but names
// no constant for the MDL itself, so it is written out here in the same shape:
// 'IDST' read as a little-endian int.
#define HL2U_STUDIO_FILE_ID  ( ( 'T' << 24 ) + ( 'S' << 16 ) + ( 'D' << 8 ) + 'I' )


namespace
{

// Diagnostics for the two ways a model used to come out shredded. Both
// were silent - the geometry was wrong, not absent - so they are counted
// and reported rather than left to be noticed by eye.
int g_nTriStripsSeen = 0;
int g_nTrianglesRejected = 0;

CUtlVector< world::CStudioModel * > g_Models;

//-----------------------------------------------------------------------------
// Same construction as bsp_swap.cpp: the file is little-endian, the machine is
// whatever it is, so this is a no-op on a little-endian host and a swap on
// Espresso with no platform gate.
//-----------------------------------------------------------------------------
CByteswap &MdlSwapper()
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

// Named Mdl* rather than Swap*: tier0/platform.h already defines SwapShort
// and SwapFloat as macros, and a function with the same name is quietly
// replaced by the macro rather than shadowing it.
inline int MdlInt( int v )
{
    MdlSwapper().SwapBufferToTargetEndian< int >( &v );
    return v;
}

inline short MdlShort( short v )
{
    MdlSwapper().SwapBufferToTargetEndian< short >( &v );
    return v;
}

inline unsigned short MdlUShort( unsigned short v )
{
    short s = (short)v;
    MdlSwapper().SwapBufferToTargetEndian< short >( &s );
    return (unsigned short)s;
}

inline float MdlFloat( float v )
{
    MdlSwapper().SwapBufferToTargetEndian< float >( &v );
    return v;
}

inline Vector MdlVector( const Vector &v )
{
    return Vector( MdlFloat( v.x ), MdlFloat( v.y ), MdlFloat( v.z ) );
}

//-----------------------------------------------------------------------------
// Read a whole file into a buffer.
//
// Models are read whole rather than streamed because every structure in all
// three files addresses the others by byte offset from its own base - there is
// no seekable record layout to walk.
//-----------------------------------------------------------------------------
bool ReadWholeFile( IFileSystem *pFS, const char *pszPath,
                    CUtlVector< unsigned char > &buf )
{
    buf.RemoveAll();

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

    CStudioModel *pModel = new CStudioModel;
    pModel->m_Name.Set( pszPath );
    g_Models.AddToTail( pModel );

    //-------------------------------------------------------------------------
    // The three files. Derive the siblings from the .mdl path.
    //-------------------------------------------------------------------------
    char szBase[MAX_PATH];
    V_strncpy( szBase, pszPath, sizeof( szBase ) );
    V_StripExtension( szBase, szBase, sizeof( szBase ) );

    char szVvd[MAX_PATH], szVtx[MAX_PATH];
    V_snprintf( szVvd, sizeof( szVvd ), "%s.vvd", szBase );
    V_snprintf( szVtx, sizeof( szVtx ), "%s.dx90.vtx", szBase );

    CUtlVector< unsigned char > mdlBuf, vvdBuf, vtxBuf;
    if ( !ReadWholeFile( pFileSystem, pszPath, mdlBuf ) )
    {
        Warning( "HL2U: mdl: could not open %s\n", pszPath );
        return NULL;
    }
    if ( !ReadWholeFile( pFileSystem, szVvd, vvdBuf ) )
    {
        Warning( "HL2U: mdl: could not open %s\n", szVvd );
        return NULL;
    }
    if ( !ReadWholeFile( pFileSystem, szVtx, vtxBuf ) )
    {
        Warning( "HL2U: mdl: could not open %s\n", szVtx );
        return NULL;
    }

    //-------------------------------------------------------------------------
    // Headers. Read fields through Swap* rather than swapping the structs in
    // place: studiohdr_t is enormous, most of it is animation and flex data
    // this does not touch, and a datadesc for all of it would be a large
    // surface to get wrong for no benefit.
    //-------------------------------------------------------------------------
    const studiohdr_t *pStudio = (const studiohdr_t *)mdlBuf.Base();
    const int nStudioId  = MdlInt( pStudio->id );
    const int nStudioVer = MdlInt( pStudio->version );
    const int nChecksum  = MdlInt( pStudio->checksum );

    if ( nStudioId != HL2U_STUDIO_FILE_ID )
    {
        Warning( "HL2U: mdl: %s is not a studiomodel (id 0x%08x)\n",
                 pszPath, nStudioId );
        return NULL;
    }

    const vertexFileHeader_t *pVvd = (const vertexFileHeader_t *)vvdBuf.Base();
    const int nVvdId  = MdlInt( pVvd->id );
    const int nVvdVer = MdlInt( pVvd->version );
    const int nVvdSum = MdlInt( pVvd->checksum );

    if ( nVvdId != MODEL_VERTEX_FILE_ID )
    {
        Warning( "HL2U: mdl: %s is not a VVD (id 0x%08x)\n", szVvd, nVvdId );
        return NULL;
    }

    const OptimizedModel::FileHeader_t *pVtx =
        (const OptimizedModel::FileHeader_t *)vtxBuf.Base();
    const int nVtxVer = MdlInt( pVtx->version );
    const int nVtxSum = MdlInt( pVtx->checkSum );

    // The checksum is the only thing tying the three files together. A
    // mismatch means they came from different compiles of the model, and the
    // indices will address vertices that moved - which produces geometry that
    // is plausibly shaped and completely wrong.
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
        const int nBones = MdlInt( pStudio->numbones );
        const int nBoneIndex = MdlInt( pStudio->boneindex );

        if ( nBones > 0 && nBones <= 256 &&
             nBoneIndex + nBones * (int)sizeof( mstudiobone_t ) <= mdlBuf.Count() )
        {
            pModel->m_Bones.SetCount( nBones );

            for ( int b = 0; b < nBones; ++b )
            {
                const mstudiobone_t *pSrc =
                    (const mstudiobone_t *)( mdlBuf.Base() + nBoneIndex ) + b;
                ModelBone_t &dst = pModel->m_Bones[b];

                dst.m_nParent = MdlInt( pSrc->parent );
                dst.m_vPos = MdlVector( pSrc->pos );
                dst.m_Quat.Init( MdlFloat( pSrc->quat.x ), MdlFloat( pSrc->quat.y ),
                                 MdlFloat( pSrc->quat.z ), MdlFloat( pSrc->quat.w ) );

                const int nBoneName = MdlInt( pSrc->sznameindex );
                if ( nBoneName != 0 )
                {
                    dst.m_Name.Set(
                        (const char *)( (const unsigned char *)pSrc + nBoneName ) );
                }

                dst.m_vRot.Init( MdlFloat( pSrc->rot.x ), MdlFloat( pSrc->rot.y ),
                                 MdlFloat( pSrc->rot.z ) );
                dst.m_vPosScale = MdlVector( pSrc->posscale );
                dst.m_vRotScale = MdlVector( pSrc->rotscale );

                for ( int r = 0; r < 3; ++r )
                {
                    for ( int col = 0; col < 4; ++col )
                    {
                        dst.m_PoseToBone[r][col] =
                            MdlFloat( pSrc->poseToBone[r][col] );
                    }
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

    // $includemodel, captured now because the MDL buffer is freed on the way
    // out of this function and posing happens much later.
    {
        const int nInc = MdlInt( pStudio->numincludemodels );
        const int nIncIdx = MdlInt( pStudio->includemodelindex );

        if ( nInc > 0 && nInc < 64 &&
             nIncIdx + nInc * (int)sizeof( mstudiomodelgroup_t ) <= mdlBuf.Count() )
        {
            for ( int i = 0; i < nInc; ++i )
            {
                const mstudiomodelgroup_t *pGroup =
                    (const mstudiomodelgroup_t *)( mdlBuf.Base() + nIncIdx ) + i;
                const int nNameOfs = MdlInt( pGroup->sznameindex );
                if ( nNameOfs == 0 )
                    continue;

                pModel->m_IncludeModels.AddToTail( CUtlString(
                    (const char *)( (const unsigned char *)pGroup + nNameOfs ) ) );
            }
        }
    }

    const int nTextures = MdlInt( pStudio->numtextures );
    const int nTexIndex = MdlInt( pStudio->textureindex );
    const int nCdTextures = MdlInt( pStudio->numcdtextures );
    const int nCdIndex = MdlInt( pStudio->cdtextureindex );

    const unsigned char *pMdlBase = mdlBuf.Base();

    // The search directories, all of them.
    //
    // The comment above says the engine tries each in turn, and for a long
    // time the code below took only index 0 and moved on - which is a comment
    // describing behaviour the code did not have. Every model whose textures
    // are spread across two directories lost the ones outside the first, and
    // the female citizen heads are exactly that shape: group01/ holds the face
    // maps, and the eyes, mouth and glint sit one level up.
    for ( int c = 0; c < nCdTextures; ++c )
    {
        const int nCdOfs = MdlInt( *( (const int *)( pMdlBase + nCdIndex ) + c ) );
        const char *pszCd = (const char *)( pMdlBase + nCdOfs );
        pModel->m_TextureDirs.AddToTail( CUtlString( pszCd ) );
    }

    for ( int t = 0; t < nTextures; ++t )
    {
        const mstudiotexture_t *pTex =
            (const mstudiotexture_t *)( pMdlBase + nTexIndex ) + t;
        const int nNameOfs = MdlInt( pTex->sznameindex );
        const char *pszTexName =
            (const char *)( (const unsigned char *)pTex + nNameOfs );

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
    //-------------------------------------------------------------------------
    const int nVertDataStart = MdlInt( pVvd->vertexDataStart );
    const int nNumLODVerts = MdlInt( pVvd->numLODVertexes[0] );
    const int nNumFixups = MdlInt( pVvd->numFixups );

    if ( nNumLODVerts <= 0 ||
         nVertDataStart + nNumLODVerts * (int)sizeof( mstudiovertex_t ) > vvdBuf.Count() )
    {
        Warning( "HL2U: mdl: %s has %d LOD0 vertices which do not fit\n",
                 szVvd, nNumLODVerts );
        return NULL;
    }

    const mstudiovertex_t *pSrcVerts =
        (const mstudiovertex_t *)( vvdBuf.Base() + nVertDataStart );

    pModel->m_Vertices.EnsureCapacity( nNumLODVerts );
    pModel->m_vMins.Init( 1e9f, 1e9f, 1e9f );
    pModel->m_vMaxs.Init( -1e9f, -1e9f, -1e9f );

    // Copy one source vertex to the tail of the output.
    struct Local
    {
        static void Append( CStudioModel *pM, const mstudiovertex_t *pSrc )
        {
            ModelVertex_t out;
            out.m_vPos = MdlVector( pSrc->m_vecPosition );
            out.m_vNormal = MdlVector( pSrc->m_vecNormal );
            out.m_vTexCoord.x = MdlFloat( pSrc->m_vecTexCoord.x );
            out.m_vTexCoord.y = MdlFloat( pSrc->m_vecTexCoord.y );

            // The dominant bone: the one carrying the most weight.
            //
            // Weights are floats and need no byteswap decision of their own,
            // but the bone indices are single bytes and the count is a byte,
            // so none of this needs MdlFloat except the comparison itself.
            out.m_nBone = 0;
            {
                const mstudioboneweight_t &w = pSrc->m_BoneWeights;
                const int nCount = ( w.numbones > 0 && w.numbones <= 3 )
                                       ? w.numbones : 1;
                float flBest = -1.0f;
                for ( int i = 0; i < nCount; ++i )
                {
                    const float flW = MdlFloat( w.weight[i] );
                    if ( flW > flBest )
                    {
                        flBest = flW;
                        out.m_nBone = (unsigned char)( w.bone[i] & 0xFF );
                    }
                }
            }

            pM->m_vMins = pM->m_vMins.Min( out.m_vPos );
            pM->m_vMaxs = pM->m_vMaxs.Max( out.m_vPos );
            pM->m_Vertices.AddToTail( out );
        }
    };

    if ( nNumFixups > 0 )
    {
        const int nFixupStart = MdlInt( pVvd->fixupTableStart );
        if ( nFixupStart + nNumFixups * (int)sizeof( vertexFileFixup_t ) >
             vvdBuf.Count() )
        {
            Warning( "HL2U: mdl: %s fixup table does not fit\n", szVvd );
            return NULL;
        }

        const vertexFileFixup_t *pFixups =
            (const vertexFileFixup_t *)( vvdBuf.Base() + nFixupStart );

        for ( int f = 0; f < nNumFixups; ++f )
        {
            // LOD 0 takes every run; the test is kept in this form because it
            // is what selects a lower LOD when one is eventually wanted.
            const int nLod = MdlInt( pFixups[f].lod );
            if ( nLod < 0 )
                continue;

            const int nSrc = MdlInt( pFixups[f].sourceVertexID );
            const int nCount = MdlInt( pFixups[f].numVertexes );
            if ( nSrc < 0 || nCount <= 0 )
                continue;

            for ( int v = 0; v < nCount; ++v )
            {
                const int nFrom = nSrc + v;
                if ( nVertDataStart + ( nFrom + 1 ) * (int)sizeof( mstudiovertex_t ) >
                     vvdBuf.Count() )
                    break;
                Local::Append( pModel, &pSrcVerts[nFrom] );
            }
        }
    }
    else
    {
        for ( int v = 0; v < nNumLODVerts; ++v )
            Local::Append( pModel, &pSrcVerts[v] );
    }

    if ( pModel->m_Vertices.Count() < nNumLODVerts )
    {
        Warning( "HL2U: mdl: %s assembled %d of %d LOD0 vertices\n",
                 szVvd, pModel->m_Vertices.Count(), nNumLODVerts );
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

    const unsigned char *pVtxBase = vtxBuf.Base();
    const int nVtxBodyParts = MdlInt( pVtx->numBodyParts );
    const int nVtxBodyOfs = MdlInt( pVtx->bodyPartOffset );
    const int nMdlBodyParts = MdlInt( pStudio->numbodyparts );
    const int nMdlBodyOfs = MdlInt( pStudio->bodypartindex );

    if ( nVtxBodyParts != nMdlBodyParts )
    {
        Warning( "HL2U: mdl: %s bodypart count differs (mdl %d, vtx %d)\n",
                 pszPath, nMdlBodyParts, nVtxBodyParts );
        return NULL;
    }

    for ( int b = 0; b < nMdlBodyParts; ++b )
    {
        const mstudiobodyparts_t *pMdlBody =
            (const mstudiobodyparts_t *)( pMdlBase + nMdlBodyOfs ) + b;
        const OptimizedModel::BodyPartHeader_t *pVtxBody =
            (const OptimizedModel::BodyPartHeader_t *)( pVtxBase + nVtxBodyOfs ) + b;

        const int nMdlModels = MdlInt( pMdlBody->nummodels );
        const int nMdlModelOfs = MdlInt( pMdlBody->modelindex );
        const int nVtxModels = MdlInt( pVtxBody->numModels );
        const int nVtxModelOfs = MdlInt( pVtxBody->modelOffset );

        for ( int m = 0; m < nMdlModels && m < nVtxModels; ++m )
        {
            const mstudiomodel_t *pMdlModel =
                (const mstudiomodel_t *)( (const unsigned char *)pMdlBody + nMdlModelOfs ) + m;
            const OptimizedModel::ModelHeader_t *pVtxModel =
                (const OptimizedModel::ModelHeader_t *)( (const unsigned char *)pVtxBody + nVtxModelOfs ) + m;

            // LOD 0.
            const int nVtxLods = MdlInt( pVtxModel->numLODs );
            if ( nVtxLods <= 0 )
                continue;
            const int nLodOfs = MdlInt( pVtxModel->lodOffset );
            const OptimizedModel::ModelLODHeader_t *pLod =
                (const OptimizedModel::ModelLODHeader_t *)( (const unsigned char *)pVtxModel + nLodOfs );

            const int nMdlMeshes = MdlInt( pMdlModel->nummeshes );
            const int nMdlMeshOfs = MdlInt( pMdlModel->meshindex );
            const int nVtxMeshes = MdlInt( pLod->numMeshes );
            const int nVtxMeshOfs = MdlInt( pLod->meshOffset );

            // Where this model's vertices start inside the VVD's flat array.
            const int nModelVertexBase =
                MdlInt( pMdlModel->vertexindex ) / (int)sizeof( mstudiovertex_t );

            for ( int e = 0; e < nMdlMeshes && e < nVtxMeshes; ++e )
            {
                const mstudiomesh_t *pMdlMesh =
                    (const mstudiomesh_t *)( (const unsigned char *)pMdlModel + nMdlMeshOfs ) + e;
                const OptimizedModel::MeshHeader_t *pVtxMesh =
                    (const OptimizedModel::MeshHeader_t *)( (const unsigned char *)pLod + nVtxMeshOfs ) + e;

                const int nMaterial = MdlInt( pMdlMesh->material );

                // THE indirection. origMeshVertID is relative to this mesh's
                // own run of vertices, which begins at the model's base plus
                // the mesh's own offset. Using it as a global index gives
                // every mesh after the first the wrong geometry.
                const int nMeshVertBase =
                    nModelVertexBase + MdlInt( pMdlMesh->vertexoffset );

                ModelMesh_t out;
                out.m_nFirstBone = 0;
                out.m_nBoneCount = 0;
                out.m_nMaterial = nMaterial;
                out.m_nFirstIndex = pModel->m_Indices.Count();
                out.m_nIndexCount = 0;
                out.m_nFirstVertex = nMeshVertBase;
                out.m_nVertexCount = MdlInt( pMdlMesh->numvertices );

                const int nGroups = MdlInt( pVtxMesh->numStripGroups );
                const int nGroupOfs = MdlInt( pVtxMesh->stripGroupHeaderOffset );

                for ( int g = 0; g < nGroups; ++g )
                {
                    const OptimizedModel::StripGroupHeader_t *pGroup =
                        (const OptimizedModel::StripGroupHeader_t *)
                            ( (const unsigned char *)pVtxMesh + nGroupOfs ) + g;

                    const int nGroupVerts = MdlInt( pGroup->numVerts );
                    const int nGroupVertOfs = MdlInt( pGroup->vertOffset );
                    const int nGroupIndices = MdlInt( pGroup->numIndices );
                    const int nGroupIndexOfs = MdlInt( pGroup->indexOffset );
                    const int nStrips = MdlInt( pGroup->numStrips );
                    const int nStripOfs = MdlInt( pGroup->stripOffset );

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

                        const int nStripIndices = MdlInt( pStrip->numIndices );
                        const int nStripFirst = MdlInt( pStrip->indexOffset );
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
                                        MdlUShort( pGroupIndices[nIdx] );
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
                                        MdlUShort( gv.origMeshVertID );
                                    if ( nMeshVert < 0 ||
                                         nMeshVert >= out.m_nVertexCount ||
                                         nMeshVertBase + nMeshVert >=
                                             pModel->m_Vertices.Count() )
                                    {
                                        bOk = false;
                                        break;
                                    }

                                    // Copy the VVD vertex, then replace the
                                    // real bone index it carries with the slot
                                    // this strip gives that bone.
                                    ModelVertex_t v =
                                        pModel->m_Vertices[nMeshVertBase + nMeshVert];

                                    int nSlot = -1;
                                    for ( int sc = 0; sc < nSlots; ++sc )
                                    {
                                        if ( slotToBone[sc] == v.m_nBone )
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
                                            // dropped triangle rather than a
                                            // silently wrong one if it does.
                                            ++g_nBoneTableOverflow;
                                            bOk = false;
                                            break;
                                        }
                                        nSlot = nSlots;
                                        slotToBone[nSlots++] = v.m_nBone;
                                    }

                                    v.m_nBone = (unsigned char)nSlot;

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

                                const int nGroupVert = MdlUShort( pGroupIndices[nIdx] );
                                if ( nGroupVert < 0 || nGroupVert >= nGroupVerts )
                                {
                                    bOk = false;
                                    break;
                                }

                                // THE indirection: origMeshVertID is relative
                                // to this mesh's own run of vertices.
                                const int nMeshVert =
                                    MdlUShort( pGroupVerts[nGroupVert].origMeshVertID );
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

    for ( int i = 0; i < g_Models.Count(); ++i )
    {
        const CStudioModel *pModel = g_Models[i];
        if ( !pModel || pModel->m_Bones.Count() <= 1 )
            continue;

        float flModelWorst = 0.0f;
        int nModelWorstBone = -1;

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

                const int nSlot = pModel->m_Vertices[nVert].m_nBone;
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

                const float flSize = pModel->m_vMaxs.DistTo( pModel->m_vMins );
                const float flFrac = ( flSize > 1.0f ) ? ( flDist / flSize ) : 0.0f;

                if ( flFrac > flModelWorst )
                {
                    flModelWorst = flFrac;
                    nModelWorstBone = nBone;
                }

                if ( flFrac > flWorstReach )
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
        if ( flModelWorst > 0.35f )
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
        Msg( "HL2U: mdl: furthest vertex from its own bone %.0f%% of the "
             "model's size%s\n",
             flWorstReach * 100.0f,
             ( flWorstReach < 0.5f ) ? " - OK" : " - MISASSIGNED" );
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
    for ( int i = 0; i < g_Models.Count(); ++i )
        delete g_Models[i];
    g_Models.Purge();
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
            builder.BoneMatrix( 0, src.m_nBone );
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
