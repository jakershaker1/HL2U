//=============================================================================
// ivp_probe.h - runtime checks of IVP's byte-order-sensitive code (HL2U).
//
// Compiled with nilusr_ivp's own include directories and defines (see
// engine_port/CMakeLists.txt), so the inline IVP code it calls is the code
// IVP itself was built with, and it reads compact surfaces through IVP's own
// classes and accessors rather than a re-implementation of their layout.
//
// See docs/PHYSICS.md.
//=============================================================================

#ifndef HL2U_PHYSICS_IVP_PROBE_H
#define HL2U_PHYSICS_IVP_PROBE_H

namespace physics
{

// Which preprocessor gates IVP's byte-order code sees in this build, and what
// ivu_float.hxx's double-layout tricks (PFM_LD, IVP_Fast_Math::isqrt) return
// for known inputs. One block of "HL2U: phys: ivp: ..." lines.
void IvpProbeFloat();

struct IvpSurfaceCensus_t
{
    int   m_nNodes;
    int   m_nLedges;          // every ledge a node points at
    int   m_nTerminalLedges;
    int   m_nTriangles;
    int   m_nBadOffsets;      // node/ledge/triangle/point outside the surface
    int   m_nBadTriIndex;     // triangle j whose tri_index is not j
    int   m_nBadOpposite;     // edge whose opposite's opposite is not itself
    float m_vMin[3], m_vMax[3];   // referenced points, IVP metres
};

// Walk a compact surface in NATIVE order (as IPhysicsCollision::CollideWrite
// serialises it after VCollideLoad, i.e. after vphysics' own swap) and check
// it structurally: every offset inside the surface, triangle indices
// consistent, every edge's opposite pointing back. pSurface is the
// IVP_Compact_Surface itself (after vphysics' 28-byte collide header). Logs one
// census line and the first ledge's fields; fills pOut if given. Returns true
// if nothing was inconsistent.
bool IvpProbeSurface( const char *pszWhat, const void *pSurface, int nBytes,
                      IvpSurfaceCensus_t *pOut );

} // namespace physics

#endif // HL2U_PHYSICS_IVP_PROBE_H
