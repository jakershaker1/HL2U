//=============================================================================
// engine_launcher.cpp - Valve's engine start-up, reached the way the launcher
// reaches it (docs/ENGINE_BRINGUP.md section 9.14).
//
// The default path. With the word "legacy" in hl2u_map.txt main() runs the
// port's own renderer instead and nothing in this file executes.
//
// The launcher's sequence (LauncherMain -> CSteamApplication ->
// CSourceAppSystemGroup), and where each step happens here:
//
//   CSteamApplication: cvar + filesystem      the port's base group
//                                               (appsystem_group.cpp),
//                                               started by main()
//   CSourceAppSystemGroup::Create/Connect/    CHL2UEngineGroup below, a child
//     PreInit (SetStartupInfo)/Init/Main        of the base group, Run() by
//     (g_pEngineAPI->Run())                     HL2U_RunEngine
//   CEngineAPI::Run -> RunListenServer ->     Valve's code, unchanged
//     CModAppSystemGroup -> eng->Load ->
//     Sys_InitGame -> Host_Init
//
// CEngineAPI has to be a *system in a group* and not an object the port
// calls: CModAppSystemGroup's factory (g_AppSystemFactory, which the client
// and server DLLs are initialised with) finds engine interfaces such as
// VEngineClient013 only through FindSystem's walk up the parent chain calling
// each system's QueryInterface, and CEngineAPI::QueryInterface is the system
// that answers for all of them (sys_dll2.cpp: "Loading the engine DLL mounts
// *all* engine interfaces"). The chain is
//   CModAppSystemGroup -> CHL2UEngineGroup -> base group.
//=============================================================================

#include "engine/appsystem_group.h"
#include "platform_wiiu.h"

#include "appframework/IAppSystemGroup.h"
#include "datacache/idatacache.h"
#include "datacache/imdlcache.h"
#include "inputsystem/iinputsystem.h"
#include "istudiorender.h"
#include "vphysics_interface.h"
#include "vgui/ISurface.h"
#include "vgui/IVGui.h"
#include "engine_launcher_api.h"
#include "filesystem.h"
#include "filesystem_init.h"
#include "icvar.h"
#include "materialsystem/imaterialsystem.h"
#include "tier0/dbg.h"
#include "tier0/icommandline.h"
#include "tier1/convar.h"
#include "tier1/interface.h"
#include "tier1/strtools.h"
#include "tier2/tier2.h"
#include "tier3/tier3.h"

#include <coreinit/debug.h>
#include <coreinit/fiber.h>
#include <coreinit/thread.h>
#include <coreinit/time.h>
#include <sys/iosupport.h>
#include <whb/log.h>
#include <whb/sdcard.h>

#include <malloc.h>
#include <stdio.h>
#include <string.h>

// The engine's own state, read for the log after Host_Init (engine/host.cpp,
// engine/zone.cpp). Declared here rather than by including host.h, which
// drags in the engine's private include set.
extern bool host_initialized;
struct engineparms_t
{
    char *basedir;
    char *mod;
    char *game;
    unsigned int memsize;
};
extern engineparms_t host_parms;
int Hunk_Size();
int Hunk_MallocSize();
// HL2U: the engine's audio, save and config entry points, for the ProcUI
// hooks below (engine/audio/snd_win.cpp, engine/host_saverestore.cpp,
// engine/host.cpp).
void S_BlockSound( void );
void S_UnblockSound( void );
void FinishAsyncSave();
void Host_WriteConfiguration( const char *filename, bool bAllVars );
// HL2U: engine/console.cpp - set while the console replays text printed off
// the main thread (host_thread_mode, docs/RENDERER.md 17).
extern bool g_bHL2UConReplaying;

namespace
{

bool g_bParkAfterHostInit = false;

//-----------------------------------------------------------------------------
// The engine's console output, to the system log.
//
// Sys_InitGame replaces the spew function with Sys_SpewFunc (sys_dll.cpp),
// whose outputs are Con_ColorPrintf -> ICvar::ConsoleColorPrintf -> the
// installed IConsoleDisplayFunc list, plus printf() under -textmode. Nothing
// is installed until the vgui console exists, so without this everything the
// engine says from Sys_InitGame on goes nowhere. A display func is Valve's
// own mechanism for exactly this (the dedicated server's text console is
// one).
//-----------------------------------------------------------------------------
class CHL2UConsoleDisplay : public IConsoleDisplayFunc
{
public:
    virtual void ColorPrint( const Color &, const char *pMessage ) OVERRIDE { Out( pMessage ); }
    virtual void Print( const char *pMessage ) OVERRIDE { Out( pMessage ); }
    virtual void DPrint( const char *pMessage ) OVERRIDE { Out( pMessage ); }

private:
    // WHBLogPrintf formats again downstream (main.cpp's HL2USpewOutput has
    // the history), so a '%' in engine text is doubled first.
    static void Out( const char *pMessage )
    {
        if ( !pMessage || !pMessage[0] )
            return;
        // HL2U: a line printed off the main thread went to the log when it
        // was printed; this is the console replaying it (engine console.cpp,
        // host_thread_mode, docs/RENDERER.md 17).
        if ( g_bHL2UConReplaying )
            return;
        char szEscaped[2048];
        size_t o = 0;
        for ( const char *p = pMessage; *p && o + 2 < sizeof( szEscaped ); ++p )
        {
            szEscaped[o++] = *p;
            if ( *p == '%' )
                szEscaped[o++] = '%';
        }
        szEscaped[o] = 0;
        WHBLogPrintf( "%s", szEscaped );
    }
};
CHL2UConsoleDisplay g_ConsoleDisplay;

//-----------------------------------------------------------------------------
// stdout/stderr, to the system log. The engine prints with printf in a few
// places that matter here (Plat_DebugString on POSIX, Sys_Error's re-entry
// path); newlib's default devoptab for them discards the text.
//-----------------------------------------------------------------------------
ssize_t StdioWrite( struct _reent *, void *, const char *ptr, size_t len )
{
    char szBuf[512];
    size_t nDone = 0;
    while ( nDone < len )
    {
        size_t n = len - nDone;
        if ( n > sizeof( szBuf ) - 1 )
            n = sizeof( szBuf ) - 1;
        memcpy( szBuf, ptr + nDone, n );
        szBuf[n] = 0;
        HL2U_LogWrite( szBuf );
        nDone += n;
    }
    return (ssize_t)len;
}

devoptab_t g_StdioDevoptab;

void RouteStdioToLog()
{
    memset( &g_StdioDevoptab, 0, sizeof( g_StdioDevoptab ) );
    g_StdioDevoptab.name = "hl2u_stdio";
    g_StdioDevoptab.write_r = StdioWrite;
    devoptab_list[STD_OUT] = &g_StdioDevoptab;
    devoptab_list[STD_ERR] = &g_StdioDevoptab;
    setvbuf( stdout, NULL, _IOLBF, 0 );
    setvbuf( stderr, NULL, _IONBF, 0 );
}

//=============================================================================
// CHL2UEngineGroup: CSourceAppSystemGroup (launcher/launcher.cpp), as far as
// it has meaning on this console. Parented to the port's base group (cvar,
// filesystem: CSteamApplication's two systems, posixapp.cpp).
//=============================================================================
class CHL2UEngineGroup : public CAppSystemGroup
{
    typedef CAppSystemGroup BaseClass;

public:
    explicit CHL2UEngineGroup( CAppSystemGroup *pParent )
        : BaseClass( pParent ), m_pEngineAPI( NULL ) {}

    virtual bool Create() OVERRIDE;
    virtual bool PreInit() OVERRIDE;
    virtual int  Main() OVERRIDE;
    virtual void PostShutdown() OVERRIDE {}
    virtual void Destroy() OVERRIDE { m_pEngineAPI = NULL; }

private:
    IEngineAPI *m_pEngineAPI;
    char m_szBaseDir[MAX_PATH];
    char m_szModDir[MAX_PATH];
};

//-----------------------------------------------------------------------------
// CSourceAppSystemGroup::Create's list (launcher.cpp:668), in its order:
//
//   engine          CVAR_QUERY_INTERFACE_VERSION     "must be first"
//   inputsystem     InputSystemVersion001            platform/wiiu/inputsystem_wiiu.cpp
//   materialsystem  VMaterialSystem081
//   datacache       VDataCache003, MDLCache004, VStudioDataCache005
//   studiorender    VStudioRender025
//   vphysics        VPhysics031
//   video_services  - left out: no target compiles it, nothing plays Bink
//   vguimatsurface  VGUI_Surface030                  before vgui2 (Valve's comment)
//   vgui2           VGUI_ivgui008
//   engine          VENGINE_LAUNCHER_API_VERSION004  CEngineAPI, last
//
// sourcevr, QUEUEDLOADER_INTERFACE_VERSION, p4lib and hammer have no meaning
// here. Every module is this image (Sys_LoadModule is static).
//
// These are the port's main group's systems (appsystem_group.cpp) plus the
// two engine entries. That group is not started in the engine path, so
// nothing is Connected twice. One list, not the main group plus a child group
// holding CEngineAPI, because CEngineAPI::Connect has to come before the
// material system's Init: its Shader_Connect calls
// materials->SetAdapter( 0, MATERIAL_INIT_ALLOCATE_FULLSCREEN_TEXTURE ), and
// CMaterialSystem::Init passes those flags to TextureManager()->Init - which
// is what allocates _rt_FullScreen. Connect-all-then-Init-all is the group
// protocol's order, so only one group gives it.
//-----------------------------------------------------------------------------
bool CHL2UEngineGroup::Create()
{
    AppModule_t self = LoadModule( Sys_GetFactoryThis() );
    if ( self == APP_MODULE_INVALID )
        return false;

    static const char *const kSystems[] =
    {
        CVAR_QUERY_INTERFACE_VERSION,
        INPUTSYSTEM_INTERFACE_VERSION,
        MATERIAL_SYSTEM_INTERFACE_VERSION,
        DATACACHE_INTERFACE_VERSION,
        MDLCACHE_INTERFACE_VERSION,
        STUDIO_DATA_CACHE_INTERFACE_VERSION,
        STUDIO_RENDER_INTERFACE_VERSION,
        VPHYSICS_INTERFACE_VERSION,
        VGUI_SURFACE_INTERFACE_VERSION,
        VGUI_IVGUI_INTERFACE_VERSION,
        VENGINE_LAUNCHER_API_VERSION,
    };

    char szList[768] = { 0 };
    for ( int i = 0; i < (int)ARRAYSIZE( kSystems ); ++i )
    {
        if ( !AddSystem( self, kSystems[i] ) )
            return false;
        V_strncat( szList, i ? ", " : "", sizeof( szList ) );
        V_strncat( szList, kSystems[i], sizeof( szList ) );
    }
    Msg( "HL2U: engine: app system group [engine]: %d system(s) added: %s\n",
         (int)ARRAYSIZE( kSystems ), szList );

    IMaterialSystem *pMaterials = (IMaterialSystem *)FindSystem( MATERIAL_SYSTEM_INTERFACE_VERSION );
    m_pEngineAPI = (IEngineAPI *)FindSystem( VENGINE_LAUNCHER_API_VERSION );
    if ( !pMaterials || !m_pEngineAPI )
        return false;

    // launcher.cpp: "Load up the appropriate shader DLL. This has to be done
    // before connection." Static here: picks the registered IShaderAPI.
    pMaterials->SetShaderAPI( "shaderapiwiiu" );
    return true;
}

//-----------------------------------------------------------------------------
// CSourceAppSystemGroup::PreInit: after every Connect, before any Init.
//
// Its ConnectTier1/2/3Libraries and ConVar_Register already ran, inside the
// systems' own CTier{1,2,3}AppSystem::Connect, with this group's factory. Its
// content mount (FileSystem_SetupSteamEnvironment, FileSystem_MountContent,
// the PLATFORM path) is the base group's PreInit. What is left is the
// StartupInfo_t and SetStartupInfo:
//
//   m_pBaseDirectory  Valve: the executable's directory. Here the same base
//                     directory FileSystem_LoadSearchPaths computes.
//   m_pInitialMod     Valve: -game, default "hl2", relative to the base. Here
//                     the directory gameinfo.txt is in, absolute: the card
//                     keeps hl2's files in wiiu/hl2u, not in <base>/hl2.
//                     COM_InitFilesystem hands it to FileSystem_LoadSearchPaths,
//                     which reads gameinfo.txt from it.
//   m_pInitialGame    Valve: -defaultgamedir, default "hl2".
//   m_pParentAppSystemGroup  this group: CModAppSystemGroup's parent.
//-----------------------------------------------------------------------------
bool CHL2UEngineGroup::PreInit()
{
    Msg( "HL2U: engine: group connected: g_pMatSystemSurface=%p g_pDataCache=%p "
         "g_pMDLCache=%p g_pStudioRender=%p g_pInputSystem=%p\n",
         (void *)g_pMatSystemSurface, (void *)g_pDataCache, (void *)g_pMDLCache,
         (void *)g_pStudioRender, (void *)g_pInputSystem );

    // The port's one platform decision ahead of the engine: the GX2 backend
    // is not ready to be driven from a material-system thread (main.cpp,
    // BringUpMaterialSystem). Before Init this only clears
    // m_bAllowQueuedRendering; Host_Init asks again through
    // Host_AllowQueuedMaterialSystem.
    materials->AllowThreading( false, -1 );

    if ( !HL2U_ResolveGameLayout( m_szBaseDir, sizeof( m_szBaseDir ),
                                  m_szModDir, sizeof( m_szModDir ) ) )
    {
        const char *pszMount = WHBGetSdCardMountPath();
        V_snprintf( m_szBaseDir, sizeof( m_szBaseDir ), "%s/" HL2U_SD_DIR,
                    pszMount ? pszMount : "/vol/external01" );
        V_strncpy( m_szModDir, m_szBaseDir, sizeof( m_szModDir ) );
    }

    StartupInfo_t info;
    info.m_pInstance = NULL;
    info.m_pBaseDirectory = m_szBaseDir;
#if defined( HL2U_GAME_EP1 ) || defined( HL2U_GAME_EP2 )
    // "-game" is the bare mod name here (HL2U_ResolveGameLayout), not a path.
    info.m_pInitialMod = m_szModDir;
#else
    info.m_pInitialMod = CommandLine()->ParmValue( "-game", m_szModDir );
#endif
#if defined( HL2U_GAME_PORTAL )
    // On the command line as well: GamepadUI reads "-defaultgamedir" from it
    // to decide whether the game has commentary and bonus maps.
    if ( !CommandLine()->FindParm( "-defaultgamedir" ) )
        CommandLine()->AppendParm( "-defaultgamedir", "portal" );
#endif
    info.m_pInitialGame = CommandLine()->ParmValue( "-defaultgamedir", "hl2" );
    info.m_pParentAppSystemGroup = this;
    info.m_bTextMode = false;

    Msg( "HL2U: engine: SetStartupInfo base='%s' mod='%s' game='%s'\n",
         info.m_pBaseDirectory, info.m_pInitialMod, info.m_pInitialGame );
    m_pEngineAPI->SetStartupInfo( info );
    Msg( "HL2U: engine: SetStartupInfo returned\n" );
    return true;
}

// CSourceAppSystemGroup::Main.
int CHL2UEngineGroup::Main()
{
    Msg( "HL2U: engine: group initialised (CEngineAPI::Init returned); calling Run\n" );
    wiiu::reportMemory( "before CEngineAPI::Run" );
    const int nRet = m_pEngineAPI->Run();
    Msg( "HL2U: engine: CEngineAPI::Run returned %d\n", nRet );
    return nRet;
}

CHL2UEngineGroup *EngineGroup()
{
    // Construct-on-first-use, for the same reason as the port's two groups
    // (appsystem_group.cpp): CAppSystemGroup's constructor allocates.
    static CHL2UEngineGroup s_Group( HL2U_BaseAppSystemGroup() );
    return &s_Group;
}

//-----------------------------------------------------------------------------
// The engine runs on its own stack.
//
// The RPX's main thread has 64 KiB (FileInfo stackSize 0x10000, elf2rpl's
// default; read from hl2u.rpx's SHT_RPL_FILEINFO section). Source's engine
// and game DLLs were written for Windows' 1 MiB and Linux's 8 MiB main
// stacks, and nothing in them is sized for 64 KiB: Host_Init alone was
// 17 KiB deep at InitMaterialSystem, and a map load goes far deeper (the
// net channel, the game DLL's spawn code, vphysics' convex builders). No
// overflow was caught in the act - this was added while chasing a fault that
// turned out to be Cemu's (docs/ENGINE_BRINGUP.md section 9.15) - but there
// is no guard page below a coreinit stack, so an overflow would be silent
// corruption of whatever the heap put there.
//
// OSSwitchFiberEx runs a function on a caller-supplied stack on the SAME
// thread and returns when it does. The same thread matters: GX2 was set up
// on this one (WHBGfxInit, wiiu::init), and ProcUI, tier0's thread id and
// the TLS slots all key on it. 8 MiB, Linux's default.
//-----------------------------------------------------------------------------
const size_t kEngineStackSize = 8u * 1024u * 1024u;
int g_nEngineRunResult = 0;

void EngineFiberEntry( uint32_t, uint32_t, uint32_t, uint32_t )
{
    g_nEngineRunResult = EngineGroup()->Run();
}

} // namespace

//-----------------------------------------------------------------------------
// TRACEINIT's return hook (engine/traceinit.cpp, __WIIU__). Called after every
// TRACEINIT'd init function returns; acts only on Host_Init.
//-----------------------------------------------------------------------------
extern "C" void HL2U_OnTraceInitReturn( const char *pszInit )
{
    if ( V_strncmp( pszInit, "Host_Init(", 10 ) != 0 )
        return;

    HL2U_LogPrintf( "HL2U: engine: Host_Init returned, host_initialized=%s\n",
                    host_initialized ? "true" : "false" );
    // Integers only: OSReport's formatter under Cemu is not trusted with %f.
    HL2U_LogPrintf( "HL2U: engine: host_parms.memsize=%u KiB, hunk used %d KiB of %d KiB committed\n",
                    host_parms.memsize / 1024, Hunk_Size() / 1024, Hunk_MallocSize() / 1024 );
    wiiu::reportMemory( "after Host_Init" );

    if ( g_bParkAfterHostInit )
    {
        // "enginepark": hold here, inside Sys_InitGame, rather than go on to
        // CEngineAPI::MainLoop and Host_Frame (section 9.4 task 10).
        HL2U_LogPrintf( "HL2U: engine: parked after Host_Init (enginepark)\n" );
        while ( wiiu::isRunning() )
            OSSleepTicks( OSMillisecondsToTicks( 100 ) );
    }
}

//-----------------------------------------------------------------------------
// The engine path. Called by main() after the base group (cvar, filesystem)
// is up, in place of everything the port's own path does after that.
//-----------------------------------------------------------------------------
// "hl2u_mem [label]": the heap, at any moment of a run.
//
// wiiu::reportMemory is called at fixed points of start-up; this is the same
// line on demand - from the console or from a "cmdscript" - for comparing the
// heap before and after a level change or a load:
//
//     HL2U: mem [after_changelevel] largest block 612 MiB, total in 8 MiB chunks 640 MiB
//
// It measures by allocating and freeing, so it costs a few milliseconds.
CON_COMMAND( hl2u_mem, "Log the largest free block and the total free memory: hl2u_mem [label]" )
{
    wiiu::reportMemory( args.ArgC() > 1 ? args[1] : "hl2u_mem" );
}

//-----------------------------------------------------------------------------
// HL2U: the engine's half of the console's foreground cycle and exit
// (platform_wiiu.cpp, "ProcUI").
//
// HOME: S_BlockSound/S_UnblockSound are what the PC's CGame::AppActivate
// does when the window loses and regains focus - the audio device's
// Pause/UnPause, which stops the two AX voices and its output clock, so the
// mixer neither plays on under the HOME menu nor runs ahead when it closes.
//
// Quit: CEngine::SetQuitting( QUIT_TODESKTOP ) (sys_engine.cpp) comes here
// instead of letting CEngineAPI::MainLoop return into the engine's teardown.
// Two parts of that teardown are worth keeping, and both only write files:
// a save still in flight (Host_Shutdown -> Host_Disconnect finishes it) and
// config.cfg (Host_Shutdown's first step). Then the platform layer leaves.
//-----------------------------------------------------------------------------
extern "C" void HL2U_EngineQuitToSystemMenu( void )
{
    HL2U_LogPrintf( "HL2U: procui: quit: the engine is quitting to the desktop; "
                    "finishing saves and config.cfg, skipping Valve's teardown\n" );
    HL2U_LogFlush();
    FinishAsyncSave();
    if ( host_initialized )
        Host_WriteConfiguration( NULL, false );
    HL2U_LogPrintf( "HL2U: procui: quit: saves and config.cfg written\n" );
    HL2U_ExitToSystemMenu( "quit" );
}

//-----------------------------------------------------------------------------
// HL2U: HOME with mat_queue_mode 2. The release callbacks run inside the
// main thread's ProcUI pump, between main-thread frames - but the MatQueue
// thread may still be playing the previous frame into GX2, and WHBGfx's own
// release callback frees the TV/DRC buffers that frame draws into. So the
// release hook takes the material system's lock first: CMaterialSystem::
// Lock waits for the queued frame to finish and moves the device to this
// thread (ThreadRelease), and nothing renders while the app is in the
// background; the acquire hook gives it back. This relies on ProcUI calling
// release callbacks in descending priority (ours is 200, WHBGfx's 100;
// platform_wiiu.cpp RegisterProcCallbacks). Mode 0: just the audio, as
// before.
//-----------------------------------------------------------------------------
static MaterialLock_t s_hForegroundLock = NULL;
static bool s_bForegroundLocked = false;

static void HL2U_ForegroundRelease( void )
{
    // HL2U: core2main (docs/RENDERER.md 16): this runs on the GX2 servant (the
    // default thread, core 1) inside the pump the engine thread forwarded
    // there from HL2U_ProcessSystemMessages, between engine frames. The
    // engine thread is blocked in that forward, so nothing new is queued;
    // the MatQueue thread may still be playing back the frames it was
    // handed - wait for those, then WHBGfx frees the buffers they draw into.
    // No materials->Lock() here: it belongs to the engine thread.
    if ( wiiu::servantActive() )
    {
        const bool bIdle = wiiu::waitQueuedFramesIdle( 2000 );
        HL2U_LogPrintf( "HL2U: procui: release on the servant: queued frames %s\n",
                        bIdle ? "all played back" : "STILL IN FLIGHT after 2 s" );
        S_BlockSound();
        return;
    }
    S_BlockSound();
    if ( materials && !s_bForegroundLocked && materials->GetThreadMode() != MATERIAL_SINGLE_THREADED )
    {
        s_hForegroundLock = materials->Lock();
        s_bForegroundLocked = true;
        HL2U_LogPrintf( "HL2U: procui: material system locked for the background (queued mode)\n" );
    }
}

static void HL2U_ForegroundAcquire( void )
{
    if ( s_bForegroundLocked )
    {
        s_bForegroundLocked = false;
        materials->Unlock( s_hForegroundLock );
        s_hForegroundLock = NULL;
        HL2U_LogPrintf( "HL2U: procui: material system unlocked\n" );
    }
    S_UnblockSound();
}

//-----------------------------------------------------------------------------
// HL2U: the exit's "GX2 side first" hook (platform_wiiu.h setGX2CoreHooks).
// Before the exit's first GX2 call, on the main thread: in a queued mode,
// CMaterialSystem::Lock waits for the queued frame and takes the device back
// (ThreadRelease), so the MatQueue thread is idle while the exit runs. Leave
// unlocks (unused). Nests with the release hook's Lock (CThreadFastMutex and
// the shader mutex are recursive).
//-----------------------------------------------------------------------------
static MaterialLock_t s_hCoreLock = NULL;
static bool s_bCoreLocked = false;

static void HL2U_GX2CoreEnter( void )
{
    if ( materials && !s_bCoreLocked && materials->GetThreadMode() != MATERIAL_SINGLE_THREADED )
    {
        s_hCoreLock = materials->Lock();
        s_bCoreLocked = true;
    }
}

static void HL2U_GX2CoreLeave( void )
{
    if ( s_bCoreLocked )
    {
        s_bCoreLocked = false;
        materials->Unlock( s_hCoreLock );
        s_hCoreLock = NULL;
    }
}

int HL2U_RunEngine( bool bParkAfterHostInit, const char *pszMap )
{
    g_bParkAfterHostInit = bParkAfterHostInit;
    wiiu::setForegroundHooks( HL2U_ForegroundRelease, HL2U_ForegroundAcquire, S_BlockSound );
    wiiu::setGX2CoreHooks( HL2U_GX2CoreEnter, HL2U_GX2CoreLeave );
    // The material system's thread mode. mat_queue_mode >= 0 overrides the
    // engine's own choice (CMaterialSystem::EndFrame), which with more than
    // one core is MATERIAL_QUEUED_THREADED once a map is active.
    //
    // Default: 0, one thread, as every release so far. The word "qms" in
    // hl2u_map.txt (main.cpp, "-hl2u_qms") sets 2 instead: the queue is
    // played back on the MatQueue thread, which runs on core 1 beside this
    // one because GX2 belongs to the core that called GX2Init; the backend
    // tracks which thread owns the device (shaderapiwiiu gx2_thread.h).
    // Opt-in until it has been run on hardware. "mat_queue_mode 0" / "2"
    // switch at run time either way. (The old reason for forcing 0 - an
    // empty ComputeVertexDescription - is gone: it is implemented.)
    // docs/RENDERER.md "Queued material system", ENGINE_BRINGUP section 9.16.
    //
    // "core2main" (main.cpp, "-hl2u_core2main"; docs/RENDERER.md 16): this
    // thread is the engine thread on core 2 and GX2 calls made here are
    // forwarded to the servant on core 1. Queued (mode 2), so in a map the
    // MatQueue thread (core 1) makes the frame's GX2 calls natively and this
    // thread only records; the job workers both go to core 0 (engine/host.cpp).
    const bool bCore2Main = CommandLine()->FindParm( "-hl2u_core2main" ) != 0;
    const bool bQueued = bCore2Main || CommandLine()->FindParm( "-hl2u_qms" ) != 0;
    CommandLine()->AppendParm( "+mat_queue_mode", bQueued ? "2" : "0" );
    Msg( "HL2U: engine: mat_queue_mode %d (%s)\n", bQueued ? 2 : 0,
         bCore2Main ? "hl2u_map.txt 'core2main': engine thread on core 2, GX2 servant on core 1"
                    : ( bQueued ? "hl2u_map.txt 'qms'" : "default; 'qms' in hl2u_map.txt for 2" ) );
    // The pad is the only input there is. "joystick" is an archived cvar that
    // defaults to 0 on the PC; with it off CInput never reads the sticks and
    // never executes 360controller.cfg (in_joystick.cpp).
    CommandLine()->AppendParm( "+joystick", "1" );
    // A map to start, the way a PC launch line names one: "+map <name>",
    // which stuffcmds (run from valve.rc) turns into a console command after
    // Host_Init.
    if ( pszMap && pszMap[0] )
    {
        CommandLine()->AppendParm( "+map", pszMap );
        Msg( "HL2U: engine: +map %s\n", pszMap );
    }
    Msg( "HL2U: engine: Valve start-up path (hl2u_map.txt 'engine'%s)\n",
         bParkAfterHostInit ? ", park after Host_Init" : "" );
    RouteStdioToLog();

    // How many ConVars/ConCommands the cvar system holds before the engine
    // starts. Every one of the image's static ConVars should be in it: a
    // weakened duplicate definition once cut ~360 of the engine's off the
    // static list (section 9.14; 2294 then, 2652 with the fix), and this is
    // the number that moved.
    {
        int nCommands = 0;
        for ( const ConCommandBase *p = g_pCVar->GetCommands(); p; p = p->GetNext() )
            ++nCommands;
        Msg( "HL2U: engine: %d ConVars/ConCommands registered before the engine group\n", nCommands );
    }

    // Before Sys_InitGame takes over spew.
    g_pCVar->InstallConsoleDisplayFunc( &g_ConsoleDisplay );

    wiiu::reportMemory( "before material system" );
    void *pEngineStack = memalign( 64, kEngineStackSize );
    if ( !pEngineStack )
    {
        Warning( "HL2U: engine: could not allocate the engine's %u KiB stack\n",
                 (unsigned)( kEngineStackSize / 1024 ) );
        return 1;
    }
    Msg( "HL2U: engine: running on an %u KiB stack at %p\n",
         (unsigned)( kEngineStackSize / 1024 ), pEngineStack );
    // The top of the block, less a 64-byte back-chain frame.
    OSSwitchFiberEx( 0, 0, 0, 0, EngineFiberEntry,
                     (uint8_t *)pEngineStack + kEngineStackSize - 64 );
    free( pEngineStack );
    const int nRet = g_nEngineRunResult;
    const int nStage = EngineGroup()->GetErrorStage();
    Msg( "HL2U: engine: engine group Run() -> %d (error stage %d)\n", nRet, nStage );

    g_pCVar->RemoveConsoleDisplayFunc( &g_ConsoleDisplay );
    return nRet;
}
