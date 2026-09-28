//=============================================================================
// ani_swap.h - the port's byteswap schedule for one .ani animation block.
//
// Compiled into nilusr_datacache, not into hl2u: CMDLCache calls it from its
// anim-block load (mdlcache.cpp, ProcessDataIntoCache's MDLCACHE_ANIMBLOCK
// case, marked // HL2U:), so it lives inside the datacache module and is
// local to it like everything else there.
//
// Why the port owns this one swap when the .mdl / .vvd / .vtx go through
// Valve's StudioByteSwap unchanged: StudioByteSwap::ByteswapANI cannot work on
// a big-endian host reading little-endian files. It is the only swapper that
// takes an external header, and here that header (the .mdl the cache already
// swapped) is native while the .ani payload is foreign - and StudioByteSwap
// has one flag for both. Either setting hangs. docs/WORLD.md 9.10.11 has the
// device traces.
//
// What this does instead is the body of Valve's ByteswapAnimData with its two
// operands treated separately: every animdesc/section field read from the
// native header, every byte of the block treated as little-endian and
// rewritten in native order in place.
//
// Swapping in place is safe here in a way it was not in the old flat cache
// (src/world/studio_glue.cpp, retired in docs/ENGINE_BRINGUP.md 9.8): the
// cache hands this function a block exactly once, freshly read, before it
// caches it. If the block is ever evicted, the next load reads raw bytes again
// and they are swapped again - so there is no "already swapped" state to
// track.
//=============================================================================

#ifndef HL2U_WORLD_ANI_SWAP_H
#define HL2U_WORLD_ANI_SWAP_H

struct studiohdr_t;

namespace world
{

//-----------------------------------------------------------------------------
// Swap, in place, every animation - or animation section - that pHdr stores in
// its anim block iBlock.
//
// pHdr is the model that OWNS the block (the animdesc's own studiohdr_t, the
// one whose GetAnimBlock was asked), already in native order. pBlock /
// nBlockSize are the block's bytes exactly as CMDLCache::UnserializeAnimBlock
// read them: [datastart, dataend) of the .ani file, so every animindex is an
// offset from pBlock.
//
// Never loops on malformed data. An animation that cannot be walked is left
// as it is and counted; the count is returned, and a non-zero one is reported
// with a Warning naming the model and block.
//-----------------------------------------------------------------------------
int SwapAnimBlock( const studiohdr_t *pHdr, int iBlock,
                   unsigned char *pBlock, int nBlockSize );

} // namespace world

#endif // HL2U_WORLD_ANI_SWAP_H
