//=============================================================================
// studio_glue.h - the resource-plumbing glue Valve's studio.cpp / bone_setup.cpp
// (nilusr_studio) are written to call into.
//
// studio.cpp declares three methods it does NOT define, on the assumption that
// whoever hosts it supplies them:
//
//   studiohdr_t::FindModel( void **cache, const char *name )  - resolve an
//                       $includemodel path to a loaded studiohdr_t
//   studiohdr_t::GetVirtualModel()                            - build/return the
//                       merged virtualmodel_t across this model + its includes
//   studiohdr_t::GetAnimBlock( int i )                        - map an external
//                       .ani block file
//   virtualgroup_t::GetStudioHdr()                            - turn a cache
//                       handle back into a studiohdr_t
//
// The engine routes all four through g_pMDLCache (datacache). The Source tools
// route them through a flat file cache. This port has no datacache, so it does
// the flat-cache version, over the port's own MDL read + StudioByteSwap.
//
// Every studiohdr_t handed to studio.cpp / bone_setup.cpp from here has already
// been through StudioByteSwap::ByteswapMDL - that is the whole point of using
// the vendored decoder: swap the file once, up front, and the decode downstream
// needs no endian awareness at all.
//=============================================================================

#ifndef HL2U_WORLD_STUDIO_GLUE_H
#define HL2U_WORLD_STUDIO_GLUE_H

#include "tier1/utlvector.h"

class IFileSystem;
struct studiohdr_t;

namespace world
{

//-----------------------------------------------------------------------------
// Point the glue at the filesystem before anything poses a skeleton. The
// include-model and .ani loads happen lazily, deep inside virtualmodel_t, with
// no filesystem argument in reach - so it has to be a module-side handle.
//-----------------------------------------------------------------------------
void SetStudioFileSystem( IFileSystem *pFileSystem );

//-----------------------------------------------------------------------------
// Read <modelname> (a "models/..." path, extension optional) whole, byte-swap
// it with StudioByteSwap::ByteswapMDL, and return a pointer to the resident,
// native-order studiohdr_t. Cached by path; NULL if the file is missing or not
// a studiomodel.
//
// Shared with mdl_load.cpp so the base prop model and its $includemodel
// skeletons go through one swap+cache path rather than two.
//-----------------------------------------------------------------------------
studiohdr_t *FindOrLoadGroupFile( const char *pszModelName );

//-----------------------------------------------------------------------------
// Read a model's .vvd / .dx90.vtx sibling and byte-swap it whole, into a
// caller-owned buffer.
//
// Here rather than in mdl_load.cpp so that every StudioByteSwap call in the
// port goes through one place: the swapper is configured globally
// (ActivateByteSwapping / SourceIsNative are module state, not per-call), so a
// second call site is a second chance to configure it differently and get a
// silently half-swapped file.
//
// Both swappers position source and destination at the SAME offsets, so the
// returned buffer has the file's own layout - vertexDataStart, stripOffset and
// the rest stay valid, and nothing downstream has to be rebased. The buffer is
// sized to the file, so bounds checks against Count() mean what they did before.
//
// Returns false, having said why, if the file is missing or the swap failed.
//-----------------------------------------------------------------------------
bool ReadAndSwapVVD( IFileSystem *pFileSystem, const char *pszPath,
                     CUtlVector< unsigned char > &out );
bool ReadAndSwapVTX( IFileSystem *pFileSystem, const char *pszPath,
                     CUtlVector< unsigned char > &out );

//-----------------------------------------------------------------------------
// Drop every cached group file, .ani block and virtualmodel_t. Call on map
// change, after UnloadModels.
//-----------------------------------------------------------------------------
void UnloadStudioGlue();

} // namespace world

#endif // HL2U_WORLD_STUDIO_GLUE_H
