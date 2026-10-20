//========= HL2U: the Wii U tab of the Options dialog. ====================//
//
// Purpose: toggles for the settings that cost the most rendering time on the
//          console, and for the debug features, so a hardware test can try a
//          change without a keyboard. Each control is bound to an existing
//          convar by name and is written by the dialog's Apply/OK.
//
//=============================================================================//

#ifndef OPTIONS_SUB_WIIU_H
#define OPTIONS_SUB_WIIU_H
#ifdef _WIN32
#pragma once
#endif

#include <vgui_controls/PropertyPage.h>

namespace vgui
{
	class CheckButton;
	class ComboBox;
	class Label;
}

//-----------------------------------------------------------------------------
// Purpose: Wii U render cost and debug toggles, part of OptionsDialog
//-----------------------------------------------------------------------------
class COptionsSubWiiU : public vgui::PropertyPage
{
	DECLARE_CLASS_SIMPLE( COptionsSubWiiU, vgui::PropertyPage );

public:
	COptionsSubWiiU( vgui::Panel *parent );
	~COptionsSubWiiU();

	virtual void OnResetData();
	virtual void OnApplyChanges();

	struct Toggle_t;

private:
	MESSAGE_FUNC( OnControlModified, "ControlModified" );
	MESSAGE_FUNC( OnTextChanged, "TextChanged" );
	MESSAGE_FUNC_PTR( OnCheckButtonChecked, "CheckButtonChecked", panel )
	{
		OnControlModified();
	}

	enum { MAX_TOGGLES = 16 };
	Toggle_t			*m_Toggles;
	int					m_nToggles;

	vgui::Label			*m_pOverlayLabel;
	vgui::ComboBox		*m_pOverlayCombo;
	int					m_nOverlayShown;
};

#endif // OPTIONS_SUB_WIIU_H
