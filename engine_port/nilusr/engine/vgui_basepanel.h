//========= Copyright Valve Corporation, All rights reserved. ============//
//
// Purpose: 
//
// $Workfile:     $
// $Date:         $
//
//-----------------------------------------------------------------------------
// $Log: $
//
// $NoKeywords: $
//=============================================================================//
#if !defined( VGUI_BASEPANEL_H )
#define VGUI_BASEPANEL_H
#ifdef _WIN32
#pragma once
#endif

#include <vgui_controls/Panel.h>

//-----------------------------------------------------------------------------
// Purpose: Base Panel for engine vgui panels ( can handle some drawing stuff )
//-----------------------------------------------------------------------------
// HL2U: Renamed from CBasePanel to CEngineBasePanel. Three unrelated classes
// named CBasePanel exist in this port (this one, game/client/vgui_basepanel.h,
// and gameui/BasePanel.h) that upstream never meet because each lives in its
// own DLL. Here, per ENGINE_BRINGUP.md 3.5's module boundary (B2), the client
// archive is partially linked and localised, so its CBasePanel symbols go
// private and can no longer collide. gameui, like this engine target, is
// linked in whole-archive and stays global, so gameui's CBasePanel and this
// class still collide at link time (measured: all three destructor variants
// are defined in both libnilusr_gameui.a and libnilusr_engine.a). Of that
// remaining pair this is the smaller by references (4 files/12 occurrences
// here vs. gameui's 8 files/116), so this one is renamed to end the clash.
abstract_class CEngineBasePanel : public vgui::Panel
{
	typedef vgui::Panel BaseClass;

public:
					CEngineBasePanel( vgui::Panel *parent, char const *panelName );
	virtual			~CEngineBasePanel( void );

	// should this panel be drawn this frame?
	virtual bool	ShouldDraw( void ) = 0;
	virtual void	OnTick( void );

protected:
};


// Global version of the DrawColoredText function.
int DrawColoredText( vgui::HFont font, int x, int y, int r, int g, int b, int a, const wchar_t *text );
int DrawColoredText( vgui::HFont font, int x, int y, Color clr, const wchar_t *text );
int DrawCenteredColoredText( vgui::HFont font, int left, int top, int right, int bottom, Color clr, const wchar_t *text );
int DrawTextLen( vgui::HFont font, const wchar_t *text );


#endif // VGUI_BASEPANEL_H
