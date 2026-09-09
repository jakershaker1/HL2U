//=============================================================================
// IInputSystem for the Wii U port, backed by VPAD.
//
// This is the port's ONLY input path, deliberately. vgui, the menu and the
// client DLL all read input through IInputSystem - Source has no other door -
// so anything that reads VPAD directly is a parallel path that has to be
// deleted again the moment real HL2 input matters.
//
// What that means concretely:
//   - VPAD is read here, in PollInputState(), and nowhere else.
//   - GamePad buttons are reported as the Xbox-style ButtonCode_t values
//     Source's joystick code already understands (KEY_XBUTTON_A and friends),
//     so joystick bindings in a stock config work without translation.
//   - Sticks are reported through GetAnalogValue as JOYSTICK_AXIS(0, ...) in
//     DirectInput's -32768..32767 range, which is what in_joystick.cpp scales
//     against.
//   - Button transitions become IE_ButtonPressed / IE_ButtonReleased events,
//     which is how vgui receives them.
//
// The contract vgui depends on is still honoured:
//   GetPollCount()  must advance every frame, or CMatSystemSurface::RunFrame
//                   early-returns forever and vgui never ticks.
//   PollInputState() is what advances it.
//=============================================================================

#include "inputsystem/iinputsystem.h"
#include "tier1/interface.h"
#include "tier2/tier2.h"
#include "tier0/dbg.h"

#include <vpad/input.h>

#include <string.h>


class CInputSystemWiiU : public IInputSystem
{
public:
    virtual ~CInputSystemWiiU() {}

    //--- polling ----------------------------------------------------------
    virtual void PollInputState() override;
    virtual int  GetPollCount() const override { return m_nPollCount; }
    virtual int  GetPollTick() const override { return m_nPollCount; }
    virtual int  GetEventCount() const override { return m_nEventCount; }
    virtual const InputEvent_t *GetEventData() const override { return m_Events; }
    virtual void SetCursorPosition(int x, int y) override { m_nCursorX = x; m_nCursorY = y; }

    //--- IAppSystem -------------------------------------------------------
    virtual bool Connect(CreateInterfaceFn factory) override { return true; }
    virtual void Disconnect() override {}
    virtual void *QueryInterface(const char *pInterfaceName) override { return NULL; }
    virtual InitReturnVal_t Init() override { return INIT_OK; }
    virtual void Shutdown() override {}

private:
    // Queue one event per button transition plus the axes. A frame cannot
    // produce more transitions than there are buttons, so this cannot overflow
    // from real input - the cap is here so a malformed read cannot run past
    // the array either.
    enum { MAX_EVENTS = 64 };

    void QueueButton( ButtonCode_t code, bool bDown );
    void QueueAnalog( AnalogCode_t code, int nValue );
    void QueueStickAsButtons( int nValue, ButtonCode_t negative,
                              ButtonCode_t positive );

    // Advanced by PollInputState, which runs once at the top of every frame,
    // before ISurface::RunFrame reads it. Starting at 0 keeps those exactly
    // one apart: CMatSystemSurface::RunFrame warns "Vgui is losing input
    // messages" whenever the gap is anything else, and a spurious version of
    // that warning is worse than none, because the real one matters.
    int m_nPollCount = 0;
    int m_nCursorX = 0;
    int m_nCursorY = 0;

    InputEvent_t m_Events[MAX_EVENTS] = {};
    int          m_nEventCount = 0;

    // Button state, indexed by ButtonCode_t. BUTTON_CODE_LAST is a few
    // hundred entries; a flat array is simpler and faster than anything
    // cleverer at this size.
    bool m_bButtonDown[BUTTON_CODE_LAST] = {};
    int  m_nButtonPressedTick[BUTTON_CODE_LAST] = {};
    int  m_nButtonReleasedTick[BUTTON_CODE_LAST] = {};

    int m_nAnalogValue[ANALOG_CODE_LAST] = {};
    int m_nAnalogDelta[ANALOG_CODE_LAST] = {};

    bool m_bJoystickEnabled = true;

public:
    //--- generated inert defaults -----------------------------------------
    virtual void AttachToWindow(void* hWnd) override { }
    virtual void DetachFromWindow() override { }
    virtual void EnableInput(bool bEnable) override { }
    virtual void EnableMessagePump(bool bEnable) override { }
    virtual bool IsButtonDown(ButtonCode_t code) const override
    { return ( code > 0 && code < BUTTON_CODE_LAST ) ? m_bButtonDown[code] : false; }
    virtual int GetButtonPressedTick(ButtonCode_t code) const override
    { return ( code > 0 && code < BUTTON_CODE_LAST ) ? m_nButtonPressedTick[code] : 0; }
    virtual int GetButtonReleasedTick(ButtonCode_t code) const override
    { return ( code > 0 && code < BUTTON_CODE_LAST ) ? m_nButtonReleasedTick[code] : 0; }
    virtual int GetAnalogValue(AnalogCode_t code) const override
    { return ( code >= 0 && code < ANALOG_CODE_LAST ) ? m_nAnalogValue[code] : 0; }
    virtual int GetAnalogDelta(AnalogCode_t code) const override
    { return ( code >= 0 && code < ANALOG_CODE_LAST ) ? m_nAnalogDelta[code] : 0; }
    // Inject an event as though the pad had produced it.
    //
    // Source's own inputsystem implements this, and it is what makes the menu
    // testable without a controller in hand: a scripted press goes through the
    // same queue, the same ISurface::RunFrame, the same focus lookup and the
    // same Button::DoClick as a real one. Anything it proves, it proves about
    // the real path - only the VPAD read itself is left out.
    virtual void PostUserEvent(const InputEvent_t &event) override
    {
        if ( m_nEventCount >= MAX_EVENTS )
            return;

        m_Events[m_nEventCount++] = event;

        // Keep the polled state in step with the queue. Without this,
        // IsButtonDown and the event stream would disagree, and the on-screen
        // readout - whose whole job is to be believed - would be the one
        // that was wrong.
        if ( event.m_nType == IE_ButtonPressed || event.m_nType == IE_ButtonReleased )
        {
            const ButtonCode_t code = (ButtonCode_t)event.m_nData2;
            if ( code > 0 && code < BUTTON_CODE_LAST )
            {
                const bool bDown = ( event.m_nType == IE_ButtonPressed );
                m_bButtonDown[code] = bDown;
                if ( bDown )
                    m_nButtonPressedTick[code] = m_nPollCount;
                else
                    m_nButtonReleasedTick[code] = m_nPollCount;
            }
        }
    }
    virtual int GetJoystickCount() const override { return 1; }
    virtual void EnableJoystickInput(int nJoystick, bool bEnable) override
    { m_bJoystickEnabled = bEnable; }
    virtual void EnableJoystickDiagonalPOV(int nJoystick, bool bEnable) override { }
    virtual void SampleDevices(void) override { PollInputState(); }
    virtual void SetRumble(float fLeftMotor, float fRightMotor, int userId) override { }
    virtual void StopRumble(void) override { }
    virtual void ResetInputState() override
    {
        memset( m_bButtonDown, 0, sizeof( m_bButtonDown ) );
        memset( m_nAnalogValue, 0, sizeof( m_nAnalogValue ) );
        memset( m_nAnalogDelta, 0, sizeof( m_nAnalogDelta ) );
        m_nEventCount = 0;
    }
    virtual void SetPrimaryUserId(int userId) override { }
    virtual const char * ButtonCodeToString(ButtonCode_t code) const override { return NULL; }
    virtual const char * AnalogCodeToString(AnalogCode_t code) const override { return NULL; }
    virtual ButtonCode_t StringToButtonCode(const char *pString) const override { return ButtonCode_t(); }
    virtual AnalogCode_t StringToAnalogCode(const char *pString) const override { return AnalogCode_t(); }
    virtual void SleepUntilInput(int nMaxSleepTimeMS) override { }
    virtual ButtonCode_t VirtualKeyToButtonCode(int nVirtualKey) const override { return ButtonCode_t(); }
    virtual int ButtonCodeToVirtualKey(ButtonCode_t code) const override { return 0; }
    virtual ButtonCode_t ScanCodeToButtonCode(int lParam) const override { return ButtonCode_t(); }
    virtual void * GetHapticsInterfaceAddress() const override { return NULL; }
    virtual void SetNovintPure(bool bPure) override { }
    virtual bool GetRawMouseAccumulators(int& accumX, int& accumY) override { return false; }
    virtual bool GetTouchAccumulators(int fingerId, float &dx, float &dy) override { return false; }
    virtual void SetConsoleTextMode(bool bConsoleTextMode) override { }
    virtual ISteamController* SteamControllerInterface() override { return NULL; }
    virtual uint32 GetNumSteamControllersConnected() override { return 0; }
    virtual bool IsSteamControllerActive() override { return false; }
    virtual bool IsSteamControllerConnected() override { return false; }
    virtual int GetSteamControllerIndexForSlot(int nSlot) override { return 0; }
    virtual bool GetRadialMenuStickValues(int nSlot, float &fX, float &fY) override { return false; }
    virtual void ActivateSteamControllerActionSetForSlot(uint64 nSlot, GameActionSet_t eActionSet) override { }
    virtual ControllerActionSetHandle_t GetActionSetHandle(GameActionSet_t eActionSet) override { return ControllerActionSetHandle_t(); }
    virtual ControllerActionSetHandle_t GetActionSetHandle(const char* szActionSet) override { return ControllerActionSetHandle_t(); }
    virtual EControllerActionOrigin GetSteamControllerActionOrigin(const char* action, GameActionSet_t action_set) override { return EControllerActionOrigin(); }
    virtual EControllerActionOrigin GetSteamControllerActionOrigin(const char* action, ControllerActionSetHandle_t action_set_handle) override { return EControllerActionOrigin(); }
    virtual const wchar_t* GetSteamControllerFontCharacterForActionOrigin(EControllerActionOrigin origin) override { return NULL; }
    virtual const wchar_t* GetSteamControllerDescriptionForActionOrigin(EControllerActionOrigin origin) override { return NULL; }
    virtual void SetSkipControllerInitialization(bool bSkip) override { }
    virtual void StartTextInput() override { }
};

//-----------------------------------------------------------------------------
void CInputSystemWiiU::QueueButton( ButtonCode_t code, bool bDown )
{
    if ( code <= 0 || code >= BUTTON_CODE_LAST )
        return;

    // Only transitions are events. A held button generates one press and one
    // release, not one per frame - vgui and the client both count on that.
    if ( m_bButtonDown[code] == bDown )
        return;

    m_bButtonDown[code] = bDown;
    if ( bDown )
        m_nButtonPressedTick[code] = m_nPollCount;
    else
        m_nButtonReleasedTick[code] = m_nPollCount;

    if ( m_nEventCount >= MAX_EVENTS )
        return;

    InputEvent_t &e = m_Events[m_nEventCount++];
    e.m_nType = bDown ? IE_ButtonPressed : IE_ButtonReleased;
    e.m_nTick = m_nPollCount;
    e.m_nData = code;
    e.m_nData2 = code;      // the "virtual key"; no keyboard here
    e.m_nData3 = 0;

}

//-----------------------------------------------------------------------------
void CInputSystemWiiU::QueueAnalog( AnalogCode_t code, int nValue )
{
    if ( code < 0 || code >= ANALOG_CODE_LAST )
        return;

    m_nAnalogDelta[code] = nValue - m_nAnalogValue[code];
    m_nAnalogValue[code] = nValue;

    if ( m_nAnalogDelta[code] == 0 || m_nEventCount >= MAX_EVENTS )
        return;

    InputEvent_t &e = m_Events[m_nEventCount++];
    e.m_nType = IE_AnalogValueChanged;
    e.m_nTick = m_nPollCount;
    e.m_nData = code;
    e.m_nData2 = nValue;
    e.m_nData3 = m_nAnalogDelta[code];
}

//-----------------------------------------------------------------------------
// One stick axis reported a second time as a pair of buttons.
//
// Source does this too, and every menu in the game depends on it: vgui
// navigates on KEY_XSTICK1_UP / _DOWN (Panel::OnKeyCodePressed), which are
// button codes, not axis values. Without this the stick moves the camera and
// does nothing at all in a menu, which reads as "the menu ignores the stick"
// rather than as a missing translation.
//
// Two thresholds rather than one. A single threshold chatters: a stick held
// near it emits press/release every frame, and vgui would step through a menu
// several times per second from a thumb that had not moved. The release
// threshold is well below the press one, so leaving the detent takes a
// deliberate return towards centre.
//-----------------------------------------------------------------------------
void CInputSystemWiiU::QueueStickAsButtons( int nValue, ButtonCode_t negative,
                                            ButtonCode_t positive )
{
    // Of full scale: press past 60%, release back inside 40%.
    const int kPress   = (int)( 32767 * 0.60f );
    const int kRelease = (int)( 32767 * 0.40f );

    const bool bWasNeg = m_bButtonDown[negative];
    const bool bWasPos = m_bButtonDown[positive];

    const bool bNeg = bWasNeg ? ( nValue < -kRelease ) : ( nValue < -kPress );
    const bool bPos = bWasPos ? ( nValue >  kRelease ) : ( nValue >  kPress );

    QueueButton( negative, bNeg );
    QueueButton( positive, bPos );
}

//-----------------------------------------------------------------------------
// Read the GamePad and turn it into Source input.
//-----------------------------------------------------------------------------
void CInputSystemWiiU::PollInputState()
{
    ++m_nPollCount;
    m_nEventCount = 0;

    VPADStatus status;
    VPADReadError err = VPAD_READ_SUCCESS;

    const int32_t nRead = VPADRead( VPAD_CHAN_0, &status, 1, &err );

    // Say once whether there is a pad at all.
    //
    // Everything downstream reports a pad that reads successfully and is not
    // being touched exactly the same as no pad: zero on every axis, nothing
    // held. Those need different fixes - one is a controller that is not bound,
    // the other is a translation that is not working - and without this line
    // there is nothing anywhere that tells them apart.
    //
    // VPAD_CHAN_0 is the GamePad specifically. Under Cemu that means the
    // emulated controller 1 has to be set to "Wii U GamePad"; with it set to a
    // Pro Controller or a Classic Controller this read fails every frame and
    // the port sees no input at all, which is not obvious from anything on
    // screen.
    static bool s_bReportedRead = false;
    if ( !s_bReportedRead )
    {
        if ( nRead > 0 && err == VPAD_READ_SUCCESS )
        {
            Msg( "HL2U: input: GamePad on VPAD_CHAN_0 reading ok\n" );
            s_bReportedRead = true;
        }
        else if ( err != VPAD_READ_NO_SAMPLES )
        {
            // NO_SAMPLES is ordinary at startup - the pad has been found but
            // has not produced a sample yet - so only a real error is worth
            // a line, and only the first one.
            Warning( "HL2U: input: VPADRead(VPAD_CHAN_0) failed, err=%d, "
                     "read=%d. No GamePad input will reach anything. Under "
                     "Cemu, set emulated controller 1 to 'Wii U GamePad'.\n",
                     (int)err, (int)nRead );
            s_bReportedRead = true;
        }
    }

    if ( nRead <= 0 || err != VPAD_READ_SUCCESS || !m_bJoystickEnabled )
    {
        // No pad this frame. Release anything that was held rather than
        // leaving it stuck down - a button that never comes up is worse than
        // one that never goes down, because it keeps firing.
        for ( int i = JOYSTICK_FIRST; i <= JOYSTICK_LAST; ++i )
        {
            if ( m_bButtonDown[i] )
                QueueButton( (ButtonCode_t)i, false );
        }
        return;
    }

    const uint32_t h = status.hold;

    // Face buttons. Nintendo's A/B and X/Y sit where Xbox's B/A and Y/X do
    // physically, but Source's KEY_XBUTTON_A means "accept" and on Wii U that
    // is A - so this maps by role, not by position, and a stock joystick
    // binding does the right thing.
    QueueButton( KEY_XBUTTON_A, ( h & VPAD_BUTTON_A ) != 0 );
    QueueButton( KEY_XBUTTON_B, ( h & VPAD_BUTTON_B ) != 0 );
    QueueButton( KEY_XBUTTON_X, ( h & VPAD_BUTTON_X ) != 0 );
    QueueButton( KEY_XBUTTON_Y, ( h & VPAD_BUTTON_Y ) != 0 );

    QueueButton( KEY_XBUTTON_LEFT_SHOULDER,  ( h & VPAD_BUTTON_L ) != 0 );
    QueueButton( KEY_XBUTTON_RIGHT_SHOULDER, ( h & VPAD_BUTTON_R ) != 0 );

    // ZL/ZR are digital on this hardware but Source treats the triggers as
    // axis-buttons; reporting them as such is what lets +attack bind to them.
    QueueButton( KEY_XBUTTON_LTRIGGER, ( h & VPAD_BUTTON_ZL ) != 0 );
    QueueButton( KEY_XBUTTON_RTRIGGER, ( h & VPAD_BUTTON_ZR ) != 0 );

    QueueButton( KEY_XBUTTON_START, ( h & VPAD_BUTTON_PLUS ) != 0 );
    QueueButton( KEY_XBUTTON_BACK,  ( h & VPAD_BUTTON_MINUS ) != 0 );

    QueueButton( KEY_XBUTTON_STICK1, ( h & VPAD_BUTTON_STICK_L ) != 0 );
    QueueButton( KEY_XBUTTON_STICK2, ( h & VPAD_BUTTON_STICK_R ) != 0 );

    // D-pad, as POV buttons.
    QueueButton( KEY_XBUTTON_UP,    ( h & VPAD_BUTTON_UP ) != 0 );
    QueueButton( KEY_XBUTTON_DOWN,  ( h & VPAD_BUTTON_DOWN ) != 0 );
    QueueButton( KEY_XBUTTON_LEFT,  ( h & VPAD_BUTTON_LEFT ) != 0 );
    QueueButton( KEY_XBUTTON_RIGHT, ( h & VPAD_BUTTON_RIGHT ) != 0 );

    // Sticks.
    //
    // VPAD gives -1..1 floats; Source's joystick path is written against
    // DirectInput's -32768..32767, and in_joystick.cpp scales against that
    // range. The y axes are negated because Source's convention is
    // screen-style (positive is down/back) while VPAD's is stick-style.
    //
    // The deadzone is deliberately NOT applied here. Source has its own
    // (joy_deadzone / joy_response_curve), and applying one at this level
    // would silently compose with it - the player would set a deadzone and get
    // a larger one, with nothing to explain the difference.
    const float kScale = 32767.0f;
    const int nLeftX  = (int)(  status.leftStick.x  * kScale );
    const int nLeftY  = (int)( -status.leftStick.y  * kScale );
    const int nRightX = (int)(  status.rightStick.x * kScale );
    const int nRightY = (int)( -status.rightStick.y * kScale );

    QueueAnalog( JOYSTICK_AXIS( 0, JOY_AXIS_X ), nLeftX );
    QueueAnalog( JOYSTICK_AXIS( 0, JOY_AXIS_Y ), nLeftY );
    QueueAnalog( JOYSTICK_AXIS( 0, JOY_AXIS_U ), nRightX );
    QueueAnalog( JOYSTICK_AXIS( 0, JOY_AXIS_R ), nRightY );

    // The same four axes again, as the button codes vgui navigates on.
    // Both reports are correct and both are wanted: the camera reads the
    // axis, the menu reads the button.
    //
    // Y is already screen-style above, so a stick pushed forward is
    // negative - which is why forward pairs with _UP and not _DOWN.
    QueueStickAsButtons( nLeftX,  KEY_XSTICK1_LEFT, KEY_XSTICK1_RIGHT );
    QueueStickAsButtons( nLeftY,  KEY_XSTICK1_UP,   KEY_XSTICK1_DOWN );
    QueueStickAsButtons( nRightX, KEY_XSTICK2_LEFT, KEY_XSTICK2_RIGHT );
    QueueStickAsButtons( nRightY, KEY_XSTICK2_UP,   KEY_XSTICK2_DOWN );
}

static CInputSystemWiiU g_InputSystemWiiU;
EXPOSE_SINGLE_INTERFACE_GLOBALVAR(CInputSystemWiiU, IInputSystem,
                                  INPUTSYSTEM_INTERFACE_VERSION, g_InputSystemWiiU)
