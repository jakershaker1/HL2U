#include "gamepadui_interface.h"
#include "gamepadui_basepanel.h"
#include "gamepadui_mainmenu.h"

#include "vgui/ILocalize.h"

// memdbgon must be the last include file in a .cpp file!!!
#include "tier0/memdbgon.h"

#if defined( __WIIU__ )
// HL2U: which menus to use. In the options of both of them.
ConVar hl2u_gamepadui( "hl2u_gamepadui", "1", FCVAR_ARCHIVE,
    "Menus: 1 = made for the controller and the GamePad's screen, 0 = the classic PC ones" );

bool HL2U_ClassicOptionsOpen();     // gameui/BasePanel.cpp
#else
static CDllDemandLoader s_GameUI( "GameUI" );
#endif

EXPOSE_SINGLE_INTERFACE_GLOBALVAR( GamepadUI, IGamepadUI, GAMEPADUI_INTERFACE_VERSION, GamepadUI::GetInstance() );

GamepadUI *GamepadUI::s_pGamepadUI = NULL;

GamepadUI& GamepadUI::GetInstance()
{
    if ( !s_pGamepadUI )
        s_pGamepadUI = new GamepadUI;

    return *s_pGamepadUI;
}

void GamepadUI::Initialize( CreateInterfaceFn factory )
{
#if !defined( __WIIU__ ) // one executable: connected and registered already
    ConnectTier1Libraries( &factory, 1 );
    ConnectTier2Libraries( &factory, 1 );
    ConVar_Register( FCVAR_CLIENTDLL );
    ConnectTier3Libraries( &factory, 1 );
#endif

    m_pEngineClient           = (IVEngineClient*)         factory( VENGINE_CLIENT_INTERFACE_VERSION, NULL );
    m_pEngineSound            = (IEngineSound*)           factory( IENGINESOUND_CLIENT_INTERFACE_VERSION, NULL );
    m_pEngineVGui             = (IEngineVGui*)            factory( VENGINE_VGUI_VERSION, NULL );
    m_pGameUIFuncs            = (IGameUIFuncs*)           factory( VENGINE_GAMEUIFUNCS_VERSION, NULL );
    m_pMaterialSystem         = (IMaterialSystem*)        factory( MATERIAL_SYSTEM_INTERFACE_VERSION, NULL );
    m_pMaterialSystemSurface  = (IMatSystemSurface*)      factory( MAT_SYSTEM_SURFACE_INTERFACE_VERSION, NULL );
    m_pRenderView             = (IVRenderView*)           factory( VENGINE_RENDERVIEW_INTERFACE_VERSION, NULL );
    m_pSoundEmitterSystemBase = (ISoundEmitterSystemBase*)factory( SOUNDEMITTERSYSTEM_INTERFACE_VERSION, NULL );

#if defined( __WIIU__ )
    m_pGameUI = (IGameUI*) factory( GAMEUI_INTERFACE_VERSION, NULL );
    if ( !m_pEngineClient )
        return;
#else
    CreateInterfaceFn gameuiFactory = s_GameUI.GetFactory();
    if ( gameuiFactory )
        m_pGameUI = (IGameUI*) gameuiFactory( GAMEUI_INTERFACE_VERSION, NULL );
#endif

    m_pAchievementMgr = (IAchievementMgr*) m_pEngineClient->GetAchievementMgr();

    bool bFailed = !m_pEngineClient           ||
                   !m_pEngineSound            ||
                   !m_pEngineVGui             ||
                   !m_pGameUIFuncs            ||
                   !m_pMaterialSystem         ||
                   !m_pMaterialSystemSurface  ||
                   !m_pRenderView             ||
                   !m_pSoundEmitterSystemBase ||
#if !defined( __WIIU__ ) // no Steam, no achievements page
                   !m_pAchievementMgr         ||
#endif
                   !m_pGameUI;
    if ( bFailed )
    {
        GamepadUI_Log( "GamepadUI::Initialize() failed to get necessary interfaces.\n" );
        return;
    }

    g_pVGuiLocalize->AddFile( "resource/gameui_%language%.txt", "GAME", true );
    g_pVGuiLocalize->AddFile( "resource/deck_%language%.txt", "GAME", true );

#ifdef HL2_RETAIL // not necessary on SDK2013 (Madi)
    SteamAPI_InitSafe();
    SteamAPI_SetTryCatchCallbacks( false );
    m_SteamAPIContext.Init();
#endif // HL2_RETAIL

#if defined( __WIIU__ )
    m_bInitialized = true;
    SetActive( hl2u_gamepadui.GetBool() );
#else
    m_pBasePanel = new GamepadUIBasePanel( GetRootVPanel() );
    if ( !m_pBasePanel )
    {
        GamepadUI_Log( "Failed to create BasePanel.\n" );
        return;
    }

    GamepadUI_Log( "Overriding menu.\n" );

    m_pGameUI->SetMainMenuOverride( GetBaseVPanel() );

    m_pAnimationController = new vgui::AnimationController( m_pBasePanel );
    m_pAnimationController->SetProportional( false );

    GetMainMenu()->Activate();
#endif
}

#if defined( __WIIU__ )
void GamepadUI::SetActive( bool bActive )
{
    if ( !m_bInitialized || bActive == ( m_pBasePanel != NULL ) )
        return;

    if ( bActive )
    {
        UpdateScreenRatio();
        m_pBasePanel = new GamepadUIBasePanel( GetRootVPanel() );
        m_pGameUI->SetMainMenuOverride( GetBaseVPanel() );
        m_pAnimationController = new vgui::AnimationController( m_pBasePanel );
        m_pAnimationController->SetProportional( false );
        GetMainMenu()->Activate();
        // The classic Options page may still hold the focus that sets these.
        ResetToMainMenuGradients();
    }
    else
    {
        // Takes the main menu, any open page and the animation controller with it.
        GamepadUIBasePanel *pOld = m_pBasePanel;
        m_pBasePanel = NULL;
        m_pAnimationController = NULL;
        pOld->SetVisible( false );
        pOld->MarkForDeletion();
        m_pGameUI->SetMainMenuOverride( 0 );
    }
    GamepadUI_Log( "HL2U: %s menus\n", bActive ? "gamepad" : "classic" );
}
#endif

void GamepadUI::Shutdown()
{
#if defined( __WIIU__ )
    m_bInitialized = false;
#endif
    if ( m_pGameUI )
        m_pGameUI->SetMainMenuOverride( 0 );

    if ( m_pBasePanel )
        m_pBasePanel->DeletePanel();
    m_pBasePanel = NULL;
    m_pAnimationController = NULL;

#ifdef HL2_RETAIL // not necessary on SDK2013 (Madi)
    m_SteamAPIContext.Clear();
#endif

#if !defined( __WIIU__ )
    ConVar_Unregister();
    DisconnectTier3Libraries();
    DisconnectTier2Libraries();
    DisconnectTier1Libraries();
#endif
}


void GamepadUI::OnUpdate( float flFrametime )
{
#if defined( __WIIU__ )
    // The classic Options dialog closes before its menu is taken away.
    if ( hl2u_gamepadui.GetBool() != ( m_pBasePanel != NULL ) && !HL2U_ClassicOptionsOpen() )
        SetActive( hl2u_gamepadui.GetBool() );
#endif
    if ( m_pAnimationController )
        m_pAnimationController->UpdateAnimations( GetTime() );
}

void GamepadUI::OnLevelInitializePreEntity()
{
}

void GamepadUI::OnLevelInitializePostEntity()
{
    if ( !m_pBasePanel )
        return;

    m_pBasePanel->OnMenuStateChanged();
    GetMainMenu()->OnMenuStateChanged();
}

void GamepadUI::OnLevelShutdown()
{
    if ( !m_pBasePanel )
        return;

    if ( m_pAnimationController )
    {
        m_pAnimationController->UpdateAnimations( GetTime() );
        m_pAnimationController->RunAllAnimationsToCompletion();
    }

    m_pBasePanel->OnMenuStateChanged();
    GetMainMenu()->OnMenuStateChanged();
}

void GamepadUI::VidInit()
{
    UpdateScreenRatio();

    if ( m_pBasePanel )
        m_pBasePanel->InvalidateLayout( false, true );
}

void GamepadUI::UpdateScreenRatio()
{
    int w, h;
    vgui::surface()->GetScreenSize( w, h );

    Assert( w != 0 && h != 0 );

    // Scale elements proportional to the aspect ratio's distance from 16:10
    const float flDefaultInvAspect = 0.625f;
    float flInvAspectRatio = ((float)h) / ((float)w);

    if (flInvAspectRatio != flDefaultInvAspect)
    {
        m_flScreenRatio = 1.0f - (flInvAspectRatio - flDefaultInvAspect);
    }
    else
    {
        m_flScreenRatio = 1.0f;
    }
}


bool GamepadUI::IsInLevel() const
{
	const char *pLevelName = m_pEngineClient->GetLevelName();
    return pLevelName && *pLevelName && !m_pEngineClient->IsLevelMainMenuBackground();
}

bool GamepadUI::IsInBackgroundLevel() const
{
	const char *pLevelName = m_pEngineClient->GetLevelName();
    return pLevelName && *pLevelName && m_pEngineClient->IsLevelMainMenuBackground();
}

bool GamepadUI::IsInMultiplayer() const
{
    return IsInLevel() && m_pEngineClient->GetMaxClients() > 1;
}

bool GamepadUI::IsGamepadUIVisible() const
{
    return !IsInLevel() || IsInBackgroundLevel();
}


void GamepadUI::ResetToMainMenuGradients()
{
    if ( GetMainMenu() )
        GetMainMenu()->UpdateGradients();
}

vgui::VPANEL GamepadUI::GetRootVPanel() const
{
    return m_pEngineVGui->GetPanel( PANEL_GAMEUIDLL );
}

vgui::Panel *GamepadUI::GetBasePanel() const
{
    return m_pBasePanel;
}

vgui::VPANEL GamepadUI::GetBaseVPanel() const
{
    return m_pBasePanel ? m_pBasePanel->GetVPanel() : 0;
}

vgui::Panel *GamepadUI::GetMainMenuPanel() const
{
    return m_pBasePanel ? m_pBasePanel->GetMainMenuPanel() : NULL;
}

vgui::VPANEL GamepadUI::GetMainMenuVPanel() const
{
    return GetMainMenuPanel() ? GetMainMenuPanel()->GetVPanel() : 0;
}

GamepadUIMainMenu* GamepadUI::GetMainMenu() const
{
    return static_cast<GamepadUIMainMenu*>( GetMainMenuPanel() );
}
