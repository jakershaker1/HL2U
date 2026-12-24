#ifndef GAMEPADUI_TOUCH_H
#define GAMEPADUI_TOUCH_H

// HL2U: a finger on the GamePad's screen, for the buttons and the frames.
//
// The Steam Deck version works by hovering: entering a button moves the
// selection to it, which can scroll the list and pull the button away before
// the click lands. A finger does not hover, so here nothing moves while it is
// down: a tap acts on release, and a drag scrolls the list.

#include "vgui/IInput.h"
#include "vgui/ISurface.h"
#include "vgui_controls/Controls.h"

// platform/wiiu/inputsystem_wiiu.cpp
extern "C" bool HL2U_FingerDown( void );

// gamepadui_options.cpp: a touch while a button is being chosen for an action
// cancels that. True if there was something to cancel.
bool GamepadUI_CancelKeyCapture();

class GamepadUITouch
{
public:
    bool IsDown() const { return m_bDown; }
    bool IsDragging() const { return m_bDragging; }

    void Begin()
    {
        m_bDown = true;
        m_bDragging = false;
        vgui::input()->GetCursorPos( m_nStartX, m_nStartY );
        m_nLastX = m_nStartX;
        m_nLastY = m_nStartY;
    }

    void End() { m_bDown = false; }

    // True once the finger has moved far enough to be a drag; dx, dy since the
    // last call.
    bool Move( int &dx, int &dy )
    {
        dx = dy = 0;
        if ( !m_bDown )
            return false;

        int x, y, w, h;
        vgui::input()->GetCursorPos( x, y );
        vgui::surface()->GetScreenSize( w, h );
        const int nSlack = h / 40;
        if ( !m_bDragging && abs( x - m_nStartX ) < nSlack && abs( y - m_nStartY ) < nSlack )
            return false;

        m_bDragging = true;
        dx = x - m_nLastX;
        dy = y - m_nLastY;
        m_nLastX = x;
        m_nLastY = y;
        return true;
    }

private:
    bool m_bDown = false;
    bool m_bDragging = false;
    int m_nStartX = 0, m_nStartY = 0;
    int m_nLastX = 0, m_nLastY = 0;
};

#endif // GAMEPADUI_TOUCH_H
