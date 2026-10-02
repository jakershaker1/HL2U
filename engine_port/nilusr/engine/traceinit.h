//========= Copyright Valve Corporation, All rights reserved. ============//
//
// Purpose: Allows matching of initialization and shutdown function calls
//
// $NoKeywords: $
//=============================================================================//
#if !defined( TRACEINIT_H )
#define TRACEINIT_H
#ifdef _WIN32
#pragma once
#endif

void TraceInit( const char *i, const char *s, int list );
#if defined( _XBOX ) || defined( __WIIU__ )
void TraceInitFinish( const char *i );
#endif
void TraceShutdown( const char *s, int list );

// HL2U: Wii U takes the _XBOX shape - TraceInitFinish after each init function
// - so every TRACEINIT step logs both entered and returned. The first engine
// start-up on this console has no debugger attached; the last "enter" line
// without its "return" names the step that failed (docs/ENGINE_BRINGUP.md
// section 9.14).
#if !defined( _XBOX ) && !defined( __WIIU__ )
#define TRACEINITNUM( initfunc, shutdownfunc, num )	\
	TraceInit( #initfunc, #shutdownfunc, num );		\
	initfunc;
#else
#define TRACEINITNUM( initfunc, shutdownfunc, num )	\
	TraceInit( #initfunc, #shutdownfunc, num );		\
	initfunc;										\
	TraceInitFinish( #initfunc );
#endif

#define TRACESHUTDOWNNUM( shutdownfunc, num )	\
	TraceShutdown( #shutdownfunc, num );		\
	shutdownfunc;

#define TRACEINIT( initfunc, shutdownfunc )	TRACEINITNUM( initfunc, shutdownfunc, 0 )
#define TRACESHUTDOWN( shutdownfunc ) TRACESHUTDOWNNUM( shutdownfunc, 0 )

#endif // TRACEINIT_H
