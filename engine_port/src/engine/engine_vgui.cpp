//=============================================================================
// engine_vgui.cpp - IEngineVGui, and the panel layer tree gameui lives in.
//
// Modelled on the engine's own CEngineVGui (engine/vgui_baseui_interface.cpp),
// because gameui is written against that shape and nothing else:
//
//   surface embedded panel
//     staticPanel                     paints nothing itself, owns Z order
//       staticClientDLLPanel     Z 25
//       staticEngineToolsPanel   Z 75
//       staticGameUIPanel        Z 100   <- gameui parents CBasePanel here
//       staticGameDLLPanel       Z 135
//
// Only the GameUI layer carries anything today. The others exist because
// IEngineVGui::GetPanel is a total function over VGuiPanel_t - returning 0 for
// a layer gameui or a future client DLL asks for produces a panel parented to
// nothing, which lays out at 0x0 and simply never appears. That failure is
// silent, and the whole point of the layer tree is that Z order is decided in
// one place rather than by construction order.
//=============================================================================

#include "engine_host.h"

#include <vgui/ISurface.h>
#include <vgui/IPanel.h>
#include <vgui/IVGui.h>
#include <vgui/Cursor.h>
#include <vgui_controls/Controls.h>
#include <vgui_controls/Panel.h>
#include <vgui_controls/EditablePanel.h>

#include "ienginevgui.h"
#include "tier1/interface.h"
#include "tier1/convar.h"
#include "tier1/strtools.h"
#include "tier0/dbg.h"

//-----------------------------------------------------------------------------
// Two ConVars vgui_controls requires. The engine owns them
// (engine/vgui_basepanel.cpp, decayed per tick in CBasePanel::OnTick).
//
// They are not optional and not cosmetic. vgui_controls looks both up with
// ConVarRef and treats "not found" as "unlocked", which for
// vgui_nav_lock_default_button is exactly backwards: it is the only thing that
// terminates this ping-pong between a focused button and its parent panel
// (Panel.cpp:3085, EditablePanel.cpp:116):
//
//   Button::OnKeyCodePressed navigates, then posts KeyCodePressed up to its
//   parent -> EditablePanel::OnKeyCodePressed sees a current default button
//   and posts KeyCodePressed straight back down to it -> repeat.
//
// Both land in vgui's secondary queue, which CVGui::DispatchMessages drains to
// empty before returning, so the frame never ends. The only symptom is that
// the log stops - no warning, no crash, no Cemu crash report. This was
// diagnosed once already against a port-owned menu; gameui drives exactly the
// same vgui_controls navigation code, so it would hang in exactly the same
// place.
//
// HL2U: this file used to define both, as the port's stand-in for the engine.
// nilusr_engine is linked now (docs/ENGINE_BRINGUP.md section 9.13), so the
// port yields and uses vgui_basepanel.cpp's: same names, same "0" default,
// same FCVAR_DEVELOPMENTONLY. Nothing ticks the engine's CBasePanel yet, so
// DecayNavLocks below still does the per-frame decay - on the engine's
// objects. It goes when the engine's own CBasePanel::OnTick runs (task 10).
//-----------------------------------------------------------------------------
extern ConVar vgui_nav_lock;
extern ConVar vgui_nav_lock_default_button;

namespace enginehost
{

//-----------------------------------------------------------------------------
// One step per frame, as CBasePanel::OnTick does in the engine. Without it a
// single press navigates forever; with it, a held direction advances one menu
// item at a time rather than sixty.
//-----------------------------------------------------------------------------
void DecayNavLocks()
{
    if ( vgui_nav_lock.GetInt() > 0 )
        vgui_nav_lock.SetValue( vgui_nav_lock.GetInt() - 1 );

    if ( vgui_nav_lock_default_button.GetInt() > 0 )
        vgui_nav_lock_default_button.SetValue(
            vgui_nav_lock_default_button.GetInt() - 1 );
}


//-----------------------------------------------------------------------------
// One layer. EditablePanel rather than Panel because the client DLL and gameui
// both expect to be able to load control settings against their layer.
//-----------------------------------------------------------------------------
class CEngineLayerPanel : public vgui::EditablePanel
{
    typedef vgui::EditablePanel BaseClass;

public:
    CEngineLayerPanel( vgui::Panel *pParent, const char *pszName )
        : BaseClass( pParent, pszName )
    {
    }

    // The engine's CEnginePanel does exactly this. Layers are containers: they
    // must never eat a press on their way to whatever is inside them.
    virtual vgui::VPANEL IsWithinTraverse( int x, int y, bool traversePopups )
    {
        vgui::VPANEL retval = BaseClass::IsWithinTraverse( x, y, traversePopups );
        if ( retval == GetVPanel() )
            return 0;
        return retval;
    }
};

namespace
{

vgui::Panel       *g_pStaticPanel      = NULL;
CEngineLayerPanel *g_pGameUIPanel      = NULL;
CEngineLayerPanel *g_pClientDLLPanel   = NULL;
CEngineLayerPanel *g_pToolsPanel       = NULL;
CEngineLayerPanel *g_pGameDLLPanel     = NULL;
CEngineLayerPanel *g_pClientToolsPanel = NULL;

bool g_bGameUIVisible = false;

//-----------------------------------------------------------------------------
// Build one layer with the engine's settings for it: painted by its children
// only, no border, no background, no cursor of its own.
//-----------------------------------------------------------------------------
CEngineLayerPanel *MakeLayer( vgui::Panel *pParent, const char *pszName,
                              int nWide, int nTall, int nZPos, bool bVisible )
{
    CEngineLayerPanel *pPanel = new CEngineLayerPanel( pParent, pszName );
    pPanel->SetBounds( 0, 0, nWide, nTall );
    pPanel->SetPaintBorderEnabled( false );
    pPanel->SetPaintBackgroundEnabled( false );
    pPanel->SetPaintEnabled( false );
    pPanel->SetVisible( bVisible );
    pPanel->SetCursor( vgui::dc_none );
    pPanel->SetZPos( nZPos );
    return pPanel;
}

} // namespace

//-----------------------------------------------------------------------------
// The interface itself.
//-----------------------------------------------------------------------------
class CEngineVGuiWiiU : public IEngineVGui
{
public:
    virtual ~CEngineVGuiWiiU() {}

    virtual vgui::VPANEL GetPanel( VGuiPanel_t type ) override
    {
        switch ( type )
        {
        case PANEL_ROOT:             return g_pStaticPanel      ? g_pStaticPanel->GetVPanel()      : 0;
        case PANEL_GAMEUIDLL:        return g_pGameUIPanel      ? g_pGameUIPanel->GetVPanel()      : 0;
        case PANEL_CLIENTDLL:        return g_pClientDLLPanel   ? g_pClientDLLPanel->GetVPanel()   : 0;
        case PANEL_TOOLS:            return g_pToolsPanel       ? g_pToolsPanel->GetVPanel()       : 0;
        case PANEL_GAMEDLL:          return g_pGameDLLPanel     ? g_pGameDLLPanel->GetVPanel()     : 0;
        case PANEL_CLIENTDLL_TOOLS:  return g_pClientToolsPanel ? g_pClientToolsPanel->GetVPanel() : 0;

        // In the engine this is a separate in-game layer cropped to the 3D
        // viewport. There is no viewport cropping here yet, so it shares the
        // client DLL layer rather than returning 0 - a panel parented to
        // nothing lays out at 0x0 and never draws, with nothing to say why.
        case PANEL_INGAMESCREENS:    return g_pClientDLLPanel   ? g_pClientDLLPanel->GetVPanel()   : 0;
        }
        return 0;
    }

    virtual bool IsGameUIVisible() override
    {
        return g_bGameUIVisible;
    }
};

static CEngineVGuiWiiU g_EngineVGui;

// HL2U: not registered through InterfaceReg. nilusr_engine registers the
// real one under the same version string, and the engine is the authority for
// that string (docs/ENGINE_BRINGUP.md sections 3.4 and 9.13). gameui reaches
// this object through FindPortInterface (engine_host.h), which the factory
// StartGameUI hands it consults before the global one.
void *FindVGuiInterface( const char *pszVersion )
{
    if ( !V_strcmp( pszVersion, VENGINE_VGUI_VERSION ) )
        return static_cast< IEngineVGui * >( &g_EngineVGui );
    return NULL;
}

//-----------------------------------------------------------------------------
bool CreatePanelLayers( int nScreenWide, int nScreenTall )
{
    if ( g_pStaticPanel )
        return true;

    if ( !vgui::surface() )
    {
        Warning( "HL2U: enginehost: no vgui surface; panel layers not built\n" );
        return false;
    }

    vgui::VPANEL hEmbedded = vgui::surface()->GetEmbeddedPanel();
    if ( !hEmbedded )
    {
        Warning( "HL2U: enginehost: surface has no embedded panel; panel "
                 "layers not built\n" );
        return false;
    }

    // The root of the engine's tree. Parented to the surface's embedded panel,
    // which is what PaintTraverseEx walks from.
    g_pStaticPanel = new vgui::Panel( NULL, "staticPanel" );
    g_pStaticPanel->SetBounds( 0, 0, nScreenWide, nScreenTall );
    g_pStaticPanel->SetPaintBorderEnabled( false );
    g_pStaticPanel->SetPaintBackgroundEnabled( false );
    g_pStaticPanel->SetPaintEnabled( false );
    g_pStaticPanel->SetVisible( true );
    g_pStaticPanel->SetCursor( vgui::dc_none );
    g_pStaticPanel->SetZPos( 0 );
    g_pStaticPanel->SetParent( hEmbedded );

    // Z values are the engine's, not invented here. They decide, for instance,
    // that the game DLL's panels draw over the menu, which is what makes a
    // loading screen work.
    g_pClientDLLPanel   = MakeLayer( g_pStaticPanel, "staticClientDLLPanel",
                                     nScreenWide, nScreenTall, 25,  true );
    g_pToolsPanel       = MakeLayer( g_pStaticPanel, "staticEngineToolsPanel",
                                     nScreenWide, nScreenTall, 75,  false );
    g_pGameUIPanel      = MakeLayer( g_pStaticPanel, "GameUI Panel",
                                     nScreenWide, nScreenTall, 100, true );
    g_pGameDLLPanel     = MakeLayer( g_pStaticPanel, "staticGameDLLPanel",
                                     nScreenWide, nScreenTall, 135, false );
    g_pClientToolsPanel = MakeLayer( g_pStaticPanel, "staticClientDLLToolsPanel",
                                     nScreenWide, nScreenTall, 130, false );

    // The game DLL layer never takes keyboard focus on its own; popups inside
    // it opt back in. Same as the engine.
    g_pGameDLLPanel->SetKeyBoardInputEnabled( false );

    Msg( "HL2U: enginehost: panel layers built (%dx%d)\n",
         nScreenWide, nScreenTall );
    return true;
}

//-----------------------------------------------------------------------------
void SetScreenSizeInternal( int nWide, int nTall )
{
    if ( g_pStaticPanel )
        g_pStaticPanel->SetSize( nWide, nTall );
    if ( g_pGameUIPanel )
        g_pGameUIPanel->SetSize( nWide, nTall );
    if ( g_pClientDLLPanel )
        g_pClientDLLPanel->SetSize( nWide, nTall );
    if ( g_pToolsPanel )
        g_pToolsPanel->SetSize( nWide, nTall );
    if ( g_pGameDLLPanel )
        g_pGameDLLPanel->SetSize( nWide, nTall );
    if ( g_pClientToolsPanel )
        g_pClientToolsPanel->SetSize( nWide, nTall );
}

//-----------------------------------------------------------------------------
void SetGameUIVisibleInternal( bool bVisible )
{
    g_bGameUIVisible = bVisible;

    // Hiding gameui means hiding its layer. CBasePanel::OnGameUIHidden does
    // NOT hide itself - it only forwards a message to the options dialog - so
    // the engine is what actually takes the menu off screen. Without this the
    // menu stays visible and keeps taking input after being "hidden", which is
    // exactly what the first run did: START issued unpause and the menu
    // carried on responding.
    if ( g_pGameUIPanel )
        g_pGameUIPanel->SetVisible( bVisible );
}

bool IsGameUIVisible()
{
    return g_bGameUIVisible;
}

} // namespace enginehost
