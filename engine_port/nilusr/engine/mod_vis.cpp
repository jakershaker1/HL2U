//========= Copyright Valve Corporation, All rights reserved. ============//
//
// Purpose: 
//
// $NoKeywords: $
//=============================================================================//
// TODO:  Should all of this Map_Vis* stuff be an interface?
//

#include "quakedef.h"
#include "gl_model_private.h"
#include "view_shared.h"
#include "cmodel_engine.h"
#include "tier0/vprof.h"
#include "utllinkedlist.h"
#include "ivrenderview.h"

// memdbgon must be the last include file in a .cpp file!!!
#include "tier0/memdbgon.h"

static ConVar	r_novis( "r_novis","0", FCVAR_CHEAT	, "Turn off the PVS." );
static ConVar	r_lockpvs( "r_lockpvs", "0", FCVAR_CHEAT, "Lock the PVS so you can fly around and inspect what is being drawn." );

// ----------------------------------------------------------------------
// Renderer interface to vis
// ----------------------------------------------------------------------
int  r_visframecount = 0;

//-----------------------------------------------------------------------------
// Purpose: For each cluster to be OR'd into vis, remember the origin, the last viewcluster
//  for that origin and the current one, so we can tell when vis is dirty and needs to be
//  recomputed
//-----------------------------------------------------------------------------
typedef struct
{
	Vector	origin;
	int		viewcluster;
	int		oldviewcluster;
} VISCLUSTER;

//-----------------------------------------------------------------------------
// Purpose: Stores info for updating vis data for the map
//-----------------------------------------------------------------------------
typedef struct
{
	// Number of relevant vis clusters
	int			nClusters;
	// Last number ( if != nClusters, recompute vis )
	int			oldnClusters;
	// List of clusters to merge together for final vis
	VISCLUSTER	rgVisClusters[ MAX_VIS_LEAVES ];
	// Composite vis data
	byte		rgCurrentVis[ MAX_MAP_LEAFS/8 ];
	bool		bSkyVisible;
	bool		bForceFullSky;
} VISINFO;

static VISINFO vis;

// I think this is enough.  We should have enough here to cover what we might have in a frame, including:
// 1) water reflection
// 2) camera/monitor (actually, this is merged with the regular world)
// 3) 3dskybox
// 4) regular world
const int VISCACHE_SIZE = 8;

class VisCacheEntry
{
public:
	VisCacheEntry() { nClusters = 0; }

	int nClusters;
	int originclusters[MAX_VIS_LEAVES];
	CUtlVector< unsigned short > leaflist;
	CUtlVector< unsigned short > nodelist;
#if defined( __WIIU__ )
	int nHL2UStamp;			// HL2U: the visframe value this entry last marked with
	unsigned nHL2UGen;		// HL2U: bumped at every VisCache_Build of this entry
#endif
};


static CUtlLinkedList< VisCacheEntry > viscache( 0, VISCACHE_SIZE );

#if defined( __WIIU__ )
//-----------------------------------------------------------------------------
// HL2U (perf): hl2u_vismark_restore. A frame sets up vis twice - the main
// view and the 3D skybox (sky camera) - so the cluster set alternates and
// Map_VisMark re-marks the whole cached leaf/node list on every call, even
// though both lists are in the cache (0.25-0.5 ms per call on the console,
// scattered stores into the leaf and node arrays; docs/HARDWARE_TEST.md
// 10.2 candidate 6).
//
// The only reader of the marks is "visframe == r_visframecount" (gl_rsurf.cpp),
// so a set of leaves/nodes is fully described by a stamp value that only they
// carry. Stamps here come from a counter that only grows. When the setup
// switches back from entry B to the entry A marked just before it, every leaf
// and node of A still carries A's stamp except those B's mark overwrote,
// which are exactly A n B. So: re-stamp only A n B with A's stamp and set
// r_visframecount back to it. The leaves/nodes equal to r_visframecount are
// then exactly A's - the same set a full re-mark gives, so the same picture.
// A n B is found once per pair (A's leaves/nodes that carry B's stamp) and
// kept until either entry is rebuilt. Main view and sky camera share only the
// tree's top nodes, so a switch costs a few stores instead of thousands.
// Anything else (a third setup in between, mark-all, a rebuild) takes Valve's
// full mark.
static ConVar hl2u_vismark_restore( "hl2u_vismark_restore", "1", 0,
	"1 = when vis switches back to the setup marked just before (main view <-> 3D skybox), "
	"re-stamp only the leaves/nodes the two share instead of re-marking the whole PVS; 0 = Valve's full re-mark; "
	"2 = 1 plus a check after every restore that exactly the entry's leaves/nodes carry the stamp (logs a mismatch)" );

static int s_nHL2UVisStamp = 0;			// last stamp handed out
static unsigned s_nHL2UVisGen = 0;		// last build generation handed out
static int s_iHL2UVisCur = -1;			// viscache index marked last (-1 = none/unknown)
static unsigned s_nHL2UVisGenCur = 0;
static int s_iHL2UVisPrev = -1;			// the one marked before it
static unsigned s_nHL2UVisGenPrev = 0;
static int s_iHL2UPairA = -1, s_iHL2UPairB = -1;	// the cached intersection
static unsigned s_nHL2UPairGenA = 0, s_nHL2UPairGenB = 0;
static CUtlVector< unsigned short > s_HL2UPairLeaves;
static CUtlVector< unsigned short > s_HL2UPairNodes;

static void HL2U_VisMarkForget()
{
	s_iHL2UVisCur = s_iHL2UVisPrev = -1;
	s_iHL2UPairA = s_iHL2UPairB = -1;
}

// After a full mark of entry i with the current r_visframecount.
static void HL2U_VisMarkNoteFull( int i )
{
	VisCacheEntry &cache = viscache[i];
	cache.nHL2UStamp = r_visframecount;
	if ( i != s_iHL2UVisCur )
	{
		s_iHL2UVisPrev = s_iHL2UVisCur;
		s_nHL2UVisGenPrev = s_nHL2UVisGenCur;
	}
	s_iHL2UVisCur = i;
	s_nHL2UVisGenCur = cache.nHL2UGen;
}

// Entry i is wanted (cache hit). True if it was restored without a full mark.
static bool HL2U_VisMarkRestore( int i, const worldbrushdata_t &worldbrush )
{
	if ( !hl2u_vismark_restore.GetBool() )
		return false;
	if ( i != s_iHL2UVisPrev || s_iHL2UVisCur < 0 || i == s_iHL2UVisCur )
		return false;
	VisCacheEntry &a = viscache[i];
	VisCacheEntry &b = viscache[s_iHL2UVisCur];
	if ( a.nHL2UGen != s_nHL2UVisGenPrev || b.nHL2UGen != s_nHL2UVisGenCur )
		return false;

	const bool bPair =
		( s_iHL2UPairA == i && s_nHL2UPairGenA == a.nHL2UGen && s_iHL2UPairB == s_iHL2UVisCur && s_nHL2UPairGenB == b.nHL2UGen ) ||
		( s_iHL2UPairB == i && s_nHL2UPairGenB == a.nHL2UGen && s_iHL2UPairA == s_iHL2UVisCur && s_nHL2UPairGenA == b.nHL2UGen );
	if ( !bPair )
	{
		// A n B: the leaves/nodes of A that B's mark overwrote.
		const int nStampB = b.nHL2UStamp;
		s_HL2UPairLeaves.RemoveAll();
		s_HL2UPairNodes.RemoveAll();
		for ( int k = 0; k < a.leaflist.Count(); k++ )
		{
			if ( worldbrush.leafs[a.leaflist[k]].visframe == nStampB )
				s_HL2UPairLeaves.AddToTail( a.leaflist[k] );
		}
		for ( int k = 0; k < a.nodelist.Count(); k++ )
		{
			if ( worldbrush.nodes[a.nodelist[k]].visframe == nStampB )
				s_HL2UPairNodes.AddToTail( a.nodelist[k] );
		}
		s_iHL2UPairA = i;
		s_nHL2UPairGenA = a.nHL2UGen;
		s_iHL2UPairB = s_iHL2UVisCur;
		s_nHL2UPairGenB = b.nHL2UGen;
	}

	const int nStampA = a.nHL2UStamp;
	for ( int k = 0; k < s_HL2UPairLeaves.Count(); k++ )
		worldbrush.leafs[s_HL2UPairLeaves[k]].visframe = nStampA;
	for ( int k = 0; k < s_HL2UPairNodes.Count(); k++ )
		worldbrush.nodes[s_HL2UPairNodes[k]].visframe = nStampA;
	r_visframecount = nStampA;

	if ( hl2u_vismark_restore.GetInt() >= 2 )
	{
		// Test mode: the marked set must be exactly A's lists.
		static int s_nChecks = 0, s_nBad = 0;
		int nBadIn = 0, nLeafMarked = 0, nNodeMarked = 0;
		for ( int k = 0; k < a.leaflist.Count(); k++ )
			nBadIn += ( worldbrush.leafs[a.leaflist[k]].visframe != nStampA );
		for ( int k = 0; k < a.nodelist.Count(); k++ )
			nBadIn += ( worldbrush.nodes[a.nodelist[k]].visframe != nStampA );
		for ( int k = 0; k < worldbrush.numleafs; k++ )
			nLeafMarked += ( worldbrush.leafs[k].visframe == nStampA );
		for ( int k = 0; k < worldbrush.numnodes; k++ )
			nNodeMarked += ( worldbrush.nodes[k].visframe == nStampA );
		const bool bBad = nBadIn || nLeafMarked != a.leaflist.Count() || nNodeMarked != a.nodelist.Count();
		s_nChecks++;
		if ( bBad )
			s_nBad++;
		if ( bBad || ( s_nChecks % 600 ) == 1 )
			Msg( "HL2U: vismark check %d: %s (bad %d) entry %d leaves %d/%d nodes %d/%d unmarked-in-list %d, shared %d/%d\n",
				s_nChecks, bBad ? "MISMATCH" : "ok", s_nBad, i, nLeafMarked, a.leaflist.Count(), nNodeMarked, a.nodelist.Count(),
				nBadIn, s_HL2UPairLeaves.Count(), s_HL2UPairNodes.Count() );
	}

	s_iHL2UVisPrev = s_iHL2UVisCur;
	s_nHL2UVisGenPrev = s_nHL2UVisGenCur;
	s_iHL2UVisCur = i;
	s_nHL2UVisGenCur = a.nHL2UGen;
	return true;
}
#endif


static void SortVisViewClusters()
{
	for (int i = 1; i < vis.nClusters; ++i)
	{
		int t = vis.rgVisClusters[i].viewcluster;
		int j = i;
		while (j > 0 && vis.rgVisClusters[j-1].viewcluster > t)
		{
			vis.rgVisClusters[j].viewcluster = vis.rgVisClusters[j-1].viewcluster;
			--j;
		}
		vis.rgVisClusters[j].viewcluster = t;
	}
}

static void VisMark_Cached( const VisCacheEntry &cache, const worldbrushdata_t &worldbrush )
{
	int count, visframe;

	visframe = r_visframecount;

	count = cache.leaflist.Count();
	const unsigned short * RESTRICT pSrc = cache.leaflist.Base();

#if _X360
	const int offsetLeaf = offsetof(mleaf_t, visframe);
	const int offsetNode = offsetof(mnode_t, visframe);
#endif

	while ( count >= 8 )
	{
#if _X360
		__dcbt( offsetLeaf, (void *)(worldbrush.leafs + pSrc[0]) );
		__dcbt( offsetLeaf, (void *)(worldbrush.leafs + pSrc[1]) );
		__dcbt( offsetLeaf, (void *)(worldbrush.leafs + pSrc[2]) );
		__dcbt( offsetLeaf, (void *)(worldbrush.leafs + pSrc[3]) );
		__dcbt( offsetLeaf, (void *)(worldbrush.leafs + pSrc[4]) );
		__dcbt( offsetLeaf, (void *)(worldbrush.leafs + pSrc[5]) );
		__dcbt( offsetLeaf, (void *)(worldbrush.leafs + pSrc[6]) );
		__dcbt( offsetLeaf, (void *)(worldbrush.leafs + pSrc[7]) );
#endif
		worldbrush.leafs[pSrc[0]].visframe = visframe;
		worldbrush.leafs[pSrc[1]].visframe = visframe;
		worldbrush.leafs[pSrc[2]].visframe = visframe;
		worldbrush.leafs[pSrc[3]].visframe = visframe;
		worldbrush.leafs[pSrc[4]].visframe = visframe;
		worldbrush.leafs[pSrc[5]].visframe = visframe;
		worldbrush.leafs[pSrc[6]].visframe = visframe;
		worldbrush.leafs[pSrc[7]].visframe = visframe;
		pSrc += 8;
		count -= 8;
	}
	while ( count )
	{
		worldbrush.leafs[pSrc[0]].visframe = visframe;
		count--;
		pSrc++;
	}

	count = cache.nodelist.Count();
	pSrc = cache.nodelist.Base();

	while ( count >= 8 )
	{
#if _X360
		__dcbt( offsetNode, (void *)(worldbrush.nodes + pSrc[0]) );
		__dcbt( offsetNode, (void *)(worldbrush.nodes + pSrc[1]) );
		__dcbt( offsetNode, (void *)(worldbrush.nodes + pSrc[2]) );
		__dcbt( offsetNode, (void *)(worldbrush.nodes + pSrc[3]) );
		__dcbt( offsetNode, (void *)(worldbrush.nodes + pSrc[4]) );
		__dcbt( offsetNode, (void *)(worldbrush.nodes + pSrc[5]) );
		__dcbt( offsetNode, (void *)(worldbrush.nodes + pSrc[6]) );
		__dcbt( offsetNode, (void *)(worldbrush.nodes + pSrc[7]) );
#endif
		worldbrush.nodes[pSrc[0]].visframe = visframe;
		worldbrush.nodes[pSrc[1]].visframe = visframe;
		worldbrush.nodes[pSrc[2]].visframe = visframe;
		worldbrush.nodes[pSrc[3]].visframe = visframe;
		worldbrush.nodes[pSrc[4]].visframe = visframe;
		worldbrush.nodes[pSrc[5]].visframe = visframe;
		worldbrush.nodes[pSrc[6]].visframe = visframe;
		worldbrush.nodes[pSrc[7]].visframe = visframe;
		pSrc += 8;
		count -= 8;
	}
	while ( count )
	{
		worldbrush.nodes[pSrc[0]].visframe = visframe;
		count--;
		pSrc++;
	}
}

static void VisCache_Build( VisCacheEntry &cache, const worldbrushdata_t &worldbrush )
{
	VPROF_INCREMENT_COUNTER( "VisCache misses", 1 );
	int			i;
	mleaf_t		*leaf;
	int			cluster;

#if defined( __WIIU__ )
	cache.nHL2UGen = ++s_nHL2UVisGen;	// HL2U: hl2u_vismark_restore
#endif

	cache.nClusters = vis.nClusters;
	for (i = 0; i < vis.nClusters; ++i)
	{
		cache.originclusters[i] = vis.rgVisClusters[i].viewcluster;
	}
	
	cache.leaflist.RemoveAll();
	cache.nodelist.RemoveAll();

	int visframe = r_visframecount;

	for ( i = 0, leaf = worldbrush.leafs ; i < worldbrush.numleafs ; i++, leaf++)
	{
		MEM_ALLOC_CREDIT();
		cluster = leaf->cluster;
		if ( cluster == -1 )
			continue;

		if (vis.rgCurrentVis[cluster>>3] & (1<<(cluster&7)))
		{
			leaf->visframe = visframe;
			cache.leaflist.AddToTail( i );
			mnode_t *node = leaf->parent;
			while (node && node->visframe != visframe)
			{
				cache.nodelist.AddToTail( node - worldbrush.nodes );
				node->visframe = visframe;
				node = node->parent;
			}
		}
	} 
}


bool Map_AreAnyLeavesVisible( const worldbrushdata_t &worldbrush, int *leafList, int nLeaves )
{
	for ( int i=0; i < nLeaves; i++ )
	{
		const mleaf_t *leaf = &worldbrush.leafs[leafList[i]];
		int cluster = leaf->cluster;
		if ( cluster == -1 )
			continue;
		
		if ( vis.rgCurrentVis[cluster>>3] & (1<<(cluster&7)) )
			return true;
	}
	return false;
}


//-----------------------------------------------------------------------------
// Purpose: Mark the leaves and nodes that are in the PVS for the current
//  cluster(s)
// Input  : *worldmodel - 
//-----------------------------------------------------------------------------
void Map_VisMark( bool forcenovis, model_t *worldmodel )
{
	VPROF( "Map_VisMark" );
	int			i, c;

	// development aid to let you run around and see exactly where
	// the pvs ends
	if ( r_lockpvs.GetInt() )
	{
		return;
	}

	SortVisViewClusters();

	bool outsideWorld = false;
	for ( i = 0; i < vis.nClusters; i++ )
	{
		if ( vis.rgVisClusters[ i ].viewcluster != vis.rgVisClusters[ i ].oldviewcluster )
		{
			break;
		}
	}

	// No changes
	if ( i >= vis.nClusters && !forcenovis && ( vis.nClusters == vis.oldnClusters ) )
	{
		return;
	}

	// Update vis frame marker
#if defined( __WIIU__ )
	// HL2U: from a counter that only grows - r_visframecount itself can go
	// back to an older stamp (HL2U_VisMarkRestore).
	r_visframecount = ++s_nHL2UVisStamp;
#else
	r_visframecount++;
#endif

	// Update cluster history
	vis.oldnClusters = vis.nClusters;
	for ( i = 0; i < vis.nClusters; i++ )
	{
		vis.rgVisClusters[ i ].oldviewcluster = vis.rgVisClusters[ i ].viewcluster;
		// Outside world?
		if ( vis.rgVisClusters[ i ].viewcluster == -1 )
		{
			outsideWorld = true;
			break;
		}
	}

#ifdef USE_CONVARS
	if ( r_novis.GetInt() || forcenovis || outsideWorld )
	{
		// mark everything
		for (i=0 ; i<worldmodel->brush.pShared->numleafs ; i++)
		{
			worldmodel->brush.pShared->leafs[i].visframe = r_visframecount;
		}
		for (i=0 ; i<worldmodel->brush.pShared->numnodes ; i++)
		{
			worldmodel->brush.pShared->nodes[i].visframe = r_visframecount;
		}
#if defined( __WIIU__ )
		HL2U_VisMarkForget();	// HL2U: every entry's marks are gone
#endif
		return;
	}
#endif

	// There should always be at least one origin and that's the default render origin in most cases
	assert( vis.nClusters >= 1 );

	CM_Vis( vis.rgCurrentVis, sizeof( vis.rgCurrentVis ), vis.rgVisClusters[ 0 ].viewcluster, DVIS_PVS );

	// Get cluster count
	c = ( CM_NumClusters() + 31 ) / 32 ;

	// Merge in any extra clusters
	for ( i = 1; i < vis.nClusters; i++ )
	{
		byte	mapVis[ MAX_MAP_CLUSTERS/8 ];
		
		CM_Vis( mapVis, sizeof( mapVis ), vis.rgVisClusters[ i ].viewcluster, DVIS_PVS );
				
		// Copy one dword at a time ( could use memcpy )
		for ( int j = 0 ; j < c ; j++ )
		{
			((int *)vis.rgCurrentVis)[ j ] |= ((int *)mapVis)[ j ];
		}
	}
	

	// search the cache for a pre-built list of leaves and nodes that matches
	// the desired vis setup, and use that to mark the map if found
	for (i = viscache.Head(); i != viscache.InvalidIndex(); i = viscache.Next(i))
	{
		VisCacheEntry &cache = viscache[i];
		if (cache.nClusters != vis.nClusters) continue;
		for (c = 0; c < cache.nClusters; ++c)
		{
			if (cache.originclusters[c] != vis.rgVisClusters[c].viewcluster) 
			{
				// NJS: This is a nasty goto, but avoids a nasty branch mispredict below 
				// (if a break and if are used instead)
				goto next_cache_check;
			}
		}

		viscache.LinkToHead( i );
#if defined( __WIIU__ )
		if ( HL2U_VisMarkRestore( i, *worldmodel->brush.pShared ) )	// HL2U
			return;
#endif
		VisMark_Cached( cache, *worldmodel->brush.pShared );
#if defined( __WIIU__ )
		HL2U_VisMarkNoteFull( i );	// HL2U
#endif

		return;

next_cache_check:;
	}

	// if we get here, we need to update the cache with a new entry
	if (viscache.Count() < VISCACHE_SIZE)
	{
		viscache.AddToHead();
	}
	else
	{
		viscache.LinkToHead( viscache.Tail() );
	}

	// this also will mark the visleafs in order to build the cache data
	VisCache_Build( viscache[viscache.Head()], *worldmodel->brush.pShared );
#if defined( __WIIU__ )
	HL2U_VisMarkNoteFull( viscache.Head() );	// HL2U
#endif
}

//-----------------------------------------------------------------------------
// Purpose: Purpose: Setup vis for the specified map
// Input  : *worldmodel - the map
//			visorigincount - how many origins to merge together ( usually 1, can be 0 if forcenovis is true )
//			origins[][3] - array of origins to merge together
//			forcenovis - if set to true, ignore all origins and just mark everything as visible ( SLOW rendering!!! )
//-----------------------------------------------------------------------------
void Map_VisSetup( model_t *worldmodel, int visorigincount, const Vector origins[], bool forcenovis /*=false*/, unsigned int &returnFlags )
{
	assert( visorigincount <= MAX_VIS_LEAVES );

	// Don't crash if the client .dll tries to do something weird/dumb
	vis.nClusters = min( visorigincount, MAX_VIS_LEAVES );
	vis.bForceFullSky = false;
	vis.bSkyVisible = false;
	returnFlags = 0;
	for ( int i = 0; i < vis.nClusters; i++ )
	{
		int leafIndex = CM_PointLeafnum( origins[ i ] );
		int flags = CM_LeafFlags( leafIndex );
		if ( flags & ( LEAF_FLAGS_SKY | LEAF_FLAGS_SKY2D ) )
		{
			vis.bSkyVisible = true;
		}
		if ( flags & LEAF_FLAGS_RADIAL )
		{
			vis.bForceFullSky = true;
			returnFlags |= IVRenderView::VIEW_SETUP_VIS_EX_RETURN_FLAGS_USES_RADIAL_VIS;
		}
		vis.rgVisClusters[ i ].viewcluster = CM_LeafCluster( leafIndex );
		VectorCopy( origins[ i ], vis.rgVisClusters[ i ].origin );
	}

	if ( !vis.bSkyVisible )
	{
		vis.bForceFullSky = false;
	}
	
	Map_VisMark( forcenovis, worldmodel );
}

//-----------------------------------------------------------------------------
// Purpose: Clear / reset vis data
//-----------------------------------------------------------------------------
void Map_VisClear( void )
{
	vis.nClusters = 1;
	vis.oldnClusters = 1;
	for ( int i = 0; i < MAX_VIS_LEAVES; i++ )
	{
		vis.rgVisClusters[ i ].oldviewcluster = -2;
		VectorClear( vis.rgVisClusters[ i ].origin );
		vis.rgVisClusters[ i ].viewcluster = -2;
	}
	viscache.RemoveAll();
#if defined( __WIIU__ )
	HL2U_VisMarkForget();	// HL2U
#endif
}

//-----------------------------------------------------------------------------
// Purpose: Returns the current vis bitfield
// Output : byte
//-----------------------------------------------------------------------------
byte *Map_VisCurrent( void )
{
	return vis.rgCurrentVis;
}

//-----------------------------------------------------------------------------
// Purpose: Returns the first viewcluster ( usually it's the only )
// Output : int
//-----------------------------------------------------------------------------
int Map_VisCurrentCluster( void )
{
	// BUGBUG: The client DLL can hit this assert during a level transition
	// because the temporary entities do visibility calculations during the 
	// wrong part of the frame loop (i.e. before a view has been set up!)
	Assert( vis.rgVisClusters[ 0 ].viewcluster >= 0 );
	if ( vis.rgVisClusters[ 0 ].viewcluster < 0 )
	{
		static int visclusterwarningcount = 0;

		if ( ++visclusterwarningcount <= 5 )
		{
			ConDMsg( "Map_VisCurrentCluster() < 0!\n" ); 
		}
	}
	return vis.rgVisClusters[ 0 ].viewcluster;
}

bool Map_VisSkyVisible()
{
	return vis.bSkyVisible;
}

bool Map_VisForceFullSky()
{
	return vis.bForceFullSky;
}
