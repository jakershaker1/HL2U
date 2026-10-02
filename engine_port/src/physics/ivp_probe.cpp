//=============================================================================
// ivp_probe.cpp - runtime checks of IVP's byte-order-sensitive code (HL2U).
//
// See ivp_probe.h and docs/PHYSICS.md. Nothing here changes IVP state; it
// reads copies and logs.
//=============================================================================

#include "tier0/dbg.h"

#include <string.h>
#include <stdlib.h>

#include "ivp_physics.hxx"
#include "ivp_compact_surface.hxx"
#include "ivp_compact_ledge.hxx"
#include "ivu_float.hxx"

#include "physics/ivp_probe.h"

namespace physics
{

//-----------------------------------------------------------------------------
void IvpProbeFloat()
{
    Msg( "HL2U: phys: ivp: gates __POWERPC__=%d WIN32=%d POSIX=%d LINUX=%d "
         "__BIG_ENDIAN__=%d VALVE_BIG_ENDIAN=%d\n",
#if defined( __POWERPC__ )
         1,
#else
         0,
#endif
#if defined( WIN32 )
         1,
#else
         0,
#endif
#if defined( POSIX )
         1,
#else
         0,
#endif
#if defined( LINUX )
         1,
#else
         0,
#endif
#if defined( __BIG_ENDIAN__ )
         1,
#else
         0,
#endif
#if defined( VALVE_BIG_ENDIAN )
         1
#else
         0
#endif
         );

    // ivu_float.hxx: p_double_ieee overlays bitfields and two ints on a
    // double. 1.0 has a biased exponent of 0x3ff and a zero low word.
    p_double_ieee one;
    one.val = 1.0;
    unsigned int raw[2];
    memcpy( raw, &one.val, sizeof( raw ) );
    Msg( "HL2U: phys: ivp: p_double_ieee(1.0): bytes %08x %08x, ln.exp=0x%x "
         "(want 0x3ff), ln2.h=0x%08x (want 0x3ff00000) ln2.l=0x%08x\n",
         raw[0], raw[1], (unsigned)one.ln.exp, (unsigned)one.ln2.h,
         (unsigned)one.ln2.l );

    volatile double d8 = 8.0, dq = 0.3, d100 = 100.0, dsmall = 0.0004;
    Msg( "HL2U: phys: ivp: PFM_LD(8.0)=%d (want 3)  PFM_LD(0.3)=%d (want -2)\n",
         PFM_LD( d8 ), PFM_LD( dq ) );
    Msg( "HL2U: phys: ivp: IVP_Fast_Math::isqrt(100,3)=%.6g (want 0.1)  "
         "isqrt(0.0004,3)=%.6g (want 50)\n",
         (double)IVP_Fast_Math::isqrt( d100, 3 ),
         (double)IVP_Fast_Math::isqrt( dsmall, 3 ) );
}

//-----------------------------------------------------------------------------
bool IvpProbeSurface( const char *pszWhat, const void *pSurfaceIn, int nBytes,
                      IvpSurfaceCensus_t *pOut )
{
    IvpSurfaceCensus_t c;
    memset( &c, 0, sizeof( c ) );
    for ( int k = 0; k < 3; ++k )
    {
        c.m_vMin[k] = 1e30f;
        c.m_vMax[k] = -1e30f;
    }

    if ( !pSurfaceIn || nBytes < (int)sizeof( IVP_Compact_Surface ) )
    {
        Warning( "HL2U: phys: ivp: %s: no surface (%d bytes)\n", pszWhat, nBytes );
        return false;
    }

    // IVP's own alignment requirement: "This structure has to be 16byte
    // aligned", and IVP_Compact_Edge::get_triangle masks the low 4 bits.
    char *pBase = (char *)memalign( 32, nBytes );
    memcpy( pBase, pSurfaceIn, nBytes );
    const char *pEnd = pBase + nBytes;
    const IVP_Compact_Surface *pSurf = (const IVP_Compact_Surface *)pBase;

    #define IN_SURF( ptr, size ) \
        ( (const char *)(ptr) >= pBase && (const char *)(ptr) + (size) <= pEnd )

    Msg( "HL2U: phys: ivp: %s: surface byte_size=%d (buffer %d) max_dev=%u "
         "offset_root=%d dummy2=0x%08x mass_center=(%.4f %.4f %.4f) "
         "upper_limit_radius=%.4f\n",
         pszWhat, pSurf->get_size(), nBytes,
         (unsigned)pSurf->max_factor_surface_deviation,
         pSurf->offset_ledgetree_root, (unsigned)pSurf->dummy[2],
         pSurf->mass_center.k[0], pSurf->mass_center.k[1],
         pSurf->mass_center.k[2], pSurf->upper_limit_radius );

    const IVP_Compact_Ledge *pFirstLedge = NULL;

    const IVP_Compact_Ledgetree_Node *pRoot = pSurf->get_compact_ledge_tree_root();
    if ( !IN_SURF( pRoot, sizeof( IVP_Compact_Ledgetree_Node ) ) )
    {
        ++c.m_nBadOffsets;
    }
    else
    {
        // Iterative walk: the world's tree is ~4000 nodes deep in places
        // only if it is garbage, and garbage is what this has to survive.
        const int kMaxStack = 4096;
        const IVP_Compact_Ledgetree_Node **stack =
            (const IVP_Compact_Ledgetree_Node **)malloc( kMaxStack * sizeof( void * ) );
        int nStack = 0;
        stack[nStack++] = pRoot;
        while ( nStack > 0 && c.m_nNodes < 1000000 )
        {
            const IVP_Compact_Ledgetree_Node *pNode = stack[--nStack];
            ++c.m_nNodes;

            if ( pNode->offset_compact_ledge )
            {
                const IVP_Compact_Ledge *pLedge = pNode->get_compact_hull();
                if ( !IN_SURF( pLedge, sizeof( IVP_Compact_Ledge ) ) )
                {
                    ++c.m_nBadOffsets;
                }
                else
                {
                    ++c.m_nLedges;
                    if ( pNode->is_terminal() )
                        ++c.m_nTerminalLedges;
                    if ( !pFirstLedge || pLedge < pFirstLedge )
                        pFirstLedge = pLedge;

                    const int nTri = pLedge->get_n_triangles();
                    const IVP_Compact_Triangle *pTri = pLedge->get_first_triangle();
                    if ( nTri < 0 || !IN_SURF( pTri, nTri * (int)sizeof( IVP_Compact_Triangle ) ) )
                    {
                        ++c.m_nBadOffsets;
                    }
                    else
                    {
                        c.m_nTriangles += nTri;
                        const IVP_Compact_Poly_Point *pPoints = pLedge->get_point_array();
                        for ( int t = 0; t < nTri; ++t )
                        {
                            if ( pTri[t].get_tri_index() != t )
                                ++c.m_nBadTriIndex;
                            for ( int e = 0; e < 3; ++e )
                            {
                                const IVP_Compact_Edge *pEdge = pTri[t].get_edge( e );
                                const IVP_Compact_Edge *pOpp = pEdge->get_opposite();
                                if ( !IN_SURF( pOpp, sizeof( IVP_Compact_Edge ) ) ||
                                     pOpp->get_opposite() != pEdge )
                                    ++c.m_nBadOpposite;

                                const IVP_Compact_Poly_Point *pPt =
                                    &pPoints[pEdge->get_start_point_index()];
                                if ( !IN_SURF( pPt, sizeof( IVP_Compact_Poly_Point ) ) )
                                {
                                    ++c.m_nBadOffsets;
                                    continue;
                                }
                                for ( int k = 0; k < 3; ++k )
                                {
                                    if ( pPt->k[k] < c.m_vMin[k] ) c.m_vMin[k] = pPt->k[k];
                                    if ( pPt->k[k] > c.m_vMax[k] ) c.m_vMax[k] = pPt->k[k];
                                }
                            }
                        }
                    }
                }
            }

            if ( !pNode->is_terminal() )
            {
                const IVP_Compact_Ledgetree_Node *pL = pNode->left_son();
                const IVP_Compact_Ledgetree_Node *pR = pNode->right_son();
                if ( !IN_SURF( pL, sizeof( *pL ) ) || !IN_SURF( pR, sizeof( *pR ) ) ||
                     nStack + 2 > kMaxStack )
                {
                    ++c.m_nBadOffsets;
                    continue;
                }
                stack[nStack++] = pR;
                stack[nStack++] = pL;
            }
        }
        free( stack );
    }

    const bool bOk = c.m_nBadOffsets == 0 && c.m_nBadTriIndex == 0 &&
                     c.m_nBadOpposite == 0 && c.m_nLedges > 0;

    Msg( "HL2U: phys: ivp: %s: nodes=%d ledges=%d (terminal %d) triangles=%d "
         "bad: offsets=%d tri_index=%d opposite=%d -> %s\n",
         pszWhat, c.m_nNodes, c.m_nLedges, c.m_nTerminalLedges, c.m_nTriangles,
         c.m_nBadOffsets, c.m_nBadTriIndex, c.m_nBadOpposite,
         bOk ? "CONSISTENT" : "INCONSISTENT" );
    if ( c.m_nTriangles )
    {
        Msg( "HL2U: phys: ivp: %s: point bounds (IVP m) min (%.3f %.3f %.3f) "
             "max (%.3f %.3f %.3f)\n", pszWhat,
             c.m_vMin[0], c.m_vMin[1], c.m_vMin[2],
             c.m_vMax[0], c.m_vMax[1], c.m_vMax[2] );
    }
    if ( pFirstLedge && IN_SURF( pFirstLedge, 32 ) )
    {
        const IVP_Compact_Triangle *pTri = pFirstLedge->get_first_triangle();
        const unsigned char *b = (const unsigned char *)pFirstLedge;
        Msg( "HL2U: phys: ivp: %s: first ledge @%d native bytes "
             "%02x%02x%02x%02x %02x%02x%02x%02x %02x%02x%02x%02x %02x%02x%02x%02x: "
             "c_point_offset=%d n_triangles=%d size=%d terminal=%d compact=%d | "
             "tri0 tri_index=%d pierce=%d material=%d sp=[%d %d %d] opp=[%d %d %d]\n",
             pszWhat, (int)( (const char *)pFirstLedge - pBase ),
             b[0], b[1], b[2], b[3], b[4], b[5], b[6], b[7],
             b[8], b[9], b[10], b[11], b[12], b[13], b[14], b[15],
             (int)( (const char *)pFirstLedge->get_point_array() - (const char *)pFirstLedge ),
             pFirstLedge->get_n_triangles(), pFirstLedge->get_size(),
             (int)pFirstLedge->is_terminal(),
             (int)const_cast< IVP_Compact_Ledge * >( pFirstLedge )->is_compact(),
             pTri->get_tri_index(), pTri->get_pierce_index(),
             pTri->get_material_index(),
             pTri->get_edge( 0 )->get_start_point_index(),
             pTri->get_edge( 1 )->get_start_point_index(),
             pTri->get_edge( 2 )->get_start_point_index(),
             pTri->get_edge( 0 )->get_opposite_index(),
             pTri->get_edge( 1 )->get_opposite_index(),
             pTri->get_edge( 2 )->get_opposite_index() );
    }
    #undef IN_SURF

    free( pBase );
    if ( pOut )
        *pOut = c;
    return bOk;
}

} // namespace physics
