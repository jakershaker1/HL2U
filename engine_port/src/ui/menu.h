//=============================================================================
// menu.h - the port's main menu.
//
// Not Valve's gameui. That module is 64 .cpp files whose entry point alone
// reaches IEngineSound, imatchmaking, IGameClientExports, iachievementmgr,
// ixboxsystem, ienginereplay, ireplaysystem, isourcevirtualreality, steam_api
// and Windows <direct.h> - none of which exist here yet. Compiling it means
// stubbing all of them, and docs/WORLD.md section 1 is about why a stub that
// returns a plausible value is the most expensive kind of bug on this target.
//
// This is instead built from vgui_controls, which is already compiled, already
// drawing, and already carries the whole console navigation model: Panel's
// KEY_XSTICK1_UP / KEY_XBUTTON_DOWN handling, NavigateUp/Down, and Button's
// KEY_XBUTTON_A activation are Valve's code, unmodified. So the thing under
// test - does a GamePad press reach a Source UI control and do the right thing
// - is tested against the real implementation, not a reimplementation of it.
//
// When the engine interfaces exist, gameui replaces this file. Nothing below
// it has to change: the input path, the focus path and the paint path are the
// ones gameui would use.
//
// See docs/WORLD.md section 9.
//=============================================================================

#ifndef HL2U_UI_MENU_H
#define HL2U_UI_MENU_H

#include <vgui/VGUI.h>

class IFileSystem;

namespace ui
{

//-----------------------------------------------------------------------------
// Build the menu under the given root panel, using the given scheme.
//
// hScheme may be 0 (no scheme loaded); the menu then draws with whatever font
// it can find and says so, rather than failing to appear. A menu that is not
// there is indistinguishable from input that does not work, and those are the
// two things this is meant to tell apart.
//
// pFileSystem is used once, to enumerate maps/ for the map list.
//-----------------------------------------------------------------------------
bool CreateMainMenu( vgui::VPANEL hRoot, vgui::HScheme hScheme,
                     IFileSystem *pFileSystem );

//-----------------------------------------------------------------------------
// Once per frame, after IInputSystem::PollInputState and before
// ISurface::RunFrame.
//
// Handles the one binding that belongs to no panel - START toggles the menu -
// and keeps the live input readout repainting. Everything else the menu does
// arrives through vgui in the ordinary way.
//-----------------------------------------------------------------------------
void RunFrame();

//-----------------------------------------------------------------------------
// While this is true the menu owns the GamePad: the caller should not also
// drive the camera from it.
//-----------------------------------------------------------------------------
bool IsMenuVisible();
void SetMenuVisible( bool bVisible );

//-----------------------------------------------------------------------------
// The map the user asked for, or NULL when there is no request outstanding.
//
// Deliberately a request rather than a call. A map load tears down and rebuilds
// the world and reallocates every lightmap page; doing that from inside a vgui
// command handler would do it in the middle of a frame the material system has
// already opened. The caller acts on this between frames and then clears it.
//-----------------------------------------------------------------------------
const char *PendingMapRequest();
void        ClearMapRequest();

//-----------------------------------------------------------------------------
// One line of text under the map list - what loaded, or why it did not.
//-----------------------------------------------------------------------------
void SetStatusText( const char *pszText );

} // namespace ui

#endif // HL2U_UI_MENU_H
