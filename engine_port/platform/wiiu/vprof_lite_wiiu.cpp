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
//
// Long windows (2026-12-11): every figure is also summed from the last
// hl2u_vprof_reset; hl2u_vprof_dump <tag> prints the sums as one line per
// site ("HL2U: vsite: ..."), every site, so a steady stretch of a map can be
// read site by site (tools/bench/vprof_dump.py). The dump also prints the
// CPU time each known thread was charged (OSThread::coreTimeConsumedNs) over
// the same stretch: the main thread, the job workers and the sound mixer.
// hl2u_vprof 2 adds the detail-1 scopes (VPROF()), g_bHL2UVProfDetail.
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
bool g_bHL2UVProfDetail = false;
// HL2U (perf): public/vstdlib/jobthread.h; set every frame from hl2u_pp_onejob
// (src/engine/debug_overlay.cpp).
bool g_bHL2UPPOneJob = false;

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

    // Sums since hl2u_vprof_reset (the dump).
    unsigned s_nSumFrames = 0;
    OSTime s_tSumStart = 0;
    unsigned long long s_nSumEnters = 0;
    int s_nSumOverflow = 0;
    unsigned long long s_nSumPPWork[kMaxPP], s_nSumPPJoin[kMaxPP];
    unsigned s_nSumPPCalls[kMaxPP], s_nSumPPItems[kMaxPP];
    volatile unsigned long long s_nSumWorkerBusy[3];
    volatile unsigned s_nSumWorkerJobs[3];

    // Threads whose CPU time the dump reports: the main thread, plus every
    // thread that called HL2U_VProfAddWorkerBusy / HL2U_VProfAddThreadBusy.
    const int kMaxThreads = 8;
    struct Thread_t
    {
        OSThread *m_pThread;
        const char *m_pszName;
        uint64_t m_nCpuNsAtReset;
        volatile unsigned long long m_nBusy;    // ticks reported by the thread itself
        volatile unsigned m_nCount;
        unsigned m_nCore;
    };
    Thread_t s_Threads[kMaxThreads];
    volatile int s_nThreads = 0;
    uint64_t s_nMainCpuNsAtReset = 0;

    Thread_t *FindThread( OSThread *p, const char *pszName )
    {
        const int n = s_nThreads;
        for ( int i = 0; i < n; ++i )
        {
            if ( s_Threads[i].m_pThread == p )
                return &s_Threads[i];
        }
        // Registration races are harmless enough here (a diagnostic, and the
        // workers start long before a reset): take a slot.
        if ( n >= kMaxThreads )
            return NULL;
        Thread_t &t = s_Threads[n];
        t.m_pThread = p;
        t.m_pszName = pszName;
        t.m_nCpuNsAtReset = p->coreTimeConsumedNs;
        t.m_nBusy = 0;
        t.m_nCount = 0;
        t.m_nCore = OSGetCoreId();
        s_nThreads = n + 1;
        return &t;
    }

    void ResetSums()
    {
        for ( int i = 0; i < s_nSites; ++i )
        {
            s_Sites[i]->m_nSumInclTicks = 0;
            s_Sites[i]->m_nSumExclTicks = 0;
            s_Sites[i]->m_nSumCalls = 0;
        }
        for ( int i = 0; i < kMaxPP; ++i )
        {
            s_nSumPPWork[i] = s_nSumPPJoin[i] = 0;
            s_nSumPPCalls[i] = s_nSumPPItems[i] = 0;
        }
        for ( int i = 0; i < 3; ++i )
        {
            s_nSumWorkerBusy[i] = 0;
            s_nSumWorkerJobs[i] = 0;
        }
        for ( int i = 0; i < s_nThreads; ++i )
        {
            s_Threads[i].m_nCpuNsAtReset = s_Threads[i].m_pThread->coreTimeConsumedNs;
            s_Threads[i].m_nBusy = 0;
            s_Threads[i].m_nCount = 0;
        }
        if ( s_pMainThread )
            s_nMainCpuNsAtReset = s_pMainThread->coreTimeConsumedNs;
        s_nSumEnters = 0;
        s_nSumOverflow = 0;
        s_nSumFrames = 0;
        s_tSumStart = OSGetSystemTime();
    }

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

static inline HL2UVProfSite_t *VProfEnter( HL2UVProfSite_t *pSite, const char *pszName, const char *pszGroup, int nDetail )
{
    if ( OSGetCurrentThread() != s_pMainThread )
        return NULL;
    if ( s_nDepth >= kMaxDepth )
    {
        ++s_nOverflow;
        ++s_nSumOverflow;
        return NULL;
    }
    if ( !pSite->m_nIndex )
    {
        if ( s_nSites >= kMaxSites )
            return NULL;
        pSite->m_pszName = pszName;
        if ( !pszGroup )
            pszGroup = "Unaccounted";
        // A detail-1 scope in "Unaccounted" counts to its parent's group,
        // as CVProfNode does (tier0/vprof.h); taken from the first parent.
        if ( nDetail && s_nDepth > 0 && !strcmp( pszGroup, "Unaccounted" ) )
            pszGroup = s_Stack[s_nDepth - 1].m_pSite->m_pszGroup;
        pSite->m_pszGroup = pszGroup;
        pSite->m_nDetail = nDetail;
        s_Sites[s_nSites++] = pSite;
        pSite->m_nIndex = s_nSites;
    }
    Frame_t &f = s_Stack[s_nDepth++];
    f.m_pSite = pSite;
    f.m_nChild = 0;
    ++s_nEnters;
    ++s_nSumEnters;
    f.m_nStart = Ticks();
    return pSite;
}

HL2UVProfSite_t *HL2U_VProfEnter( HL2UVProfSite_t *pSite, const char *pszName, const char *pszGroup )
{
    return VProfEnter( pSite, pszName, pszGroup, 0 );
}

HL2UVProfSite_t *HL2U_VProfEnterDetail( HL2UVProfSite_t *pSite, const char *pszName, const char *pszGroup )
{
    return VProfEnter( pSite, pszName, pszGroup, 1 );
}

void HL2U_VProfExit()
{
    const unsigned long long nNow = Ticks();
    if ( s_nDepth <= 0 )
        return;
    Frame_t &f = s_Stack[--s_nDepth];
    const unsigned long long nIncl = nNow - f.m_nStart;
    HL2UVProfSite_t *p = f.m_pSite;
    const unsigned long long nExcl = nIncl > f.m_nChild ? nIncl - f.m_nChild : 0;
    p->m_nInclTicks += nIncl;
    p->m_nExclTicks += nExcl;
    ++p->m_nCalls;
    p->m_nSumInclTicks += nIncl;
    p->m_nSumExclTicks += nExcl;
    ++p->m_nSumCalls;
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
    s_nSumPPWork[i] += nWorkTicks;
    s_nSumPPJoin[i] += nJoinTicks;
    ++s_nSumPPCalls[i];
    s_nSumPPItems[i] += nItems;
}

void HL2U_VProfAddWorkerBusy( unsigned long long nTicks )
{
    const uint32_t nCore = OSGetCoreId();
    if ( nCore < 3 )
    {
        s_nWorkerBusy[nCore] += nTicks;
        ++s_nWorkerJobs[nCore];
        s_nSumWorkerBusy[nCore] += nTicks;
        ++s_nSumWorkerJobs[nCore];
    }
    if ( Thread_t *t = FindThread( OSGetCurrentThread(), "job worker" ) )
    {
        t->m_nBusy += nTicks;
        ++t->m_nCount;
    }
}

// Any other thread's own busy time (the sound mixer, snd_dma.cpp), for the dump.
void HL2U_VProfAddThreadBusy( const char *pszName, unsigned long long nTicks )
{
    if ( Thread_t *t = FindThread( OSGetCurrentThread(), pszName ) )
    {
        t->m_nBusy += nTicks;
        ++t->m_nCount;
    }
}

// Once per frame on the main thread (debug_overlay.cpp). bOn: hl2u_vprof is
// set and the client is in a map; bDetail: hl2u_vprof 2.
void HL2U_VProfFrame( bool bOn, bool bDetail )
{
    if ( bOn && !s_bArmed )
    {
        s_pMainThread = OSGetCurrentThread();
        // Scopes open now were entered while off (no exit will come) or,
        // after a quick off/on, while on (their exits still come and drain
        // the stack): s_nDepth is left alone either way.
        ResetWindow();
        ResetSums();
        s_bArmed = true;
        g_bHL2UVProf = true;
        g_bHL2UVProfDetail = bDetail;
        return;
    }
    if ( !bOn && s_bArmed )
    {
        // Scopes open now still exit through their pointer, so the stack
        // drains on its own.
        g_bHL2UVProf = false;
        g_bHL2UVProfDetail = false;
        s_bArmed = false;
        return;
    }
    if ( s_bArmed )
    {
        // Detail scopes switch at a frame boundary; open ones drain as above.
        g_bHL2UVProfDetail = bDetail;
        ++s_nFrames;
        ++s_nSumFrames;
    }
}

// hl2u_vprof_reset: the sums start again from here.
void HL2U_VProfResetSums()
{
    if ( !s_bArmed )
    {
        Msg( "HL2U: vprof: hl2u_vprof_reset: hl2u_vprof is off (or not in a map)\n" );
        return;
    }
    ResetSums();
    Msg( "HL2U: vprof: sums reset\n" );
}

// hl2u_vprof_dump <tag>: every site's sums since the last reset, one line
// each, largest exclusive first; then the jobs and the threads.
// tools/bench/vprof_dump.py reads these lines; keep the format in step.
void HL2U_VProfDumpSums( const char *pszTag, const char *pszMap )
{
    if ( !s_bArmed || !s_nSumFrames )
    {
        Msg( "HL2U: vprof: hl2u_vprof_dump: nothing summed (hl2u_vprof off, or no frame since the reset)\n" );
        return;
    }
    if ( !pszTag || !*pszTag )
        pszTag = "-";
    const unsigned nFrames = s_nSumFrames;
    const float flPer = 1.0f / (float)nFrames;
    const unsigned long long nWallTicks = (unsigned long long)( OSGetSystemTime() - s_tSumStart );
    const float flWall = TicksToMs( nWallTicks ) * flPer;

    static HL2UVProfSite_t *s_Sorted[kMaxSites];
    int nSorted = 0;
    unsigned long long nExclSum = 0;
    for ( int i = 0; i < s_nSites; ++i )
    {
        if ( !s_Sites[i]->m_nSumCalls )
            continue;
        s_Sorted[nSorted++] = s_Sites[i];
        nExclSum += s_Sites[i]->m_nSumExclTicks;
    }
    qsort( s_Sorted, nSorted, sizeof( s_Sorted[0] ), []( const void *a, const void *b ) -> int {
        const unsigned long long na = ( *(HL2UVProfSite_t *const *)a )->m_nSumExclTicks;
        const unsigned long long nb = ( *(HL2UVProfSite_t *const *)b )->m_nSumExclTicks;
        return na < nb ? 1 : ( na > nb ? -1 : 0 );
    } );
    const float flScoped = TicksToMs( nExclSum ) * flPer;
    Msg( "HL2U: vdump: %s map %s frames %u secs %.1f | frame %.3f scoped %.3f unscoped %.3f | detail %d | scopes %.0f overflow %d | sites %d\n",
         pszTag, pszMap, nFrames, TicksToMs( nWallTicks ) / 1000.0f, flWall, flScoped, flWall - flScoped,
         g_bHL2UVProfDetail ? 1 : 0, (double)s_nSumEnters * flPer, s_nSumOverflow, nSorted );
    // One line per site, all of them: excl/incl ms per frame, calls per
    // frame, detail level, group | name. Names and groups as the engine
    // spells them (spaces kept; '|' separates the group from the name).
    for ( int i = 0; i < nSorted; ++i )
    {
        HL2UVProfSite_t *p = s_Sorted[i];
        Msg( "HL2U: vsite: %s %.4f %.4f %.2f d%d %s|%s\n", pszTag,
             TicksToMs( p->m_nSumExclTicks ) * flPer, TicksToMs( p->m_nSumInclTicks ) * flPer,
             p->m_nSumCalls * flPer, p->m_nDetail, p->m_pszGroup ? p->m_pszGroup : "?",
             p->m_pszName ? p->m_pszName : "?" );
    }
    for ( int i = 0; i < s_nPP; ++i )
    {
        if ( !s_nSumPPCalls[i] )
            continue;
        Msg( "HL2U: vpp: %s work %.4f join %.4f calls %.2f items %.2f | %s\n", pszTag,
             TicksToMs( s_nSumPPWork[i] ) * flPer, TicksToMs( s_nSumPPJoin[i] ) * flPer,
             s_nSumPPCalls[i] * flPer, s_nSumPPItems[i] * flPer, s_PP[i].m_pszDesc ? s_PP[i].m_pszDesc : "?" );
    }
    Msg( "HL2U: vworkers: %s core0 %.4f (%.2f jobs) core1 %.4f (%.2f jobs) core2 %.4f (%.2f jobs)\n", pszTag,
         TicksToMs( s_nSumWorkerBusy[0] ) * flPer, s_nSumWorkerJobs[0] * flPer,
         TicksToMs( s_nSumWorkerBusy[1] ) * flPer, s_nSumWorkerJobs[1] * flPer,
         TicksToMs( s_nSumWorkerBusy[2] ) * flPer, s_nSumWorkerJobs[2] * flPer );
    // Thread CPU time charged by the OS over the stretch, as ms per main
    // frame and as a share of the wall time.
    const double flWallNs = (double)nWallTicks * 1.0e9 / (double)OSTimerClockSpeed;
    if ( s_pMainThread )
    {
        const double flCpu = (double)( s_pMainThread->coreTimeConsumedNs - s_nMainCpuNsAtReset );
        Msg( "HL2U: vthread: %s main core %u cpu %.4f ms/f (%.1f%% of wall)\n", pszTag,
             (unsigned)OSGetCoreId(), flCpu / 1.0e6 * flPer, flWallNs > 0 ? 100.0 * flCpu / flWallNs : 0.0 );
    }
    for ( int i = 0; i < s_nThreads; ++i )
    {
        Thread_t &t = s_Threads[i];
        const double flCpu = (double)( t.m_pThread->coreTimeConsumedNs - t.m_nCpuNsAtReset );
        const char *pszOSName = OSGetThreadName( t.m_pThread );
        Msg( "HL2U: vthread: %s %s core %u cpu %.4f ms/f (%.1f%% of wall) busy %.4f ms/f count %.2f/f | %s\n", pszTag,
             t.m_pszName, t.m_nCore, flCpu / 1.0e6 * flPer, flWallNs > 0 ? 100.0 * flCpu / flWallNs : 0.0,
             TicksToMs( t.m_nBusy ) * flPer, t.m_nCount * flPer, pszOSName ? pszOSName : "" );
    }
    Msg( "HL2U: vdump end: %s\n", pszTag );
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
