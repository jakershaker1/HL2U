//=============================================================================
// bsp_swap.h - byte-swapping BSP lumps from disk order into native order.
//
// Espresso is big-endian. Every Source BSP ever shipped is little-endian,
// including the 360 ones - Valve swapped those *offline*, in bsppack.dll,
// producing a .360.bsp that the runtime then read natively. So the engine's
// runtime loader byteswaps nothing at all: bspfile.h carries no byteswap
// datadescs and every Mod_Load* function overlays a struct on raw file bytes.
//
// This port reads stock little-endian PC assets and swaps them itself, the
// same position already taken for VTF and VPK. This is where that happens for
// the BSP.
//
// See docs/WORLD.md section 2.
//=============================================================================

#ifndef HL2U_WORLD_BSP_SWAP_H
#define HL2U_WORLD_BSP_SWAP_H

struct dheader_t;

namespace world
{

//-----------------------------------------------------------------------------
// What SwapLump did, so a caller can tell "swapped" from "deliberately left
// alone" from "nobody has written this yet". The middle case is not a failure:
// LUMP_LIGHTING is the largest lump in the file and needs no swap at all,
// because ColorRGBExp32 is three bytes and a signed char.
//-----------------------------------------------------------------------------
enum SwapResult_t
{
    SWAP_DONE = 0,      // swapped in place
    SWAP_NOT_NEEDED,    // byte-order-independent contents (text, bytes)
    SWAP_UNSUPPORTED,   // a lump this port does not swap yet
    SWAP_MALFORMED,     // size is not a multiple of the element size
};

//-----------------------------------------------------------------------------
// Swap a dheader_t read raw off disk into native order, lump table included.
//
// Returns false if it is still not a BSP afterwards, or the version is outside
// the range this port reads (MINBSPVERSION..BSPVERSION). Call this before
// testing the identifier: comparing a magic number against unswapped bytes is
// how the VPK marker test failed, and how AddMapPackFile still fails.
//-----------------------------------------------------------------------------
bool SwapBspHeader( dheader_t *pHeader );

//-----------------------------------------------------------------------------
// Swap one lump's contents in place.
//
//   nLumpId   - LUMP_* from bspfile.h
//   pData     - the lump, as read from the file
//   nSize     - its length in bytes (lump_t::filelen)
//   nVersion  - lump_t::version. Only LUMP_LEAFS reads it, and it has to:
//               version 0 is a different, larger struct with the ambient cube
//               stored inline.
//-----------------------------------------------------------------------------
SwapResult_t SwapBspLump( int nLumpId, void *pData, int nSize, int nVersion );

//-----------------------------------------------------------------------------
// Swap a game lump directory in place: the dgamelumpheader_t count followed by
// that many dgamelump_t entries.
//
// Game lumps are lumps within LUMP_GAME_LUMP, each with its own id, version
// and - importantly - a fileofs that is absolute within the BSP, not relative
// to the game lump. Returns the entry count, or -1 if the directory does not
// fit in nSize.
//-----------------------------------------------------------------------------
int SwapGameLumpDirectory( void *pData, int nSize );

//-----------------------------------------------------------------------------
// Swap the contents of the 'sprp' game lump in place, for versions 4 and 5.
//
// Layout is three counted arrays back to back: the model dictionary, the leaf
// list, then the prop instances. The instance struct grows with the version,
// which is why the version has to be passed rather than inferred.
//
// Returns false for a version this does not know, leaving the data untouched.
//-----------------------------------------------------------------------------
bool SwapStaticPropLump( void *pData, int nSize, int nVersion );

//-----------------------------------------------------------------------------
// "LUMP_FACES" etc, or "UNKNOWN". Diagnostics only.
//-----------------------------------------------------------------------------
const char *BspLumpName( int nLumpId );

//-----------------------------------------------------------------------------
// sizeof() one element of a lump, or 0 for lumps with no fixed element size
// (text, bytes, and the bespoke ones). Lets a caller derive an element count
// without repeating the type table.
//-----------------------------------------------------------------------------
int BspLumpElementSize( int nLumpId, int nVersion );

} // namespace world

#endif // HL2U_WORLD_BSP_SWAP_H
