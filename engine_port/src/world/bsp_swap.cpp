//=============================================================================
// bsp_swap.cpp - byte-swapping BSP lumps from disk order into native order.
//
// The byteswap datadescs below are lifted verbatim from
// utils/common/bsplib.cpp:39-356, which is the offline 360 swapper and the
// only place in the tree that describes the on-disk layout of every BSP
// structure. They are *definitions* for the DECLARE_BYTESWAP_DATADESC()
// declarations that already sit in public/bspfile.h, so they must exist
// exactly once in the image.
//
// Do not include bsplib.h to get them instead: that header drags in cmdlib,
// scriplib, physdll and the rest of the compile-tools world.
//
// Two of them are not here: engine/modelloader.cpp defines its own dheader_t
// and lump_t datadescs, identical to bsplib.cpp's, and nilusr_engine is on
// hl2u's link line (docs/ENGINE_BRINGUP.md section 9.13). The engine's are the
// ones in the image; this file's copies were deleted, not renamed - keep the
// vendored engine unpatched where there is a choice.
//
// The datadesc block ends at "From gamebspfile.h" in bsplib.cpp. The static
// prop and detail prop lumps are deliberately not brought over: they live in
// gamebspfile.h, they are game lumps rather than BSP lumps, and static props
// are a separate milestone that needs MDL/VVD/VTX first.
//
// See docs/WORLD.md section 2.
//=============================================================================

#include "bsp_swap.h"

#include "bspfile.h"
#include "gamebspfile.h"
#include "tier1/byteswap.h"
#include "tier0/dbg.h"

#include <stddef.h>
#include <string.h>

namespace
{

//-----------------------------------------------------------------------------
// The file is little-endian; the machine is whatever it is.
//
// Expressed as "the target is little-endian" rather than
// ActivateByteSwapping(true) on purpose. CByteswap derives m_bSwapBytes from
// (machine != target), so this is automatically a no-op on a little-endian
// host and a swap on Espresso - which means no IsByteswappedAssetPlatform()
// gate is needed here at all, and this file compiles and behaves correctly if
// it is ever built as a host tool.
//
// Swapping is byte reversal, so it is symmetric: the same call converts disk
// order to native and back.
//-----------------------------------------------------------------------------
CByteswap &BspSwapper()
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

} // anonymous namespace

//=============================================================================
// Lifted verbatim from utils/common/bsplib.cpp:39-356.
//=============================================================================

// Data descriptions for byte swapping - only needed
// for structures that are written to file for use by the game.
// HL2U: dheader_t and lump_t (bsplib.cpp:39-52) deleted here; the image has
// engine/modelloader.cpp's, field for field the same. See the file header.

BEGIN_BYTESWAP_DATADESC( dflagslump_t )
	DEFINE_FIELD( m_LevelFlags, FIELD_INTEGER ),
END_BYTESWAP_DATADESC()

BEGIN_BYTESWAP_DATADESC( dplane_t )
	DEFINE_FIELD( normal, FIELD_VECTOR ),
	DEFINE_FIELD( dist, FIELD_FLOAT ),
	DEFINE_FIELD( type, FIELD_INTEGER ),
END_BYTESWAP_DATADESC()

BEGIN_BYTESWAP_DATADESC( dleaf_version_0_t )
	DEFINE_FIELD( contents, FIELD_INTEGER ),
	DEFINE_FIELD( cluster, FIELD_SHORT ),
	DEFINE_BITFIELD( bf, FIELD_SHORT, 16 ),
	DEFINE_ARRAY( mins, FIELD_SHORT, 3 ),
	DEFINE_ARRAY( maxs, FIELD_SHORT, 3 ),
	DEFINE_FIELD( firstleafface, FIELD_SHORT ),
	DEFINE_FIELD( numleaffaces, FIELD_SHORT ),
	DEFINE_FIELD( firstleafbrush, FIELD_SHORT ),
	DEFINE_FIELD( numleafbrushes, FIELD_SHORT ),
	DEFINE_FIELD( leafWaterDataID, FIELD_SHORT ),
	DEFINE_EMBEDDED( m_AmbientLighting ),
END_BYTESWAP_DATADESC()

BEGIN_BYTESWAP_DATADESC( dleaf_t )
	DEFINE_FIELD( contents, FIELD_INTEGER ),
	DEFINE_FIELD( cluster, FIELD_SHORT ),
	DEFINE_BITFIELD( bf, FIELD_SHORT, 16 ),
	DEFINE_ARRAY( mins, FIELD_SHORT, 3 ),
	DEFINE_ARRAY( maxs, FIELD_SHORT, 3 ),
	DEFINE_FIELD( firstleafface, FIELD_SHORT ),
	DEFINE_FIELD( numleaffaces, FIELD_SHORT ),
	DEFINE_FIELD( firstleafbrush, FIELD_SHORT ),
	DEFINE_FIELD( numleafbrushes, FIELD_SHORT ),
	DEFINE_FIELD( leafWaterDataID, FIELD_SHORT ),
END_BYTESWAP_DATADESC()

BEGIN_BYTESWAP_DATADESC( CompressedLightCube )	// array of 6 ColorRGBExp32 (3 bytes and 1 char)
	DEFINE_ARRAY( m_Color, FIELD_CHARACTER, 6 * sizeof(ColorRGBExp32) ),
END_BYTESWAP_DATADESC()

BEGIN_BYTESWAP_DATADESC( dleafambientindex_t )
	DEFINE_FIELD( ambientSampleCount, FIELD_SHORT ),
	DEFINE_FIELD( firstAmbientSample, FIELD_SHORT ),
END_BYTESWAP_DATADESC()

BEGIN_BYTESWAP_DATADESC( dleafambientlighting_t )	// array of 6 ColorRGBExp32 (3 bytes and 1 char)
	DEFINE_EMBEDDED( cube ),
	DEFINE_FIELD( x, FIELD_CHARACTER ),
	DEFINE_FIELD( y, FIELD_CHARACTER ),
	DEFINE_FIELD( z, FIELD_CHARACTER ),
	DEFINE_FIELD( pad, FIELD_CHARACTER ),
END_BYTESWAP_DATADESC()

BEGIN_BYTESWAP_DATADESC( dvertex_t )
	DEFINE_FIELD( point, FIELD_VECTOR ),
END_BYTESWAP_DATADESC()

BEGIN_BYTESWAP_DATADESC( dnode_t )
	DEFINE_FIELD( planenum, FIELD_INTEGER ),
	DEFINE_ARRAY( children, FIELD_INTEGER, 2 ),
	DEFINE_ARRAY( mins, FIELD_SHORT, 3 ),
	DEFINE_ARRAY( maxs, FIELD_SHORT, 3 ),
	DEFINE_FIELD( firstface, FIELD_SHORT ),
	DEFINE_FIELD( numfaces, FIELD_SHORT ),
	DEFINE_FIELD( area, FIELD_SHORT ),
END_BYTESWAP_DATADESC()

BEGIN_BYTESWAP_DATADESC( texinfo_t )
	DEFINE_ARRAY( textureVecsTexelsPerWorldUnits, FIELD_FLOAT, 2 * 4 ),
	DEFINE_ARRAY( lightmapVecsLuxelsPerWorldUnits, FIELD_FLOAT, 2 * 4 ),
	DEFINE_FIELD( flags, FIELD_INTEGER ),
	DEFINE_FIELD( texdata, FIELD_INTEGER ),
END_BYTESWAP_DATADESC()

BEGIN_BYTESWAP_DATADESC( dtexdata_t )
	DEFINE_FIELD( reflectivity, FIELD_VECTOR ),
	DEFINE_FIELD( nameStringTableID, FIELD_INTEGER ),
	DEFINE_FIELD( width, FIELD_INTEGER ),
	DEFINE_FIELD( height, FIELD_INTEGER ),
	DEFINE_FIELD( view_width, FIELD_INTEGER ),
	DEFINE_FIELD( view_height, FIELD_INTEGER ),
END_BYTESWAP_DATADESC()

BEGIN_BYTESWAP_DATADESC( ddispinfo_t )
	DEFINE_FIELD( startPosition, FIELD_VECTOR ),
	DEFINE_FIELD( m_iDispVertStart, FIELD_INTEGER ),
	DEFINE_FIELD( m_iDispTriStart, FIELD_INTEGER ),
	DEFINE_FIELD( power, FIELD_INTEGER ),
	DEFINE_FIELD( minTess, FIELD_INTEGER ),
	DEFINE_FIELD( smoothingAngle, FIELD_FLOAT ),
	DEFINE_FIELD( contents, FIELD_INTEGER ),
	DEFINE_FIELD( m_iMapFace, FIELD_SHORT ),
	DEFINE_FIELD( m_iLightmapAlphaStart, FIELD_INTEGER ),
	DEFINE_FIELD( m_iLightmapSamplePositionStart, FIELD_INTEGER ),
	DEFINE_EMBEDDED_ARRAY( m_EdgeNeighbors, 4 ),
	DEFINE_EMBEDDED_ARRAY( m_CornerNeighbors, 4 ),
	DEFINE_ARRAY( m_AllowedVerts, FIELD_INTEGER, ddispinfo_t::ALLOWEDVERTS_SIZE ),	// unsigned long
END_BYTESWAP_DATADESC()

BEGIN_BYTESWAP_DATADESC( CDispNeighbor )
	DEFINE_EMBEDDED_ARRAY( m_SubNeighbors, 2 ),
END_BYTESWAP_DATADESC()

BEGIN_BYTESWAP_DATADESC( CDispCornerNeighbors )
	DEFINE_ARRAY( m_Neighbors, FIELD_SHORT, MAX_DISP_CORNER_NEIGHBORS ),
	DEFINE_FIELD( m_nNeighbors, FIELD_CHARACTER ),
END_BYTESWAP_DATADESC()

BEGIN_BYTESWAP_DATADESC( CDispSubNeighbor )
	DEFINE_FIELD( m_iNeighbor, FIELD_SHORT ),
	DEFINE_FIELD( m_NeighborOrientation, FIELD_CHARACTER ),
	DEFINE_FIELD( m_Span, FIELD_CHARACTER ),
	DEFINE_FIELD( m_NeighborSpan, FIELD_CHARACTER ),
END_BYTESWAP_DATADESC()

BEGIN_BYTESWAP_DATADESC( CDispVert )
	DEFINE_FIELD( m_vVector, FIELD_VECTOR ),
	DEFINE_FIELD( m_flDist, FIELD_FLOAT ),
	DEFINE_FIELD( m_flAlpha, FIELD_FLOAT ),
END_BYTESWAP_DATADESC()

BEGIN_BYTESWAP_DATADESC( CDispTri )
	DEFINE_FIELD( m_uiTags, FIELD_SHORT ),
END_BYTESWAP_DATADESC()

BEGIN_BYTESWAP_DATADESC( CFaceMacroTextureInfo )
	DEFINE_FIELD( m_MacroTextureNameID, FIELD_SHORT ),
END_BYTESWAP_DATADESC()

BEGIN_BYTESWAP_DATADESC( dprimitive_t )
	DEFINE_FIELD( type, FIELD_CHARACTER ),
	DEFINE_FIELD( firstIndex, FIELD_SHORT ),
	DEFINE_FIELD( indexCount, FIELD_SHORT ),
	DEFINE_FIELD( firstVert, FIELD_SHORT ),
	DEFINE_FIELD( vertCount, FIELD_SHORT ),
END_BYTESWAP_DATADESC()

BEGIN_BYTESWAP_DATADESC( dprimvert_t )
	DEFINE_FIELD( pos, FIELD_VECTOR ),
END_BYTESWAP_DATADESC()

BEGIN_BYTESWAP_DATADESC( dface_t )
	DEFINE_FIELD( planenum, FIELD_SHORT ),
	DEFINE_FIELD( side, FIELD_CHARACTER ),
	DEFINE_FIELD( onNode, FIELD_CHARACTER ),
	DEFINE_FIELD( firstedge, FIELD_INTEGER ),
	DEFINE_FIELD( numedges, FIELD_SHORT ),
	DEFINE_FIELD( texinfo, FIELD_SHORT ),
	DEFINE_FIELD( dispinfo, FIELD_SHORT ),
	DEFINE_FIELD( surfaceFogVolumeID, FIELD_SHORT ),
	DEFINE_ARRAY( styles, FIELD_CHARACTER, MAXLIGHTMAPS ),
	DEFINE_FIELD( lightofs, FIELD_INTEGER ),
	DEFINE_FIELD( area, FIELD_FLOAT ),
	DEFINE_ARRAY( m_LightmapTextureMinsInLuxels, FIELD_INTEGER, 2 ),
	DEFINE_ARRAY( m_LightmapTextureSizeInLuxels, FIELD_INTEGER, 2 ),
	DEFINE_FIELD( origFace, FIELD_INTEGER ),
	DEFINE_FIELD( m_NumPrims, FIELD_SHORT ),
	DEFINE_FIELD( firstPrimID, FIELD_SHORT ),
	DEFINE_FIELD( smoothingGroups, FIELD_INTEGER ),
END_BYTESWAP_DATADESC()

BEGIN_BYTESWAP_DATADESC( dfaceid_t )
	DEFINE_FIELD( hammerfaceid, FIELD_SHORT ),
END_BYTESWAP_DATADESC()

BEGIN_BYTESWAP_DATADESC( dbrush_t )
	DEFINE_FIELD( firstside, FIELD_INTEGER ),
	DEFINE_FIELD( numsides, FIELD_INTEGER ),
	DEFINE_FIELD( contents, FIELD_INTEGER ),
END_BYTESWAP_DATADESC()

BEGIN_BYTESWAP_DATADESC( dbrushside_t )
	DEFINE_FIELD( planenum, FIELD_SHORT ),
	DEFINE_FIELD( texinfo, FIELD_SHORT ),
	DEFINE_FIELD( dispinfo, FIELD_SHORT ),
	DEFINE_FIELD( bevel, FIELD_SHORT ),
END_BYTESWAP_DATADESC()

BEGIN_BYTESWAP_DATADESC( dedge_t )
	DEFINE_ARRAY( v, FIELD_SHORT, 2 ),
END_BYTESWAP_DATADESC()

BEGIN_BYTESWAP_DATADESC( dmodel_t )
	DEFINE_FIELD( mins, FIELD_VECTOR ),
	DEFINE_FIELD( maxs, FIELD_VECTOR ),
	DEFINE_FIELD( origin, FIELD_VECTOR ),
	DEFINE_FIELD( headnode, FIELD_INTEGER ),
	DEFINE_FIELD( firstface, FIELD_INTEGER ),
	DEFINE_FIELD( numfaces, FIELD_INTEGER ),
END_BYTESWAP_DATADESC()

BEGIN_BYTESWAP_DATADESC( dphysmodel_t )
	DEFINE_FIELD( modelIndex, FIELD_INTEGER ),
	DEFINE_FIELD( dataSize, FIELD_INTEGER ),
	DEFINE_FIELD( keydataSize, FIELD_INTEGER ),
	DEFINE_FIELD( solidCount, FIELD_INTEGER ),
END_BYTESWAP_DATADESC()

BEGIN_BYTESWAP_DATADESC( dphysdisp_t )
	DEFINE_FIELD( numDisplacements, FIELD_SHORT ),
END_BYTESWAP_DATADESC()

BEGIN_BYTESWAP_DATADESC( darea_t )
	DEFINE_FIELD( numareaportals, FIELD_INTEGER ),
	DEFINE_FIELD( firstareaportal, FIELD_INTEGER ),
END_BYTESWAP_DATADESC()

BEGIN_BYTESWAP_DATADESC( dareaportal_t )
	DEFINE_FIELD( m_PortalKey, FIELD_SHORT ),
	DEFINE_FIELD( otherarea, FIELD_SHORT ),
	DEFINE_FIELD( m_FirstClipPortalVert, FIELD_SHORT ),
	DEFINE_FIELD( m_nClipPortalVerts, FIELD_SHORT ),
	DEFINE_FIELD( planenum, FIELD_INTEGER ),
END_BYTESWAP_DATADESC()

BEGIN_BYTESWAP_DATADESC( dworldlight_t )
	DEFINE_FIELD( origin, FIELD_VECTOR ),
	DEFINE_FIELD( intensity, FIELD_VECTOR ),
	DEFINE_FIELD( normal, FIELD_VECTOR ),
	// ---- HL2U CORRECTION 1 of 1 inside the lifted block ----
	// Not in bsplib.cpp. dworldlight_t grew shadow_cast_offset after that
	// table was written and the table was never updated, so upstream's
	// version-1 worldlight swap silently leaves this field in disk order.
	// The other fields are unaffected: the datadesc addresses each by
	// offsetof, so a missing entry drops one field rather than shifting the
	// rest. Diffing this block against bsplib.cpp should show this and
	// nothing else.
	DEFINE_FIELD( shadow_cast_offset, FIELD_VECTOR ),
	DEFINE_FIELD( cluster, FIELD_INTEGER ),
	DEFINE_FIELD( type, FIELD_INTEGER ),	// enumeration
	DEFINE_FIELD( style, FIELD_INTEGER ),
	DEFINE_FIELD( stopdot, FIELD_FLOAT ),
	DEFINE_FIELD( stopdot2, FIELD_FLOAT ),
	DEFINE_FIELD( exponent, FIELD_FLOAT ),
	DEFINE_FIELD( radius, FIELD_FLOAT ),
	DEFINE_FIELD( constant_attn, FIELD_FLOAT ),
	DEFINE_FIELD( linear_attn, FIELD_FLOAT ),
	DEFINE_FIELD( quadratic_attn, FIELD_FLOAT ),
	DEFINE_FIELD( flags, FIELD_INTEGER ),
	DEFINE_FIELD( texinfo, FIELD_INTEGER ),
	DEFINE_FIELD( owner, FIELD_INTEGER ),
END_BYTESWAP_DATADESC()

BEGIN_BYTESWAP_DATADESC( dleafwaterdata_t )
	DEFINE_FIELD( surfaceZ, FIELD_FLOAT ),
	DEFINE_FIELD( minZ, FIELD_FLOAT ),
	DEFINE_FIELD( surfaceTexInfoID, FIELD_SHORT ),
END_BYTESWAP_DATADESC()

BEGIN_BYTESWAP_DATADESC( doccluderdata_t )
	DEFINE_FIELD( flags, FIELD_INTEGER ),
	DEFINE_FIELD( firstpoly, FIELD_INTEGER ),
	DEFINE_FIELD( polycount, FIELD_INTEGER ),
	DEFINE_FIELD( mins, FIELD_VECTOR ),
	DEFINE_FIELD( maxs, FIELD_VECTOR ),
	DEFINE_FIELD( area, FIELD_INTEGER ),
END_BYTESWAP_DATADESC()

BEGIN_BYTESWAP_DATADESC( doccluderpolydata_t )
	DEFINE_FIELD( firstvertexindex, FIELD_INTEGER ),
	DEFINE_FIELD( vertexcount, FIELD_INTEGER ),
	DEFINE_FIELD( planenum, FIELD_INTEGER ),
END_BYTESWAP_DATADESC()

BEGIN_BYTESWAP_DATADESC( dcubemapsample_t )
	DEFINE_ARRAY( origin, FIELD_INTEGER, 3 ),
	DEFINE_FIELD( size, FIELD_CHARACTER ),
END_BYTESWAP_DATADESC()

BEGIN_BYTESWAP_DATADESC( doverlay_t )
	DEFINE_FIELD( nId, FIELD_INTEGER ),
	DEFINE_FIELD( nTexInfo, FIELD_SHORT ),
	DEFINE_FIELD( m_nFaceCountAndRenderOrder, FIELD_SHORT ),
	DEFINE_ARRAY( aFaces, FIELD_INTEGER, OVERLAY_BSP_FACE_COUNT ),
	DEFINE_ARRAY( flU, FIELD_FLOAT, 2 ),
	DEFINE_ARRAY( flV, FIELD_FLOAT, 2 ),
	DEFINE_ARRAY( vecUVPoints, FIELD_VECTOR, 4 ),
	DEFINE_FIELD( vecOrigin, FIELD_VECTOR ),
	DEFINE_FIELD( vecBasisNormal, FIELD_VECTOR ),
END_BYTESWAP_DATADESC()

BEGIN_BYTESWAP_DATADESC( dwateroverlay_t )
	DEFINE_FIELD( nId, FIELD_INTEGER ),
	DEFINE_FIELD( nTexInfo, FIELD_SHORT ),
	DEFINE_FIELD( m_nFaceCountAndRenderOrder, FIELD_SHORT ),
	DEFINE_ARRAY( aFaces, FIELD_INTEGER, WATEROVERLAY_BSP_FACE_COUNT ),
	DEFINE_ARRAY( flU, FIELD_FLOAT, 2 ),
	DEFINE_ARRAY( flV, FIELD_FLOAT, 2 ),
	DEFINE_ARRAY( vecUVPoints, FIELD_VECTOR, 4 ),
	DEFINE_FIELD( vecOrigin, FIELD_VECTOR ),
	DEFINE_FIELD( vecBasisNormal, FIELD_VECTOR ),
END_BYTESWAP_DATADESC()

BEGIN_BYTESWAP_DATADESC( doverlayfade_t )
	DEFINE_FIELD( flFadeDistMinSq, FIELD_FLOAT ),
	DEFINE_FIELD( flFadeDistMaxSq, FIELD_FLOAT ),
END_BYTESWAP_DATADESC()

BEGIN_BYTESWAP_DATADESC( dgamelumpheader_t )
	DEFINE_FIELD( lumpCount, FIELD_INTEGER ),
END_BYTESWAP_DATADESC()

BEGIN_BYTESWAP_DATADESC( dgamelump_t )
	DEFINE_FIELD( id, FIELD_INTEGER ),	// GameLumpId_t
	DEFINE_FIELD( flags, FIELD_SHORT ),
	DEFINE_FIELD( version, FIELD_SHORT ),
	DEFINE_FIELD( fileofs, FIELD_INTEGER ),
	DEFINE_FIELD( filelen, FIELD_INTEGER ),
END_BYTESWAP_DATADESC()


//=============================================================================
// End of the lifted block.
//=============================================================================

//=============================================================================
// Game lump structures, from bsplib.cpp's "From gamebspfile.h" block.
//
// Phase 0 deliberately stopped at that boundary: game lumps are not BSP lumps,
// and static props needed MDL/VVD/VTX before they meant anything. They do now.
//
// Only the static prop tables are brought over. Detail props (dprp) are grass
// and litter sprites - a separate system with its own lump and its own
// renderer - and they stay out until something needs them.
//=============================================================================
BEGIN_BYTESWAP_DATADESC( StaticPropDictLump_t )
	DEFINE_ARRAY( m_Name, FIELD_CHARACTER, STATIC_PROP_NAME_LENGTH ),
END_BYTESWAP_DATADESC()

BEGIN_BYTESWAP_DATADESC( StaticPropLeafLump_t )
	DEFINE_FIELD( m_Leaf, FIELD_SHORT ),
END_BYTESWAP_DATADESC()

BEGIN_BYTESWAP_DATADESC( StaticPropLumpV4_t )
	DEFINE_FIELD( m_Origin, FIELD_VECTOR ),
	DEFINE_FIELD( m_Angles, FIELD_VECTOR ),	// QAngle
	DEFINE_FIELD( m_PropType, FIELD_SHORT ),
	DEFINE_FIELD( m_FirstLeaf, FIELD_SHORT ),
	DEFINE_FIELD( m_LeafCount, FIELD_SHORT ),
	DEFINE_FIELD( m_Solid, FIELD_CHARACTER ),
	DEFINE_FIELD( m_Flags, FIELD_CHARACTER ),
	DEFINE_FIELD( m_Skin, FIELD_INTEGER ),
	DEFINE_FIELD( m_FadeMinDist, FIELD_FLOAT ),
	DEFINE_FIELD( m_FadeMaxDist, FIELD_FLOAT ),
	DEFINE_FIELD( m_LightingOrigin, FIELD_VECTOR ),
END_BYTESWAP_DATADESC()

BEGIN_BYTESWAP_DATADESC( StaticPropLumpV5_t )
	DEFINE_FIELD( m_Origin, FIELD_VECTOR ),
	DEFINE_FIELD( m_Angles, FIELD_VECTOR ),	// QAngle
	DEFINE_FIELD( m_PropType, FIELD_SHORT ),
	DEFINE_FIELD( m_FirstLeaf, FIELD_SHORT ),
	DEFINE_FIELD( m_LeafCount, FIELD_SHORT ),
	DEFINE_FIELD( m_Solid, FIELD_CHARACTER ),
	DEFINE_FIELD( m_Flags, FIELD_CHARACTER ),
	DEFINE_FIELD( m_Skin, FIELD_INTEGER ),
	DEFINE_FIELD( m_FadeMinDist, FIELD_FLOAT ),
	DEFINE_FIELD( m_FadeMaxDist, FIELD_FLOAT ),
	DEFINE_FIELD( m_LightingOrigin, FIELD_VECTOR ),
	DEFINE_FIELD( m_flForcedFadeScale, FIELD_FLOAT ),
END_BYTESWAP_DATADESC()

BEGIN_BYTESWAP_DATADESC( StaticPropLumpV6_t )
	DEFINE_FIELD( m_Origin, FIELD_VECTOR ),
	DEFINE_FIELD( m_Angles, FIELD_VECTOR ),	// QAngle
	DEFINE_FIELD( m_PropType, FIELD_SHORT ),
	DEFINE_FIELD( m_FirstLeaf, FIELD_SHORT ),
	DEFINE_FIELD( m_LeafCount, FIELD_SHORT ),
	DEFINE_FIELD( m_Solid, FIELD_CHARACTER ),
	DEFINE_FIELD( m_Flags, FIELD_CHARACTER ),
	DEFINE_FIELD( m_Skin, FIELD_INTEGER ),
	DEFINE_FIELD( m_FadeMinDist, FIELD_FLOAT ),
	DEFINE_FIELD( m_FadeMaxDist, FIELD_FLOAT ),
	DEFINE_FIELD( m_LightingOrigin, FIELD_VECTOR ),
	DEFINE_FIELD( m_flForcedFadeScale, FIELD_FLOAT ),
	DEFINE_FIELD( m_nMinDXLevel, FIELD_SHORT ),
	DEFINE_FIELD( m_nMaxDXLevel, FIELD_SHORT ),
END_BYTESWAP_DATADESC()

//-----------------------------------------------------------------------------
// Not in bsplib.cpp at all: LUMP_WORLDLIGHTS version 0.
//
// The lump is versioned (LUMP_WORLDLIGHTS_VERSION is 1) and version 0 is a
// different, smaller struct - it predates shadow_cast_offset, so it is 88
// bytes against version 1's 100. modelloader.cpp:1154-1167 reads both and
// converts, so both reach the runtime.
//
// The offline swapper only ever handled version 1, because by the time the
// 360 pipeline existed everything it shipped was version 1. Stock HL2 content
// is version 0, which means this is the variant that actually matters here and
// the one upstream provides no table for. Without it, a stock map's
// worldlights swap as if they were 100 bytes each: the count comes out wrong,
// the last one runs off the end of the lump, and every field after `normal`
// is read from the wrong offset.
//-----------------------------------------------------------------------------
BEGIN_BYTESWAP_DATADESC( dworldlight_version0_t )
	DEFINE_FIELD( origin, FIELD_VECTOR ),
	DEFINE_FIELD( intensity, FIELD_VECTOR ),
	DEFINE_FIELD( normal, FIELD_VECTOR ),
	DEFINE_FIELD( cluster, FIELD_INTEGER ),
	DEFINE_FIELD( type, FIELD_INTEGER ),	// enumeration
	DEFINE_FIELD( style, FIELD_INTEGER ),
	DEFINE_FIELD( stopdot, FIELD_FLOAT ),
	DEFINE_FIELD( stopdot2, FIELD_FLOAT ),
	DEFINE_FIELD( exponent, FIELD_FLOAT ),
	DEFINE_FIELD( radius, FIELD_FLOAT ),
	DEFINE_FIELD( constant_attn, FIELD_FLOAT ),
	DEFINE_FIELD( linear_attn, FIELD_FLOAT ),
	DEFINE_FIELD( quadratic_attn, FIELD_FLOAT ),
	DEFINE_FIELD( flags, FIELD_INTEGER ),
	DEFINE_FIELD( texinfo, FIELD_INTEGER ),
	DEFINE_FIELD( owner, FIELD_INTEGER ),
END_BYTESWAP_DATADESC()

namespace
{

//-----------------------------------------------------------------------------
// One thunk per lump element type, so the table below can hold a function
// pointer rather than needing a switch over templates at every call site.
//
// These take a *byte* count and derive their own element count, which keeps
// the size a lump is swapped in independent of the size it is reported in.
// The two are not always the same: LUMP_VERTNORMALS is an array of Vector and
// its count means "how many normals", but it swaps identically whether you
// treat it as 14 Vectors or 42 floats, and the float form is simpler. Reporting
// 42 would be arithmetically true and useless.
//-----------------------------------------------------------------------------
template <typename T>
void SwapStructArray( void *pData, int nBytes )
{
    BspSwapper().SwapFieldsToTargetEndian<T>( (T *)pData,
                                              (unsigned int)( nBytes / sizeof( T ) ) );
}

template <typename T>
void SwapScalarArray( void *pData, int nBytes )
{
    BspSwapper().SwapBufferToTargetEndian<T>( (T *)pData, NULL,
                                              (int)( nBytes / sizeof( T ) ) );
}

//-----------------------------------------------------------------------------
// Visibility is the one lump whose header is variable-length: an int cluster
// count, then that many pairs of int offsets, then run-length-encoded bytes.
// Only the header swaps; the RLE payload is bytes and has no byte order.
//
// Mirrors SwapVisibilityLump (bsplib.cpp:1805).
//-----------------------------------------------------------------------------
void SwapVisibility( void *pData, int nSize )
{
    if ( nSize < (int)sizeof( int ) )
        return;

    // Read the cluster count in disk order, swap a copy of it, and use that to
    // size the header - the count itself has not been swapped in place yet.
    int nClusters = *(int *)pData;
    BspSwapper().SwapBufferToTargetEndian< int >( &nClusters );

    // numclusters, then bitofs[numclusters][2].
    const int nHeaderInts = nClusters * 2 + 1;
    if ( nClusters < 0 || (int)( nHeaderInts * sizeof( int ) ) > nSize )
    {
        Warning( "BSP: visibility lump header claims %d clusters, which does not "
                 "fit in %d bytes - not swapped\n", nClusters, nSize );
        return;
    }

    BspSwapper().SwapBufferToTargetEndian< int >( (int *)pData, NULL, nHeaderInts );
}

//-----------------------------------------------------------------------------
// LUMP_PHYSCOLLIDE's collide headers.
//
// bsplib.cpp:1513-1552 describes these as swapcollideheader_t plus two derived
// structs. They are flattened here into the shape common/studiobyteswap.cpp:
// 433-453 already uses for the same bytes (its swapcompactsurfaceheader_t,
// copied verbatim; the MOPP one is the same flattening of bsplib's), for a
// compiler reason: a derived datadesc calls DataMapAccess, and inside this
// anonymous namespace the friend that DECLARE_BYTESWAP_DATADESC declares makes
// that call ambiguous. They are in the anonymous namespace at all because
// studiobyteswap.cpp, which hl2u links, defines its swapcompactsurfaceheader_t
// at global scope.
//-----------------------------------------------------------------------------
struct swapcompactsurfaceheader_t
{
	DECLARE_BYTESWAP_DATADESC();
	int		size;
	int		vphysicsID;
	short	version;
	short	modelType;
	int		surfaceSize;
	Vector	dragAxisAreas;
	int		axisMapSize;
};

BEGIN_BYTESWAP_DATADESC( swapcompactsurfaceheader_t )
	DEFINE_FIELD( size, FIELD_INTEGER ),
	DEFINE_FIELD( vphysicsID, FIELD_INTEGER ),
	DEFINE_FIELD( version, FIELD_SHORT ),
	DEFINE_FIELD( modelType, FIELD_SHORT ),
	DEFINE_FIELD( surfaceSize, FIELD_INTEGER ),
	DEFINE_FIELD( dragAxisAreas, FIELD_VECTOR ),
	DEFINE_FIELD( axisMapSize, FIELD_INTEGER ),
END_BYTESWAP_DATADESC()

struct swapmoppsurfaceheader_t
{
	DECLARE_BYTESWAP_DATADESC();
	int		size;
	int		vphysicsID;
	short	version;
	short	modelType;
	int		moppSize;
};

BEGIN_BYTESWAP_DATADESC( swapmoppsurfaceheader_t )
	DEFINE_FIELD( size, FIELD_INTEGER ),
	DEFINE_FIELD( vphysicsID, FIELD_INTEGER ),
	DEFINE_FIELD( version, FIELD_SHORT ),
	DEFINE_FIELD( modelType, FIELD_SHORT ),
	DEFINE_FIELD( moppSize, FIELD_INTEGER ),
END_BYTESWAP_DATADESC()

//-----------------------------------------------------------------------------
// Swap one header in place, through a local copy: these headers sit at
// whatever offset the previous solid's size left them, and a FIELD_VECTOR swap
// through a misaligned pointer is not something to rely on.
//-----------------------------------------------------------------------------
template < typename T >
void SwapHeaderInPlace( unsigned char *p )
{
    T hdr;
    memcpy( &hdr, p, sizeof( hdr ) );
    BspSwapper().SwapFieldsToTargetEndian< T >( &hdr );
    memcpy( p, &hdr, sizeof( hdr ) );
}

//-----------------------------------------------------------------------------
// LUMP_PHYSCOLLIDE: a run of dphysmodel_t, each followed by solidCount
// collides (an int size, a collide header, then IVP's compact surface or MOPP
// of that size) and keydataSize bytes of text. A dphysmodel_t with dataSize
// -1 ends it.
//
// Only the headers are swapped here. The IVP data behind each one is left in
// disk order for vphysics to swap itself, which it does when the consumer
// passes swap=true to IPhysicsCollision::VCollideLoad - exactly how bsplib's
// SwapPhyscollideLump loads a foreign-endian lump (its g_bSwapOnLoad path:
// "src needs the native header data to load the vcollides", then
// VCollideLoad( ..., true )). VCollideLoad reads each solid's size and header
// as plain native ints, so after this the lump is what it expects.
//
// Returns false, having swapped a prefix, if any size runs off the lump.
//-----------------------------------------------------------------------------
bool SwapPhysCollide( void *pData, int nSize )
{
    unsigned char *p = (unsigned char *)pData;
    unsigned char *pEnd = p + nSize;

    for ( ;; )
    {
        if ( pEnd - p < (int)sizeof( dphysmodel_t ) )
            return false;

        SwapHeaderInPlace< dphysmodel_t >( p );
        dphysmodel_t model;
        memcpy( &model, p, sizeof( model ) );
        p += sizeof( dphysmodel_t );

        // The terminator: modelIndex -1, dataSize -1.
        if ( model.dataSize <= 0 )
            return true;

        if ( model.solidCount < 0 || model.keydataSize < 0 ||
             model.dataSize > pEnd - p ||
             model.keydataSize > ( pEnd - p ) - model.dataSize )
        {
            Warning( "BSP: LUMP_PHYSCOLLIDE model %d claims %d+%d bytes for %d "
                     "solids, %d left\n", model.modelIndex, model.dataSize,
                     model.keydataSize, model.solidCount, (int)( pEnd - p ) );
            return false;
        }

        unsigned char *pSolid = p;
        unsigned char *pSolidsEnd = p + model.dataSize;
        for ( int i = 0; i < model.solidCount; ++i )
        {
            if ( pSolidsEnd - pSolid < (int)sizeof( swapmoppsurfaceheader_t ) )
                return false;

            // modelType decides which header follows; read it in disk order.
            short modelType;
            memcpy( &modelType, pSolid + offsetof( swapmoppsurfaceheader_t, modelType ),
                    sizeof( modelType ) );
            BspSwapper().SwapBufferToTargetEndian< short >( &modelType );

            if ( modelType == 0 )        // COLLIDE_POLY
            {
                if ( pSolidsEnd - pSolid < (int)sizeof( swapcompactsurfaceheader_t ) )
                    return false;
                SwapHeaderInPlace< swapcompactsurfaceheader_t >( pSolid );
            }
            else if ( modelType == 1 )   // COLLIDE_MOPP: vphysics loads it as NULL
            {
                if ( pSolidsEnd - pSolid < (int)sizeof( swapmoppsurfaceheader_t ) )
                    return false;
                SwapHeaderInPlace< swapmoppsurfaceheader_t >( pSolid );
            }
            else
            {
                Warning( "BSP: LUMP_PHYSCOLLIDE model %d solid %d has model type "
                         "%d\n", model.modelIndex, i, modelType );
                return false;
            }

            int nSolidSize;
            memcpy( &nSolidSize, pSolid, sizeof( int ) );
            if ( nSolidSize < 0 ||
                 nSolidSize > ( pSolidsEnd - pSolid ) - (int)sizeof( int ) )
                return false;
            pSolid += sizeof( int ) + nSolidSize;
        }

        p += model.dataSize + model.keydataSize;
    }
}

//-----------------------------------------------------------------------------
// The lump table. One row per LUMP_*, in numeric order.
//
// The type of each lump is taken from SwapBSPFile (bsplib.cpp), which is the
// authority - it is what shipped every 360 BSP. Where a row says "no swap",
// that is a positive statement rather than a gap: LUMP_LIGHTING is the largest
// lump in the file and ColorRGBExp32 is three bytes and a signed char, so a
// dark map is never an endianness bug.
//-----------------------------------------------------------------------------
typedef void ( *LumpSwapFn_t )( void *pData, int nBytes );

struct LumpSwapDesc_t
{
    const char   *m_pszName;
    int           m_nElementSize;    // for reporting; 0 = no fixed element size
    LumpSwapFn_t  m_pfnSwap;         // NULL = nothing to do, or bespoke
    bool          m_bSupported;
};

// Shorthand so the table below reads as a table.
//
// The element size is what a count is *reported* in; the swap type is what the
// bytes are *swapped* as. They differ in two places, and both are deliberate:
// LUMP_VECTOR reports Vectors but swaps floats, and LUMP_NOSWAP_SIZED reports
// a count for a lump that needs no swap at all.
#define LUMP_STRUCT( name, type )       { name, sizeof( type ), &SwapStructArray< type >, true }
#define LUMP_SCALAR( name, type )       { name, sizeof( type ), &SwapScalarArray< type >, true }
#define LUMP_VECTOR( name )             { name, (int)sizeof( Vector ), &SwapScalarArray< float >, true }
#define LUMP_NOSWAP_SIZED( name, type ) { name, sizeof( type ), NULL, true }
#define LUMP_NOSWAP( name )             { name, 0, NULL, true }
#define LUMP_BESPOKE( name )            { name, 0, NULL, true }
#define LUMP_TODO( name )               { name, 0, NULL, false }

const LumpSwapDesc_t s_Lumps[] =
{
    /*  0 */ LUMP_NOSWAP( "LUMP_ENTITIES" ),                        // text
    /*  1 */ LUMP_STRUCT( "LUMP_PLANES", dplane_t ),
    /*  2 */ LUMP_STRUCT( "LUMP_TEXDATA", dtexdata_t ),
    /*  3 */ LUMP_STRUCT( "LUMP_VERTEXES", dvertex_t ),
    /*  4 */ LUMP_BESPOKE( "LUMP_VISIBILITY" ),                     // SwapVisibility
    /*  5 */ LUMP_STRUCT( "LUMP_NODES", dnode_t ),
    /*  6 */ LUMP_STRUCT( "LUMP_TEXINFO", texinfo_t ),
    /*  7 */ LUMP_STRUCT( "LUMP_FACES", dface_t ),
    /*  8 */ LUMP_NOSWAP_SIZED( "LUMP_LIGHTING", ColorRGBExp32 ),   // 3 bytes + signed char
    /*  9 */ LUMP_TODO( "LUMP_OCCLUSION" ),                         // variable layout
    /* 10 */ LUMP_BESPOKE( "LUMP_LEAFS" ),                          // version-dispatched
    /* 11 */ LUMP_STRUCT( "LUMP_FACEIDS", dfaceid_t ),
    /* 12 */ LUMP_STRUCT( "LUMP_EDGES", dedge_t ),
    /* 13 */ LUMP_SCALAR( "LUMP_SURFEDGES", int ),
    /* 14 */ LUMP_STRUCT( "LUMP_MODELS", dmodel_t ),
    /* 15 */ LUMP_BESPOKE( "LUMP_WORLDLIGHTS" ),                    // version-dispatched
    /* 16 */ LUMP_SCALAR( "LUMP_LEAFFACES", unsigned short ),
    /* 17 */ LUMP_SCALAR( "LUMP_LEAFBRUSHES", unsigned short ),
    /* 18 */ LUMP_STRUCT( "LUMP_BRUSHES", dbrush_t ),
    /* 19 */ LUMP_STRUCT( "LUMP_BRUSHSIDES", dbrushside_t ),
    /* 20 */ LUMP_STRUCT( "LUMP_AREAS", darea_t ),
    /* 21 */ LUMP_STRUCT( "LUMP_AREAPORTALS", dareaportal_t ),
    /* 22 */ LUMP_NOSWAP( "LUMP_UNUSED0" ),
    /* 23 */ LUMP_NOSWAP( "LUMP_UNUSED1" ),
    /* 24 */ LUMP_NOSWAP( "LUMP_UNUSED2" ),
    /* 25 */ LUMP_NOSWAP( "LUMP_UNUSED3" ),
    /* 26 */ LUMP_STRUCT( "LUMP_DISPINFO", ddispinfo_t ),
    /* 27 */ LUMP_STRUCT( "LUMP_ORIGINALFACES", dface_t ),
    /* 28 */ LUMP_TODO( "LUMP_PHYSDISP" ),                          // collision only
    /* 29 */ LUMP_BESPOKE( "LUMP_PHYSCOLLIDE" ),                    // SwapPhysCollide: headers only
    /* 30 */ LUMP_VECTOR( "LUMP_VERTNORMALS" ),
    /* 31 */ LUMP_SCALAR( "LUMP_VERTNORMALINDICES", unsigned short ),
    /* 32 */ LUMP_NOSWAP( "LUMP_DISP_LIGHTMAP_ALPHAS" ),            // bytes
    /* 33 */ LUMP_STRUCT( "LUMP_DISP_VERTS", CDispVert ),
    /* 34 */ LUMP_NOSWAP( "LUMP_DISP_LIGHTMAP_SAMPLE_POSITIONS" ),  // bytes
    /* 35 */ LUMP_TODO( "LUMP_GAME_LUMP" ),                         // static props: later
    /* 36 */ LUMP_STRUCT( "LUMP_LEAFWATERDATA", dleafwaterdata_t ),
    /* 37 */ LUMP_STRUCT( "LUMP_PRIMITIVES", dprimitive_t ),
    /* 38 */ LUMP_STRUCT( "LUMP_PRIMVERTS", dprimvert_t ),
    /* 39 */ LUMP_SCALAR( "LUMP_PRIMINDICES", unsigned short ),
    /* 40 */ LUMP_NOSWAP( "LUMP_PAKFILE" ),                         // a ZIP
    /* 41 */ LUMP_VECTOR( "LUMP_CLIPPORTALVERTS" ),
    /* 42 */ LUMP_STRUCT( "LUMP_CUBEMAPS", dcubemapsample_t ),
    /* 43 */ LUMP_NOSWAP( "LUMP_TEXDATA_STRING_DATA" ),             // text
    /* 44 */ LUMP_SCALAR( "LUMP_TEXDATA_STRING_TABLE", int ),
    /* 45 */ LUMP_STRUCT( "LUMP_OVERLAYS", doverlay_t ),
    /* 46 */ LUMP_SCALAR( "LUMP_LEAFMINDISTTOWATER", unsigned short ),
    /* 47 */ LUMP_STRUCT( "LUMP_FACE_MACRO_TEXTURE_INFO", CFaceMacroTextureInfo ),
    /* 48 */ LUMP_STRUCT( "LUMP_DISP_TRIS", CDispTri ),
    /* 49 */ LUMP_TODO( "LUMP_PHYSCOLLIDESURFACE" ),                // collision only
    /* 50 */ LUMP_STRUCT( "LUMP_WATEROVERLAYS", dwateroverlay_t ),
    /* 51 */ LUMP_STRUCT( "LUMP_LEAF_AMBIENT_INDEX_HDR", dleafambientindex_t ),
    /* 52 */ LUMP_STRUCT( "LUMP_LEAF_AMBIENT_INDEX", dleafambientindex_t ),
    /* 53 */ LUMP_NOSWAP_SIZED( "LUMP_LIGHTING_HDR", ColorRGBExp32 ),
    /* 54 */ LUMP_BESPOKE( "LUMP_WORLDLIGHTS_HDR" ),                // version-dispatched
    /* 55 */ LUMP_STRUCT( "LUMP_LEAF_AMBIENT_LIGHTING_HDR", dleafambientlighting_t ),
    /* 56 */ LUMP_STRUCT( "LUMP_LEAF_AMBIENT_LIGHTING", dleafambientlighting_t ),
    /* 57 */ LUMP_NOSWAP( "LUMP_XZIPPAKFILE" ),                     // a ZIP
    /* 58 */ LUMP_STRUCT( "LUMP_FACES_HDR", dface_t ),
    /* 59 */ LUMP_STRUCT( "LUMP_MAP_FLAGS", dflagslump_t ),
    /* 60 */ LUMP_STRUCT( "LUMP_OVERLAY_FADES", doverlayfade_t ),

    // HEADER_LUMPS is 64 but bspfile.h only names lumps through 60. The three
    // spare slots are real - dheader_t reserves them and a future BSP version
    // could use them - so they are described rather than left off the end,
    // which is what the assert below is checking.
    /* 61 */ LUMP_NOSWAP( "LUMP_UNNAMED61" ),
    /* 62 */ LUMP_NOSWAP( "LUMP_UNNAMED62" ),
    /* 63 */ LUMP_NOSWAP( "LUMP_UNNAMED63" ),
};

#undef LUMP_STRUCT
#undef LUMP_SCALAR
#undef LUMP_VECTOR
#undef LUMP_NOSWAP_SIZED
#undef LUMP_NOSWAP
#undef LUMP_BESPOKE
#undef LUMP_TODO

const int s_nLumpCount = (int)( sizeof( s_Lumps ) / sizeof( s_Lumps[0] ) );

// If this fires, bspfile.h grew a lump and the table above did not.
COMPILE_TIME_ASSERT( sizeof( s_Lumps ) / sizeof( s_Lumps[0] ) == HEADER_LUMPS );

inline bool LumpIdValid( int nLumpId )
{
    return nLumpId >= 0 && nLumpId < s_nLumpCount;
}

} // anonymous namespace

namespace world
{

//-----------------------------------------------------------------------------
int SwapGameLumpDirectory( void *pData, int nSize )
{
    if ( !pData || nSize < (int)sizeof( dgamelumpheader_t ) )
        return -1;

    dgamelumpheader_t *pHeader = (dgamelumpheader_t *)pData;
    BspSwapper().SwapFieldsToTargetEndian< dgamelumpheader_t >( pHeader );

    const int nCount = pHeader->lumpCount;
    const int nNeeded = (int)sizeof( dgamelumpheader_t ) +
                        nCount * (int)sizeof( dgamelump_t );
    if ( nCount < 0 || nNeeded > nSize )
    {
        Warning( "BSP: game lump directory claims %d entries, needing %d of %d "
                 "bytes\n", nCount, nNeeded, nSize );
        return -1;
    }

    dgamelump_t *pLumps = (dgamelump_t *)( pHeader + 1 );
    BspSwapper().SwapFieldsToTargetEndian< dgamelump_t >( pLumps,
                                                          (unsigned int)nCount );
    return nCount;
}

//-----------------------------------------------------------------------------
bool SwapStaticPropLump( void *pData, int nSize, int nVersion )
{
    // Versions 4 and 5 are what stock HL2 ships; version 6 adds min/max DX level
    // shorts (written by current Steam vbsp.exe). The struct only grows, so a newer
    // version would be readable as far as v6 and then wrong - which is why
    // this refuses rather than guessing.
    if ( nVersion < 4 || nVersion > 6 )
    {
        Warning( "BSP: static prop lump version %d is not supported "
                 "(4, 5 and 6 are)\n", nVersion );
        return false;
    }

    unsigned char *p = (unsigned char *)pData;
    int nRemaining = nSize;

    // Three counted arrays back to back. Each count is an int that must be
    // swapped before it can be used to step over its own array.
    #define SWAP_COUNT( outVar )                                        \
        if ( nRemaining < (int)sizeof( int ) ) return false;            \
        BspSwapper().SwapBufferToTargetEndian< int >( (int *)p );       \
        const int outVar = *(int *)p;                                   \
        p += sizeof( int ); nRemaining -= (int)sizeof( int );           \
        if ( outVar < 0 ) return false;

    SWAP_COUNT( nDict )
    if ( nRemaining < nDict * (int)sizeof( StaticPropDictLump_t ) )
        return false;
    BspSwapper().SwapFieldsToTargetEndian< StaticPropDictLump_t >(
        (StaticPropDictLump_t *)p, (unsigned int)nDict );
    p += nDict * sizeof( StaticPropDictLump_t );
    nRemaining -= nDict * (int)sizeof( StaticPropDictLump_t );

    SWAP_COUNT( nLeaf )
    if ( nRemaining < nLeaf * (int)sizeof( StaticPropLeafLump_t ) )
        return false;
    BspSwapper().SwapFieldsToTargetEndian< StaticPropLeafLump_t >(
        (StaticPropLeafLump_t *)p, (unsigned int)nLeaf );
    p += nLeaf * sizeof( StaticPropLeafLump_t );
    nRemaining -= nLeaf * (int)sizeof( StaticPropLeafLump_t );

    SWAP_COUNT( nProps )
    #undef SWAP_COUNT

    const int nStride = ( nVersion == 4 ) ? (int)sizeof( StaticPropLumpV4_t )
                      : ( nVersion == 5 ) ? (int)sizeof( StaticPropLumpV5_t )
                                          : (int)sizeof( StaticPropLumpV6_t );
    if ( nRemaining < nProps * nStride )
    {
        Warning( "BSP: static prop lump has %d props at %d bytes but only %d "
                 "bytes left\n", nProps, nStride, nRemaining );
        return false;
    }

    if ( nVersion == 4 )
    {
        BspSwapper().SwapFieldsToTargetEndian< StaticPropLumpV4_t >(
            (StaticPropLumpV4_t *)p, (unsigned int)nProps );
    }
    else if ( nVersion == 5 )
    {
        BspSwapper().SwapFieldsToTargetEndian< StaticPropLumpV5_t >(
            (StaticPropLumpV5_t *)p, (unsigned int)nProps );
    }
    else
    {
        BspSwapper().SwapFieldsToTargetEndian< StaticPropLumpV6_t >(
            (StaticPropLumpV6_t *)p, (unsigned int)nProps );
    }

    return true;
}

//-----------------------------------------------------------------------------
const char *BspLumpName( int nLumpId )
{
    return LumpIdValid( nLumpId ) ? s_Lumps[nLumpId].m_pszName : "UNKNOWN";
}

//-----------------------------------------------------------------------------
int BspLumpElementSize( int nLumpId, int nVersion )
{
    if ( !LumpIdValid( nLumpId ) )
        return 0;

    // The lumps whose element size is not a constant.
    //
    // Version 0 leaves are larger: they carry the ambient light cube inline,
    // which version 1 moved out into its own lump. Version 0 worldlights are
    // smaller: they predate shadow_cast_offset. Stock HL2 content is version 0
    // for both, so these are the sizes that actually get used here.
    if ( nLumpId == LUMP_LEAFS )
    {
        return ( nVersion == 0 ) ? (int)sizeof( dleaf_version_0_t )
                                 : (int)sizeof( dleaf_t );
    }

    if ( nLumpId == LUMP_WORLDLIGHTS || nLumpId == LUMP_WORLDLIGHTS_HDR )
    {
        return ( nVersion < LUMP_WORLDLIGHTS_VERSION )
                   ? (int)sizeof( dworldlight_version0_t )
                   : (int)sizeof( dworldlight_t );
    }

    return s_Lumps[nLumpId].m_nElementSize;
}

//-----------------------------------------------------------------------------
bool SwapBspHeader( dheader_t *pHeader )
{
    if ( !pHeader )
        return false;

    BspSwapper().SwapFieldsToTargetEndian< dheader_t >( pHeader );

    // Only now is it meaningful to compare the identifier. Doing this the
    // other way round is exactly how CBaseFileSystem::AddMapPackFile still
    // silently declines to mount a map's embedded pak on this target.
    if ( pHeader->ident != IDBSPHEADER )
    {
        Warning( "BSP: not a BSP file (ident 0x%08x, expected 0x%08x)\n",
                 pHeader->ident, IDBSPHEADER );
        return false;
    }

    if ( pHeader->version < MINBSPVERSION || pHeader->version > BSPVERSION )
    {
        Warning( "BSP: version %d is outside the supported range %d..%d\n",
                 pHeader->version, MINBSPVERSION, BSPVERSION );
        return false;
    }

    return true;
}

//-----------------------------------------------------------------------------
SwapResult_t SwapBspLump( int nLumpId, void *pData, int nSize, int nVersion )
{
    if ( !LumpIdValid( nLumpId ) )
        return SWAP_UNSUPPORTED;

    if ( !pData || nSize <= 0 )
        return SWAP_NOT_NEEDED;

    const LumpSwapDesc_t &desc = s_Lumps[nLumpId];

    if ( !desc.m_bSupported )
        return SWAP_UNSUPPORTED;

    // The lump whose header is variable-length rather than an array at all.
    if ( nLumpId == LUMP_VISIBILITY )
    {
        SwapVisibility( pData, nSize );
        return SWAP_DONE;
    }

    // Collision models: headers only, see SwapPhysCollide. The IVP data is
    // swapped by VCollideLoad( ..., swap = true ).
    if ( nLumpId == LUMP_PHYSCOLLIDE )
    {
        if ( !SwapPhysCollide( pData, nSize ) )
        {
            Warning( "BSP: LUMP_PHYSCOLLIDE is malformed (%d bytes)\n", nSize );
            return SWAP_MALFORMED;
        }
        return SWAP_DONE;
    }

    // The version-dispatched lumps. Both pick a different struct for version 0,
    // and both are version 0 in stock HL2 content, so this is the path that
    // runs - not the fallback.
    if ( nLumpId == LUMP_LEAFS || nLumpId == LUMP_WORLDLIGHTS ||
         nLumpId == LUMP_WORLDLIGHTS_HDR )
    {
        const int nElementSize = BspLumpElementSize( nLumpId, nVersion );
        if ( nElementSize <= 0 || ( nSize % nElementSize ) )
        {
            Warning( "BSP: %s is %d bytes, not a multiple of %d (lump version %d)\n",
                     desc.m_pszName, nSize, nElementSize, nVersion );
            return SWAP_MALFORMED;
        }

        if ( nLumpId == LUMP_LEAFS )
        {
            if ( nVersion == 0 )
                SwapStructArray< dleaf_version_0_t >( pData, nSize );
            else
                SwapStructArray< dleaf_t >( pData, nSize );
        }
        else
        {
            if ( nVersion < LUMP_WORLDLIGHTS_VERSION )
                SwapStructArray< dworldlight_version0_t >( pData, nSize );
            else
                SwapStructArray< dworldlight_t >( pData, nSize );
        }
        return SWAP_DONE;
    }

    if ( !desc.m_pfnSwap )
        return SWAP_NOT_NEEDED;

    // A size that is not a whole number of elements means the struct layout
    // here disagrees with the file, and swapping it would quietly scramble the
    // tail. Refuse rather than produce plausible garbage.
    if ( nSize % desc.m_nElementSize )
    {
        Warning( "BSP: %s is %d bytes, not a multiple of its %d-byte element\n",
                 desc.m_pszName, nSize, desc.m_nElementSize );
        return SWAP_MALFORMED;
    }

    desc.m_pfnSwap( pData, nSize );
    return SWAP_DONE;
}

} // namespace world
