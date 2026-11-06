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

#include "audio/snd_wiiu.h"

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
//-----------------------------------------------------------------------------
// IEngineSound, on the port's own mixer (src/audio/snd_wiiu.h).
//
// This used to be silent-but-present: every method inherited from
// CEngineSoundStubs and did nothing, with PrecacheSound returning true so
// gameui would stop warning about a subsystem that did not exist. It exists
// now, so the lie can go and the calls can land.
//
// Only the parts that mean something without a game DLL are implemented.
// Sentences are indices into a table the game DLL owns; DSP presets and
// soundscapes are the engine's mixer, which this is not. Those stay inherited
// and inert rather than faked.
//-----------------------------------------------------------------------------
class CEngineSoundWiiU : public CEngineSoundStubs
{
public:
    virtual ~CEngineSoundWiiU() {}

    virtual bool PrecacheSound( const char *pSample, bool bPreload,
                                bool bIsUISound ) override
    {
        if ( !pSample || !pSample[0] )
            return false;

        // Preload only when asked. gameui precaches its whole UI sound list at
        // start-up and most of it is never played; reading every one of those
        // files off the SD card would add to a boot time that is already the
        // slowest thing here. Without bPreload this answers "yes, that is a
        // sound I can play" and loads it on first use.
        if ( bPreload )
            return snd::Precache( pSample );

        return true;
    }

    virtual bool IsSoundPrecached( const char *pSample ) override
    {
        return snd::IsPrecached( pSample );
    }

    virtual void PrefetchSound( const char *pSample ) override
    {
        snd::Precache( pSample );
    }

    // The two EmitSound overloads differ only in how the caller spells
    // attenuation: one passes it directly, the other passes a soundlevel in
    // decibels. Valve's own conversion is in soundflags.h, and using it rather
    // than a second guess keeps the two paths at the same loudness.
    virtual void EmitSound( IRecipientFilter &filter, int iEntIndex,
                            int iChannel, const char *pSample, float flVolume,
                            float flAttenuation, int iFlags, int iPitch,
                            int iSpecialDSP, const Vector *pOrigin,
                            const Vector *pDirection,
                            CUtlVector< Vector > *pUtlVecOrigins,
                            bool bUpdatePositions, float soundtime,
                            int speakerentity ) override
    {
        if ( !pSample )
            return;

        if ( pOrigin )
            m_nLastGuid = snd::PlayAt( pSample, flVolume, flAttenuation,
                                       *pOrigin );
        else
            m_nLastGuid = snd::Play( pSample, flVolume );
    }

    virtual void EmitSound( IRecipientFilter &filter, int iEntIndex,
                            int iChannel, const char *pSample, float flVolume,
                            soundlevel_t iSoundlevel, int iFlags, int iPitch,
                            int iSpecialDSP, const Vector *pOrigin,
                            const Vector *pDirection,
                            CUtlVector< Vector > *pUtlVecOrigins,
                            bool bUpdatePositions, float soundtime,
                            int speakerentity ) override
    {
        EmitSound( filter, iEntIndex, iChannel, pSample, flVolume,
                   SNDLVL_TO_ATTN( iSoundlevel ), iFlags, iPitch, iSpecialDSP,
                   pOrigin, pDirection, pUtlVecOrigins, bUpdatePositions,
                   soundtime, speakerentity );
    }

    virtual void EmitAmbientSound( const char *pSample, float flVolume,
                                   int iPitch, int flags,
                                   float soundtime ) override
    {
        if ( pSample )
            m_nLastGuid = snd::Play( pSample, flVolume );
    }

    virtual void StopSound( int iEntIndex, int iChannel,
                            const char *pSample ) override
    {
        if ( pSample )
            snd::Stop( pSample );
    }

    virtual void StopAllSounds( bool bClearBuffers ) override
    {
        snd::StopAll();
    }

    virtual float GetSoundDuration( const char *pSample ) override
    {
        return snd::Duration( pSample );
    }

    virtual int GetGuidForLastSoundEmitted() override
    {
        return m_nLastGuid;
    }

    virtual bool IsSoundStillPlaying( int guid ) override
    {
        return snd::IsPlaying( guid );
    }

    virtual void StopSoundByGuid( int guid ) override
    {
        snd::StopByGuid( guid );
    }

private:
    int m_nLastGuid = 0;
};

static CEngineSoundWiiU g_EngineSound;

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

//-----------------------------------------------------------------------------
// The four interfaces above, by version string.
//
// HL2U: not registered through InterfaceReg. nilusr_engine registers the
// real one under the same version string, and the engine is the authority for
// that string (docs/ENGINE_BRINGUP.md sections 3.4 and 9.13). gameui reaches
// this object through FindPortInterface (engine_host.h), which the factory
// StartGameUI hands it consults before the global one.
//-----------------------------------------------------------------------------
void *FindMiscInterface( const char *pszVersion )
{
    if ( !V_strcmp( pszVersion, VENGINE_GAMEUIFUNCS_VERSION ) )
        return static_cast< IGameUIFuncs * >( &g_GameUIFuncs );
    if ( !V_strcmp( pszVersion, XBOXSYSTEM_INTERFACE_VERSION ) )
        return static_cast< IXboxSystem * >( &g_XboxSystem );
    if ( !V_strcmp( pszVersion, IENGINESOUND_CLIENT_INTERFACE_VERSION ) )
        return static_cast< IEngineSound * >( &g_EngineSound );
    if ( !V_strcmp( pszVersion, VENGINE_MATCHMAKING_VERSION ) )
        return static_cast< IMatchmaking * >( &g_Matchmaking );
    return NULL;
}

//-----------------------------------------------------------------------------
void SetGameUIFuncsResolution( int nWide, int nTall )
{
    g_GameUIFuncs.SetResolution( nWide, nTall );
}

} // namespace enginehost
