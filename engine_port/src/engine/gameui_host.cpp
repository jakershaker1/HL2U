//=============================================================================
// gameui_host.cpp - bring Valve's gameui up and drive it.
//
// This is the sequence the engine runs, in the engine's order, because gameui
// depends on that order:
//
//   Initialize(factory)   resolves every engine interface, loads localization
//                         and gameinfo.txt, and parents CBasePanel into the
//                         PANEL_GAMEUIDLL layer - so the layers must exist
//                         first (enginehost::CreatePanelLayers).
//   PostInit()            precaches UI sounds.
//   Start()               platform dir, CONFIG/PLATFORM search paths, more
//                         localization.
//   OnGameUIActivated()   what actually puts the menu on screen. Without it
//                         gameui is fully initialised and completely invisible,
//                         which looks identical to a failed bring-up.
//
// Then RunFrame() every frame, before vgui's own, because it is what advances
// the menu's animations and its notion of what should be visible.
//=============================================================================

#include "engine_host.h"

#include "GameUI/IGameUI.h"

#include "filesystem.h"
#include "tier1/interface.h"
#include "tier1/strtools.h"
#include "tier0/dbg.h"
#include "tier0/icommandline.h"

#include <vgui/ISurface.h>
#include <vgui/IScheme.h>
#include <vgui/ILocalize.h>
#include "tier3/tier3.h"
#include <vgui_controls/Controls.h>

namespace enginehost
{

// Defined in engine_vgui.cpp / engine_client.cpp / engine_misc.cpp.
void SetScreenSizeInternal( int nWide, int nTall );
void SetGameUIVisibleInternal( bool bVisible );
void SetGameDirectory( const char *pszDir );
void SetGameUIFuncsResolution( int nWide, int nTall );
void DecayNavLocks();
void *FindClientInterface( const char *pszVersion );
void *FindVGuiInterface( const char *pszVersion );
void *FindMiscInterface( const char *pszVersion );

//-----------------------------------------------------------------------------
void *FindPortInterface( const char *pszVersion )
{
    if ( !pszVersion )
        return NULL;
    if ( void *p = FindClientInterface( pszVersion ) )
        return p;
    if ( void *p = FindVGuiInterface( pszVersion ) )
        return p;
    return FindMiscInterface( pszVersion );
}

namespace
{
IGameUI *g_pGameUI = NULL;

//-----------------------------------------------------------------------------
// The factory gameui is initialised with: the port's six engine interfaces
// first, then the image's one global factory for everything else (vgui,
// filesystem, cvar, material system, ...). See engine_host.h for why the six
// are not in the global InterfaceReg list.
//-----------------------------------------------------------------------------
void *GameUIFactory( const char *pszVersion, int *pReturnCode )
{
    if ( void *p = FindPortInterface( pszVersion ) )
    {
        if ( pReturnCode )
            *pReturnCode = IFACE_OK;
        return p;
    }
    return Sys_GetFactoryThis()( pszVersion, pReturnCode );
}
}

//-----------------------------------------------------------------------------
bool StartGameUI( IFileSystem *pFileSystem )
{
    if ( g_pGameUI )
        return true;

    CreateInterfaceFn factory = GameUIFactory;

    g_pGameUI = (IGameUI *)factory( GAMEUI_INTERFACE_VERSION, NULL );
    if ( !g_pGameUI )
    {
        Warning( "HL2U: gameui: %s did not resolve. The gameui sources are "
                 "probably not linked whole-archive, so its InterfaceReg never "
                 "ran.\n", GAMEUI_INTERFACE_VERSION );
        return false;
    }

    // gameui reads gameinfo.txt and the platform directory relative to the
    // game dir, so tell the engine side where that is before Initialize runs.
    //
    // The game dir is the directory gameinfo.txt is in, which gameinfo.txt
    // itself names as the one MOD_WRITE path (|gameinfo_path|.). "GAME" cannot
    // be asked: with Steam's order its first entry is a VPK.
    if ( pFileSystem )
    {
        char szGameDir[MAX_PATH] = { 0 };
        if ( pFileSystem->GetSearchPath( "MOD_WRITE", false, szGameDir,
                                         sizeof( szGameDir ) ) )
        {
            // GetSearchPath hands back a ';'-separated list; the game dir is
            // the first entry.
            char *pSep = strchr( szGameDir, ';' );
            if ( pSep )
                *pSep = '\0';
            V_StripTrailingSlash( szGameDir );
            SetGameDirectory( szGameDir );
            Msg( "HL2U: gameui: game directory '%s'\n", szGameDir );
        }
    }

    int nWide = 1280, nTall = 720;
    if ( vgui::surface() )
        vgui::surface()->GetScreenSize( nWide, nTall );
    SetScreenSize( nWide, nTall );
    SetGameUIFuncsResolution( nWide, nTall );

    // ClientScheme, which in a real game the client DLL loads and which
    // nothing here would otherwise.
    //
    // Not cosmetic. CBasePanel::ApplySchemeSettings takes every position in
    // the main menu from it - Main.Menu.X/Y, Main.Title1.X/Y,
    // Main.BottomBorder - and falls back to a branch that sets none of them
    // when the scheme is missing. The menu then lays out at the origin at
    // default size: present, readable, and jammed into the top-left corner,
    // which looks like a broken port rather than a missing file.
    //
    // Has to happen before Initialize, because that is when CBasePanel is
    // constructed and first applies its scheme.
    if ( vgui::scheme() )
    {
        vgui::HScheme hClient = vgui::scheme()->LoadSchemeFromFile(
            "resource/ClientScheme.res", "ClientScheme" );
        Msg( "HL2U: gameui: ClientScheme -> %s\n",
             hClient ? "ok" : "FAILED (menu will lay out at the origin)" );
    }

    // The mod's own string table, which in a real game the client DLL adds.
    //
    // gameui adds Resource/gameui_%language%.txt and valve_%language%.txt
    // itself, but not hl2_%language%.txt - that one belongs to the game, not
    // the UI. Without it every #HL2_* token in the chapter picker renders as
    // the raw token text, which looks like a broken localisation system rather
    // than a file nobody loaded.
    if ( g_pVGuiLocalize )
    {
        const bool bOk = g_pVGuiLocalize->AddFile(
            "Resource/hl2_%language%.txt", "GAME", true );
        Msg( "HL2U: gameui: hl2 localisation -> %s\n",
             bOk ? "ok" : "FAILED (chapter names will show as #tokens)" );
    }

    Msg( "HL2U: gameui: Initialize...\n" );
    g_pGameUI->Initialize( factory );
    Msg( "HL2U: gameui: Initialize ok\n" );

    g_pGameUI->PostInit();
    Msg( "HL2U: gameui: PostInit ok\n" );

    // Connect() hands gameui the *game* factory - the client DLL's. There is
    // no client DLL here, so it is deliberately not called: it exists to wire
    // IGameClientExports, and gameui already treats that as optional
    // (GameClientExports() is null-checked at every use).

    g_pGameUI->Start();
    Msg( "HL2U: gameui: Start ok\n" );

    // What actually puts the menu on screen. Without it gameui is fully
    // initialised, fully laid out, and completely invisible - which looks
    // exactly like a bring-up that failed silently.
    ActivateGameUI();
    Msg( "HL2U: gameui: activated\n" );

    return true;
}

//-----------------------------------------------------------------------------
void RunFrame()
{
    // Before anything reads them. See the note beside their definitions in
    // engine_vgui.cpp - without this the first press into any vgui_controls
    // menu never returns.
    DecayNavLocks();

    if ( !g_pGameUI )
        return;

    // Keep the reported screen size honest. The surface is the authority, and
    // gameui lays the whole menu out against GetScreenSize - if the two ever
    // disagree the menu is laid out for a resolution that is not on screen.
    int nWide = 0, nTall = 0;
    if ( vgui::surface() )
    {
        vgui::surface()->GetScreenSize( nWide, nTall );
        if ( nWide > 0 && nTall > 0 )
        {
            SetScreenSize( nWide, nTall );
            SetGameUIFuncsResolution( nWide, nTall );
        }
    }

    g_pGameUI->RunFrame();
}

//-----------------------------------------------------------------------------
void ActivateGameUI()
{
    if ( !g_pGameUI )
        return;

    SetGameUIVisibleInternal( true );
    g_pGameUI->OnGameUIActivated();
}

//-----------------------------------------------------------------------------
void HideGameUI()
{
    if ( !g_pGameUI )
        return;

    SetGameUIVisibleInternal( false );
    g_pGameUI->OnGameUIHidden();
}

} // namespace enginehost
