//=============================================================================
// drc_panel.cpp - GamePad steps 3-4: Valve's weapon-selection HUD
// (CHudWeaponSelection, "HudWeaponSelection") painted a second time each
// frame, into a small render target that Present() shows on the DRC instead
// of the TV mirror. In menus, while loading and with no local player nothing
// is painted and the DRC mirrors the TV (shaderapiwiiu.cpp, Present).
//
// Two "// HL2U:" hooks in Valve's code:
//   - engine/vgui_baseui_interface.cpp, end of CEngineVGui::Paint's
//     PAINT_INGAMEPANELS branch: calls HL2U_PaintDRCPanel, right after the
//     client's HUD has been painted onto the TV for this view.
//   - game/client/hl2/hud_weaponselection.cpp, top of Paint(): the paint
//     into this render target skips the "is the selection open" test, so the
//     slot layout is drawn on the DRC all the time. Nothing in the selection
//     state is touched, so the TV's selection, +attack and switching are
//     stock.
//
// The panel is found by name under the client DLL's root, and painted through
// the vgui surface entry point the engine uses for its own roots
// (PaintTraverseEx), with the RT pushed as the target: StartDrawing reads the
// viewport, so the 2D ortho is the RT's size. The DRC shows Valve's PC
// layout (hud_fastswitch 0) while the TV keeps the console one; see below.
//=============================================================================

#include <vgui/ISurface.h>
#include <vgui/IPanel.h>
#include <vgui/IVGui.h>
#include <vgui_controls/Controls.h>
#include "materialsystem/imaterialsystem.h"
#include "tier1/callqueue.h"
#include "materialsystem/itexture.h"
#include "materialsystem/imaterial.h"
#include "VGuiMatSurface/IMatSystemSurface.h"
#include "cdll_int.h"
#include <vgui_controls/Panel.h>
#include "tier1/KeyValues.h"
#include "tier2/tier2.h"
#include "tier1/convar.h"
#include "tier1/strtools.h"
#include "tier0/dbg.h"

#include <coreinit/time.h>

namespace wiiu
{
// Defined in shaderapiwiiu.cpp: Present() blits "_rt_HL2U_DRC" to the DRC
// for a frame that called this, and mirrors the TV otherwise.
void markDRCPanelFrame();
}

extern IMatSystemSurface *g_pMatSystemSurface;
extern IVEngineClient *engineClient;

static ConVar hl2u_drcpanel( "hl2u_drcpanel", "1", 0,
    "GamePad: show the weapon-selection HUD on the DRC (0 = mirror the TV)" );

// The render target is three quarters of the TV back buffer's size (960x540 at
// 720p), and Present() scales it to the DRC. vgui's proportional sizes (boxes,
// icon fonts) follow the back buffer, so this size sets how large the panel
// looks: a smaller target means larger boxes. At 3/4 a row of five open weapon
// slots (948 of 960 pixels; HL2's weapons use four) and a column of four
// weapons (540 of 540) still fit; at 854x480 the row would not.
static int s_nRTWide = 0;
static int s_nRTTall = 0;
static const int kDRCTopMargin = 24;

static vgui::VPANEL FindByName( vgui::VPANEL parent, const char *pszName, int nDepth )
{
    if ( !parent || nDepth > 8 )
        return 0;
    const char *pszThis = vgui::ipanel()->GetName( parent );
    if ( pszThis && !V_strcmp( pszThis, pszName ) )
        return parent;
    int nChildren = vgui::ipanel()->GetChildCount( parent );
    for ( int i = 0; i < nChildren; ++i )
    {
        vgui::VPANEL found = FindByName( vgui::ipanel()->GetChild( parent, i ), pszName, nDepth + 1 );
        if ( found )
            return found;
    }
    return 0;
}

#if defined( HL2U_GAME_PORTAL )
// portal:U - the GamePad shows what the two portals see, blue on the left and
// orange on the right, in place of the weapon panel (Portal has one weapon).
// The client draws the two views (game/client/portal/PortalRender.cpp,
// HL2U_DrawGamePadViews) into the targets named here; this copies them side by
// side into the DRC's target, one pixel to one at full resolution, stretched when
// hl2u_drcportals_scale makes the views smaller.
static ConVar hl2u_drcportals( "hl2u_drcportals", "1", FCVAR_ARCHIVE,
    "GamePad: show what the blue portal (left) and the orange portal (right) see; 0 = mirror the TV" );

static ConVar hl2u_drcportals_scale( "hl2u_drcportals_scale", "100", FCVAR_ARCHIVE,
    "GamePad: resolution of the two portal views, percent of the screen's own (100 = 427x480 each)",
    true, 25, true, 100 );

// The width and height each view was last drawn at, from the top left of its
// target. Written by the client; the two are drawn on different frames, so for
// a frame after a change they differ.
int g_HL2U_GamePadViewSize[2][2] = { { 427, 480 }, { 427, 480 } };

static const int kDRCWide = 854;
static const int kDRCTall = 480;

static void PaintDRCPortals()
{
    using namespace wiiu;

    static ITexture *s_pRT = NULL;
    static ITexture *s_pView[2] = { NULL, NULL };
    static IMaterial *s_pMaterial[2] = { NULL, NULL };
    if ( !s_pRT )
    {
        static const char *const s_pszView[2] = { "_rt_HL2U_PortalBlue", "_rt_HL2U_PortalOrange" };
        for ( int i = 0; i < 2; ++i )
        {
            s_pView[i] = materials->FindTexture( s_pszView[i], TEXTURE_GROUP_RENDER_TARGET, false );
            if ( IsErrorTexture( s_pView[i] ) )
                return;
            s_pView[i]->IncrementReferenceCount();
            KeyValues *pKV = new KeyValues( "UnlitGeneric" );
            pKV->SetString( "$basetexture", s_pszView[i] );
            pKV->SetInt( "$ignorez", 1 );
            pKV->SetInt( "$nofog", 1 );
            pKV->SetInt( "$nocull", 1 );
            s_pMaterial[i] = materials->CreateMaterial( i ? "hl2u_drc_portal_orange" : "hl2u_drc_portal_blue", pKV );
            s_pMaterial[i]->IncrementReferenceCount();
        }
        s_pRT = materials->CreateNamedRenderTargetTextureEx( "_rt_HL2U_DRC",
            kDRCWide, kDRCTall, RT_SIZE_NO_CHANGE, IMAGE_FORMAT_RGBA8888,
            MATERIAL_RT_DEPTH_NONE, TEXTUREFLAGS_CLAMPS | TEXTUREFLAGS_CLAMPT, 0 );
        if ( !s_pRT )
            return;
        s_pRT->IncrementReferenceCount();
        Msg( "HL2U: drc: portal views, %dx%d each\n",
             s_pView[0]->GetActualWidth(), s_pView[0]->GetActualHeight() );
    }

    CMatRenderContextPtr pRenderContext( materials );
    pRenderContext->PushRenderTargetAndViewport( s_pRT, 0, 0, kDRCWide, kDRCTall );
    for ( int i = 0; i < 2; ++i )
    {
        const int w = s_pView[i]->GetActualWidth(), h = s_pView[i]->GetActualHeight();
        pRenderContext->DrawScreenSpaceRectangle( s_pMaterial[i], i * kDRCWide / 2, 0,
            kDRCWide / 2, kDRCTall, 0, 0,
            g_HL2U_GamePadViewSize[i][0] - 1, g_HL2U_GamePadViewSize[i][1] - 1, w, h );
    }
    pRenderContext->PopRenderTargetAndViewport();

    // On the thread that presents, with this frame's draws (see below).
    if ( ICallQueue *pCallQueue = pRenderContext->GetCallQueue() )
        pCallQueue->QueueCall( markDRCPanelFrame );
    else
        markDRCPanelFrame();
}
#endif

// Defined in inputsystem_wiiu.cpp: a new touch-down, in DRC pixels.
bool HL2U_GetDRCTouchDown( int *pX, int *pY );
// Whether touches are the menus' mouse just now.
void HL2U_SetMenuTouch( bool bMenu );

void HL2U_PaintDRCPanel( vgui::VPANEL clientRoot, bool bGameUIVisible )
{
    using namespace wiiu;

    // A tap on a weapon box of the last paint switches to that weapon: the
    // client hit-tests it against the boxes it drew and runs the command the
    // stock HUD ends up running (hud_weaponselection.cpp, hl2u_drc_touch).
    // Taps in menus reach vgui from the input system instead.
    HL2U_SetMenuTouch( bGameUIVisible );
    int nTouchX, nTouchY;
    if ( HL2U_GetDRCTouchDown( &nTouchX, &nTouchY ) )
    {
        if ( !bGameUIVisible && engineClient && engineClient->IsInGame() )
        {
            char szCmd[48];
            V_snprintf( szCmd, sizeof( szCmd ), "hl2u_drc_touch %d %d", nTouchX, nTouchY );
            engineClient->ClientCmd( szCmd );
        }
    }
    // Menus, the console's game UI, loading and no local player: no call to
    // markDRCPanelFrame(), so Present() mirrors the TV.
    if ( !hl2u_drcpanel.GetBool() || !clientRoot || !materials || bGameUIVisible )
        return;
    if ( !engineClient || !engineClient->IsInGame() || engineClient->IsLevelMainMenuBackground() )
        return;

#if defined( HL2U_GAME_PORTAL )
    if ( hl2u_drcportals.GetBool() )
        PaintDRCPortals();
    return;
#endif

    // The panel, cached by vgui handle so a deleted panel is noticed.
    static vgui::HPanel s_hPanel = 0;
    static int s_nNextSearch = 0;
    vgui::VPANEL panel = s_hPanel ? vgui::ivgui()->HandleToPanel( s_hPanel ) : 0;
    if ( !panel )
    {
        if ( --s_nNextSearch > 0 )
            return;
        s_nNextSearch = 60;
        panel = FindByName( clientRoot, "HudWeaponSelection", 0 );
        if ( !panel )
            return;
        s_hPanel = vgui::ivgui()->PanelToHandle( panel );
        Msg( "HL2U: drc: found HudWeaponSelection\n" );
    }

    static ITexture *s_pRT = NULL;
    if ( !s_pRT )
    {
        materials->GetBackBufferDimensions( s_nRTWide, s_nRTTall );
        s_nRTWide = s_nRTWide * 3 / 4;
        s_nRTTall = s_nRTTall * 3 / 4;
        s_pRT = materials->CreateNamedRenderTargetTextureEx( "_rt_HL2U_DRC",
            s_nRTWide, s_nRTTall, RT_SIZE_NO_CHANGE, IMAGE_FORMAT_RGBA8888,
            MATERIAL_RT_DEPTH_NONE, TEXTUREFLAGS_CLAMPS | TEXTUREFLAGS_CLAMPT, 0 );
        if ( !s_pRT )
            return;
        s_pRT->IncrementReferenceCount();
        Msg( "HL2U: drc: render target _rt_HL2U_DRC %dx%d\n",
             s_pRT->GetActualWidth(), s_pRT->GetActualHeight() );
    }

    OSTime tStart = OSGetSystemTime();

    // HL2U: the surface's "fullscreen" viewport is read here, before the RT
    // is pushed. With no override set GetFullscreenViewportAndRenderTarget
    // answers with the render context's current viewport, so reading it after
    // the push saved the RT's size (then 854x480) and the restore made it the
    // fullscreen viewport for good: every TV HUD element centred on it
    // (crosshair, quickinfo, damage indicator, zoom, PushFullscreenViewport
    // users) landed at 427,240 instead of 640,360.
    int fx = 0, fy = 0, fw = 0, fh = 0;
    ITexture *pFullscreenRT = NULL;
    g_pMatSystemSurface->GetFullscreenViewportAndRenderTarget( fx, fy, fw, fh, &pFullscreenRT );

    CMatRenderContextPtr pRenderContext( materials );
    pRenderContext->PushRenderTargetAndViewport( s_pRT, 0, 0, s_nRTWide, s_nRTTall );
    pRenderContext->ClearColor4ub( 20, 20, 24, 255 );
    pRenderContext->ClearBuffers( true, false, false );

    // The PC layout (hud_fastswitch 0, "buckets"): numbered slots across the
    // top, each slot's weapons stacked under its number (every slot, not only
    // the selected one: hud_weaponselection.cpp, Paint). The TV keeps
    // the console "plus" layout 360controller.cfg selects (hud_fastswitch 2).
    // CHudWeaponSelection::Paint reads the cvar at every layout decision, so
    // it is 0 for the duration of this paint only and put back before
    // anything else runs: hud_fastswitch has no change callback and is not
    // FCVAR_USERINFO/NOTIFY, so nothing sees the value but this paint. The
    // TV's own paint has already run this frame, and the selection input
    // (SelectSlot etc.) never runs inside a paint.
    static ConVarRef s_hud_fastswitch( "hud_fastswitch" );
    const int nSavedFastSwitch = s_hud_fastswitch.IsValid() ? s_hud_fastswitch.GetInt() : 0;
    if ( nSavedFastSwitch != 0 )
        s_hud_fastswitch.SetValue( 0 );

    // The bucket layout is centred on GetWide()/2 from the panel's top, so
    // the panel is moved for the paint to centre that on the RT, with a
    // small top margin. The surface's "fullscreen" target is pointed at this
    // RT for the paint too: CHudWeaponSelection::Paint's HL2U hook uses it to
    // tell this paint from the TV's, and the plus/fastswitch layouts escape
    // to it from a bound render target (PushFullscreenViewport).
    int x, y, w, h;
    vgui::ipanel()->GetPos( panel, x, y );
    vgui::ipanel()->GetSize( panel, w, h );
    const bool bWasVisible = vgui::ipanel()->IsVisible( panel );
    g_pMatSystemSurface->SetFullscreenViewportAndRenderTarget( 0, 0, s_nRTWide, s_nRTTall, s_pRT );
    vgui::ipanel()->SetPos( panel, s_nRTWide / 2 - w / 2, kDRCTopMargin );
    // CHud::Think hides the panel (SetVisible) while the selection is
    // closed; PaintTraverse skips an invisible panel.
    vgui::ipanel()->SetVisible( panel, true );
    // Absolute position and clip rect are what the last Solve left (none at
    // all for a panel that was hidden); recompute them for the paint.
    vgui::ipanel()->Solve( panel );

    // The panel's fade variables ("Alpha", "SelectionAlpha") belong to the
    // TV's open/close animations and are 0 while the selection is closed.
    // They are set to opaque for this paint only and put back after it, the
    // way vgui's AnimationController itself writes them (Panel::SetInfo).
    // One executable: every module's vgui_controls is the same code, so
    // the Panel * is usable here. IPanel::GetPanel checks the module name
    // the panel was created under; the client registers as "CLIENT"
    // (vgui_int.cpp).
    vgui::Panel *pPanel = vgui::ipanel()->GetPanel( panel, "CLIENT" );
    if ( !pPanel )
        pPanel = vgui::ipanel()->GetPanel( panel, vgui::GetControlsModuleName() );
    static bool s_bLogged = false;
    if ( !s_bLogged )
    {
        s_bLogged = true;
        Msg( "HL2U: drc: panel object %s\n", pPanel ? "found" : "NOT found (fade vars left alone)" );
    }
    static KeyValues *const s_pFadeKVs[2] = {
        new KeyValues( "Alpha" ),
        new KeyValues( "SelectionAlpha" )
    };
    static const char *const s_pszFadeVars[2] = { "Alpha", "SelectionAlpha" };
    float flSaved[2] = { 0.0f, 0.0f };
    if ( pPanel )
    {
        for ( int i = 0; i < 2; ++i )
        {
            KeyValues *kv = s_pFadeKVs[i];
            if ( pPanel->RequestInfo( kv ) )
                flSaved[i] = kv->GetFloat( s_pszFadeVars[i] );
            kv->SetFloat( s_pszFadeVars[i], 255.0f );
            pPanel->SetInfo( kv );
        }
    }

    vgui::surface()->PaintTraverseEx( panel, false );

    if ( pPanel )
    {
        for ( int i = 0; i < 2; ++i )
        {
            KeyValues *kv = s_pFadeKVs[i];
            kv->SetFloat( s_pszFadeVars[i], flSaved[i] );
            pPanel->SetInfo( kv );
        }
    }
    vgui::ipanel()->SetVisible( panel, bWasVisible );
    vgui::ipanel()->SetPos( panel, x, y );
    vgui::ipanel()->Solve( panel );
    g_pMatSystemSurface->SetFullscreenViewportAndRenderTarget( fx, fy, fw, fh, pFullscreenRT );
    if ( nSavedFastSwitch != 0 )
        s_hud_fastswitch.SetValue( nSavedFastSwitch );

    pRenderContext->PopRenderTargetAndViewport();
    // The flag is read by Present. With mat_queue_mode 2 that runs on the
    // MatQueue thread, a frame behind this one: queue it with this frame's
    // draws so it lands on the right Present and is not a cross-thread
    // write. Mode 0 has no queue and sets it at once, as before.
    if ( ICallQueue *pCallQueue = pRenderContext->GetCallQueue() )
        pCallQueue->QueueCall( markDRCPanelFrame );
    else
        markDRCPanelFrame();

    // CPU cost, logged once a minute (3600 frames).
    static OSTime s_tTotal = 0;
    static int s_nFrames = 0;
    s_tTotal += OSGetSystemTime() - tStart;
    if ( ++s_nFrames == 3600 )
    {
        Msg( "HL2U: drc: panel paint %.1f us/frame (CPU, avg of 3600)\n",
             (float)OSTicksToMicroseconds( s_tTotal ) / 3600.0f );
        s_tTotal = 0;
        s_nFrames = 0;
    }
}
