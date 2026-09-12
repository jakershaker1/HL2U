//=============================================================================
// engine_misc.cpp - the small engine interfaces gameui requires to resolve.
//
// CGameUI::Initialize() calls Error() - which is fatal - unless
// IGameUIFuncs, IEngineVGui and IXboxSystem all come back from the factory.
// IEngineSound is not checked but is dereferenced, and IMatchmaking is only
// required on X360. So all of them have to exist here whether or not they can
// do anything, and most of them cannot yet.
//
// IGameUIFuncs is the only one with real answers: key state and video modes,
// both of which the port genuinely knows.
//=============================================================================

#include "engine_host.h"
#include "engine_stubs.h"

#include "IGameUIFuncs.h"
#include "modes.h"

#include "inputsystem/iinputsystem.h"
#include "tier2/tier2.h"
#include "tier1/interface.h"
#include "tier1/strtools.h"
#include "tier0/dbg.h"

#include <vgui/IInput.h>
#include <vgui_controls/Controls.h>

namespace enginehost
{

//-----------------------------------------------------------------------------
// IGameUIFuncs. Options screens ask this what a key is bound to and what
// resolutions exist.
//-----------------------------------------------------------------------------
class CGameUIFuncsWiiU : public IGameUIFuncs
{
public:
    virtual ~CGameUIFuncsWiiU() {}

    virtual bool IsKeyDown( const char *keyname, bool &isdown ) override
    {
        isdown = false;
        if ( !keyname || !keyname[0] || !g_pInputSystem )
            return false;

        const ButtonCode_t code = g_pInputSystem->StringToButtonCode( keyname );
        if ( code == BUTTON_CODE_INVALID || code == BUTTON_CODE_NONE )
            return false;

        isdown = g_pInputSystem->IsButtonDown( code );
        return true;
    }

    // There is no bind system in the port yet - no config.cfg is executed and
    // nothing maps a button to a command. Returning NULL is the honest answer
    // and gameui handles it (the key column in Options simply comes up empty).
    // Returning a made-up binding would put wrong text on screen that looks
    // exactly like a working one.
    virtual const char *GetBindingForButtonCode( ButtonCode_t code ) override
    {
        return NULL;
    }

    virtual ButtonCode_t GetButtonCodeForBind( const char *pBind ) override
    {
        return BUTTON_CODE_INVALID;
    }

    // One mode, because that is true: the TV surface is fixed for the life of
    // the process and the port does not switch modes. A list with one entry is
    // what makes the video options screen show the right thing rather than an
    // empty dropdown.
    virtual void GetVideoModes( struct vmode_s **liststart, int *count ) override
    {
        static vmode_s s_Mode;
        s_Mode.width       = m_nWide;
        s_Mode.height      = m_nTall;
        s_Mode.bpp         = 32;
        s_Mode.refreshRate = 60;

        if ( liststart )
            *liststart = &s_Mode;
        if ( count )
            *count = 1;
    }

    virtual void SetFriendsID( uint friendsID, const char *friendsName ) override
    {
    }

    virtual void GetDesktopResolution( int &width, int &height ) override
    {
        width  = m_nWide;
        height = m_nTall;
    }

    virtual bool IsConnectedToVACSecureServer() override
    {
        return false;
    }

    void SetResolution( int nWide, int nTall )
    {
        m_nWide = nWide;
        m_nTall = nTall;
    }

private:
    int m_nWide = 1280;
    int m_nTall = 720;
};

static CGameUIFuncsWiiU g_GameUIFuncs;
EXPOSE_SINGLE_INTERFACE_GLOBALVAR( CGameUIFuncsWiiU, IGameUIFuncs,
                                   VENGINE_GAMEUIFUNCS_VERSION, g_GameUIFuncs );

//-----------------------------------------------------------------------------
// IXboxSystem. Required non-NULL, entirely inert. Every method comes from the
// generated stubs; there is no Wii U answer to "which 360 storage device".
//-----------------------------------------------------------------------------
class CXboxSystemWiiU : public CXboxSystemStubs
{
public:
    virtual ~CXboxSystemWiiU() {}
};

static CXboxSystemWiiU g_XboxSystem;
EXPOSE_SINGLE_INTERFACE_GLOBALVAR( CXboxSystemWiiU, IXboxSystem,
                                   XBOXSYSTEM_INTERFACE_VERSION, g_XboxSystem );

//-----------------------------------------------------------------------------
// IEngineSound. There is no sound system in the port yet, so this is silent
// rather than absent: gameui precaches and plays UI sounds unconditionally on
// some paths, and a null interface there is a crash rather than a quiet menu.
//-----------------------------------------------------------------------------
class CEngineSoundWiiU : public CEngineSoundStubs
{
public:
    virtual ~CEngineSoundWiiU() {}

    // Claiming a precache succeeded is the useful lie here and the only one in
    // this file: gameui checks the return and warns loudly on failure, and a
    // warning per UI sound per menu open would bury everything else in the log
    // for a subsystem that does not exist yet.
    virtual bool PrecacheSound( const char *pSample, bool bPreload,
                                bool bIsUISound ) override
    {
        return true;
    }
};

static CEngineSoundWiiU g_EngineSound;
EXPOSE_SINGLE_INTERFACE_GLOBALVAR( CEngineSoundWiiU, IEngineSound,
                                   IENGINESOUND_CLIENT_INTERFACE_VERSION,
                                   g_EngineSound );

//-----------------------------------------------------------------------------
// IMatchmaking. Only required non-NULL on X360; supplied anyway so the session
// paths do not need a null check they were never written to have.
//-----------------------------------------------------------------------------
class CMatchmakingWiiU : public CMatchmakingStubs
{
public:
    virtual ~CMatchmakingWiiU() {}
};

static CMatchmakingWiiU g_Matchmaking;
EXPOSE_SINGLE_INTERFACE_GLOBALVAR( CMatchmakingWiiU, IMatchmaking,
                                   VENGINE_MATCHMAKING_VERSION, g_Matchmaking );

//-----------------------------------------------------------------------------
void SetGameUIFuncsResolution( int nWide, int nTall )
{
    g_GameUIFuncs.SetResolution( nWide, nTall );
}

} // namespace enginehost
