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
    const int nTextures = MdlInt( pStudio->numtextures );
    const int nTexIndex = MdlInt( pStudio->textureindex );
    const int nCdTextures = MdlInt( pStudio->numcdtextures );
    const int nCdIndex = MdlInt( pStudio->cdtextureindex );

    const unsigned char *pMdlBase = mdlBuf.Base();

    for ( int t = 0; t < nTextures; ++t )
    {
        const mstudiotexture_t *pTex =
            (const mstudiotexture_t *)( pMdlBase + nTexIndex ) + t;
        const int nNameOfs = MdlInt( pTex->sznameindex );
        const char *pszTexName =
            (const char *)( (const unsigned char *)pTex + nNameOfs );

        // First cd path that yields a name; resolution happens later.
        char szFull[MAX_PATH];
        if ( nCdTextures > 0 )
        {
            const int nCdOfs = MdlInt( *( (const int *)( pMdlBase + nCdIndex ) ) );
            const char *pszCd = (const char *)( pMdlBase + nCdOfs );
            V_snprintf( szFull, sizeof( szFull ), "%s%s", pszCd, pszTexName );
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

                    const OptimizedModel::Vertex_t *pGroupVerts =
                        (const OptimizedModel::Vertex_t *)
                            ( (const unsigned char *)pGroup + nGroupVertOfs );
                    const unsigned short *pGroupIndices =
                        (const unsigned short *)
                            ( (const unsigned char *)pGroup + nGroupIndexOfs );

                    for ( int i = 0; i < nGroupIndices; ++i )
                    {
                        const int nGroupVert = MdlUShort( pGroupIndices[i] );
                        if ( nGroupVert < 0 || nGroupVert >= nGroupVerts )
                            continue;

                        const int nMeshVert =
                            MdlUShort( pGroupVerts[nGroupVert].origMeshVertID );

                        // Bounds-check against the global array, but store the
                        // MESH-RELATIVE index so the draw can upload just this
                        // mesh's vertices.
                        const int nFinal = nMeshVertBase + nMeshVert;
                        if ( nFinal < 0 || nFinal >= pModel->m_Vertices.Count() ||
                             nMeshVert < 0 || nMeshVert >= out.m_nVertexCount )
                            continue;

                        pModel->m_Indices.AddToTail( (unsigned short)nMeshVert );
                        ++out.m_nIndexCount;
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
void ResolveModelMaterials()
{
    if ( !materials )
        return;

    int nResolved = 0, nFailed = 0;

    for ( int i = 0; i < g_Models.Count(); ++i )
    {
        CStudioModel *pModel = g_Models[i];
        pModel->m_Materials.SetCount( pModel->m_MaterialNames.Count() );

        for ( int m = 0; m < pModel->m_MaterialNames.Count(); ++m )
        {
            IMaterial *pMat = materials->FindMaterial(
                pModel->m_MaterialNames[m].Get(), TEXTURE_GROUP_MODEL, false );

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
        }
    }

    Msg( "HL2U: mdl: %d model(s), %d material(s) resolved, %d unresolved\n",
         g_Models.Count(), nResolved, nFailed );
}

//-----------------------------------------------------------------------------
void UnloadModels()
{
    for ( int i = 0; i < g_Models.Count(); ++i )
        delete g_Models[i];
    g_Models.Purge();
}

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

} // namespace world
