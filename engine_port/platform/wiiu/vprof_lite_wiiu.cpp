//=============================================================================
// vprof_lite_wiiu.cpp - "VPROF lite": where the main thread's CPU time goes,
// by the engine's own VPROF budget scopes (tools/bench/README.md, "The VPROF
// log"; ConVar hl2u_vprof, default 0, in src/engine/debug_overlay.cpp).
//
// Full VPROF (VPROF_ENABLED: CVProfile in tier0/vprof.cpp, vprof_engine.cpp,
// the vgui budget panels) is not built for Wii U. What a retail PC build keeps
// of it at VPROF_LEVEL 0 are the budget scopes - VPROF_BUDGET,
// VPROF_BUDGET_FLAGS and detail-0 VPROF_, a few hundred sites across engine,
// client, server, studiorender and materialsystem, each naming its budget
// group ("World Rendering", "Client_Animation", "NPCs", ...). On Wii U,
// public/tier0/vprof.h ("// HL2U:") turns each into a function-local
// HL2UVProfSite_t and a scope object that calls HL2U_VProfEnter/Exit while
// g_bHL2UVProf is set. Off, a scope is one load and one branch.
//
// Main thread only: a scope entered on any other thread (job workers, the
// sound mixer, the MatQueue thread) is ignored, as VPROF's own
// InTargetThread() check does. The stack gives exclusive times: a scope's
// time minus the time in scopes nested inside it, which is what VPROF's
// budget panel adds up per group.
//
// Also kept here, because they need the same switch and window:
//  - ParallelProcess (public/vstdlib/jobthread.h, CParallelProcessor::Run):
//    the calling thread's own share of the items and its wait at the join
//    (jobs[i]->Abort() blocks on a job a worker is running);
//  - job workers (vstdlib/jobthread.cpp, CJobThread::Run): time spent running
//    jobs, per core (the two workers sit on cores 2 and 0).
//
// HL2U_VProfFrame (once per frame, main thread) arms or disarms it;
// HL2U_VProfReport (from the perf log's 2 s window, debug_overlay.cpp) prints
// "HL2U: vprof ..." lines and starts the next window.
//=============================================================================

#include "tier0/platform.h"
#include "tier0/dbg.h"
#include "tier0/vprof.h"

#include <coreinit/core.h>
#include <coreinit/thread.h>
#include <coreinit/time.h>
#include <string.h>
#include <stdio.h>
#include <stdlib.h>

bool g_bHL2UVProf = false;

namespace
{
    const int kMaxSites = 2048;
    const int kMaxDepth = 96;
    const int kMaxPP = 32;

    struct Frame_t
    {
        HL2UVProfSite_t *m_pSite;
        unsigned long long m_nStart;
        unsigned long long m_nChild;
    };

    struct PP_t
    {
        const char *m_pszDesc;
        unsigned long long m_nWork, m_nJoin;
        unsigned m_nCalls, m_nItems;
    };

    HL2UVProfSite_t *s_Sites[kMaxSites];
    int s_nSites = 0;
    Frame_t s_Stack[kMaxDepth];
    int s_nDepth = 0;
    int s_nOverflow = 0;            // scopes refused because the stack was full
    OSThread *s_pMainThread = NULL;
    unsigned long long s_nEnters = 0;

    PP_t s_PP[kMaxPP];
    int s_nPP = 0;
    // Worker busy ticks per core. Each worker adds to its own core's slot.
    volatile unsigned long long s_nWorkerBusy[3];
    volatile unsigned s_nWorkerJobs[3];

    unsigned s_nFrames = 0;
    OSTime s_tWindowStart = 0;
    bool s_bArmed = false;

    inline unsigned long long Ticks()
    {
        return (unsigned long long)OSGetSystemTime();
    }

    inline float TicksToMs( unsigned long long n )
    {
        return (float)( (double)n * 1000.0 / (double)OSTimerClockSpeed );
    }

    void ResetWindow()
    {
        for ( int i = 0; i < s_nSites; ++i )
        {
            s_Sites[i]->m_nInclTicks = 0;
            s_Sites[i]->m_nExclTicks = 0;
            s_Sites[i]->m_nCalls = 0;
        }
        for ( int i = 0; i < s_nPP; ++i )
        {
            s_PP[i].m_nWork = s_PP[i].m_nJoin = 0;
            s_PP[i].m_nCalls = s_PP[i].m_nItems = 0;
        }
        for ( int i = 0; i < 3; ++i )
        {
            s_nWorkerBusy[i] = 0;
            s_nWorkerJobs[i] = 0;
        }
        s_nEnters = 0;
        s_nOverflow = 0;
        s_nFrames = 0;
        s_tWindowStart = OSGetSystemTime();
    }

    // The engine's names as they are, cut to fit the line.
    void AppendName( char *pBuf, int nLen, int &nPos, const char *psz, int nMax )
    {
        if ( !psz )
            psz = "?";
        int n = (int)strlen( psz );
        if ( n > nMax )
            psz += n - nMax;    // keep the tail: "...::Function" says more than the head
        nPos += snprintf( pBuf + nPos, nPos < nLen ? nLen - nPos : 0, "%s", psz );
    }
}

unsigned long long HL2U_VProfTicks()
{
    return Ticks();
}

HL2UVProfSite_t *HL2U_VProfEnter( HL2UVProfSite_t *pSite, const char *pszName, const char *pszGroup )
{
    if ( OSGetCurrentThread() != s_pMainThread )
        return NULL;
    if ( s_nDepth >= kMaxDepth )
    {
        ++s_nOverflow;
        return NULL;
    }
    if ( !pSite->m_nIndex )
    {
        if ( s_nSites >= kMaxSites )
            return NULL;
        pSite->m_pszName = pszName;
        pSite->m_pszGroup = pszGroup ? pszGroup : "Unaccounted";
        s_Sites[s_nSites++] = pSite;
        pSite->m_nIndex = s_nSites;
    }
    Frame_t &f = s_Stack[s_nDepth++];
    f.m_pSite = pSite;
    f.m_nChild = 0;
    ++s_nEnters;
    f.m_nStart = Ticks();
    return pSite;
}

void HL2U_VProfExit()
{
    const unsigned long long nNow = Ticks();
    if ( s_nDepth <= 0 )
        return;
    Frame_t &f = s_Stack[--s_nDepth];
    const unsigned long long nIncl = nNow - f.m_nStart;
    HL2UVProfSite_t *p = f.m_pSite;
    p->m_nInclTicks += nIncl;
    p->m_nExclTicks += nIncl > f.m_nChild ? nIncl - f.m_nChild : 0;
    ++p->m_nCalls;
    if ( s_nDepth > 0 )
        s_Stack[s_nDepth - 1].m_nChild += nIncl;
}

void HL2U_VProfAddParallel( const char *pszDescription, unsigned long long nWorkTicks,
                            unsigned long long nJoinTicks, unsigned nItems )
{
    if ( OSGetCurrentThread() != s_pMainThread )
        return;
    int i = 0;
    for ( ; i < s_nPP; ++i )
    {
        if ( s_PP[i].m_pszDesc == pszDescription )
            break;
    }
    if ( i == s_nPP )
    {
        // Same description from another module's copy of the template: match
        // by text before taking a new slot.
        for ( i = 0; i < s_nPP; ++i )
        {
            if ( pszDescription && s_PP[i].m_pszDesc && !strcmp( s_PP[i].m_pszDesc, pszDescription ) )
                break;
        }
        if ( i == s_nPP )
        {
            if ( s_nPP >= kMaxPP )
                return;
            memset( &s_PP[i], 0, sizeof( s_PP[i] ) );
            s_PP[i].m_pszDesc = pszDescription;
            ++s_nPP;
        }
    }
    s_PP[i].m_nWork += nWorkTicks;
    s_PP[i].m_nJoin += nJoinTicks;
    ++s_PP[i].m_nCalls;
    s_PP[i].m_nItems += nItems;
}

void HL2U_VProfAddWorkerBusy( unsigned long long nTicks )
{
    const uint32_t nCore = OSGetCoreId();
    if ( nCore < 3 )
    {
        s_nWorkerBusy[nCore] += nTicks;
        ++s_nWorkerJobs[nCore];
    }
}

// Once per frame on the main thread (debug_overlay.cpp). bOn: hl2u_vprof is
// set and the client is in a map.
void HL2U_VProfFrame( bool bOn )
{
    if ( bOn && !s_bArmed )
    {
        s_pMainThread = OSGetCurrentThread();
        // Scopes open now were entered while off (no exit will come) or,
        // after a quick off/on, while on (their exits still come and drain
        // the stack): s_nDepth is left alone either way.
        ResetWindow();
        s_bArmed = true;
        g_bHL2UVProf = true;
        return;
    }
    if ( !bOn && s_bArmed )
    {
        // Scopes open now still exit through their pointer, so the stack
        // drains on its own.
        g_bHL2UVProf = false;
        s_bArmed = false;
        return;
    }
    if ( s_bArmed )
        ++s_nFrames;
}

// From the perf log at the end of its 2 s window. Prints the window and
// starts the next one.
void HL2U_VProfReport( const char *pszMap )
{
    if ( !s_bArmed || !s_nFrames )
        return;

    const unsigned nFrames = s_nFrames;
    const float flWall = TicksToMs( (unsigned long long)( OSGetSystemTime() - s_tWindowStart ) ) / nFrames;
    const float flPer = 1.0f / (float)nFrames;

    // Budget groups by exclusive time. Group strings are literals from many
    // modules, so equal names have different addresses: compare text.
    struct Group_t { const char *m_psz; unsigned long long m_n; };
    static Group_t s_Groups[96];
    int nGroups = 0;
    unsigned long long nExclSum = 0;
    for ( int i = 0; i < s_nSites; ++i )
    {
        HL2UVProfSite_t *p = s_Sites[i];
        if ( !p->m_nExclTicks )
            continue;
        nExclSum += p->m_nExclTicks;
        int g = 0;
        for ( ; g < nGroups; ++g )
        {
            if ( s_Groups[g].m_psz == p->m_pszGroup || !strcmp( s_Groups[g].m_psz, p->m_pszGroup ) )
                break;
        }
        if ( g == nGroups )
        {
            if ( nGroups >= (int)( sizeof( s_Groups ) / sizeof( s_Groups[0] ) ) )
                continue;
            s_Groups[g].m_psz = p->m_pszGroup;
            s_Groups[g].m_n = 0;
            ++nGroups;
        }
        s_Groups[g].m_n += p->m_nExclTicks;
    }
    qsort( s_Groups, nGroups, sizeof( Group_t ), []( const void *a, const void *b ) -> int {
        const unsigned long long na = ( (const Group_t *)a )->m_n, nb = ( (const Group_t *)b )->m_n;
        return na < nb ? 1 : ( na > nb ? -1 : 0 );
    } );

    const float flScoped = TicksToMs( nExclSum ) * flPer;
    char sz[1200];
    int n = snprintf( sz, sizeof( sz ), "HL2U: vprof: %s n %u | frame %.2f scoped %.2f unscoped %.2f | groups excl:",
                      pszMap, nFrames, flWall, flScoped, flWall - flScoped );
    // Every group of 0.01 ms or more: the first 18 on this line, the rest on
    // a "groups2" line (so the small ones are not lost - they add up).
    int g = 0;
    for ( ; g < nGroups && g < 18; ++g )
    {
        const float flMs = TicksToMs( s_Groups[g].m_n ) * flPer;
        if ( flMs < 0.01f )
            break;
        n += snprintf( sz + n, n < (int)sizeof( sz ) ? sizeof( sz ) - n : 0, " %s %.2f", s_Groups[g].m_psz, flMs );
    }
    Msg( "%s\n", sz );
    if ( g < nGroups && TicksToMs( s_Groups[g].m_n ) * flPer >= 0.01f )
    {
        n = snprintf( sz, sizeof( sz ), "HL2U: vprof groups2: %s |", pszMap );
        for ( ; g < nGroups; ++g )
        {
            const float flMs = TicksToMs( s_Groups[g].m_n ) * flPer;
            if ( flMs < 0.01f || n > (int)sizeof( sz ) - 64 )
                break;
            n += snprintf( sz + n, sizeof( sz ) - n, " %s %.2f", s_Groups[g].m_psz, flMs );
        }
        Msg( "%s\n", sz );
    }

    // Nodes: inclusive and exclusive per site, the 24 largest inclusive, in
    // two lines. Sites with the same name (one per module copy of an inline
    // function) are printed separately; rare.
    static HL2UVProfSite_t *s_Sorted[kMaxSites];
    int nSorted = 0;
    for ( int i = 0; i < s_nSites; ++i )
    {
        if ( s_Sites[i]->m_nCalls )
            s_Sorted[nSorted++] = s_Sites[i];
    }
    qsort( s_Sorted, nSorted, sizeof( s_Sorted[0] ), []( const void *a, const void *b ) -> int {
        const unsigned long long na = ( *(HL2UVProfSite_t *const *)a )->m_nInclTicks;
        const unsigned long long nb = ( *(HL2UVProfSite_t *const *)b )->m_nInclTicks;
        return na < nb ? 1 : ( na > nb ? -1 : 0 );
    } );
    for ( int nLine = 0; nLine < 2; ++nLine )
    {
        n = snprintf( sz, sizeof( sz ), "HL2U: vprof nodes%d: %s (incl/excl ms, calls per frame):", nLine + 1, pszMap );
        for ( int i = nLine * 12; i < nSorted && i < nLine * 12 + 12; ++i )
        {
            HL2UVProfSite_t *p = s_Sorted[i];
            n += snprintf( sz + n, n < (int)sizeof( sz ) ? sizeof( sz ) - n : 0, " " );
            AppendName( sz, sizeof( sz ), n, p->m_pszName, 44 );
            n += snprintf( sz + n, n < (int)sizeof( sz ) ? sizeof( sz ) - n : 0, " %.2f/%.2f x%.1f",
                           TicksToMs( p->m_nInclTicks ) * flPer, TicksToMs( p->m_nExclTicks ) * flPer,
                           p->m_nCalls * flPer );
        }
        Msg( "%s\n", sz );
    }

    // Job threads: the main thread's ParallelProcess calls (own share + join
    // wait), and the workers' busy time per core.
    unsigned long long nWork = 0, nJoin = 0;
    for ( int i = 0; i < s_nPP; ++i )
    {
        nWork += s_PP[i].m_nWork;
        nJoin += s_PP[i].m_nJoin;
    }
    n = snprintf( sz, sizeof( sz ),
                  "HL2U: vprof jobs: %s | pp main work %.2f join wait %.2f | worker busy core0 %.2f (%.1f jobs) core2 %.2f (%.1f jobs) core1 %.2f | scopes %.0f overflow %d |",
                  pszMap, TicksToMs( nWork ) * flPer, TicksToMs( nJoin ) * flPer,
                  TicksToMs( s_nWorkerBusy[0] ) * flPer, s_nWorkerJobs[0] * flPer,
                  TicksToMs( s_nWorkerBusy[2] ) * flPer, s_nWorkerJobs[2] * flPer,
                  TicksToMs( s_nWorkerBusy[1] ) * flPer, (double)s_nEnters * flPer, s_nOverflow );
    for ( int i = 0; i < s_nPP; ++i )
    {
        if ( !s_PP[i].m_nCalls )
            continue;
        n += snprintf( sz + n, n < (int)sizeof( sz ) ? sizeof( sz ) - n : 0, " " );
        AppendName( sz, sizeof( sz ), n, s_PP[i].m_pszDesc, 40 );
        n += snprintf( sz + n, n < (int)sizeof( sz ) ? sizeof( sz ) - n : 0, " %.2f+%.2f x%.1f items %.1f",
                       TicksToMs( s_PP[i].m_nWork ) * flPer, TicksToMs( s_PP[i].m_nJoin ) * flPer,
                       s_PP[i].m_nCalls * flPer, s_PP[i].m_nItems * flPer );
    }
    Msg( "%s\n", sz );

    ResetWindow();
}
