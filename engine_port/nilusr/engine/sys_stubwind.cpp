//========= Copyright Valve Corporation, All rights reserved. ============//
//
// Purpose: Linux support for the IGame interface
//
// $Workfile:     $
// $Date:         $
// $NoKeywords: $
//=============================================================================//
#include "iengine.h"
#include <stdlib.h>

#include "engine_launcher_api.h"
#include "basetypes.h"
#include "ivideomode.h"
#include "igame.h"

#define UINT unsigned int
#define WPARAM int
#define LPARAM int

#include "profile.h"
#include "server.h"
#include "cdll_int.h"
#if defined( __WIIU__ ) && !defined( SWDS )
// HL2U: for DispatchAllStoredGameMessages, as sys_mainwind.cpp includes them.
#include "keys.h"
#include "VGuiMatSurface/IMatSystemSurface.h"
#include "tier3/tier3.h"
#include "inputsystem/iinputsystem.h"
// HL2U: engine_port/include/platform_wiiu.h.
extern "C" void HL2U_ProcessSystemMessages( void );
#endif

// HL2U: PC gates this whole file behind SWDS, the dedicated-server build -
// the one IGame consumer that was never sys_mainwind.cpp's windowed CGame.
// The Wii U's nilusr_engine target never defines SWDS (only
// nilusr_game_server's GAME_DLL build does; see engine_port/CMakeLists.txt)
// but also excludes sys_mainwind.cpp outright (docs/ENGINE_BRINGUP.md 1.3:
// SDL.h / objc/message.h / winlite.h, an actual-window platform surface too
// large to re-express behind __WIIU__ branches - CafeOS's GX2 surface has no
// HWND/SDL_Window*, no WM_* queue, and no WindowProc to chain). CafeOS has
// no window to own either, so the dedicated server's "there is no window"
// CGame is already the honest answer for this console, not a placeholder
// standing in for one - the port's own input path
// (engine_port/platform/wiiu/inputsystem_wiiu.cpp, VPAD/KPAD) is polled
// through IInputSystem, not through this class's (nonexistent) message pump;
// see the note at DispatchAllStoredGameMessages() below for where that would
// meet a real Wii U message pump if this class ever grew one.
#if defined( SWDS ) || defined( __WIIU__ )
void ForceReloadProfile( void );

void ClearIOStates( void );
//-----------------------------------------------------------------------------
// Purpose: Main game interface, including message pump and window creation
//-----------------------------------------------------------------------------
class CGame : public IGame
{
public:
					CGame( void );
	virtual			~CGame( void );

	bool			Init( void *pvInstance );
	bool			Shutdown( void );

	bool			CreateGameWindow( void );
	virtual void	DestroyGameWindow( void );
	virtual void	SetGameWindow( void *hWnd );

	virtual bool	InputAttachToGameWindow();
	virtual void	InputDetachFromGameWindow();

	void*			GetMainWindow( void );
	void*			GetMainDeviceWindow( void );
	void**			GetMainWindowAddress( void );

	void			SetWindowXY( int x, int y );
	void			SetWindowSize( int w, int h );
	void			GetWindowRect( int *x, int *y, int *w, int *h );

	bool			IsActiveApp( void );
	virtual void		DispatchAllStoredGameMessages();
	virtual void		PlayStartupVideos() {}
	virtual void		GetDesktopInfo( int &width, int &height, int &refreshRate );
private:
	void			SetActiveApp( bool fActive );

private:
	bool m_bActiveApp;
	static const char CLASSNAME[];

};

static CGame g_Game;
IGame *game = ( IGame * )&g_Game;

const char CGame::CLASSNAME[] = "Valve001";

// In VCR playback mode, it sleeps this amount each frame.
int g_iVCRPlaybackSleepInterval = 0;

// During VCR playback, if this is true, then it'll pause at the end of each frame.
bool g_bVCRSingleStep = false;

// HL2U: PC's SWDS build never defines this: SWDS's own engine.vpc file list
// never compiles gl_screen.cpp (SCR_ShowVCRPlaybackAmount, the only reader of
// this global), because a dedicated server has no screen to draw the VCR
// on-screen display onto. The Wii U's nilusr_engine target globs every
// engine/*.cpp unconditionally (docs/ENGINE_BRINGUP.md 1.3), so gl_screen.cpp
// is on this build's link line and needs the global SWDS's narrower file set
// never required this file to supply.
bool g_bShowVCRPlaybackDisplay = true;

void VCR_EnterPausedState()
{
        // Turn this off in case they're in single-step mode.
        g_bVCRSingleStep = false;

        // This is cheesy, but GetAsyncKeyState is blocked (in protected_things. h)
        // from being accidentally used, so we get it through it by getting its pointer directly.

         // In this mode, we enter a wait state where we only pay attention to R and Q.
 /*        while ( 1 )
         {
                 if ( pfn( 'R' ) & 0x8000 )
                        break;

                if ( pfn( 'Q' ) & 0x8000 )
                      kill( getpid(), SIGKILL );

                if ( pfn( 'S' ) & 0x8000 )
                {
                        // Do a single step.
                        g_bVCRSingleStep = true;
                        break;
                }

                Sleep( 2 );
        }
*/
}


bool CGame::CreateGameWindow( void )
{
#if defined( __WIIU__ ) && !defined( SWDS )
	// HL2U: tell vgui's surface that the engine drives its input.
	//
	// sys_mainwind.cpp's CGame does this when it attaches the surface to its
	// window (AttachToWindow( hWnd, true )). Until it is told, the surface
	// feeds itself: CMatSystemSurface::RunFrame hands every event of the poll
	// to vgui. DispatchAllStoredGameMessages below hands the same events to
	// Key_Event, which also passes them to vgui - so every button press
	// arrived twice and the menu's selection moved two items at a time.
	// There is no window here; a null one is the surface's own spelling of
	// "never generate input from RunFrame".
	if ( g_pMatSystemSurface )
	{
		g_pMatSystemSurface->AttachToWindow( NULL, true );
	}
#endif
	return true;
}

void CGame::DestroyGameWindow( void )
{
}


// This is used in edit mode to override the default wnd proc associated w/
bool CGame::InputAttachToGameWindow()
{
	return true;
}

void CGame::InputDetachFromGameWindow()
{
}

void CGame::SetGameWindow( void *hWnd )
{
	return;
}

CGame::CGame( void )
{
	m_bActiveApp = true;
}

CGame::~CGame( void )
{
}

bool CGame::Init( void *pvInstance )
{
	return true;
}

bool CGame::Shutdown( void )
{
	return true;
}

void *CGame::GetMainWindow( void )
{
	return 0;
}

void *CGame::GetMainDeviceWindow( void )
{
	return 0;
}

void **CGame::GetMainWindowAddress( void )
{
	return NULL;
}

void CGame::SetWindowXY( int x, int y )
{
}

void CGame::SetWindowSize( int w, int h )
{
}

void CGame::GetWindowRect( int *x, int *y, int *w, int *h )
{
	if ( x )
	{
		*x = 0;
	}
	if ( y )
	{
		*y = 0;
	}
	if ( w )
	{
		*w = 0;
	}
	if ( h )
	{
		*h = 0;
	}
}

bool CGame::IsActiveApp( void )
{
	return m_bActiveApp;
}

void CGame::SetActiveApp( bool active )
{
	m_bActiveApp = active;
}

// HL2U: the input system's events, handed to the engine.
//
// On the PC this is sys_mainwind.cpp's CGame::DispatchAllStoredGameMessages
// and DispatchInputEvent: after CEngineAPI::PumpMessages has polled the input
// system, every button event goes to Key_Event - tools, vgui, the client and
// then the key bindings - and every other event to vgui's surface. That file
// is not built here (SDL / Win32 window code), and this one stood in for it
// with an empty body, written when nothing read input through the engine.
//
// So on the engine path the pad's sticks worked, because the client reads
// analog values by polling, and no button did anything: Key_Event was never
// called, with 360controller.cfg's bindings all in place
// (docs/ENGINE_BRINGUP.md section 9.20).
//
// The body below is the PC's, less the VCR recording and less the window
// message handlers (g_GameMessageHandlers: close, activate, move), which have
// no source on this console.
void CGame::DispatchAllStoredGameMessages()
{
#if defined( __WIIU__ ) && !defined( SWDS )
	// HL2U: the console's messages first, as the PC's window messages are
	// (sys_mainwind.cpp: activate, close). This is ProcUI's pump: the HOME
	// button menu runs inside it - the call returns once the app has the
	// foreground back - and an exit from the OS leaves through it
	// (engine_port/platform/wiiu/platform_wiiu.cpp, "ProcUI").
	HL2U_ProcessSystemMessages();

	if ( !g_pInputSystem )
		return;

	int nEventCount = g_pInputSystem->GetEventCount();
	const InputEvent_t *pEvents = g_pInputSystem->GetEventData();
	for ( int i = 0; i < nEventCount; ++i )
	{
		const InputEvent_t &event = pEvents[i];
		switch ( event.m_nType )
		{
		case IE_ButtonPressed:
		case IE_ButtonDoubleClicked:
		case IE_ButtonReleased:
			Key_Event( event );
			break;

		default:
			if ( g_pMatSystemSurface )
			{
				g_pMatSystemSurface->HandleInputEvent( event );
			}
			break;
		}
	}
#endif
}

void CGame::GetDesktopInfo( int &width, int &height, int &refreshRate )
{
    width = 0;
    height = 0;
	refreshRate = 0;
}

#endif // defined( SWDS ) || defined( __WIIU__ )
