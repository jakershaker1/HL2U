//========= HL2U: the Wii U tab of the Options dialog. ====================//
//
// Purpose: see OptionsSubWiiU.h
//
// Layout: Resource\OptionsSubWiiU.res (assets/resource/ in the repo; the SD
// card keeps it in wiiu/hl2u/resource/). Every control below is created here
// by name and positioned by that file, as the other pages do.
//
//=============================================================================//
#include "OptionsSubWiiU.h"

#include <KeyValues.h>
#include <vgui/IScheme.h>
#include <vgui_controls/CheckButton.h>
#include <vgui_controls/ComboBox.h>
#include <vgui_controls/Label.h>
#include "tier1/convar.h"
#include "tier1/strtools.h"
#include <stdlib.h>
#include <math.h>
// memdbgon must be the last include file in a .cpp file!!!
#include <tier0/memdbgon.h>

using namespace vgui;

//-----------------------------------------------------------------------------
// One check box and the convar(s) it drives.
//
// A convar is "on" when its value differs from pszUnchecked. Checking the box
// writes pszChecked, or, when that is NULL, the value the convar had when the
// dialog opened (if it was on), else its default (if that is on), else "1".
// Nothing is written for a box that was not changed, so opening the tab and
// pressing OK changes no setting.
//-----------------------------------------------------------------------------
struct COptionsSubWiiU::Toggle_t
{
	const char		*pszControl;
	const char		*pszCvar[2];
	const char		*pszUnchecked;
	const char		*pszChecked;

	CheckButton		*pBox;
	bool			bInitial;
	char			szOn[2][64];
};

static COptionsSubWiiU::Toggle_t g_Toggles[] =
{
	// control name		cvar(s)									unchecked	checked
	{ "FlashlightCheck",	{ "r_flashlightrender", NULL },				"0",	NULL },
	{ "ShadowsCheck",		{ "r_shadows", NULL },						"0",	NULL },
	{ "DetailPropsCheck",	{ "r_drawdetailprops", NULL },				"0",	NULL },
	{ "ParticlesCheck",		{ "r_drawparticles", NULL },				"0",	NULL },
	{ "BloomCheck",			{ "mat_disable_bloom", NULL },				"1",	"0" },
	{ "DynamicLightsCheck",	{ "r_dynamic", NULL },						"0",	NULL },
	{ "DecalsCheck",		{ "r_decals", NULL },						"0",	NULL },
	{ "Sky3DCheck",			{ "r_3dsky", NULL },						"0",	NULL },
	{ "GyroAimCheck",		{ "hl2u_gyro", NULL },						"0",	NULL },
	{ "GyroInvertCheck",	{ "hl2u_gyro_inverty", NULL },				"0",	NULL },
	{ "GamePadPanelCheck",	{ "hl2u_drcpanel", NULL },					"0",	NULL },
	{ "GamepadMenusCheck",	{ "hl2u_gamepadui", NULL },					"0",	NULL },
};

static bool IsOn( const ConVarRef &ref, const char *pszUnchecked )
{
	return fabsf( ref.GetFloat() - (float)atof( pszUnchecked ) ) > 0.0001f;
}

COptionsSubWiiU::COptionsSubWiiU( vgui::Panel *parent ) : PropertyPage( parent, NULL )
{
	m_Toggles = g_Toggles;
	m_nToggles = ARRAYSIZE( g_Toggles );

	for ( int i = 0; i < m_nToggles; i++ )
	{
		Toggle_t &t = m_Toggles[i];
		t.pBox = new CheckButton( this, t.pszControl, "" );
		t.bInitial = false;
	}

	// hl2u_debug_overlay is made by another module: 0 off, 1 compact, 2 full.
	m_pOverlayLabel = new Label( this, "OverlayLabel", "Debug overlay" );
	m_pOverlayCombo = new ComboBox( this, "OverlayCombo", 3, false );
	m_pOverlayCombo->AddItem( "Off", NULL );
	m_pOverlayCombo->AddItem( "Compact", NULL );
	m_pOverlayCombo->AddItem( "Full", NULL );
	m_nOverlayShown = 0;

	LoadControlSettings( "Resource\\OptionsSubWiiU.res" );

	// A card set up by an older version keeps its own copy of that file.
	static const struct { const char *pszControl; int y; const char *pszText; } s_Added[] =
	{
		{ "GyroAimCheck",		120,	"GamePad gyro aim" },
		{ "GyroInvertCheck",	154,	"Invert gyro up/down" },
		{ "GamepadMenusCheck",	222,	"Gamepad menus" },
	};
	for ( int i = 0; i < ARRAYSIZE( s_Added ); i++ )
	{
		Panel *pBox = FindChildByName( s_Added[i].pszControl );
		if ( !pBox )
			continue;
		int x, y;
		pBox->GetPos( x, y );
		if ( x == 0 && y == 0 )
		{
			pBox->SetBounds( 262, s_Added[i].y, 230, 24 );
			// The dialog puts every control back at its pin offset when it is sized.
			pBox->SetPinCorner( PIN_TOPLEFT, 262, s_Added[i].y );
			static_cast< CheckButton * >( pBox )->SetText( s_Added[i].pszText );
		}
	}

	// A convar this build does not have gets no control (the overlay's, a
	// toggle's): hidden, so the pad's focus search skips it.
	ConVarRef overlay( "hl2u_debug_overlay", true );
	bool bOverlay = overlay.IsValid();
	m_pOverlayLabel->SetVisible( bOverlay );
	m_pOverlayCombo->SetVisible( bOverlay );
	for ( int i = 0; i < m_nToggles; i++ )
	{
		Toggle_t &t = m_Toggles[i];
		ConVarRef a( t.pszCvar[0], true );
		bool bHave = a.IsValid();
		t.pBox->SetVisible( bHave );
	}
}

COptionsSubWiiU::~COptionsSubWiiU()
{
}

void COptionsSubWiiU::OnResetData()
{
	for ( int i = 0; i < m_nToggles; i++ )
	{
		Toggle_t &t = m_Toggles[i];
		for ( int c = 0; c < 2 && t.pszCvar[c]; c++ )
		{
			ConVarRef ref( t.pszCvar[c], true );
			t.szOn[c][0] = 0;
			if ( !ref.IsValid() )
				continue;
			if ( IsOn( ref, t.pszUnchecked ) )
				V_strncpy( t.szOn[c], ref.GetString(), sizeof( t.szOn[c] ) );
			else if ( atof( ref.GetDefault() ) != atof( t.pszUnchecked ) )
				V_strncpy( t.szOn[c], ref.GetDefault(), sizeof( t.szOn[c] ) );
			else
				V_strncpy( t.szOn[c], "1", sizeof( t.szOn[c] ) );
		}
		ConVarRef first( t.pszCvar[0], true );
		t.bInitial = first.IsValid() && IsOn( first, t.pszUnchecked );
		t.pBox->SetSelected( t.bInitial );
	}

	ConVarRef overlay( "hl2u_debug_overlay", true );
	if ( overlay.IsValid() )
	{
		m_nOverlayShown = clamp( overlay.GetInt(), 0, 2 );
		m_pOverlayCombo->ActivateItemByRow( m_nOverlayShown );
	}
}

void COptionsSubWiiU::OnApplyChanges()
{
	for ( int i = 0; i < m_nToggles; i++ )
	{
		Toggle_t &t = m_Toggles[i];
		bool bNow = t.pBox->IsSelected();
		if ( bNow == t.bInitial )
			continue;
		for ( int c = 0; c < 2 && t.pszCvar[c]; c++ )
		{
			ConVarRef ref( t.pszCvar[c], true );
			if ( !ref.IsValid() )
				continue;
			const char *pszValue = t.pszUnchecked;
			if ( bNow )
				pszValue = t.pszChecked ? t.pszChecked : t.szOn[c];
			ref.SetValue( pszValue );
		}
		t.bInitial = bNow;
	}

	ConVarRef overlay( "hl2u_debug_overlay", true );
	if ( overlay.IsValid() )
	{
		int nRow = m_pOverlayCombo->GetActiveItem();
		if ( nRow >= 0 && nRow != m_nOverlayShown )
		{
			overlay.SetValue( nRow );
			m_nOverlayShown = nRow;
		}
	}
}

void COptionsSubWiiU::OnControlModified()
{
	PostActionSignal( new KeyValues( "ApplyButtonEnable" ) );
}

void COptionsSubWiiU::OnTextChanged()
{
	OnControlModified();
}
