//=============================================================================
// engine_host.h - the thin slice of "engine" that Valve's gameui needs to run.
//
// gameui is not written against a game; it is written against the engine. It
// reaches for IVEngineClient, IEngineVGui, IGameUIFuncs, IXboxSystem,
// IEngineSound and IMatchmaking, and CGameUI::Initialize() hard-Errors if the
// middle three do not resolve. None of them exist in this port, because this
// port has no engine.
//
// So this supplies them - not as a reimplementation of the engine, but as the
// smallest set of honest answers that lets the real menu run:
//
//   IEngineVGui    the panel layer tree gameui parents itself into
//   IVEngineClient time, screen size, level name, console commands
//   IGameUIFuncs   key bindings and video modes
//   IXboxSystem    inert; only required to be non-NULL
//   IEngineSound   inert; there is no sound system yet
//   IMatchmaking   inert
//
// None of the six is registered through InterfaceReg. nilusr_engine is on
// hl2u's link line (docs/ENGINE_BRINGUP.md section 9.13) and registers its own
// CEngineClient, CEngineVGui, CGameUIFuncs, CXboxSystem, CEngineSoundClient
// and CMatchmaking under the same six version strings; the engine is the
// authority for those strings, and two registrations of one string would be a
// coin flip (section 3.4). The port yields the strings and keeps the objects:
// StartGameUI hands gameui a factory that asks FindPortInterface first and the
// image's global factory for everything else, so gameui talks to exactly the
// objects it talked to before the engine was linked. All of this retires when
// the engine starts gameui itself (EngineVGui()->Init, after Host_Init).
//
// See docs/WORLD.md section 8.7.
//=============================================================================

#ifndef HL2U_ENGINE_HOST_H
#define HL2U_ENGINE_HOST_H

#include <vgui/VGUI.h>

class IFileSystem;

namespace enginehost
{

//-----------------------------------------------------------------------------
// Build the engine's panel layer tree under the vgui root.
//
// This is what CEngineVGui does in the real engine: a staticPanel rooted on
// the surface's embedded panel, with one child layer per consumer
// (PANEL_GAMEUIDLL, PANEL_CLIENTDLL, ...) at fixed Z order. gameui parents its
// CBasePanel into the layer it gets back from IEngineVGui::GetPanel, so the
// layers have to exist before gameui is initialised.
//
// Must be called after the vgui surface has an embedded panel.
//-----------------------------------------------------------------------------
bool CreatePanelLayers( int nScreenWide, int nScreenTall );

//-----------------------------------------------------------------------------
// Load and start Valve's gameui.
//
// Resolves IGameUI from the static factory, then runs the sequence the engine
// runs: Initialize -> PostInit -> Start -> OnGameUIActivated. Returns false and
// says why if any step could not be completed.
//-----------------------------------------------------------------------------
bool StartGameUI( IFileSystem *pFileSystem );

//-----------------------------------------------------------------------------
// Once per frame, before the vgui frame. Drives gameui's own RunFrame, which
// is what advances its animations and menu state.
//-----------------------------------------------------------------------------
void RunFrame();

//-----------------------------------------------------------------------------
// Whether the menu is up. While it is, it owns the GamePad and the caller
// should not also drive the world camera from the same sticks.
//-----------------------------------------------------------------------------
bool IsGameUIVisible();
void ActivateGameUI();
void HideGameUI();

//-----------------------------------------------------------------------------
// Console commands issued by gameui - "map d1_trainstation_01", "quit",
// "disconnect" - arrive here rather than being executed where they are issued.
//
// Deliberately a queue. A map load tears down and rebuilds every surface,
// vertex buffer and lightmap page the renderer holds; running it from inside
// a vgui command handler would do that in the middle of a frame the material
// system has already opened, and the next draw would read freed memory. The
// caller drains this between frames.
//
// Returns NULL when nothing is pending. PopCommand advances the queue.
//-----------------------------------------------------------------------------
const char *NextCommand();
void        PopCommand();

//-----------------------------------------------------------------------------
// Push more console text into the queue.
//
// This is how "exec <file>" works: the caller reads the config file and hands
// its contents back here rather than executing them itself, so a config that
// execs another config, or that contains a map change, goes through exactly
// the same between-frames path as anything gameui issues directly.
//
// Accepts a whole script; it is split on newlines and semicolons.
//-----------------------------------------------------------------------------
void QueueCommandText( const char *pszCommands );

//-----------------------------------------------------------------------------
// What the engine reports back to gameui about the running game.
//
// gameui asks IsConnected() to decide whether to show "Resume Game" and
// "Disconnect" instead of "New Game", and IsLevelMainMenuBackground() to decide
// whether the menu is floating over a live map or over a still image. Both
// answers come from the port, so they are set here when a map is loaded.
//-----------------------------------------------------------------------------
void SetLoadedMap( const char *pszMapName, bool bIsBackgroundMap );

//-----------------------------------------------------------------------------
// The screen size IVEngineClient::GetScreenSize reports. gameui lays its whole
// menu out against this, so it has to match what the surface actually paints
// into or the menu is laid out for the wrong resolution.
//-----------------------------------------------------------------------------
void SetScreenSize( int nWide, int nTall );

//-----------------------------------------------------------------------------
// The port's six engine interfaces, by version string - IVEngineClient,
// IEngineVGui, IGameUIFuncs, IXboxSystem, IEngineSound, IMatchmaking - or NULL
// for any other string. See the note at the top of this file.
//-----------------------------------------------------------------------------
void *FindPortInterface( const char *pszVersion );

} // namespace enginehost

#endif // HL2U_ENGINE_HOST_H
