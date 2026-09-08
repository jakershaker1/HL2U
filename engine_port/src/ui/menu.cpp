//=============================================================================
// menu.cpp - the port's main menu, built on vgui_controls.
//
// The point of this file is how little of it there is. Navigation, focus and
// activation are Valve's, in Panel.cpp and Button.cpp, and they were already
// correct for a GamePad - HL2 shipped on the 360. What was missing was
// upstream of them, in three places, all of which are fixed rather than
// worked around:
//
//   1. Nothing called ISurface::RunFrame(), which is what drains
//      IInputSystem's event queue into vgui (main.cpp).
//   2. Nothing called ISurface::SetPanelForInput(), so vgui's input context
//      had no root panel and CalculateNewKeyFocus() could never hand focus to
//      anything (main.cpp).
//   3. The Wii U input system reported the sticks as axes only. vgui navigates
//      on KEY_XSTICK1_UP and friends, which are button codes
//      (inputsystem_wiiu.cpp).
//
// With those three, a stock vgui::Button responds to the GamePad with no
// translation layer at all. That is the result worth having: it means gameui,
// when it compiles, works for the same reason - and if it does not, the fault
// is in gameui rather than underneath it.
//=============================================================================

#include "menu.h"

#include "../world/bsp_probe.h"
#include "../world/bsp_load.h"

#include <vgui/ISurface.h>
#include <vgui/IScheme.h>
#include <vgui/IInput.h>
#include <vgui/IVGui.h>
#include <vgui_controls/Controls.h>
#include <vgui_controls/EditablePanel.h>
#include <vgui_controls/Button.h>
#include <vgui_controls/Label.h>

#include "inputsystem/iinputsystem.h"
#include "tier2/tier2.h"
#include "tier0/dbg.h"
#include "tier1/strtools.h"
#include "tier1/utlstring.h"
#include "tier1/utlvector.h"

using namespace vgui;

namespace ui
{

namespace
{

//-----------------------------------------------------------------------------
// The map list is capped. A stock HL2 install carries around eighty maps; a
// column of eighty buttons is taller than the screen and slower to walk than
// it is worth. The list is smallest-first, and the small ones are the ones to
// bring up on (docs/WORLD.md section 11).
//-----------------------------------------------------------------------------
const int kMaxMapButtons = 14;

char g_szMapRequest[64] = { 0 };
bool g_bMenuVisible     = true;

//-----------------------------------------------------------------------------
// Live GamePad state, read straight from IInputSystem.
//
// This exists because "the menu did not move" has two very different causes -
// the pad is not being read, or it is being read and vgui is not receiving it -
// and they need different fixes. The readout sits upstream of vgui entirely,
// so it separates them on sight: numbers that move while the menu does not
// means the event path is broken; numbers that do not move means the VPAD read
// is.
//
// It also closes the outstanding item from docs/WORLD.md section 8. Phase 6
// built the camera against the stick and shipped it unverified, because
// nothing on screen showed what the stick was reporting. This shows it.
//-----------------------------------------------------------------------------
class CInputReadout : public Panel
{
    DECLARE_CLASS_SIMPLE( CInputReadout, Panel );

public:
    CInputReadout( Panel *pParent )
        : BaseClass( pParent, "HL2UInputReadout" )
        , m_hFont( INVALID_FONT )
    {
        SetPaintBackgroundEnabled( true );
        SetBgColor( Color( 0, 0, 0, 160 ) );
        SetKeyBoardInputEnabled( false );
        SetMouseInputEnabled( false );
    }

    virtual void ApplySchemeSettings( IScheme *pScheme )
    {
        BaseClass::ApplySchemeSettings( pScheme );
        if ( !pScheme )
            return;

        m_hFont = pScheme->GetFont( "DefaultVerySmall" );
        if ( m_hFont == INVALID_FONT )
            m_hFont = pScheme->GetFont( "Default" );
        if ( m_hFont == INVALID_FONT && pScheme->GetFontCount() > 0 )
            m_hFont = pScheme->GetFontAtIndex( 0 );
    }

    virtual void Paint()
    {
        if ( m_hFont == INVALID_FONT || !g_pInputSystem )
            return;

        char szLine[256];

        // Raw axis values, in the -32768..32767 range the rest of Source
        // expects. Printed unscaled and without a deadzone on purpose: this is
        // the number the camera and in_joystick.cpp actually receive, and a
        // readout that had already been massaged would agree with the stick
        // while disagreeing with them.
        V_snprintf( szLine, sizeof( szLine ),
                    "L %6d %6d    R %6d %6d",
                    g_pInputSystem->GetAnalogValue( JOYSTICK_AXIS( 0, JOY_AXIS_X ) ),
                    g_pInputSystem->GetAnalogValue( JOYSTICK_AXIS( 0, JOY_AXIS_Y ) ),
                    g_pInputSystem->GetAnalogValue( JOYSTICK_AXIS( 0, JOY_AXIS_U ) ),
                    g_pInputSystem->GetAnalogValue( JOYSTICK_AXIS( 0, JOY_AXIS_R ) ) );
        DrawLine( 8, 6, szLine, Color( 180, 220, 255, 255 ) );

        // Whatever is held, by name. IsButtonDown reports the state
        // IInputSystem keeps, not the event queue, so a button that lights up
        // here while the menu stays put localises the fault to the event path.
        static const struct { ButtonCode_t code; const char *pszName; } kButtons[] =
        {
            { KEY_XBUTTON_A, "A" },        { KEY_XBUTTON_B, "B" },
            { KEY_XBUTTON_X, "X" },        { KEY_XBUTTON_Y, "Y" },
            { KEY_XBUTTON_UP, "up" },      { KEY_XBUTTON_DOWN, "down" },
            { KEY_XBUTTON_LEFT, "left" },  { KEY_XBUTTON_RIGHT, "right" },
            { KEY_XBUTTON_LEFT_SHOULDER, "L" },
            { KEY_XBUTTON_RIGHT_SHOULDER, "R" },
            { KEY_XBUTTON_LTRIGGER, "ZL" }, { KEY_XBUTTON_RTRIGGER, "ZR" },
            { KEY_XBUTTON_START, "plus" }, { KEY_XBUTTON_BACK, "minus" },
            { KEY_XBUTTON_STICK1, "L3" },  { KEY_XBUTTON_STICK2, "R3" },
            // The synthesised ones. These lighting up is what proves the
            // stick-to-button translation, which is what the menu navigates
            // on - the axis numbers above say nothing about it.
            { KEY_XSTICK1_UP, "s1up" },    { KEY_XSTICK1_DOWN, "s1dn" },
            { KEY_XSTICK1_LEFT, "s1lf" },  { KEY_XSTICK1_RIGHT, "s1rt" },
        };

        char szHeld[256];
        szHeld[0] = 0;
        for ( int i = 0; i < (int)( sizeof( kButtons ) / sizeof( kButtons[0] ) ); ++i )
        {
            if ( !g_pInputSystem->IsButtonDown( kButtons[i].code ) )
                continue;
            if ( szHeld[0] )
                V_strncat( szHeld, " ", sizeof( szHeld ) );
            V_strncat( szHeld, kButtons[i].pszName, sizeof( szHeld ) );
        }

        V_snprintf( szLine, sizeof( szLine ), "held: %s",
                    szHeld[0] ? szHeld : "-" );
        DrawLine( 8, 24, szLine, Color( 255, 255, 255, 255 ) );
    }

private:
    void DrawLine( int x, int y, const char *pszText, Color color )
    {
        // ISurface draws wide characters only, and the readout is ASCII by
        // construction, so this is a widen rather than a conversion.
        wchar_t wsz[256];
        int i = 0;
        for ( ; pszText[i] && i < 255; ++i )
            wsz[i] = (wchar_t)(unsigned char)pszText[i];
        wsz[i] = 0;

        surface()->DrawSetTextFont( m_hFont );
        surface()->DrawSetTextColor( color );
        surface()->DrawSetTextPos( x, y );
        surface()->DrawPrintText( wsz, i );
    }

    HFont m_hFont;
};

//-----------------------------------------------------------------------------
// The menu itself.
//
// A popup, which is not cosmetic. CInputSystem::CalculateNewKeyFocus takes the
// topmost visible popup as the panel that owns key focus and asks it - through
// EditablePanel::GetCurrentKeyFocus - which of its children is focused. A
// non-popup menu would leave focus on the root panel, which is a bare
// vgui::Panel with no nav links, and every press would land there and do
// nothing.
//-----------------------------------------------------------------------------
class CMainMenu : public EditablePanel
{
    DECLARE_CLASS_SIMPLE( CMainMenu, EditablePanel );

public:
    CMainMenu( VPANEL hParent, HScheme hScheme, IFileSystem *pFileSystem );

    virtual void OnCommand( const char *pszCommand );
    virtual void PerformLayout();
    virtual void ApplySchemeSettings( IScheme *pScheme );

    void SetStatus( const char *pszText );
    void RefreshStatus();
    void FocusFirstItem();

    CInputReadout *Readout() { return m_pReadout; }

private:
    Button *AddItem( const char *pszName, const char *pszText,
                     const char *pszCommand );

    Label                 *m_pTitle;
    Label                 *m_pHint;
    Label                 *m_pStatus;
    CInputReadout         *m_pReadout;
    CUtlVector< Button * > m_Items;
};

CMainMenu *g_pMenu = NULL;

//-----------------------------------------------------------------------------
CMainMenu::CMainMenu( VPANEL hParent, HScheme hScheme, IFileSystem *pFileSystem )
    : BaseClass( NULL, "HL2UMainMenu" )
    , m_pTitle( NULL )
    , m_pHint( NULL )
    , m_pStatus( NULL )
    , m_pReadout( NULL )
{
    SetParent( hParent );
    if ( hScheme != 0 )
    {
        SetScheme( hScheme );
    }

    MakePopup( false );
    SetKeyBoardInputEnabled( true );
    SetMouseInputEnabled( false );
    SetPaintBackgroundEnabled( true );
    SetBgColor( Color( 12, 16, 22, 235 ) );

    m_pTitle = new Label( this, "Title", "HALF-LIFE 2   Wii U" );
    m_pHint  = new Label( this, "Hint",
                          "d-pad or left stick to move, A to select, + to hide" );
    m_pStatus  = new Label( this, "Status", "" );
    m_pReadout = new CInputReadout( this );

    // The map list comes off the card rather than out of a table, so what the
    // menu offers is what is actually mounted. A hardcoded entry for a map
    // that is not there would report as a load failure and send anyone
    // debugging it into the loader.
    CUtlVector< CUtlString > maps;
    world::BspCollectMapNames( pFileSystem, maps );

    const int nShow = ( maps.Count() < kMaxMapButtons ) ? maps.Count()
                                                        : kMaxMapButtons;
    for ( int i = 0; i < nShow; ++i )
    {
        char szCommand[96];
        V_snprintf( szCommand, sizeof( szCommand ), "map %s", maps[i].Get() );

        char szName[64];
        V_snprintf( szName, sizeof( szName ), "Map%d", i );

        AddItem( szName, maps[i].Get(), szCommand );
    }

    AddItem( "Close", "Close menu", "close" );

    // Chain the items into a navigation ring. Valve's NavigateUp/NavigateDown
    // walk these links; wrapping at the ends means a stick held in one
    // direction cannot come to rest against a wall with nothing to say why.
    for ( int i = 0; i < m_Items.Count(); ++i )
    {
        Button *pPrev = m_Items[ ( i + m_Items.Count() - 1 ) % m_Items.Count() ];
        Button *pNext = m_Items[ ( i + 1 ) % m_Items.Count() ];
        m_Items[i]->SetNavUp( pPrev );
        m_Items[i]->SetNavDown( pNext );
    }

    if ( maps.Count() == 0 )
    {
        SetStatus( "no maps under maps/ - is the SD card mounted?" );
    }

    Msg( "HL2U: ui: menu built, %d map(s) found, %d item(s)\n",
         maps.Count(), m_Items.Count() );
}

//-----------------------------------------------------------------------------
Button *CMainMenu::AddItem( const char *pszName, const char *pszText,
                            const char *pszCommand )
{
    Button *pButton = new Button( this, pszName, pszText, this, pszCommand );
    pButton->SetContentAlignment( Label::a_west );
    pButton->SetTextInset( 12, 0 );

    // The armed colour is the only thing that says which item is selected.
    // There is no cursor on screen, so a list that all looks the same is a
    // menu that appears not to respond even while it navigates correctly.
    pButton->SetDefaultColor( Color( 190, 190, 190, 255 ), Color( 30, 36, 46, 255 ) );
    pButton->SetArmedColor( Color( 20, 20, 20, 255 ), Color( 240, 170, 60, 255 ) );
    pButton->SetDepressedColor( Color( 20, 20, 20, 255 ), Color( 255, 210, 120, 255 ) );
    pButton->SetPaintBackgroundEnabled( true );

    m_Items.AddToTail( pButton );
    return pButton;
}

//-----------------------------------------------------------------------------
void CMainMenu::ApplySchemeSettings( IScheme *pScheme )
{
    BaseClass::ApplySchemeSettings( pScheme );

    SetBgColor( Color( 12, 16, 22, 235 ) );

    if ( !pScheme )
        return;

    HFont hBody = pScheme->GetFont( "Default" );
    if ( hBody == INVALID_FONT && pScheme->GetFontCount() > 0 )
    {
        hBody = pScheme->GetFontAtIndex( 0 );
    }

    HFont hTitle = pScheme->GetFont( "DefaultLarge" );
    if ( hTitle == INVALID_FONT )
    {
        hTitle = hBody;
    }

    if ( m_pTitle )
    {
        m_pTitle->SetFont( hTitle );
        m_pTitle->SetFgColor( Color( 240, 170, 60, 255 ) );
    }
    if ( m_pHint )
    {
        m_pHint->SetFont( hBody );
        m_pHint->SetFgColor( Color( 150, 160, 170, 255 ) );
    }
    if ( m_pStatus )
    {
        m_pStatus->SetFont( hBody );
        m_pStatus->SetFgColor( Color( 200, 210, 220, 255 ) );
    }
    for ( int i = 0; i < m_Items.Count(); ++i )
    {
        m_Items[i]->SetFont( hBody );
    }
}

//-----------------------------------------------------------------------------
void CMainMenu::PerformLayout()
{
    BaseClass::PerformLayout();

    int nWide, nTall;
    GetSize( nWide, nTall );

    const int kMargin   = 24;
    const int kItemTall = 26;
    const int kItemGap  = 2;

    int y = kMargin;
    if ( m_pTitle )
    {
        m_pTitle->SetBounds( kMargin, y, nWide - 2 * kMargin, 30 );
        y += 34;
    }
    if ( m_pHint )
    {
        m_pHint->SetBounds( kMargin, y, nWide - 2 * kMargin, 20 );
        y += 26;
    }

    for ( int i = 0; i < m_Items.Count(); ++i )
    {
        m_Items[i]->SetBounds( kMargin, y, nWide - 2 * kMargin, kItemTall );
        y += kItemTall + kItemGap;
    }

    y += 8;
    if ( m_pStatus )
    {
        m_pStatus->SetBounds( kMargin, y, nWide - 2 * kMargin, 20 );
        y += 26;
    }
    if ( m_pReadout )
    {
        m_pReadout->SetBounds( kMargin, y, nWide - 2 * kMargin, 44 );
    }
}

//-----------------------------------------------------------------------------
void CMainMenu::OnCommand( const char *pszCommand )
{
    if ( !pszCommand )
        return;

    if ( !V_stricmp( pszCommand, "close" ) )
    {
        SetMenuVisible( false );
        return;
    }

    if ( !V_strnicmp( pszCommand, "map ", 4 ) )
    {
        V_strncpy( g_szMapRequest, pszCommand + 4, sizeof( g_szMapRequest ) );
        Msg( "HL2U: ui: map requested: '%s'\n", g_szMapRequest );

        SetStatus( "loading..." );

        // The menu stays up while the load runs. The load blocks the frame
        // loop for seconds and there is nothing else on screen during it; a
        // menu that vanished first would be indistinguishable from a hang.
        return;
    }

    BaseClass::OnCommand( pszCommand );
}

//-----------------------------------------------------------------------------
void CMainMenu::SetStatus( const char *pszText )
{
    if ( m_pStatus )
    {
        m_pStatus->SetText( pszText ? pszText : "" );
    }
}

//-----------------------------------------------------------------------------
void CMainMenu::RefreshStatus()
{
    const char *pszMap = world::LoadedMapName();

    char szStatus[160];
    if ( pszMap && pszMap[0] && world::WorldBrush() )
    {
        V_snprintf( szStatus, sizeof( szStatus ), "loaded: %s", pszMap );
    }
    else
    {
        V_strncpy( szStatus, "no map loaded", sizeof( szStatus ) );
    }
    SetStatus( szStatus );
}

//-----------------------------------------------------------------------------
void CMainMenu::FocusFirstItem()
{
    if ( m_Items.Count() > 0 )
    {
        // Button::NavigateTo arms the item and calls RequestFocus, which is
        // what drives EditablePanel's nav group - and so GetCurrentKeyFocus,
        // and so vgui's key focus. Without it the menu draws with nothing
        // selected and the first press has nowhere to land.
        m_Items[0]->NavigateTo();
    }
}

} // namespace

//-----------------------------------------------------------------------------
bool CreateMainMenu( VPANEL hRoot, HScheme hScheme, IFileSystem *pFileSystem )
{
    if ( g_pMenu )
        return true;

    if ( !hRoot )
    {
        Warning( "HL2U: ui: no root panel; menu not created\n" );
        return false;
    }

    g_pMenu = new CMainMenu( hRoot, hScheme, pFileSystem );

    int nScreenWide = 640, nScreenTall = 480;
    if ( surface() )
    {
        surface()->GetScreenSize( nScreenWide, nScreenTall );
    }

    // A left-hand column, deliberately not the whole screen: with a map loaded
    // the world keeps drawing beside it, and seeing both at once is what says
    // the menu is composited into the frame rather than replacing it.
    g_pMenu->SetBounds( 0, 0, ( nScreenWide * 45 ) / 100, nScreenTall );

    g_pMenu->SetVisible( g_bMenuVisible );
    g_pMenu->RefreshStatus();
    g_pMenu->FocusFirstItem();

    return true;
}

//-----------------------------------------------------------------------------
void RunFrame()
{
    if ( !g_pMenu || !g_pInputSystem )
        return;

    // START toggles. This is the one binding that belongs to no panel: it has
    // to work while the menu is hidden, and a hidden panel receives nothing.
    //
    // Read from the event queue rather than IsButtonDown so it fires once per
    // press rather than every frame the button is held. GetEventData is a read
    // of the queue, not a consume, so reading it here and again in
    // ISurface::RunFrame is not a conflict.
    const int nEvents = g_pInputSystem->GetEventCount();
    const InputEvent_t *pEvents = g_pInputSystem->GetEventData();
    for ( int i = 0; i < nEvents; ++i )
    {
        if ( pEvents[i].m_nType != IE_ButtonPressed )
            continue;
        if ( pEvents[i].m_nData2 != KEY_XBUTTON_START )
            continue;

        SetMenuVisible( !g_bMenuVisible );
        break;
    }

    // The readout draws live state, which vgui has no way to know changed.
    if ( g_bMenuVisible && g_pMenu->Readout() )
    {
        g_pMenu->Readout()->Repaint();
    }
}

//-----------------------------------------------------------------------------
bool IsMenuVisible()
{
    return g_bMenuVisible && g_pMenu != NULL;
}

//-----------------------------------------------------------------------------
void SetMenuVisible( bool bVisible )
{
    g_bMenuVisible = bVisible;
    if ( !g_pMenu )
        return;

    g_pMenu->SetVisible( bVisible );
    if ( bVisible )
    {
        g_pMenu->MoveToFront();
        g_pMenu->RefreshStatus();
        g_pMenu->FocusFirstItem();
    }
}

//-----------------------------------------------------------------------------
const char *PendingMapRequest()
{
    return g_szMapRequest[0] ? g_szMapRequest : NULL;
}

//-----------------------------------------------------------------------------
void ClearMapRequest()
{
    g_szMapRequest[0] = 0;
    if ( g_pMenu )
    {
        g_pMenu->RefreshStatus();
    }
}

//-----------------------------------------------------------------------------
void SetStatusText( const char *pszText )
{
    if ( g_pMenu )
    {
        g_pMenu->SetStatus( pszText );
    }
}

} // namespace ui
