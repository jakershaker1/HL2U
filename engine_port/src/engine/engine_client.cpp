//=============================================================================
// engine_client.cpp - IVEngineClient, as much of it as gameui actually asks.
//
// 144 pure virtuals reach this class; gameui calls about 38 of them and only
// a dozen have an answer that is not "nothing here yet". Those dozen are
// below. Everything else comes from CEngineClientStubs (generated - see
// tools/gen_engine_stubs), so the methods in this file are exactly the ones
// that do something. If it is here, it matters.
//
// The rule followed throughout: answer honestly or answer inertly, never
// plausibly. GetLevelName returning a made-up name would put gameui into its
// in-game menu with no game running, and the wrong menu is much harder to
// diagnose than no menu.
//=============================================================================

#include "engine_host.h"
#include "engine_stubs.h"

#include "filesystem.h"
#include "tier0/dbg.h"
#include "tier0/platform.h"
#include "tier1/interface.h"
#include "tier1/strtools.h"
#include "tier1/utlstring.h"
#include "tier1/utlvector.h"

#include <vgui/ISurface.h>
#include <vgui_controls/Controls.h>

namespace enginehost
{

namespace
{

// What the port has told us about the running game.
char g_szLevelName[64]     = { 0 };
bool g_bLevelIsBackground  = false;
bool g_bConnected          = false;

char g_szGameDir[MAX_PATH] = { 0 };

int g_nScreenWide = 1280;
int g_nScreenTall = 720;

// Console commands from gameui, drained by the host between frames.
//
// Capped rather than unbounded: a command handler that queued a command every
// frame would otherwise grow this without limit and the symptom would be
// memory exhaustion a long way from the cause.
const int kMaxQueuedCommands = 32;
CUtlVector< CUtlString > g_CommandQueue;

//-----------------------------------------------------------------------------
// The Source token parser: skip whitespace and // comments, return one token,
// where a token is either a quoted string, a single character of punctuation
// ({ } ( ) ' , : ), or a run of everything else.
//
// Written here rather than borrowed because the engine's lives in
// engine/common.cpp, which brings the engine with it.
//-----------------------------------------------------------------------------
const char *ParseOneToken( const char *pData, char *pszToken, int nMaxLen )
{
    int nLen = 0;
    pszToken[0] = '\0';

    if ( !pData )
        return NULL;

    for ( ;; )
    {
        // Whitespace.
        while ( *pData && (unsigned char)*pData <= ' ' )
        {
            if ( *pData == '\0' )
                return NULL;
            ++pData;
        }

        if ( *pData == '\0' )
            return NULL;

        // Comment to end of line.
        if ( pData[0] == '/' && pData[1] == '/' )
        {
            while ( *pData && *pData != '\n' )
                ++pData;
            continue;
        }
        break;
    }

    // Quoted string.
    if ( *pData == '"' )
    {
        ++pData;
        while ( *pData && *pData != '"' )
        {
            if ( nLen < nMaxLen - 1 )
                pszToken[nLen++] = *pData;
            ++pData;
        }
        pszToken[nLen] = '\0';
        if ( *pData == '"' )
            ++pData;
        return pData;
    }

    // Single-character punctuation.
    if ( strchr( "{}()':,", *pData ) )
    {
        if ( nMaxLen > 1 )
        {
            pszToken[0] = *pData;
            pszToken[1] = '\0';
        }
        return pData + 1;
    }

    // A plain word.
    while ( *pData && (unsigned char)*pData > ' ' && !strchr( "{}()':,", *pData ) )
    {
        if ( nLen < nMaxLen - 1 )
            pszToken[nLen++] = *pData;
        ++pData;
    }
    pszToken[nLen] = '\0';
    return pData;
}

//-----------------------------------------------------------------------------
// Queue one already-separated command line.
//-----------------------------------------------------------------------------
void QueueOneCommand( const char *pszCmd )
{
    if ( !pszCmd )
        return;

    // Leading whitespace: config files indent.
    while ( *pszCmd && (unsigned char)*pszCmd <= ' ' )
        ++pszCmd;

    if ( !*pszCmd )
        return;

    char szTrimmed[256];
    V_strncpy( szTrimmed, pszCmd, sizeof( szTrimmed ) );

    // And trailing. gameui appends a newline to almost everything it issues,
    // so an exact compare against "disconnect" would never match. That
    // failure is quiet: the command falls through to "not implemented" and
    // the menu button simply does nothing.
    for ( int i = (int)strlen( szTrimmed ) - 1; i >= 0; --i )
    {
        if ( (unsigned char)szTrimmed[i] > ' ' )
            break;
        szTrimmed[i] = '\0';
    }

    if ( !szTrimmed[0] || szTrimmed[0] == '/' )
        return;

    if ( g_CommandQueue.Count() >= kMaxQueuedCommands )
    {
        Warning( "HL2U: enginehost: command queue full, dropping '%s'\n", szTrimmed );
        return;
    }

    Msg( "HL2U: enginehost: command '%s'\n", szTrimmed );
    g_CommandQueue.AddToTail( CUtlString( szTrimmed ) );
}

//-----------------------------------------------------------------------------
// Queue whatever gameui just handed over.
//
// It is not always one command. CNewGameDialog::StartGame builds a whole
// script and passes it through as a single string:
//
//     disconnect
//     deathmatch 0
//     progress_enable
//     exec chapter1.cfg
//
// Treating that as one opaque command matches nothing, and New Game silently
// does nothing at all - which looks like the button is dead rather than like
// the parser is. Source splits console input on newlines and semicolons; so
// does this.
//-----------------------------------------------------------------------------
void QueueCommand( const char *pszCmd )
{
    if ( !pszCmd || !pszCmd[0] )
        return;

    const char *p = pszCmd;
    while ( *p )
    {
        const char *pEnd = p;
        while ( *pEnd && *pEnd != '\n' && *pEnd != ';' )
            ++pEnd;

        char szLine[256];
        int nLen = (int)( pEnd - p );
        if ( nLen > (int)sizeof( szLine ) - 1 )
            nLen = (int)sizeof( szLine ) - 1;
        memcpy( szLine, p, nLen );
        szLine[nLen] = '\0';

        QueueOneCommand( szLine );

        p = pEnd;
        if ( *p )
            ++p;
    }
}

} // namespace

//-----------------------------------------------------------------------------
class CEngineClientWiiU : public CEngineClientStubs
{
public:
    virtual ~CEngineClientWiiU() {}

    //--- time ---------------------------------------------------------------
    // gameui's AnimationController advances against this, so it has to be real
    // seconds and monotonic. A constant here makes every menu fade freeze
    // half-done, which reads as a hang rather than a clock problem.
    virtual float Time( void ) override
    {
        return (float)Plat_FloatTime();
    }

    //--- screen -------------------------------------------------------------
    virtual void GetScreenSize( int &width, int &height ) override
    {
        width  = g_nScreenWide;
        height = g_nScreenTall;
    }

    //--- console commands ---------------------------------------------------
    // All three routes queue. gameui uses ClientCmd_Unrestricted for menu
    // actions ("map ...", "quit", "disconnect"); ExecuteClientCmd means "run it
    // now", which this port cannot honour mid-frame and does not pretend to -
    // see the note in engine_host.h.
    virtual void ClientCmd( const char *szCmdString ) override
    {
        QueueCommand( szCmdString );
    }

    virtual void ClientCmd_Unrestricted( const char *szCmdString ) override
    {
        QueueCommand( szCmdString );
    }

    virtual void ExecuteClientCmd( const char *szCmdString ) override
    {
        QueueCommand( szCmdString );
    }

    //--- the running game ---------------------------------------------------
    virtual const char *GetGameDirectory( void ) override
    {
        return g_szGameDir;
    }

    virtual char const *GetLevelName( void ) override
    {
        return g_szLevelName;
    }

    // "Connected" gates the whole menu layout: gameui shows Resume/Save/
    // Disconnect instead of New Game when this is true. A background map is
    // deliberately NOT connected - that is exactly the state the main menu
    // runs in, with a map rendering behind it and no game in progress.
    virtual bool IsConnected( void ) override
    {
        return g_bConnected;
    }

    virtual bool IsInGame( void ) override
    {
        return g_bConnected;
    }

    virtual bool IsLevelMainMenuBackground( void ) override
    {
        return g_bLevelIsBackground;
    }

    virtual void GetMainMenuBackgroundName( char *dest, int destlen ) override
    {
        if ( !dest || destlen <= 0 )
            return;
        V_strncpy( dest, g_bLevelIsBackground ? g_szLevelName : "", destlen );
    }

    virtual int GetMaxClients( void ) override
    {
        return 1;
    }

    //--- identity -----------------------------------------------------------
    virtual const char *GetProductVersionString() override
    {
        return "HL2U";
    }

    virtual unsigned int GetEngineBuildNumber() override
    {
        return 1;
    }

    // Half-Life 2. gameui uses it for Steam plumbing that is inert here, but
    // an app id of 0 makes some paths treat this as a mod of nothing.
    virtual int GetAppID() override
    {
        return 220;
    }

    virtual void GetUILanguage( char *dest, int destlen ) override
    {
        if ( dest && destlen > 0 )
            V_strncpy( dest, "english", destlen );
    }

    //--- parsing ------------------------------------------------------------
    virtual const char *ParseFile( const char *data, char *token, int maxlen ) override
    {
        return ParseOneToken( data, token, maxlen );
    }
};

static CEngineClientWiiU g_EngineClient;

// HL2U: not registered through InterfaceReg. nilusr_engine registers the
// real one under the same version string, and the engine is the authority for
// that string (docs/ENGINE_BRINGUP.md sections 3.4 and 9.13). gameui reaches
// this object through FindPortInterface (engine_host.h), which the factory
// StartGameUI hands it consults before the global one.
void *FindClientInterface( const char *pszVersion )
{
    if ( !V_strcmp( pszVersion, VENGINE_CLIENT_INTERFACE_VERSION ) )
        return static_cast< IVEngineClient * >( &g_EngineClient );
    return NULL;
}

//-----------------------------------------------------------------------------
// Port-facing side.
//-----------------------------------------------------------------------------
void QueueCommandText( const char *pszCmd )
{
    QueueCommand( pszCmd );
}

//-----------------------------------------------------------------------------
const char *NextCommand()
{
    return g_CommandQueue.Count() > 0 ? g_CommandQueue[0].Get() : NULL;
}

void PopCommand()
{
    if ( g_CommandQueue.Count() > 0 )
        g_CommandQueue.Remove( 0 );
}

void SetLoadedMap( const char *pszMapName, bool bIsBackgroundMap )
{
    V_strncpy( g_szLevelName, pszMapName ? pszMapName : "", sizeof( g_szLevelName ) );
    g_bLevelIsBackground = bIsBackgroundMap && g_szLevelName[0] != '\0';

    // A background map is scenery for the menu, not a game in progress.
    g_bConnected = g_szLevelName[0] != '\0' && !g_bLevelIsBackground;
}

void SetScreenSize( int nWide, int nTall )
{
    g_nScreenWide = nWide;
    g_nScreenTall = nTall;

    // Declared in engine_vgui.cpp; keeps the layer tree the same size as what
    // gameui is laying out against.
    extern void SetScreenSizeInternal( int nWide, int nTall );
    SetScreenSizeInternal( nWide, nTall );
}

void SetGameDirectory( const char *pszDir )
{
    V_strncpy( g_szGameDir, pszDir ? pszDir : "", sizeof( g_szGameDir ) );
}

} // namespace enginehost
