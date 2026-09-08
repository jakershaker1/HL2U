//=============================================================================
// bsp_probe.h - the Phase 0 diagnostic: open a map, swap it, describe it.
//
// This is not the loader. It reads a BSP's header and a handful of small
// lumps and prints what it finds, so that the byteswap can be verified before
// anything depends on it. Cross-check its output against
// tools/bsp_lumps.py run on the same file on the host: the two must agree
// exactly.
//
// See docs/WORLD.md section 2.5.
//=============================================================================

#ifndef HL2U_WORLD_BSP_PROBE_H
#define HL2U_WORLD_BSP_PROBE_H

#include "tier1/utlstring.h"
#include "tier1/utlvector.h"

class IFileSystem;

namespace world
{

//-----------------------------------------------------------------------------
// Print the lump table of maps/<pszMapName>.bsp, plus the derived element
// counts and the world bounding box.
//
// pszMapName is a bare map name ("background01"), not a path.
// Returns false if the file could not be opened or is not a readable BSP.
//-----------------------------------------------------------------------------
bool BspProbe( IFileSystem *pFileSystem, const char *pszMapName );

//-----------------------------------------------------------------------------
// Structural checks on a world loaded by LoadBsp.
//
// The Phase 1 acceptance in docs/WORLD.md called for dumping a surface's
// vertices and eyeballing whether they form a planar polygon. This does that
// test on every surface in the map instead, and arithmetically: a surface's
// vertices must all lie on its own plane. That is the check that catches the
// surfedge sign error, which is the single most likely transcription fault in
// the loader - a negative surfedge means traverse the edge backwards, and
// getting it wrong yields a non-planar zig-zag rather than a polygon.
//
// Returns false if any check failed. Prints what it found either way.
//-----------------------------------------------------------------------------
bool BspValidateWorld();

//-----------------------------------------------------------------------------
// List the .bsp files under maps/, smallest first, with their sizes.
//
// Phase 0 has no map to point at until someone looks, and docs/WORLD.md §11
// says to start from the smallest lit map rather than a story level. This is
// how you find it without pulling the SD card.
//
// pszSmallestOut, if given, receives the smallest map's bare name - suitable
// to hand straight back to BspProbe. There is no usable command line on this
// platform (the Homebrew Launcher passes a path and nothing else), so
// "whatever is smallest" is the only selection the port can make for itself.
//
// Returns the number of maps found.
//-----------------------------------------------------------------------------
int BspListMaps( IFileSystem *pFileSystem, int nMaxToPrint,
                 char *pszSmallestOut = 0, int nSmallestOutLen = 0 );

//-----------------------------------------------------------------------------
// The same enumeration as BspListMaps, handed back instead of printed.
//
// Bare map names ("d1_trainstation_01"), smallest first, with the truncated
// files a card accumulates from interrupted copies already dropped - the menu
// should not offer a map that cannot open. Same order as the printed list, so
// what the log says and what the menu shows are the same thing in the same
// sequence.
//
// Returns the number of names appended.
//-----------------------------------------------------------------------------
int BspCollectMapNames( IFileSystem *pFileSystem,
                        CUtlVector< CUtlString > &names );

} // namespace world

#endif // HL2U_WORLD_BSP_PROBE_H
