//=============================================================================
// remote_debug.cpp - the engine's half of the remote debug kit
// (platform/wiiu/debugkit_wiiu.cpp, screenshot_wiiu.cpp; docs/HARDWARE_TEST.md
// section 9).
//
// - The remote console's command handler: every line the console receives on
//   TCP 4406 is appended to the engine's command buffer (Cbuf_AddText), on
//   the main thread, exactly as if typed at the console. Its output reaches
//   the client through the log, which the kit streams back.
// - ConVars: hl2u_rcon (remote console on/off, default 1), hl2u_watchdog
//   (hang report after N s without a main-thread heartbeat, default 10, 0 off)
//   and hl2u_watchdog_exit (leave to the Wii U menu after N s, default 30,
//   0 never).
// - Commands: hl2u_screenshot, hl2u_relaunch, and the kit's own tests
//   hl2u_debug_hang / hl2u_debug_crash; hl2u_ents lists live entities for test
//   scripts that play the game.
//
// No Valve file is touched for any of this: the kit pumps the queue from
// HL2U_ProcessSystemMessages (platform_wiiu.cpp), which the engine already
// calls every frame and every loading-screen update.
//=============================================================================

#include "tier0/dbg.h"
#include "tier1/convar.h"
#include "tier1/strtools.h"
#include "platform_wiiu.h"
#include "eiface.h"
#include "engine/ICollideable.h"
#include "engine/ivmodelinfo.h"

#include <coreinit/time.h>
#include <stdlib.h>
#include <string.h>

void Cbuf_AddText( const char *pText );     // engine/cmd.h

namespace
{
    void ExecuteRemoteLine( const char *pszLine )
    {
        char szCmd[300];
        V_snprintf( szCmd, sizeof( szCmd ), "%s\n", pszLine );
        Cbuf_AddText( szCmd );
    }

    // Installed before main(): the kit queues lines until the first pump,
    // and that is in the engine's frame loop, after Cbuf_Init.
    struct RemoteDebugInit_t
    {
        RemoteDebugInit_t() { wiiu::setRemoteCommandHandler( ExecuteRemoteLine ); }
    } s_RemoteDebugInit;

    void OnRconChanged( IConVar *pVar, const char *, float );
    void OnWatchdogChanged( IConVar *pVar, const char *, float );
}

#if defined( HL2U_HW_RELEASE )
static ConVar hl2u_rcon( "hl2u_rcon", "0", 0,
    "Remote console on TCP 4406 (private LAN peers only): 1 on, 0 off. tools/hw_cmd.py.",
    true, 0, true, 1, OnRconChanged );
#else
static ConVar hl2u_rcon( "hl2u_rcon", "1", 0,
    "Remote console on TCP 4406 (private LAN peers only): 1 on, 0 off. tools/hw_cmd.py.",
    true, 0, true, 1, OnRconChanged );
#endif
static ConVar hl2u_watchdog( "hl2u_watchdog", "10", 0,
    "Seconds without a main-thread heartbeat before the watchdog logs HL2U: watchdog: HANG "
    "(0 = no reports)", true, 0, true, 600, OnWatchdogChanged );
static ConVar hl2u_watchdog_exit( "hl2u_watchdog_exit", "30", 0,
    "Seconds without a heartbeat before the watchdog leaves to the Wii U menu (0 = never)",
    true, 0, true, 3600, OnWatchdogChanged );

namespace
{
    void OnRconChanged( IConVar *, const char *, float )
    {
        wiiu::setRemoteConsoleEnabled( hl2u_rcon.GetBool() );
    }

    void OnWatchdogChanged( IConVar *, const char *, float )
    {
        wiiu::setWatchdog( hl2u_watchdog.GetInt(), hl2u_watchdog_exit.GetInt() );
        Msg( "HL2U: watchdog: hang report at %d s, exit at %d s\n", hl2u_watchdog.GetInt(),
             hl2u_watchdog_exit.GetInt() );
    }
}

CON_COMMAND( hl2u_screenshot, "hl2u_screenshot [name] [tv|drc|both] [nosave] [nostream]: copy "
             "the TV and/or GamePad picture after this frame to sd:/" HL2U_SD_DIR "/screenshots/"
             "<name>_tv.tga / _drc.tga and to the remote-console clients" )
{
    const char *pszName = NULL;
    unsigned nWhich = 0;
    unsigned nWhere = wiiu::kScreenshotSave | wiiu::kScreenshotStream;
    for ( int i = 1; i < args.ArgC(); ++i )
    {
        const char *psz = args[i];
        if ( !V_stricmp( psz, "tv" ) )
            nWhich |= wiiu::kScreenshotTV;
        else if ( !V_stricmp( psz, "drc" ) || !V_stricmp( psz, "gamepad" ) )
            nWhich |= wiiu::kScreenshotDRC;
        else if ( !V_stricmp( psz, "both" ) )
            nWhich |= wiiu::kScreenshotTV | wiiu::kScreenshotDRC;
        else if ( !V_stricmp( psz, "nosave" ) )
            nWhere &= ~(unsigned)wiiu::kScreenshotSave;
        else if ( !V_stricmp( psz, "nostream" ) )
            nWhere &= ~(unsigned)wiiu::kScreenshotStream;
        else
            pszName = psz;
    }
    if ( !nWhich )
        nWhich = wiiu::kScreenshotTV | wiiu::kScreenshotDRC;
    if ( !nWhere )
        nWhere = wiiu::kScreenshotSave;
    if ( !wiiu::requestScreenshot( pszName, nWhich | nWhere ) )
        Msg( "HL2U: screenshot: one is already pending\n" );
}

CON_COMMAND( hl2u_relaunch, "hl2u_relaunch [sd path]: leave and start the bundle at the path "
             "(default wiiu/apps/hl2u.wuhb) through Aroma's RPX loader" )
{
    const char *pszPath = args.ArgC() > 1 ? args[1] : "wiiu/apps/hl2u.wuhb";
    if ( !HL2U_RelaunchHomebrew( pszPath ) )
        Msg( "HL2U: relaunch: not possible here (no Aroma RPX loader?)\n" );
}

// For scripts that play: where things are now. Networked entities only.
CON_COMMAND_F( hl2u_ents, "hl2u_ents [substring]: server entities whose class or model name "
               "contains it: index, class, model, origin, angles", FCVAR_CHEAT )
{
    IVEngineServer *pEngine = (IVEngineServer *)CreateInterface( INTERFACEVERSION_VENGINESERVER, NULL );
    IVModelInfo *pModelInfo = (IVModelInfo *)CreateInterface( VMODELINFO_SERVER_INTERFACE_VERSION, NULL );
    if ( !pEngine || !pModelInfo )
        return;
    const char *pszFind = args.ArgC() > 1 ? args[1] : "";
    int nFound = 0;
    for ( int i = 1; i < pEngine->GetEntityCount() + 64 && i < MAX_EDICTS; ++i )
    {
        edict_t *pEdict = pEngine->PEntityOfEntIndex( i );
        ICollideable *pColl = pEdict && !pEdict->IsFree() ? pEdict->GetCollideable() : NULL;
        if ( !pColl )
            continue;
        const model_t *pModel = pColl->GetCollisionModel();
        const char *pszModel = pModel ? pModelInfo->GetModelName( pModel ) : "-";
        const char *pszClass = pEdict->GetClassName();
        if ( !V_stristr( pszClass, pszFind ) && !V_stristr( pszModel, pszFind ) )
            continue;
        const Vector &org = pColl->GetCollisionOrigin();
        const QAngle &ang = pColl->GetCollisionAngles();
        Msg( "HL2U: ent %d %s %s org %.1f %.1f %.1f ang %.1f %.1f %.1f\n", i, pszClass, pszModel,
             org.x, org.y, org.z, ang.x, ang.y, ang.z );
        ++nFound;
    }
    Msg( "HL2U: ents: %d\n", nFound );
}

// The kit's own tests. Not cheat-protected on purpose: they are how a
// session checks that the watchdog and the crash handler work on this build.
CON_COMMAND( hl2u_debug_hang, "hl2u_debug_hang <seconds>|forever: stop the main thread (busy "
             "loop) to test the watchdog" )
{
    const bool bForever = args.ArgC() > 1 && !V_stricmp( args[1], "forever" );
    const int nSeconds = args.ArgC() > 1 ? atoi( args[1] ) : 15;
    Msg( "HL2U: watchdog: test hang on the main thread, %s\n", bForever ? "forever" : args.ArgS() );
    HL2U_LogFlush();
    const OSTime tEnd = OSGetTime() + OSSecondsToTicks( nSeconds > 0 ? nSeconds : 15 );
    volatile unsigned nSpin = 0;
    while ( bForever || OSGetTime() < tEnd )
        ++nSpin;
    Msg( "HL2U: watchdog: test hang over\n" );
}

CON_COMMAND( hl2u_debug_crash, "hl2u_debug_crash [dsi|isi|program]: crash the main thread to "
             "test the crash handler" )
{
    const char *pszKind = args.ArgC() > 1 ? args[1] : "dsi";
    Msg( "HL2U: crash: test %s exception on the main thread\n", pszKind );
    HL2U_LogFlush();
    if ( !V_stricmp( pszKind, "isi" ) )
    {
        void ( *pfn )() = (void ( * )())0x00000100;
        pfn();
    }
    else if ( !V_stricmp( pszKind, "program" ) )
    {
        __builtin_trap();
    }
    else
    {
        *(volatile int *)0x00000004 = 0x48324c55;
    }
}
