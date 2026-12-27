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
#include "tier1/convar.h"
#include "tier1/strtools.h"     // V_strncpy, V_stricmp (cmdscript @waitload)
#include "cdll_int.h"
#include "materialsystem/imaterialsystem.h"
// Valve's button and axis names (nilusr/inputsystem/key_translation.cpp,
// compiled into this library): "JOY1", "A_BUTTON", "Z AXIS POS", "X AXIS".
#include "../../nilusr/inputsystem/key_translation.h"

#include <coreinit/atomic.h>
#include <coreinit/time.h>
#include <nsyskbd/nsyskbd.h>
#include <nsyshid/hid.h>
#include <vpad/input.h>
#include <padscore/kpad.h>
#include <padscore/wpad.h>

#include <whb/sdcard.h>

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

bool HL2U_IsMouseAttached();


// What one poll found across every device. Defined below, next to the readers
// that fill it; named here because the class declares them.
struct PollState_t;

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
    virtual void SetCursorPosition(int x, int y) override
    {
        m_nCursorX = x;
        m_nCursorY = y;
        m_nAnalogValue[MOUSE_X] = x;
        m_nAnalogValue[MOUSE_Y] = y;
        m_nAnalogDelta[MOUSE_X] = 0;
        m_nAnalogDelta[MOUSE_Y] = 0;
    }

    //--- IAppSystem -------------------------------------------------------
    virtual bool Connect(CreateInterfaceFn factory) override { return true; }
    virtual void Disconnect() override {}
    virtual void *QueryInterface(const char *pInterfaceName) override { return NULL; }
    virtual InitReturnVal_t Init() override;
    virtual void Shutdown() override;

private:
    // Queue one event per button transition plus the axes, USB keyboard keys,
    // and mouse movement/wheel ticks.
    enum { MAX_EVENTS = 256 };

    void ReadGamePad( PollState_t &state );
    void QueueMenuTouch( PollState_t &state );
    void QueueFinger( InputEventType_t type, float x, float y );
    void ReadKPad( PollState_t &state );
    void ReadUsbKeyboard();
    void ReadUsbMouse();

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
    int m_nCursorX = 640;
    int m_nCursorY = 360;
    int m_nRawMouseX = 0;
    int m_nRawMouseY = 0;
    int m_nMouseWheelTotal = 0;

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
    bool m_bInitialised = false;
    bool m_bUsbInit = false;

    // Poll census. The no-sample count is the one that matters: it is how
    // often VPADRead is asked for a state the pad has not produced yet, and
    // this file used to treat every one of those as "everything was released".
    // Reported rather than asserted, because the rate depends on how the
    // frame rate lines up with the pad's own 60 Hz and that is not something
    // to reason about from a desk.
    int m_nPolls = 0;
    int m_nNoSample = 0;
    int m_nEventsQueued = 0;
    int m_nPollsWithButton = 0;

    // What each controller was holding and tilting at its last real sample,
    // so a poll that finds no new sample (VPAD_READ_NO_SAMPLES /
    // KPAD_ERROR_NO_SAMPLES) contributes the state that still applies rather
    // than dropping buttons or analog sticks to zero for a frame.
    struct LastPadState_t
    {
        uint32_t m_nButtons = 0;
        float    m_flLeftX = 0.0f;
        float    m_flLeftY = 0.0f;
        float    m_flRightX = 0.0f;
        float    m_flRightY = 0.0f;
        bool     m_bConnected = false;
    };

    LastPadState_t m_LastGamePad;
    LastPadState_t m_LastKPad[4];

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
        memset( &m_LastGamePad, 0, sizeof( m_LastGamePad ) );
        memset( m_LastKPad, 0, sizeof( m_LastKPad ) );
        m_nAnalogValue[MOUSE_X] = m_nCursorX;
        m_nAnalogValue[MOUSE_Y] = m_nCursorY;
        m_nRawMouseX = 0;
        m_nRawMouseY = 0;
        m_nEventCount = 0;
    }
    virtual void SetPrimaryUserId(int userId) override { }
    // Names, by Valve's own tables. These four were stubs returning NULL and
    // code 0, which is what "bind" asks: every bind in every config, and so
    // all of 360controller.cfg, named BUTTON_CODE_INVALID's neighbour and
    // bound nothing (docs/ENGINE_BRINGUP.md section 9.20). The pad is always
    // an "xcontroller" here, so both spellings of a pad button are accepted
    // ("JOY1" and "A_BUTTON"), as on a PC with a 360 pad plugged in.
    virtual const char * ButtonCodeToString(ButtonCode_t code) const override
    { return ( code >= 0 && code < BUTTON_CODE_LAST ) ? ButtonCode_ButtonCodeToString( code, true ) : ""; }
    virtual const char * AnalogCodeToString(AnalogCode_t code) const override
    { return ( code >= 0 && code < ANALOG_CODE_LAST ) ? AnalogCode_AnalogCodeToString( code ) : ""; }
    virtual ButtonCode_t StringToButtonCode(const char *pString) const override
    { return ButtonCode_StringToButtonCode( pString, true ); }
    virtual AnalogCode_t StringToAnalogCode(const char *pString) const override
    { return AnalogCode_StringToAnalogCode( pString ); }
    virtual void SleepUntilInput(int nMaxSleepTimeMS) override { }
    virtual ButtonCode_t VirtualKeyToButtonCode(int nVirtualKey) const override { return ButtonCode_t(); }
    virtual int ButtonCodeToVirtualKey(ButtonCode_t code) const override { return 0; }
    virtual ButtonCode_t ScanCodeToButtonCode(int lParam) const override { return ButtonCode_t(); }
    virtual void * GetHapticsInterfaceAddress() const override { return NULL; }
    virtual void SetNovintPure(bool bPure) override { }
    virtual bool GetRawMouseAccumulators(int& accumX, int& accumY) override
    {
        accumX = m_nRawMouseX;
        accumY = m_nRawMouseY;
        m_nRawMouseX = 0;
        m_nRawMouseY = 0;
        return HL2U_IsMouseAttached() || accumX != 0 || accumY != 0;
    }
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

    //--- census -----------------------------------------------------------
    void ReportPolls();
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
// The logical buttons this port drives, and the Source code each one becomes.
//
// Every physical device fills this same small set, so the merge below is a
// bitwise OR and the transition logic downstream does not know or care which
// controller a press came from. Adding a device is adding a reader; it is not
// adding a code path.
//-----------------------------------------------------------------------------
enum LogicalButton_t
{
    LB_A = 0, LB_B, LB_X, LB_Y,
    LB_L, LB_R, LB_ZL, LB_ZR,
    LB_START, LB_BACK,
    LB_STICK1, LB_STICK2,
    LB_UP, LB_DOWN, LB_LEFT, LB_RIGHT,
    LB_COUNT
};

static const ButtonCode_t kLogicalToButtonCode[LB_COUNT] =
{
    // Face buttons. Nintendo's A/B and X/Y sit where Xbox's B/A and Y/X do
    // physically, but Source's KEY_XBUTTON_A means "accept" and on every
    // Nintendo pad that is A - so this maps by role, not by position, and a
    // stock joystick binding does the right thing.
    KEY_XBUTTON_A, KEY_XBUTTON_B, KEY_XBUTTON_X, KEY_XBUTTON_Y,
    KEY_XBUTTON_LEFT_SHOULDER, KEY_XBUTTON_RIGHT_SHOULDER,
    // ZL/ZR are digital on this hardware but Source treats the triggers as
    // axis-buttons; reporting them as such is what lets +attack bind to them.
    KEY_XBUTTON_LTRIGGER, KEY_XBUTTON_RTRIGGER,
    KEY_XBUTTON_START, KEY_XBUTTON_BACK,
    KEY_XBUTTON_STICK1, KEY_XBUTTON_STICK2,
    KEY_XBUTTON_UP, KEY_XBUTTON_DOWN, KEY_XBUTTON_LEFT, KEY_XBUTTON_RIGHT,
};

//-----------------------------------------------------------------------------
// What one poll found, across every device.
//-----------------------------------------------------------------------------
struct PollState_t
{
    uint32_t m_nButtons;      // bit per LogicalButton_t
    float    m_flLeftX, m_flLeftY;
    float    m_flRightX, m_flRightY;
    bool     m_bAnyDevice;    // at least one controller answered

    void Set( LogicalButton_t b, bool bDown )
    {
        if ( bDown )
            m_nButtons |= ( 1u << b );
    }

    // Sticks merge by magnitude rather than by sum: two devices pushing the
    // same way must not produce double deflection, and a device sitting at
    // rest must not cancel one that is being used.
    void Stick( float &flOut, float flIn )
    {
        if ( ( flIn < 0.0f ? -flIn : flIn ) > ( flOut < 0.0f ? -flOut : flOut ) )
            flOut = flIn;
    }
};

//-----------------------------------------------------------------------------
// The GamePad's touch screen. A touch-down (not-touched to touched) is logged
// and kept, scaled to the DRC's 854x480 pixels, until HL2U_GetDRCTouchDown
// (drc_panel.cpp, once a frame) takes it. A touch is not a pad button: it
// reaches no binding.
//
// While a menu is up the GamePad mirrors the TV, so the touch is also the
// menus' mouse: PollInputState reports it as IE_FingerDown / _Motion / _Up,
// which vguimatsurface/Input.cpp turns into the cursor and the left button.
//-----------------------------------------------------------------------------
namespace
{
    // Written by the drawing side (drc_panel.cpp) once a frame.
    volatile bool s_bMenuTouch = false;
    float s_flTouchX = 0.0f, s_flTouchY = 0.0f;     // 0..1, last sample
    bool  s_bFingerDown = false;                    // reported to vgui
    bool  s_bParkCursor = false;                    // after a lift

    // "hl2u_tap" / "hl2u_press": injected input, for tests over rcon.
    struct Inject_t
    {
        int   nTouchPolls, nTouchTotal;
        float x0, y0, x1, y1;
        int   nPressPolls;
        uint32_t nButtons;
    };
    Inject_t s_Inject = {};

    bool s_bTouchHeld = false;
    bool s_bTouchPending = false;
    int  s_nTouchX = 0, s_nTouchY = 0;
}

// For the gamepad menus (game/gamepadui/gamepadui_touch.h).
extern "C" bool HL2U_FingerDown( void )
{
    return s_bFingerDown;
}

void HL2U_SetMenuTouch( bool bMenu )
{
    s_bMenuTouch = bMenu;
}

bool HL2U_GetDRCTouchDown( int *pX, int *pY )
{
    if ( !s_bTouchPending )
        return false;
    s_bTouchPending = false;
    *pX = s_nTouchX;
    *pY = s_nTouchY;
    return true;
}

//-----------------------------------------------------------------------------
// The GamePad's gyro, turned into the degrees the player has aimed since the
// client last asked (CInput::GyroMove, game/client/in_joystick.cpp).
//
// VPAD reports turn rate in revolutions per second, about the pad's own axes:
//   +x  the top edge tips away from the player (aim down)
//   +y  about the screen's normal; a left turn when the pad lies flat
//   +z  about the pad's vertical; a left turn when the pad stands upright
// People hold it somewhere between flat and upright, so neither y nor z alone
// is "turn left". The accelerometer reads (0,-1,0) with the pad flat, that is,
// it points down in these same axes, so the turn about the room's vertical is
// the rate projected on its opposite. That works at any holding angle.
//-----------------------------------------------------------------------------
namespace
{
    const int   GYRO_MAX_SAMPLES   = 16;        // per poll; the pad samples faster than we draw
    const float GYRO_MAX_STEP      = 0.1f;      // s: a longer gap is a hitch, not a turn
    const float GYRO_GRAVITY_TIME  = 0.1f;      // s: smooths hand shake out of "down"
    const float GYRO_STILL_TIME    = 1.0f;      // s at rest before the drift is measured
    const float GYRO_STILL_RANGE   = 0.003f;    // rev/s: more spread than this is a hand
    const float GYRO_MAX_BIAS      = 0.01f;     // rev/s: more than this is a slow turn
    const float GYRO_STEADY_RATE   = 1.0f;      // deg/s: turns slower than this are damped

    struct GyroState_t
    {
        OSTime  nLastRead;          // 0: no sample yet
        OSTime  nLastTaken;
        bool    bHaveDown;
        float   down[3];
        float   bias[3];
        // The window the drift is measured over.
        float   lo[3], hi[3], sum[3];
        float   flStill;
        // Degrees not yet taken, in Source's signs: +yaw left, +pitch down.
        float   flYaw, flPitch;
    };
    GyroState_t s_Gyro = {};

    float SecondsSince( OSTime nNow, OSTime nThen )
    {
        return (float)OSTicksToMicroseconds( nNow - nThen ) * 1.0e-6f;
    }

    // Newer wut spells the field "accelerometer", older "accelorometer".
    template< class T >
    auto GetAcc( const T *p, int ) -> decltype( &p->accelerometer.acc ) { return &p->accelerometer.acc; }
    template< class T >
    auto GetAcc( const T *p, long ) -> decltype( &p->accelorometer.acc ) { return &p->accelorometer.acc; }

    void ReadGyro( const VPADStatus *pSamples, int nSamples )
    {
        GyroState_t &g = s_Gyro;

        const OSTime nNow = OSGetTime();
        const float dt = g.nLastRead ? SecondsSince( nNow, g.nLastRead ) : 0.0f;
        g.nLastRead = nNow;
        if ( dt <= 0.0f || dt > GYRO_MAX_STEP )
        {
            g.flStill = 0.0f;
            return;
        }

        float rate[3] = {}, acc[3] = {};
        for ( int i = 0; i < nSamples; ++i )
        {
            const VPADVec3D *pAcc = GetAcc( &pSamples[i], 0 );
            rate[0] += pSamples[i].gyro.x;
            rate[1] += pSamples[i].gyro.y;
            rate[2] += pSamples[i].gyro.z;
            acc[0]  += pAcc->x;
            acc[1]  += pAcc->y;
            acc[2]  += pAcc->z;
        }

        // A pad lying still reads a small constant: that is the drift.
        bool bStill = true;
        for ( int i = 0; i < 3; ++i )
        {
            rate[i] /= nSamples;
            acc[i] /= nSamples;
            if ( g.flStill <= 0.0f )
            {
                g.lo[i] = g.hi[i] = rate[i];
                g.sum[i] = 0.0f;
            }
            g.lo[i] = MIN( g.lo[i], rate[i] );
            g.hi[i] = MAX( g.hi[i], rate[i] );
            g.sum[i] += rate[i] * dt;
            if ( g.hi[i] - g.lo[i] > GYRO_STILL_RANGE || fabsf( rate[i] ) > GYRO_MAX_BIAS )
                bStill = false;
        }
        g.flStill = bStill ? g.flStill + dt : 0.0f;
        if ( g.flStill >= GYRO_STILL_TIME )
        {
            for ( int i = 0; i < 3; ++i )
                g.bias[i] = g.sum[i] / g.flStill;
            g.flStill = 0.0f;
        }
        for ( int i = 0; i < 3; ++i )
            rate[i] -= g.bias[i];

        const float flBlend = g.bHaveDown ? dt / ( GYRO_GRAVITY_TIME + dt ) : 1.0f;
        for ( int i = 0; i < 3; ++i )
            g.down[i] += ( acc[i] - g.down[i] ) * flBlend;
        g.bHaveDown = true;

        const float flDown = sqrtf( g.down[0] * g.down[0] + g.down[1] * g.down[1] +
                                    g.down[2] * g.down[2] );
        // No usable "down" (free fall, or no accelerometer data): take the pad
        // as lying flat.
        float flYaw = rate[1];
        if ( flDown > 0.2f )
            flYaw = -( rate[0] * g.down[0] + rate[1] * g.down[1] +
                       rate[2] * g.down[2] ) / flDown;
        flYaw *= 360.0f;
        float flPitch = rate[0] * 360.0f;

        // Fade out the last of the noise instead of cutting it off, so a slow
        // aim starts smoothly.
        const float flSpeed = sqrtf( flYaw * flYaw + flPitch * flPitch );
        if ( flSpeed < GYRO_STEADY_RATE )
        {
            flYaw *= flSpeed / GYRO_STEADY_RATE;
            flPitch *= flSpeed / GYRO_STEADY_RATE;
        }

        g.flYaw += flYaw * dt;
        g.flPitch += flPitch * dt;
    }
}

// The aim since the last call, in degrees. Whatever built up while nobody was
// asking (a menu, a pause, a load) is dropped, or the view would jump.
extern "C" void HL2U_TakeGyroAim( float *pYaw, float *pPitch )
{
    const OSTime nNow = OSGetTime();
    const bool bFresh = s_Gyro.nLastTaken &&
                        SecondsSince( nNow, s_Gyro.nLastTaken ) < 0.25f;
    s_Gyro.nLastTaken = nNow;
    *pYaw = bFresh ? s_Gyro.flYaw : 0.0f;
    *pPitch = bFresh ? s_Gyro.flPitch : 0.0f;
    s_Gyro.flYaw = s_Gyro.flPitch = 0.0f;
}

// For tests over rcon, like hl2u_tap: the pad turned by this much at once.
CON_COMMAND( hl2u_gyro_turn, "Turn the GamePad: hl2u_gyro_turn yaw pitch (degrees, + is left and down)" )
{
    if ( args.ArgC() < 3 )
    {
        Msg( "usage: hl2u_gyro_turn yaw pitch\n" );
        return;
    }
    s_Gyro.flYaw += (float)atof( args[1] );
    s_Gyro.flPitch += (float)atof( args[2] );
}

//-----------------------------------------------------------------------------
// The GamePad, through VPAD.
//-----------------------------------------------------------------------------
void CInputSystemWiiU::ReadGamePad( PollState_t &state )
{
    // Every sample since the last poll, newest first. The gyro wants them all;
    // buttons, sticks and touch use the newest.
    VPADStatus samples[GYRO_MAX_SAMPLES];
    const VPADStatus &status = samples[0];
    VPADReadError err = VPAD_READ_SUCCESS;

    const int32_t nRead = VPADRead( VPAD_CHAN_0, samples, GYRO_MAX_SAMPLES, &err );

    // NO_SAMPLES is not a failure, and treating it as one is a bug this code
    // had. The GamePad produces a sample every 1/60 s; the game polls once per
    // rendered frame, which is close to but not locked to that rate, so a
    // handful of polls every second legitimately find nothing new. "No new
    // sample" means the pad's state is UNCHANGED, not that everything was let
    // go - releasing on it turns a held button or stick into a
    // press/release/press stutter at the frame rate, which in a vgui menu is a
    // single tap on the stick walking several items down the list. Report the
    // device as present and contribute both the buttons and stick deflections
    // we already had.
    if ( nRead <= 0 && err == VPAD_READ_NO_SAMPLES )
    {
        ++m_nNoSample;
        state.m_bAnyDevice = true;
        state.m_nButtons |= m_LastGamePad.m_nButtons;
        state.Stick( state.m_flLeftX,  m_LastGamePad.m_flLeftX );
        state.Stick( state.m_flLeftY,  m_LastGamePad.m_flLeftY );
        state.Stick( state.m_flRightX, m_LastGamePad.m_flRightX );
        state.Stick( state.m_flRightY, m_LastGamePad.m_flRightY );
        return;
    }

    if ( nRead <= 0 || err != VPAD_READ_SUCCESS )
    {
        memset( &m_LastGamePad, 0, sizeof( m_LastGamePad ) );
        s_Gyro.nLastRead = 0;
        return;
    }

    state.m_bAnyDevice = true;
    m_LastGamePad.m_bConnected = true;

    ReadGyro( samples, MIN( (int)nRead, GYRO_MAX_SAMPLES ) );

    {
        VPADTouchData touch;
        VPADGetTPCalibratedPoint( VPAD_CHAN_0, &touch, &status.tpNormal );
        const bool bTouched = touch.touched != 0 && ( touch.validity & 0x3 ) == 0;
        if ( bTouched )
        {
            s_flTouchX = clamp( touch.x / 1280.0f, 0.0f, 0.999f );
            s_flTouchY = clamp( touch.y / 720.0f, 0.0f, 0.999f );
        }
        if ( bTouched && !s_bTouchHeld )
        {
            // Calibrated points are in the 1280x720 touch space.
            s_nTouchX = (int)touch.x * 854 / 1280;
            s_nTouchY = (int)touch.y * 480 / 720;
            s_bTouchPending = true;
            Msg( "HL2U: touch down raw %d,%d -> DRC %d,%d\n",
                 (int)touch.x, (int)touch.y, s_nTouchX, s_nTouchY );
        }
        s_bTouchHeld = bTouched;
    }

    const uint32_t h = status.hold;
    PollState_t pad = {};

    pad.Set( LB_A,      ( h & VPAD_BUTTON_A ) != 0 );
    pad.Set( LB_B,      ( h & VPAD_BUTTON_B ) != 0 );
    pad.Set( LB_X,      ( h & VPAD_BUTTON_X ) != 0 );
    pad.Set( LB_Y,      ( h & VPAD_BUTTON_Y ) != 0 );
    pad.Set( LB_L,      ( h & VPAD_BUTTON_L ) != 0 );
    pad.Set( LB_R,      ( h & VPAD_BUTTON_R ) != 0 );
    pad.Set( LB_ZL,     ( h & VPAD_BUTTON_ZL ) != 0 );
    pad.Set( LB_ZR,     ( h & VPAD_BUTTON_ZR ) != 0 );
    pad.Set( LB_START,  ( h & VPAD_BUTTON_PLUS ) != 0 );
    pad.Set( LB_BACK,   ( h & VPAD_BUTTON_MINUS ) != 0 );
    pad.Set( LB_STICK1, ( h & VPAD_BUTTON_STICK_L ) != 0 );
    pad.Set( LB_STICK2, ( h & VPAD_BUTTON_STICK_R ) != 0 );
    pad.Set( LB_UP,     ( h & VPAD_BUTTON_UP ) != 0 );
    pad.Set( LB_DOWN,   ( h & VPAD_BUTTON_DOWN ) != 0 );
    pad.Set( LB_LEFT,   ( h & VPAD_BUTTON_LEFT ) != 0 );
    pad.Set( LB_RIGHT,  ( h & VPAD_BUTTON_RIGHT ) != 0 );

    m_LastGamePad.m_nButtons = pad.m_nButtons;
    m_LastGamePad.m_flLeftX  = status.leftStick.x;
    m_LastGamePad.m_flLeftY  = status.leftStick.y;
    m_LastGamePad.m_flRightX = status.rightStick.x;
    m_LastGamePad.m_flRightY = status.rightStick.y;

    state.m_nButtons |= pad.m_nButtons;
    state.Stick( state.m_flLeftX,  status.leftStick.x );
    state.Stick( state.m_flLeftY,  status.leftStick.y );
    state.Stick( state.m_flRightX, status.rightStick.x );
    state.Stick( state.m_flRightY, status.rightStick.y );
}

//-----------------------------------------------------------------------------
// Pro Controllers, Classic Controllers and Wii Remotes, through KPAD.
//
// This is the half that was missing, and it is why "my controller does nothing"
// and "the scripted menu test passes" were both true at once. VPAD_CHAN_0 is
// the GamePad and ONLY the GamePad. A Wii U Pro Controller is a different
// device on a different bus - KPAD/WPAD - and no amount of reading VPAD will
// ever see it. Under Cemu the failure is especially quiet: the emulator always
// presents a GamePad on VPAD channel 0, so VPADRead succeeds and reports
// "reading ok" every time while every button the player mapped is being
// delivered to the Pro Controller the port never read.
//
// Four channels, because KPAD numbers its controllers separately from the
// GamePad and player one may be on any of them.
//-----------------------------------------------------------------------------
void CInputSystemWiiU::ReadKPad( PollState_t &state )
{
    for ( int nChan = 0; nChan < 4; ++nChan )
    {
        KPADStatus status;
        KPADError err = KPAD_ERROR_OK;
        LastPadState_t &last = m_LastKPad[nChan];

        const int32_t nRead =
            (int32_t)KPADReadEx( (KPADChan)nChan, &status, 1, &err );

        // Like VPAD, KPADReadEx returns KPAD_ERROR_NO_SAMPLES when a connected
        // controller has not produced a new Bluetooth packet since the last
        // poll. Preserve the channel's last sample rather than dropping its
        // held buttons and stick axes for the frame.
        if ( nRead <= 0 && err == KPAD_ERROR_NO_SAMPLES )
        {
            if ( last.m_bConnected )
            {
                state.m_bAnyDevice = true;
                state.m_nButtons |= last.m_nButtons;
                state.Stick( state.m_flLeftX,  last.m_flLeftX );
                state.Stick( state.m_flLeftY,  last.m_flLeftY );
                state.Stick( state.m_flRightX, last.m_flRightX );
                state.Stick( state.m_flRightY, last.m_flRightY );
            }
            continue;
        }

        if ( nRead <= 0 || err != KPAD_ERROR_OK )
        {
            memset( &last, 0, sizeof( last ) );
            continue;
        }

        state.m_bAnyDevice = true;
        PollState_t pad = {};

        switch ( status.extensionType )
        {
        case WPAD_EXT_PRO_CONTROLLER:
        {
            const uint32_t h = status.pro.hold;
            pad.Set( LB_A,      ( h & WPAD_PRO_BUTTON_A ) != 0 );
            pad.Set( LB_B,      ( h & WPAD_PRO_BUTTON_B ) != 0 );
            pad.Set( LB_X,      ( h & WPAD_PRO_BUTTON_X ) != 0 );
            pad.Set( LB_Y,      ( h & WPAD_PRO_BUTTON_Y ) != 0 );
            pad.Set( LB_L,      ( h & WPAD_PRO_TRIGGER_L ) != 0 );
            pad.Set( LB_R,      ( h & WPAD_PRO_TRIGGER_R ) != 0 );
            pad.Set( LB_ZL,     ( h & WPAD_PRO_TRIGGER_ZL ) != 0 );
            pad.Set( LB_ZR,     ( h & WPAD_PRO_TRIGGER_ZR ) != 0 );
            pad.Set( LB_START,  ( h & WPAD_PRO_BUTTON_PLUS ) != 0 );
            pad.Set( LB_BACK,   ( h & WPAD_PRO_BUTTON_MINUS ) != 0 );
            pad.Set( LB_STICK1, ( h & WPAD_PRO_BUTTON_STICK_L ) != 0 );
            pad.Set( LB_STICK2, ( h & WPAD_PRO_BUTTON_STICK_R ) != 0 );
            pad.Set( LB_UP,     ( h & WPAD_PRO_BUTTON_UP ) != 0 );
            pad.Set( LB_DOWN,   ( h & WPAD_PRO_BUTTON_DOWN ) != 0 );
            pad.Set( LB_LEFT,   ( h & WPAD_PRO_BUTTON_LEFT ) != 0 );
            pad.Set( LB_RIGHT,  ( h & WPAD_PRO_BUTTON_RIGHT ) != 0 );

            pad.m_flLeftX  = status.pro.leftStick.x;
            pad.m_flLeftY  = status.pro.leftStick.y;
            pad.m_flRightX = status.pro.rightStick.x;
            pad.m_flRightY = status.pro.rightStick.y;
            break;
        }

        case WPAD_EXT_CLASSIC:
        case WPAD_EXT_MPLUS_CLASSIC:
        {
            const uint32_t h = status.classic.hold;
            pad.Set( LB_A,     ( h & WPAD_CLASSIC_BUTTON_A ) != 0 );
            pad.Set( LB_B,     ( h & WPAD_CLASSIC_BUTTON_B ) != 0 );
            pad.Set( LB_X,     ( h & WPAD_CLASSIC_BUTTON_X ) != 0 );
            pad.Set( LB_Y,     ( h & WPAD_CLASSIC_BUTTON_Y ) != 0 );
            pad.Set( LB_L,     ( h & WPAD_CLASSIC_BUTTON_L ) != 0 );
            pad.Set( LB_R,     ( h & WPAD_CLASSIC_BUTTON_R ) != 0 );
            pad.Set( LB_ZL,    ( h & WPAD_CLASSIC_BUTTON_ZL ) != 0 );
            pad.Set( LB_ZR,    ( h & WPAD_CLASSIC_BUTTON_ZR ) != 0 );
            pad.Set( LB_START, ( h & WPAD_CLASSIC_BUTTON_PLUS ) != 0 );
            pad.Set( LB_BACK,  ( h & WPAD_CLASSIC_BUTTON_MINUS ) != 0 );
            pad.Set( LB_UP,    ( h & WPAD_CLASSIC_BUTTON_UP ) != 0 );
            pad.Set( LB_DOWN,  ( h & WPAD_CLASSIC_BUTTON_DOWN ) != 0 );
            pad.Set( LB_LEFT,  ( h & WPAD_CLASSIC_BUTTON_LEFT ) != 0 );
            pad.Set( LB_RIGHT, ( h & WPAD_CLASSIC_BUTTON_RIGHT ) != 0 );

            pad.m_flLeftX  = status.classic.leftStick.x;
            pad.m_flLeftY  = status.classic.leftStick.y;
            pad.m_flRightX = status.classic.rightStick.x;
            pad.m_flRightY = status.classic.rightStick.y;
            break;
        }

        default:
        {
            // A bare Wii Remote, or one with a Nunchuk. Held sideways, which
            // is the only way its face buttons make sense for a menu: A and B
            // are accept and back, 1 and 2 fall where X and Y would, and the
            // d-pad rotates with the remote. Not a good way to play Half-Life
            // 2, but a perfectly good way to work a menu, and a player with
            // nothing else plugged in should not be stuck.
            const uint32_t h = status.hold;
            pad.Set( LB_A,     ( h & WPAD_BUTTON_A ) != 0 );
            pad.Set( LB_B,     ( h & WPAD_BUTTON_B ) != 0 );
            pad.Set( LB_X,     ( h & WPAD_BUTTON_1 ) != 0 );
            pad.Set( LB_Y,     ( h & WPAD_BUTTON_2 ) != 0 );
            pad.Set( LB_START, ( h & WPAD_BUTTON_PLUS ) != 0 );
            pad.Set( LB_BACK,  ( h & WPAD_BUTTON_MINUS ) != 0 );

            // Sideways: the remote's "up" is the player's left.
            pad.Set( LB_UP,    ( h & WPAD_BUTTON_RIGHT ) != 0 );
            pad.Set( LB_DOWN,  ( h & WPAD_BUTTON_LEFT ) != 0 );
            pad.Set( LB_LEFT,  ( h & WPAD_BUTTON_UP ) != 0 );
            pad.Set( LB_RIGHT, ( h & WPAD_BUTTON_DOWN ) != 0 );

            if ( status.extensionType == WPAD_EXT_NUNCHUK ||
                 status.extensionType == WPAD_EXT_MPLUS_NUNCHUK )
            {
                pad.Set( LB_ZL, ( status.nunchuk.hold & WPAD_NUNCHUK_BUTTON_Z ) != 0 );
                pad.Set( LB_ZR, ( status.nunchuk.hold & WPAD_NUNCHUK_BUTTON_C ) != 0 );
                pad.m_flLeftX = status.nunchuk.stick.x;
                pad.m_flLeftY = status.nunchuk.stick.y;
            }
            break;
        }
        }

        last.m_bConnected = true;
        last.m_nButtons   = pad.m_nButtons;
        last.m_flLeftX    = pad.m_flLeftX;
        last.m_flLeftY    = pad.m_flLeftY;
        last.m_flRightX   = pad.m_flRightX;
        last.m_flRightY   = pad.m_flRightY;

        state.m_nButtons |= pad.m_nButtons;
        state.Stick( state.m_flLeftX,  pad.m_flLeftX );
        state.Stick( state.m_flLeftY,  pad.m_flLeftY );
        state.Stick( state.m_flRightX, pad.m_flRightX );
        state.Stick( state.m_flRightY, pad.m_flRightY );
    }
}

//-----------------------------------------------------------------------------
// "padscript <file>" in hl2u_map.txt: a scripted pad for the engine path.
//
// The file is text in the card's wiiu/hl2u directory. Each line is a time in
// seconds and the state the pad holds from then until the next line:
//
//     # seconds   state
//     0      -
//     4      ly=1              left stick forward
//     9.5    ly=1 rx=0.4       ... while turning right
//     11     a                 A held
//     11.2   -
//
// Sticks are lx ly rx ry in -1..1, stick-style (ly=1 is forward, rx=1 is
// right). Buttons are a b x y l r zl zr start back ls rs up down left right,
// the pad's own names. "-" is everything released. '#' starts a comment.
//
// Time zero is the first poll at which the engine says the local client is in
// the game (IVEngineClient::IsInGame), so a script does not depend on how long
// the map took to load. It is wall-clock time after that.
//
// The state replaces whatever the real pads reported, at the one place they
// are merged, so everything downstream - events, analog values, the stick-as-
// button codes, the client's bindings - is the real path. What it leaves out
// is VPAD and KPAD themselves. docs/TESTING.md section 4.1.
//-----------------------------------------------------------------------------
namespace
{
    struct PadScriptStep_t
    {
        float    m_flTime;
        uint32_t m_nButtons;
        float    m_flLeftX, m_flLeftY, m_flRightX, m_flRightY;
        char     m_szText[64];
    };

    const int        kMaxPadScriptSteps = 512;
    PadScriptStep_t  s_PadScript[kMaxPadScriptSteps];
    int              s_nPadScriptSteps = 0;
    int              s_iPadScriptStep = -1;
    double           s_flPadScriptStart = -1.0;
    IVEngineClient  *s_pPadScriptEngine = NULL;

    const char *const kPadScriptButtons[LB_COUNT] =
    {
        "a", "b", "x", "y", "l", "r", "zl", "zr", "start", "back",
        "ls", "rs", "up", "down", "left", "right",
    };

    bool ParsePadScriptToken( const char *pszToken, PadScriptStep_t &step )
    {
        if ( !strcmp( pszToken, "-" ) )
            return true;

        float *pAxis = NULL;
        if ( !strncmp( pszToken, "lx=", 3 ) ) pAxis = &step.m_flLeftX;
        else if ( !strncmp( pszToken, "ly=", 3 ) ) pAxis = &step.m_flLeftY;
        else if ( !strncmp( pszToken, "rx=", 3 ) ) pAxis = &step.m_flRightX;
        else if ( !strncmp( pszToken, "ry=", 3 ) ) pAxis = &step.m_flRightY;
        if ( pAxis )
        {
            float fl = (float)atof( pszToken + 3 );
            *pAxis = fl < -1.0f ? -1.0f : ( fl > 1.0f ? 1.0f : fl );
            return true;
        }

        for ( int i = 0; i < LB_COUNT; ++i )
        {
            if ( !strcmp( pszToken, kPadScriptButtons[i] ) )
            {
                step.m_nButtons |= ( 1u << i );
                return true;
            }
        }
        return false;
    }

    // The scripted state for this poll, if a script is loaded and running.
    void ApplyPadScript( PollState_t &state )
    {
        if ( s_nPadScriptSteps <= 0 )
            return;

        if ( s_flPadScriptStart < 0.0 )
        {
            if ( !s_pPadScriptEngine )
            {
                s_pPadScriptEngine = (IVEngineClient *)CreateInterface(
                    VENGINE_CLIENT_INTERFACE_VERSION, NULL );
            }
            if ( !s_pPadScriptEngine || !s_pPadScriptEngine->IsInGame() )
                return;
            s_flPadScriptStart = Plat_FloatTime();
            Msg( "HL2U: padscript: client is in the game, clock started\n" );
        }

        const float flNow = (float)( Plat_FloatTime() - s_flPadScriptStart );
        int iStep = s_iPadScriptStep;
        while ( iStep + 1 < s_nPadScriptSteps && s_PadScript[iStep + 1].m_flTime <= flNow )
            ++iStep;
        if ( iStep < 0 )
            return;

        const PadScriptStep_t &step = s_PadScript[iStep];
        if ( iStep != s_iPadScriptStep )
        {
            s_iPadScriptStep = iStep;
            Msg( "HL2U: padscript: %.2f s, step %d of %d: %s\n", flNow,
                 iStep + 1, s_nPadScriptSteps, step.m_szText );
        }

        state.m_bAnyDevice = true;
        state.m_nButtons = step.m_nButtons;
        state.m_flLeftX = step.m_flLeftX;
        state.m_flLeftY = step.m_flLeftY;
        state.m_flRightX = step.m_flRightX;
        state.m_flRightY = step.m_flRightY;
    }
}

// Called by main() when hl2u_map.txt names a script. pszName is a file name
// in the card's wiiu/hl2u directory.
bool HL2U_LoadPadScript( const char *pszName )
{
    char szPath[256];
    const char *pszMount = WHBGetSdCardMountPath();
    snprintf( szPath, sizeof( szPath ), "%s/" HL2U_SD_DIR "/%s",
              pszMount ? pszMount : "/vol/external01", pszName );

    FILE *fp = fopen( szPath, "r" );
    if ( !fp )
    {
        Warning( "HL2U: padscript: cannot open %s\n", szPath );
        return false;
    }

    s_nPadScriptSteps = 0;
    char szLine[256];
    int nLine = 0, nBad = 0;
    while ( fgets( szLine, sizeof( szLine ), fp ) && s_nPadScriptSteps < kMaxPadScriptSteps )
    {
        ++nLine;
        if ( char *pszComment = strchr( szLine, '#' ) )
            *pszComment = 0;

        char *pszSave = NULL;
        char *pszTok = strtok_r( szLine, " \t\r\n", &pszSave );
        if ( !pszTok )
            continue;

        PadScriptStep_t step;
        memset( &step, 0, sizeof( step ) );
        step.m_flTime = (float)atof( pszTok );

        bool bOk = true;
        size_t nText = 0;
        while ( ( pszTok = strtok_r( NULL, " \t\r\n", &pszSave ) ) != NULL )
        {
            if ( !ParsePadScriptToken( pszTok, step ) )
            {
                Warning( "HL2U: padscript: %s line %d: unknown token '%s'\n", pszName, nLine, pszTok );
                bOk = false;
            }
            const size_t nLen = strlen( pszTok );
            if ( nText + nLen + 2 < sizeof( step.m_szText ) )
            {
                if ( nText ) step.m_szText[nText++] = ' ';
                memcpy( step.m_szText + nText, pszTok, nLen );
                nText += nLen;
            }
        }
        if ( nText == 0 )
            strcpy( step.m_szText, "-" );

        // Times must not go backwards: the player walks the list once.
        if ( s_nPadScriptSteps > 0 && step.m_flTime < s_PadScript[s_nPadScriptSteps - 1].m_flTime )
        {
            Warning( "HL2U: padscript: %s line %d: time goes backwards, line ignored\n", pszName, nLine );
            bOk = false;
        }
        if ( !bOk )
        {
            ++nBad;
            continue;
        }
        s_PadScript[s_nPadScriptSteps++] = step;
    }
    fclose( fp );

    s_iPadScriptStep = -1;
    s_flPadScriptStart = -1.0;
    Msg( "HL2U: padscript: %s - %d step(s), %d line(s) refused, last at %.2f s\n", szPath,
         s_nPadScriptSteps, nBad,
         s_nPadScriptSteps ? s_PadScript[s_nPadScriptSteps - 1].m_flTime : 0.0f );
    return s_nPadScriptSteps > 0;
}

//-----------------------------------------------------------------------------
// "cmdscript <file>" in hl2u_map.txt: timed console commands for the engine
// path, the companion of "padscript" for getting somewhere without walking.
//
// The file is text in the card's wiiu/hl2u directory. Each line is a time in
// seconds and a console command line, issued once when the time is reached:
//
//     # seconds   command
//     5      sv_cheats 1
//     6      noclip
//     7      setpos -4236 -1154 64
//     8      setang 0 90 0
//     20     changelevel d1_trainstation_02
//
// Time zero is the same as padscript's: the first poll at which the local
// client is in the game. The clock then runs on (wall time) through later
// level changes, so lines after a "changelevel" are timed from the first map.
// A line is held back while the client is not in the game (a level is
// loading), and issued at the first poll after it is.
//
// HL2U (benchmark tour, tools/bench/README.md): a line whose command is
// "@waitload" is not sent to the engine. When it comes due the script waits
// for the client to leave the game (the level change a preceding "map" line
// started) and enter it again, then restarts the clock at zero: the lines
// after it are timed from the moment the new level is in the game, however
// long it took to load. Times may start again from 0 after it. If the client
// has not left the game within 60 s (the level change failed) the clock is
// restarted anyway, with a warning.
//
// The commands go through IVEngineClient::ClientCmd_Unrestricted, i.e. into
// the engine's own command buffer exactly as if typed at the console. Cheat-
// protected commands need "sv_cheats 1" first, and that only takes once a map
// is active - which is why time zero is where it is. docs/TESTING.md 4.1.
//-----------------------------------------------------------------------------
namespace
{
    struct CmdScriptStep_t
    {
        float m_flTime;
        char  m_szCmd[200];
        bool  m_bWaitLoad;      // "@waitload" (see above)
    };

    const int        kMaxCmdScriptSteps = 2048;  // HL2U: long turn soaks (HARDWARE_TEST 10.4)
    CmdScriptStep_t  s_CmdScript[kMaxCmdScriptSteps];
    int              s_nCmdScriptSteps = 0;
    int              s_iCmdScriptNext = 0;
    double           s_flCmdScriptStart = -1.0;
    IVEngineClient  *s_pCmdScriptEngine = NULL;
    int              s_nCmdScriptWaitPhase = 0;    // @waitload: 1 = until out of the game, 2 = until back in
    double           s_flCmdScriptWaitStart = 0.0;
    char             s_szCmdScriptWaitLevel[64];   // level name when @waitload began

    void RunCmdScript()
    {
        if ( s_iCmdScriptNext >= s_nCmdScriptSteps && s_nCmdScriptWaitPhase == 0 )
            return;

        if ( !s_pCmdScriptEngine )
        {
            s_pCmdScriptEngine = (IVEngineClient *)CreateInterface(
                VENGINE_CLIENT_INTERFACE_VERSION, NULL );
        }
        if ( !s_pCmdScriptEngine )
            return;

        // "@waitload" comes due even while a level is loading (the "map"
        // line before it may already have taken the client out of the game).
        if ( s_nCmdScriptWaitPhase == 0 && s_flCmdScriptStart >= 0.0 &&
             s_iCmdScriptNext < s_nCmdScriptSteps && s_CmdScript[s_iCmdScriptNext].m_bWaitLoad &&
             s_CmdScript[s_iCmdScriptNext].m_flTime <= (float)( Plat_FloatTime() - s_flCmdScriptStart ) )
        {
            ++s_iCmdScriptNext;
            const bool bInGame = s_pCmdScriptEngine->IsInGame();
            Msg( "HL2U: cmdscript: %.2f s, line %d of %d: @waitload (%s)\n",
                 (float)( Plat_FloatTime() - s_flCmdScriptStart ), s_iCmdScriptNext,
                 s_nCmdScriptSteps, bInGame ? "still in the old level" : "loading" );
            s_nCmdScriptWaitPhase = bInGame ? 1 : 2;
            s_flCmdScriptWaitStart = Plat_FloatTime();
            const char *pszLevel = bInGame ? s_pCmdScriptEngine->GetLevelName() : NULL;
            V_strncpy( s_szCmdScriptWaitLevel, pszLevel ? pszLevel : "", sizeof( s_szCmdScriptWaitLevel ) );
            return;
        }

        // "@waitload": out of the game, then back in, then the clock restarts.
        // The input poll may not run while a level loads, so a different
        // level name counts as having been out of the game.
        if ( s_nCmdScriptWaitPhase == 1 )
        {
            const char *pszLevel = s_pCmdScriptEngine->IsInGame() ? s_pCmdScriptEngine->GetLevelName() : NULL;
            if ( !s_pCmdScriptEngine->IsInGame() ||
                 ( pszLevel && V_stricmp( pszLevel, s_szCmdScriptWaitLevel ) != 0 ) )
            {
                s_nCmdScriptWaitPhase = 2;
            }
            else if ( Plat_FloatTime() - s_flCmdScriptWaitStart > 60.0 )
            {
                Warning( "HL2U: cmdscript: @waitload - the client never left the game in 60 s "
                         "(level change failed?), clock restarted anyway\n" );
                s_nCmdScriptWaitPhase = 0;
                s_flCmdScriptStart = Plat_FloatTime();
            }
            return;
        }
        if ( s_nCmdScriptWaitPhase == 2 )
        {
            if ( !s_pCmdScriptEngine->IsInGame() )
                return;
            s_nCmdScriptWaitPhase = 0;
            s_flCmdScriptStart = Plat_FloatTime();
            Msg( "HL2U: cmdscript: level loaded after %.1f s, clock restarted\n",
                 (float)( s_flCmdScriptStart - s_flCmdScriptWaitStart ) );
            return;
        }

        if ( s_iCmdScriptNext >= s_nCmdScriptSteps || !s_pCmdScriptEngine->IsInGame() )
            return;

        if ( s_flCmdScriptStart < 0.0 )
        {
            s_flCmdScriptStart = Plat_FloatTime();
            Msg( "HL2U: cmdscript: client is in the game, clock started\n" );
        }

        // One command per poll: a command that changes the level must not be
        // followed in the same buffer by lines meant for the next map.
        const float flNow = (float)( Plat_FloatTime() - s_flCmdScriptStart );
        const CmdScriptStep_t &step = s_CmdScript[s_iCmdScriptNext];
        if ( step.m_flTime > flNow || step.m_bWaitLoad )   // @waitload: handled above, next poll
            return;

        ++s_iCmdScriptNext;
        Msg( "HL2U: cmdscript: %.2f s, line %d of %d: %s\n", flNow,
             s_iCmdScriptNext, s_nCmdScriptSteps, step.m_szCmd );
        s_pCmdScriptEngine->ClientCmd_Unrestricted( step.m_szCmd );
    }
}

// Called by main() when hl2u_map.txt names a command script. pszName is a file
// name in the card's wiiu/hl2u directory.
bool HL2U_LoadCmdScript( const char *pszName )
{
    char szPath[256];
    const char *pszMount = WHBGetSdCardMountPath();
    snprintf( szPath, sizeof( szPath ), "%s/" HL2U_SD_DIR "/%s",
              pszMount ? pszMount : "/vol/external01", pszName );

    FILE *fp = fopen( szPath, "r" );
    if ( !fp )
    {
        Warning( "HL2U: cmdscript: cannot open %s\n", szPath );
        return false;
    }

    s_nCmdScriptSteps = 0;
    char szLine[256];
    int nLine = 0, nBad = 0;
    while ( fgets( szLine, sizeof( szLine ), fp ) && s_nCmdScriptSteps < kMaxCmdScriptSteps )
    {
        ++nLine;
        if ( char *pszComment = strchr( szLine, '#' ) )
            *pszComment = 0;

        // <seconds> <rest of the line, verbatim>
        char *psz = szLine;
        while ( *psz == ' ' || *psz == '\t' )
            ++psz;
        char *pszEnd = NULL;
        const float flTime = (float)strtod( psz, &pszEnd );
        if ( pszEnd == psz )
        {
            if ( *psz && *psz != '\r' && *psz != '\n' )
            {
                Warning( "HL2U: cmdscript: %s line %d: no time, line ignored\n", pszName, nLine );
                ++nBad;
            }
            continue;
        }
        psz = pszEnd;
        while ( *psz == ' ' || *psz == '\t' )
            ++psz;
        size_t nLen = strlen( psz );
        while ( nLen > 0 && (unsigned char)psz[nLen - 1] <= ' ' )
            psz[--nLen] = 0;
        if ( nLen == 0 )
            continue;

        CmdScriptStep_t &step = s_CmdScript[s_nCmdScriptSteps];
        if ( nLen >= sizeof( step.m_szCmd ) )
        {
            Warning( "HL2U: cmdscript: %s line %d: command too long, line ignored\n", pszName, nLine );
            ++nBad;
            continue;
        }
        if ( s_nCmdScriptSteps > 0 && flTime < s_CmdScript[s_nCmdScriptSteps - 1].m_flTime &&
             !s_CmdScript[s_nCmdScriptSteps - 1].m_bWaitLoad )   // times restart after @waitload
        {
            Warning( "HL2U: cmdscript: %s line %d: time goes backwards, line ignored\n", pszName, nLine );
            ++nBad;
            continue;
        }
        step.m_flTime = flTime;
        memcpy( step.m_szCmd, psz, nLen + 1 );
        step.m_bWaitLoad = !strcmp( step.m_szCmd, "@waitload" );
        ++s_nCmdScriptSteps;
    }
    fclose( fp );

    s_iCmdScriptNext = 0;
    s_flCmdScriptStart = -1.0;
    s_nCmdScriptWaitPhase = 0;
    Msg( "HL2U: cmdscript: %s - %d command(s), %d line(s) refused, last at %.2f s\n", szPath,
         s_nCmdScriptSteps, nBad,
         s_nCmdScriptSteps ? s_CmdScript[s_nCmdScriptSteps - 1].m_flTime : 0.0f );
    return s_nCmdScriptSteps > 0;
}

//-----------------------------------------------------------------------------
// USB Keyboard (nsyskbd) and USB Mouse (nsyshid).
//
// Callbacks run on CafeOS USB/IOSU threads: they MUST stay lock-free (no
// OSFastMutex across cores, never call Msg()/Warning(), and never call
// synchronous HID functions inside attach). Everything is drained onto the main
// thread once per frame in PollInputState() using atomic ops.
//-----------------------------------------------------------------------------
namespace
{
    // VGUI surface input event IDs beyond IE_FirstVguiEvent (see vguimatsurface/Input.cpp:43-50).
    enum
    {
        WIIU_IE_VGUI_KEYTYPED     = IE_FirstVguiEvent + 3,
        WIIU_IE_VGUI_KEYCODETYPED = IE_FirstVguiEvent + 4,
    };

    // --- Keyboard ring buffer (single-producer callback, single-consumer main) ---
    enum { KBD_RING_SIZE = 128 };
    struct UsbKeyEvent_t
    {
        uint8_t  hidCode;
        uint8_t  pressed;
        uint16_t utf16;
    };

    UsbKeyEvent_t     s_KeyRing[KBD_RING_SIZE] = {};
    volatile uint32_t s_nKeyHead = 0;
    volatile uint32_t s_nKeyTail = 0;
    volatile int32_t  s_nKbdAttachedCount = 0;
    volatile uint32_t s_bKbdLogAttach = 0;
    volatile uint8_t  s_nKbdAttachChan = 0;
    volatile uint32_t s_bKbdLogDetach = 0;
    volatile uint8_t  s_nKbdDetachChan = 0;
    volatile uint32_t s_bKbdDetachedClearKeys = 0;
    bool              s_bKbdClientActive = false;

    void OnKbdAttach( KBDAttachEvent *ev )
    {
        if ( !ev )
            return;
        __atomic_add_fetch( &s_nKbdAttachedCount, 1, __ATOMIC_RELEASE );
        s_nKbdAttachChan = ev->channel;
        __atomic_store_n( &s_bKbdLogAttach, 1u, __ATOMIC_RELEASE );
    }

    void OnKbdDetach( KBDAttachEvent *ev )
    {
        if ( !ev )
            return;
        int32_t count = __atomic_sub_fetch( &s_nKbdAttachedCount, 1, __ATOMIC_ACQ_REL );
        if ( count < 0 )
        {
            __atomic_store_n( &s_nKbdAttachedCount, 0, __ATOMIC_RELEASE );
            count = 0;
        }
        s_nKbdDetachChan = ev->channel;
        __atomic_store_n( &s_bKbdLogDetach, 1u, __ATOMIC_RELEASE );
        if ( count == 0 )
            __atomic_store_n( &s_bKbdDetachedClearKeys, 1u, __ATOMIC_RELEASE );
    }

    void OnKbdKey( KBDKeyEvent *ev )
    {
        if ( !ev )
            return;
        const uint32_t head = __atomic_load_n( &s_nKeyHead, __ATOMIC_RELAXED );
        const uint32_t tail = __atomic_load_n( &s_nKeyTail, __ATOMIC_ACQUIRE );
        const uint32_t next = ( head + 1u ) % KBD_RING_SIZE;
        if ( next != tail )
        {
            s_KeyRing[head].hidCode = ev->hidCode;
            s_KeyRing[head].pressed = ev->isPressedDown ? 1 : 0;
            s_KeyRing[head].utf16   = ev->asUTF16Character;
            __atomic_store_n( &s_nKeyHead, next, __ATOMIC_RELEASE );
        }
    }

    ButtonCode_t HidCodeToButtonCode( uint8_t hidCode )
    {
        if ( hidCode >= 0x04 && hidCode <= 0x1D )
            return (ButtonCode_t)( KEY_A + ( hidCode - 0x04 ) );
        if ( hidCode >= 0x1E && hidCode <= 0x26 )
            return (ButtonCode_t)( KEY_1 + ( hidCode - 0x1E ) );
        if ( hidCode == 0x27 )
            return KEY_0;
        if ( hidCode >= 0x3A && hidCode <= 0x45 )
            return (ButtonCode_t)( KEY_F1 + ( hidCode - 0x3A ) );

        switch ( hidCode )
        {
        case 0x28: return KEY_ENTER;
        case 0x29: return KEY_ESCAPE;
        case 0x2A: return KEY_BACKSPACE;
        case 0x2B: return KEY_TAB;
        case 0x2C: return KEY_SPACE;
        case 0x2D: return KEY_MINUS;
        case 0x2E: return KEY_EQUAL;
        case 0x2F: return KEY_LBRACKET;
        case 0x30: return KEY_RBRACKET;
        case 0x31: return KEY_BACKSLASH;
        case 0x33: return KEY_SEMICOLON;
        case 0x34: return KEY_APOSTROPHE;
        case 0x35: return KEY_BACKQUOTE;
        case 0x36: return KEY_COMMA;
        case 0x37: return KEY_PERIOD;
        case 0x38: return KEY_SLASH;
        case 0x39: return KEY_CAPSLOCK;
        case 0x47: return KEY_SCROLLLOCK;
        case 0x48: return KEY_BREAK;
        case 0x49: return KEY_INSERT;
        case 0x4A: return KEY_HOME;
        case 0x4B: return KEY_PAGEUP;
        case 0x4C: return KEY_DELETE;
        case 0x4D: return KEY_END;
        case 0x4E: return KEY_PAGEDOWN;
        case 0x4F: return KEY_RIGHT;
        case 0x50: return KEY_LEFT;
        case 0x51: return KEY_DOWN;
        case 0x52: return KEY_UP;
        case 0x53: return KEY_NUMLOCK;
        case 0x54: return KEY_PAD_DIVIDE;
        case 0x55: return KEY_PAD_MULTIPLY;
        case 0x56: return KEY_PAD_MINUS;
        case 0x57: return KEY_PAD_PLUS;
        case 0x58: return KEY_PAD_ENTER;
        case 0x59: return KEY_PAD_1;
        case 0x5A: return KEY_PAD_2;
        case 0x5B: return KEY_PAD_3;
        case 0x5C: return KEY_PAD_4;
        case 0x5D: return KEY_PAD_5;
        case 0x5E: return KEY_PAD_6;
        case 0x5F: return KEY_PAD_7;
        case 0x60: return KEY_PAD_8;
        case 0x61: return KEY_PAD_9;
        case 0x62: return KEY_PAD_0;
        case 0x63: return KEY_PAD_DECIMAL;
        case 0x65: return KEY_APP;
        case 0xE0: return KEY_LCONTROL;
        case 0xE1: return KEY_LSHIFT;
        case 0xE2: return KEY_LALT;
        case 0xE3: return KEY_LWIN;
        case 0xE4: return KEY_RCONTROL;
        case 0xE5: return KEY_RSHIFT;
        case 0xE6: return KEY_RALT;
        case 0xE7: return KEY_RWIN;
        default:   return KEY_NONE;
        }
    }

    bool IsPrintableHidKey( uint8_t hidCode )
    {
        // Only standard printable USB HID Usage Page 0x07 keys should emit
        // typed characters. CafeOS nsyskbd populates asUTF16Character with
        // non-printable / Private Use Area values for Shift, Backspace, etc.
        if ( hidCode >= 0x04 && hidCode <= 0x27 ) // A-Z, 1-9, 0
            return true;
        if ( hidCode == 0x2C )                    // Space
            return true;
        if ( hidCode >= 0x2D && hidCode <= 0x38 ) // -=[]\#;'`,./
            return true;
        if ( hidCode >= 0x54 && hidCode <= 0x57 ) // Keypad / * - +
            return true;
        if ( hidCode >= 0x59 && hidCode <= 0x64 ) // Keypad 1-0, ., Non-US backslash
            return true;
        if ( hidCode == 0x67 )                    // Keypad =
            return true;
        if ( hidCode >= 0x87 && hidCode <= 0x89 ) // International keys
            return true;
        return false;
    }

    bool IsPrintableUtf16( uint16_t ch )
    {
        if ( ch < 0x0020 || ch == 0x007F )        // C0 controls and DEL
            return false;
        if ( ch >= 0x0080 && ch <= 0x009F )       // C1 controls
            return false;
        if ( ch >= 0xD800 && ch <= 0xF8FF )       // Surrogates & Private Use Area
            return false;
        if ( ch >= 0xFDD0 )                       // Non-characters & specials
            return false;
        return true;
    }

    // --- Mouse (nsyshid) ---
    enum { MAX_USB_MICE = 4 };
    struct alignas(64) UsbMouseSlot_t
    {
        // Own 64-byte cache line at offset 0 for DMA cache coherency in HIDRead.
        alignas(64) uint8_t readBuf[64];
        uint32_t handle;
        uint16_t vid;
        uint16_t pid;
        uint16_t readLen;
        uint8_t  interfaceIndex;
        uint8_t  subClass;
        uint8_t  protocol;
        volatile uint32_t buttons;
        volatile uint32_t attached;
        bool     loggedFirstPacket;
        int32_t  setProtoErr;
    };

    UsbMouseSlot_t    s_MouseSlots[MAX_USB_MICE] = {};
    HIDClient         s_HidClient = {};
    bool              s_bHidClientAdded = false;
    bool              s_bHidSetupOk = false;

    volatile int32_t  s_nMouseAccumDX = 0;
    volatile int32_t  s_nMouseAccumDY = 0;
    volatile int32_t  s_nMouseAccumWheel = 0;
    volatile uint32_t s_nMouseButtonMask = 0;
    volatile int32_t  s_nMouseAttachedCount = 0;

    // Deferred main-thread logs for mouse events.
    volatile uint32_t s_bMouseLogAttach = 0;
    uint16_t          s_nMouseLogVid = 0;
    uint16_t          s_nMouseLogPid = 0;
    uint8_t           s_nMouseLogSubClass = 0;
    uint8_t           s_nMouseLogProtocol = 0;
    uint16_t          s_nMouseLogMaxRx = 0;
    volatile uint32_t s_bMouseLogDetach = 0;
    uint16_t          s_nMouseLogDetachVid = 0;
    uint16_t          s_nMouseLogDetachPid = 0;
    volatile uint32_t s_bMouseLogSetProto = 0;
    int32_t           s_nMouseLogSetProtoErr = 0;
    volatile uint32_t s_bMouseLogPacket = 0;
    uint8_t           s_nMouseLogPktBytes[8] = {};
    uint32_t          s_nMouseLogPktLen = 0;

    uint32_t RecomputeMouseButtonMask()
    {
        uint32_t mask = 0;
        for ( int i = 0; i < MAX_USB_MICE; ++i )
        {
            if ( __atomic_load_n( &s_MouseSlots[i].attached, __ATOMIC_ACQUIRE ) )
                mask |= __atomic_load_n( &s_MouseSlots[i].buttons, __ATOMIC_RELAXED );
        }
        return mask;
    }

    void OnMouseRead( uint32_t handle, int32_t error, uint8_t *buffer,
                      uint32_t bytesTransferred, void *userContext )
    {
        UsbMouseSlot_t *slot = (UsbMouseSlot_t *)userContext;
        if ( !slot )
            return;

        if ( !__atomic_load_n( &slot->attached, __ATOMIC_ACQUIRE ) || slot->handle != handle )
            return;

        if ( error == 0 )
        {
            if ( buffer && bytesTransferred >= 3 )
            {
                const uint32_t btns = (uint32_t)buffer[0];
                const int32_t dx = (int32_t)(int8_t)buffer[1];
                const int32_t dy = (int32_t)(int8_t)buffer[2];
                const int32_t wheel = ( bytesTransferred >= 4 ) ? (int32_t)(int8_t)buffer[3] : 0;

                __atomic_store_n( &slot->buttons, btns, __ATOMIC_RELAXED );
                __atomic_store_n( &s_nMouseButtonMask, RecomputeMouseButtonMask(), __ATOMIC_RELEASE );
                if ( dx )
                    __atomic_add_fetch( &s_nMouseAccumDX, dx, __ATOMIC_RELAXED );
                if ( dy )
                    __atomic_add_fetch( &s_nMouseAccumDY, dy, __ATOMIC_RELAXED );
                if ( wheel )
                    __atomic_add_fetch( &s_nMouseAccumWheel, wheel, __ATOMIC_RELAXED );

                if ( !slot->loggedFirstPacket &&
                     ( btns != 0 || dx != 0 || dy != 0 || wheel != 0 ) )
                {
                    slot->loggedFirstPacket = true;
                    s_nMouseLogPktLen = bytesTransferred < 8 ? bytesTransferred : 8;
                    memcpy( s_nMouseLogPktBytes, buffer, s_nMouseLogPktLen );
                    __atomic_store_n( &s_bMouseLogPacket, 1u, __ATOMIC_RELEASE );
                }
            }
            if ( slot->readLen > 0 )
            {
                HIDRead( handle, slot->readBuf, slot->readLen, OnMouseRead, slot );
            }
        }
    }

    void OnMouseSetProtocol( uint32_t handle, int32_t error, uint8_t *buffer,
                             uint32_t bytesTransferred, void *userContext )
    {
        (void)buffer;
        (void)bytesTransferred;
        UsbMouseSlot_t *slot = (UsbMouseSlot_t *)userContext;
        if ( !slot )
            return;

        if ( __atomic_load_n( &slot->attached, __ATOMIC_ACQUIRE ) && slot->handle == handle )
        {
            slot->setProtoErr = error;
            s_nMouseLogSetProtoErr = error;
            __atomic_store_n( &s_bMouseLogSetProto, 1u, __ATOMIC_RELEASE );
            if ( slot->readLen > 0 )
            {
                HIDRead( handle, slot->readBuf, slot->readLen, OnMouseRead, slot );
            }
        }
    }

    int32_t OnHidAttach( HIDClient *client, HIDDevice *device, HIDAttachEvent attach )
    {
        (void)client;
        if ( !device )
            return HID_DEVICE_DETACH;

        if ( attach == HID_DEVICE_ATTACH )
        {
            // Claim ONLY USB mice (protocol == 2, subClass <= 1); return 0 for
            // keyboards and all other interfaces so nsyskbd keeps keyboards.
            if ( device->protocol != 2 || device->subClass > 1 )
                return HID_DEVICE_DETACH;

            UsbMouseSlot_t *slot = NULL;
            uint32_t handle = device->handle;
            uint8_t ifaceIdx = device->interfaceIndex;
            uint8_t subClass = device->subClass;
            uint16_t readLen = device->maxPacketSizeRx;
            if ( readLen < 4 )
                readLen = 4;
            if ( readLen > 64 )
                readLen = 64;

            for ( int i = 0; i < MAX_USB_MICE; ++i )
            {
                if ( !__atomic_load_n( &s_MouseSlots[i].attached, __ATOMIC_ACQUIRE ) )
                {
                    slot = &s_MouseSlots[i];
                    memset( slot, 0, sizeof( *slot ) );
                    slot->handle         = handle;
                    slot->vid            = device->vid;
                    slot->pid            = device->pid;
                    slot->interfaceIndex = ifaceIdx;
                    slot->subClass       = subClass;
                    slot->protocol       = device->protocol;
                    slot->readLen        = readLen;
                    __atomic_store_n( &slot->attached, 1u, __ATOMIC_RELEASE );
                    __atomic_add_fetch( &s_nMouseAttachedCount, 1, __ATOMIC_RELEASE );
                    s_nMouseLogVid       = device->vid;
                    s_nMouseLogPid       = device->pid;
                    s_nMouseLogSubClass  = device->subClass;
                    s_nMouseLogProtocol  = device->protocol;
                    s_nMouseLogMaxRx     = device->maxPacketSizeRx;
                    __atomic_store_n( &s_bMouseLogAttach, 1u, __ATOMIC_RELEASE );
                    break;
                }
            }

            if ( !slot )
                return HID_DEVICE_DETACH;

            // Issue async HID requests; never block in attach.
            if ( subClass == 1 )
            {
                HIDSetProtocol( handle, ifaceIdx, 0 /* Boot Protocol */, OnMouseSetProtocol, slot );
            }
            else
            {
                HIDRead( handle, slot->readBuf, readLen, OnMouseRead, slot );
            }
            return HID_DEVICE_ATTACH;
        }
        else
        {
            for ( int i = 0; i < MAX_USB_MICE; ++i )
            {
                if ( __atomic_load_n( &s_MouseSlots[i].attached, __ATOMIC_ACQUIRE ) &&
                     s_MouseSlots[i].handle == device->handle )
                {
                    s_nMouseLogDetachVid = s_MouseSlots[i].vid;
                    s_nMouseLogDetachPid = s_MouseSlots[i].pid;
                    __atomic_store_n( &s_bMouseLogDetach, 1u, __ATOMIC_RELEASE );
                    __atomic_store_n( &s_MouseSlots[i].attached, 0u, __ATOMIC_RELEASE );
                    s_MouseSlots[i].handle = 0;
                    __atomic_store_n( &s_MouseSlots[i].buttons, 0u, __ATOMIC_RELAXED );
                    if ( __atomic_sub_fetch( &s_nMouseAttachedCount, 1, __ATOMIC_ACQ_REL ) < 0 )
                        __atomic_store_n( &s_nMouseAttachedCount, 0, __ATOMIC_RELEASE );
                }
            }
            __atomic_store_n( &s_nMouseButtonMask, RecomputeMouseButtonMask(), __ATOMIC_RELEASE );
            return HID_DEVICE_DETACH;
        }
    }
}

bool HL2U_IsMouseAttached()
{
    return __atomic_load_n( &s_nMouseAttachedCount, __ATOMIC_ACQUIRE ) > 0;
}

InitReturnVal_t CInputSystemWiiU::Init()
{
    // The name tables, as Valve's CInputSystem::Init does.
    ButtonCode_InitKeyTranslationTable();

    m_nCursorX = 640;
    m_nCursorY = 360;
    m_nAnalogValue[MOUSE_X] = 640;
    m_nAnalogValue[MOUSE_Y] = 360;

    // VPAD has to be initialised before VPADRead will answer. Cemu is
    // forgiving about this and returns samples regardless; real hardware
    // is not, and reports VPAD_READ_UNINITIALIZED forever - which reads
    // downstream as "the pad is connected but nothing is pressed", the
    // one failure this file's logging exists to tell apart. Calling it
    // twice is harmless, so there is no guard.
    VPADInit();

    // KPAD is a separate stack for a separate set of devices: the Wii U
    // Pro Controller, the Classic Controller and Wii Remotes. VPAD reads
    // the GamePad and nothing else, so without this the port is blind to
    // every controller that is not the tablet - which is the single
    // reason a mapped Pro Controller did nothing while the scripted menu
    // test passed.
    //
    // WPADEnableURCC is what lets a Pro Controller appear through KPAD at
    // all; a title that does not call it sees the pad connect and then
    // report nothing.
    KPADInit();
    WPADEnableURCC( TRUE );

    const KDBError kbdErr = KBDSetup( OnKbdAttach, OnKbdDetach, OnKbdKey );
    if ( kbdErr == KDB_ERROR_NONE )
        s_bKbdClientActive = true;

    const int32_t hidSetupErr = HIDSetup();
    s_bHidSetupOk = ( hidSetupErr >= 0 );

    int32_t hidAddErr = -1;
    if ( s_bHidSetupOk )
    {
        memset( &s_HidClient, 0, sizeof( s_HidClient ) );
        hidAddErr = HIDAddClient( &s_HidClient, OnHidAttach );
        s_bHidClientAdded = ( hidAddErr >= 0 );
    }

    Msg( "HL2U: usb: KBDSetup=%d HIDSetup=%d HIDAddClient=%d\n",
         (int)kbdErr, (int)hidSetupErr, (int)hidAddErr );

    m_bUsbInit = true;
    m_bInitialised = true;
    return INIT_OK;
}

void CInputSystemWiiU::Shutdown()
{
    if ( !m_bUsbInit )
        return;

    if ( s_bHidClientAdded )
    {
        HIDDelClient( &s_HidClient );
        s_bHidClientAdded = false;
    }
    if ( s_bHidSetupOk )
    {
        HIDTeardown();
        s_bHidSetupOk = false;
    }
    if ( s_bKbdClientActive )
    {
        KBDTeardown();
        s_bKbdClientActive = false;
    }

    for ( int i = 0; i < MAX_USB_MICE; ++i )
    {
        __atomic_store_n( &s_MouseSlots[i].attached, 0u, __ATOMIC_RELEASE );
        s_MouseSlots[i].handle = 0;
        __atomic_store_n( &s_MouseSlots[i].buttons, 0u, __ATOMIC_RELAXED );
    }
    __atomic_store_n( &s_nMouseAttachedCount, 0, __ATOMIC_RELEASE );
    __atomic_store_n( &s_nMouseButtonMask, 0u, __ATOMIC_RELEASE );

    m_bUsbInit = false;
}

void CInputSystemWiiU::ReadUsbKeyboard()
{
    if ( !m_bUsbInit )
        return;

    const bool bLogAttach = ( __atomic_exchange_n( &s_bKbdLogAttach, 0u, __ATOMIC_ACQ_REL ) != 0 );
    const bool bLogDetach = ( __atomic_exchange_n( &s_bKbdLogDetach, 0u, __ATOMIC_ACQ_REL ) != 0 );
    const bool bClearKeys = ( __atomic_exchange_n( &s_bKbdDetachedClearKeys, 0u, __ATOMIC_ACQ_REL ) != 0 );
    const uint8_t attachChan = s_nKbdAttachChan;
    const uint8_t detachChan = s_nKbdDetachChan;

    UsbKeyEvent_t events[KBD_RING_SIZE];
    int count = 0;
    uint32_t tail = __atomic_load_n( &s_nKeyTail, __ATOMIC_RELAXED );
    const uint32_t head = __atomic_load_n( &s_nKeyHead, __ATOMIC_ACQUIRE );
    while ( tail != head && count < KBD_RING_SIZE )
    {
        events[count++] = s_KeyRing[tail];
        tail = ( tail + 1u ) % KBD_RING_SIZE;
    }
    if ( count > 0 )
    {
        __atomic_store_n( &s_nKeyTail, tail, __ATOMIC_RELEASE );
    }

    if ( bLogAttach )
        Msg( "HL2U: usb: keyboard attached (channel %u)\n", (unsigned)attachChan );
    if ( bLogDetach )
        Msg( "HL2U: usb: keyboard detached (channel %u)\n", (unsigned)detachChan );

    if ( bClearKeys )
    {
        for ( int c = KEY_FIRST + 1; c <= KEY_LAST; ++c )
        {
            if ( m_bButtonDown[c] )
                QueueButton( (ButtonCode_t)c, false );
        }
    }

    for ( int i = 0; i < count; ++i )
    {
        const UsbKeyEvent_t &ev = events[i];
        const ButtonCode_t code = HidCodeToButtonCode( ev.hidCode );

        if ( code != KEY_NONE )
        {
            if ( ev.pressed && m_bButtonDown[code] )
            {
                // Held key repeat: do NOT emit a duplicate IE_ButtonPressed
                // (Key_Event asserts s_pKeyInfo[code].m_bKeyDown != bDown).
                if ( m_nEventCount < MAX_EVENTS )
                {
                    InputEvent_t &e = m_Events[m_nEventCount++];
                    e.m_nType  = WIIU_IE_VGUI_KEYCODETYPED;
                    e.m_nTick  = m_nPollCount;
                    e.m_nData  = code;
                    e.m_nData2 = 0;
                    e.m_nData3 = 0;
                }
            }
            else
            {
                QueueButton( code, ev.pressed != 0 );
            }
        }

        const bool bCtrlOrAltDown =
            m_bButtonDown[KEY_LCONTROL] || m_bButtonDown[KEY_RCONTROL] ||
            m_bButtonDown[KEY_LALT]     || m_bButtonDown[KEY_RALT];

        if ( ev.pressed && !bCtrlOrAltDown &&
             IsPrintableHidKey( ev.hidCode ) && IsPrintableUtf16( ev.utf16 ) )
        {
            // Do not type a stray '`'/tilde into the console when pressing KEY_BACKQUOTE.
            if ( code == KEY_BACKQUOTE && ( ev.utf16 == '`' || ev.utf16 == '~' ) )
                continue;

            if ( m_nEventCount < MAX_EVENTS )
            {
                InputEvent_t &e = m_Events[m_nEventCount++];
                e.m_nType  = WIIU_IE_VGUI_KEYTYPED;
                e.m_nTick  = m_nPollCount;
                e.m_nData  = (int)ev.utf16;
                e.m_nData2 = 0;
                e.m_nData3 = 0;
            }
        }
    }
}

void CInputSystemWiiU::ReadUsbMouse()
{
    if ( !m_bUsbInit )
        return;

    const int dx = (int)__atomic_exchange_n( &s_nMouseAccumDX, 0, __ATOMIC_ACQ_REL );
    const int dy = (int)__atomic_exchange_n( &s_nMouseAccumDY, 0, __ATOMIC_ACQ_REL );
    const int wheel = (int)__atomic_exchange_n( &s_nMouseAccumWheel, 0, __ATOMIC_ACQ_REL );
    const uint8_t buttonMask = (uint8_t)__atomic_load_n( &s_nMouseButtonMask, __ATOMIC_ACQUIRE );

    const bool bLogAttach = ( __atomic_exchange_n( &s_bMouseLogAttach, 0u, __ATOMIC_ACQ_REL ) != 0 );
    const bool bLogDetach = ( __atomic_exchange_n( &s_bMouseLogDetach, 0u, __ATOMIC_ACQ_REL ) != 0 );
    const bool bLogSetProto = ( __atomic_exchange_n( &s_bMouseLogSetProto, 0u, __ATOMIC_ACQ_REL ) != 0 );
    const bool bLogPkt = ( __atomic_exchange_n( &s_bMouseLogPacket, 0u, __ATOMIC_ACQ_REL ) != 0 );

    const uint16_t logVid = s_nMouseLogVid;
    const uint16_t logPid = s_nMouseLogPid;
    const uint8_t logSubClass = s_nMouseLogSubClass;
    const uint8_t logProtocol = s_nMouseLogProtocol;
    const uint16_t logMaxRx = s_nMouseLogMaxRx;
    const uint16_t detachVid = s_nMouseLogDetachVid;
    const uint16_t detachPid = s_nMouseLogDetachPid;
    const int32_t setProtoErr = s_nMouseLogSetProtoErr;
    uint8_t pktBytes[8] = {};
    uint32_t pktLen = 0;
    if ( bLogPkt )
    {
        pktLen = s_nMouseLogPktLen;
        if ( pktLen > 8 )
            pktLen = 8;
        memcpy( pktBytes, s_nMouseLogPktBytes, pktLen );
    }

    if ( bLogAttach )
    {
        Msg( "HL2U: usb: mouse attached VID=%04X PID=%04X subClass=%u protocol=%u maxRx=%u\n",
             logVid, logPid, (unsigned)logSubClass, (unsigned)logProtocol, (unsigned)logMaxRx );
    }
    if ( bLogSetProto )
        Msg( "HL2U: usb: mouse HIDSetProtocol(boot) -> %d\n", (int)setProtoErr );
    if ( bLogDetach )
        Msg( "HL2U: usb: mouse detached VID=%04X PID=%04X\n", detachVid, detachPid );
    if ( bLogPkt )
    {
        Msg( "HL2U: usb: mouse first report (%uB): %02X %02X %02X %02X\n",
             (unsigned)pktLen,
             pktLen > 0 ? pktBytes[0] : 0,
             pktLen > 1 ? pktBytes[1] : 0,
             pktLen > 2 ? pktBytes[2] : 0,
             pktLen > 3 ? pktBytes[3] : 0 );
    }

    m_nRawMouseX += dx;
    m_nRawMouseY += dy;

    if ( dx != 0 || dy != 0 )
    {
        int sw = 1280, sh = 720;
        if ( g_pMaterialSystem )
        {
            int bw = 0, bh = 0;
            g_pMaterialSystem->GetBackBufferDimensions( bw, bh );
            if ( bw > 0 && bh > 0 )
            {
                sw = bw;
                sh = bh;
            }
        }

        int newX = m_nCursorX + dx;
        int newY = m_nCursorY + dy;
        if ( newX < 0 ) newX = 0;
        if ( newX >= sw ) newX = sw - 1;
        if ( newY < 0 ) newY = 0;
        if ( newY >= sh ) newY = sh - 1;

        m_nAnalogDelta[MOUSE_X] = newX - m_nAnalogValue[MOUSE_X];
        m_nAnalogDelta[MOUSE_Y] = newY - m_nAnalogValue[MOUSE_Y];
        m_nAnalogValue[MOUSE_X] = newX;
        m_nAnalogValue[MOUSE_Y] = newY;
        m_nCursorX = newX;
        m_nCursorY = newY;

        // Input.cpp reads MOUSE_XY as InternalCursorMoved(m_nData2, m_nData3).
        if ( m_nEventCount < MAX_EVENTS )
        {
            InputEvent_t &e = m_Events[m_nEventCount++];
            e.m_nType  = IE_AnalogValueChanged;
            e.m_nTick  = m_nPollCount;
            e.m_nData  = MOUSE_XY;
            e.m_nData2 = newX;
            e.m_nData3 = newY;
        }
    }

    QueueButton( MOUSE_LEFT,   ( buttonMask & 0x01 ) != 0 );
    QueueButton( MOUSE_RIGHT,  ( buttonMask & 0x02 ) != 0 );
    QueueButton( MOUSE_MIDDLE, ( buttonMask & 0x04 ) != 0 );
    QueueButton( MOUSE_4,      ( buttonMask & 0x08 ) != 0 );
    QueueButton( MOUSE_5,      ( buttonMask & 0x10 ) != 0 );

    if ( wheel != 0 )
    {
        m_nMouseWheelTotal += wheel;
        QueueAnalog( MOUSE_WHEEL, m_nMouseWheelTotal );

        const ButtonCode_t wc = ( wheel > 0 ) ? MOUSE_WHEEL_UP : MOUSE_WHEEL_DOWN;
        int pulses = ( wheel > 0 ) ? wheel : -wheel;
        if ( pulses > 4 )
            pulses = 4;
        for ( int p = 0; p < pulses; ++p )
        {
            QueueButton( wc, true );
            QueueButton( wc, false );
        }
    }
}

//-----------------------------------------------------------------------------
// The GamePad touch as the menus' mouse (see HL2U_GetDRCTouchDown above).
//-----------------------------------------------------------------------------
void CInputSystemWiiU::QueueFinger( InputEventType_t type, float x, float y )
{
    if ( m_nEventCount >= MAX_EVENTS )
        return;
    InputEvent_t &e = m_Events[m_nEventCount++];
    e.m_nType = type;
    e.m_nTick = m_nPollCount;
    e.m_nData = 0;
    memcpy( &e.m_nData2, &x, sizeof( x ) );
    memcpy( &e.m_nData3, &y, sizeof( y ) );
}

void CInputSystemWiiU::QueueMenuTouch( PollState_t &state )
{
    bool bTouched = s_bTouchHeld;
    Inject_t &inj = s_Inject;
    if ( inj.nTouchPolls > 0 )
    {
        const float t = inj.nTouchTotal > 1
            ? 1.0f - (float)( inj.nTouchPolls - 1 ) / (float)( inj.nTouchTotal - 1 ) : 0.0f;
        s_flTouchX = inj.x0 + ( inj.x1 - inj.x0 ) * t;
        s_flTouchY = inj.y0 + ( inj.y1 - inj.y0 ) * t;
        --inj.nTouchPolls;
        bTouched = true;
    }
    if ( inj.nPressPolls > 0 )
    {
        --inj.nPressPolls;
        state.m_bAnyDevice = true;
        state.m_nButtons |= inj.nButtons;
    }

    if ( s_bParkCursor )
    {
        // A finger does not hover: without this the item last tapped stayed
        // lit next to the one the pad moves to.
        s_bParkCursor = false;
        QueueFinger( IE_FingerMotion, 2.0f, 2.0f );
    }

    // A touch that began in the game does not become a click when a menu opens.
    static bool s_bWasTouched = false;
    const bool bNewTouch = bTouched && !s_bWasTouched;
    s_bWasTouched = bTouched;

    if ( bNewTouch && s_bMenuTouch )
    {
        s_bFingerDown = true;
        QueueFinger( IE_FingerDown, s_flTouchX, s_flTouchY );
    }
    else if ( s_bFingerDown && bTouched )
    {
        static float s_flLastX = -1.0f, s_flLastY = -1.0f;
        if ( s_flLastX != s_flTouchX || s_flLastY != s_flTouchY )
            QueueFinger( IE_FingerMotion, s_flTouchX, s_flTouchY );
        s_flLastX = s_flTouchX;
        s_flLastY = s_flTouchY;
    }
    else if ( s_bFingerDown )
    {
        s_bFingerDown = false;
        s_bParkCursor = true;
        QueueFinger( IE_FingerUp, s_flTouchX, s_flTouchY );
    }
}

// Tests over rcon. Coordinates are the 1280x720 the TV and the GamePad's touch
// panel share.
CON_COMMAND( hl2u_tap, "Touch the GamePad: hl2u_tap x y [x2 y2 [polls]]" )
{
    if ( args.ArgC() < 3 )
        return;
    Inject_t &inj = s_Inject;
    inj.x0 = atof( args[1] ) / 1280.0f;
    inj.y0 = atof( args[2] ) / 720.0f;
    inj.x1 = args.ArgC() > 4 ? atof( args[3] ) / 1280.0f : inj.x0;
    inj.y1 = args.ArgC() > 4 ? atof( args[4] ) / 720.0f : inj.y0;
    inj.nTouchTotal = args.ArgC() > 5 ? atoi( args[5] ) : ( args.ArgC() > 4 ? 20 : 6 );
    inj.nTouchPolls = inj.nTouchTotal;
}

CON_COMMAND( hl2u_press, "Press a pad button: hl2u_press a|b|x|y|l|r|zl|zr|start|back|up|down|left|right [polls]" )
{
    static const struct { const char *pszName; int nButton; } s_Names[] =
    {
        { "a", LB_A }, { "b", LB_B }, { "x", LB_X }, { "y", LB_Y }, { "l", LB_L }, { "r", LB_R },
        { "zl", LB_ZL }, { "zr", LB_ZR }, { "start", LB_START }, { "back", LB_BACK },
        { "up", LB_UP }, { "down", LB_DOWN }, { "left", LB_LEFT }, { "right", LB_RIGHT },
    };
    for ( int i = 0; args.ArgC() > 1 && i < ARRAYSIZE( s_Names ); ++i )
    {
        if ( !V_stricmp( args[1], s_Names[i].pszName ) )
        {
            s_Inject.nButtons = 1u << s_Names[i].nButton;
            s_Inject.nPressPolls = args.ArgC() > 2 ? atoi( args[2] ) : 4;
        }
    }
}

//-----------------------------------------------------------------------------
// Read every controller and turn the result into Source input.
//-----------------------------------------------------------------------------
void CInputSystemWiiU::PollInputState()
{
    ++m_nPollCount;
    m_nEventCount = 0;
    ++m_nPolls;

    PollState_t state;
    memset( &state, 0, sizeof( state ) );

    if ( m_bJoystickEnabled )
    {
        ReadGamePad( state );
        ReadKPad( state );
    }

    ReadUsbKeyboard();
    ReadUsbMouse();

    QueueMenuTouch( state );

    // "padscript": a scripted state stands in for the pads' (see above).
    ApplyPadScript( state );

    // "cmdscript": timed console commands (see above).
    RunCmdScript();

    // Say once what answered, and what did not.
    //
    // Everything downstream reports a pad that reads successfully and is not
    // being touched exactly the same as no pad: zero on every axis, nothing
    // held. Those need different fixes - one is a controller that is not
    // bound, the other is a translation that is not working - and without this
    // line there is nothing anywhere that tells them apart.
    static bool s_bReportedRead = false;
    if ( !s_bReportedRead && state.m_bAnyDevice )
    {
        Msg( "HL2U: input: controller found (GamePad via VPAD and/or "
             "Pro/Classic/Remote via KPAD)\n" );
        s_bReportedRead = true;
    }

    if ( !state.m_bAnyDevice )
    {
        // No controller at all this frame. Fall through with the zeroed
        // PollState_t so that held logical buttons, analog stick axes, and
        // virtual stick-as-button keys (KEY_XSTICK1_*/KEY_XSTICK2_*) are all
        // cleanly released rather than left stuck at their last deflection.
    }

    for ( int i = 0; i < LB_COUNT; ++i )
    {
        QueueButton( kLogicalToButtonCode[i],
                     ( state.m_nButtons & ( 1u << i ) ) != 0 );
    }

    // Sticks.
    //
    // VPAD and KPAD both give -1..1 floats; Source's joystick path is written
    // against DirectInput's -32768..32767, and in_joystick.cpp scales against
    // that range. The y axes are negated because Source's convention is
    // screen-style (positive is down/back) while the pads' is stick-style.
    //
    // The deadzone is deliberately NOT applied here. Source has its own
    // (joy_deadzone / joy_response_curve), and applying one at this level
    // would silently compose with it - the player would set a deadzone and get
    // a larger one, with nothing to explain the difference.
    const float kScale = 32767.0f;
    const int nLeftX  = (int)(  state.m_flLeftX  * kScale );
    const int nLeftY  = (int)( -state.m_flLeftY  * kScale );
    const int nRightX = (int)(  state.m_flRightX * kScale );
    const int nRightY = (int)( -state.m_flRightY * kScale );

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

    m_nEventsQueued += m_nEventCount;
    if ( state.m_nButtons != 0 )
        ++m_nPollsWithButton;
}

//-----------------------------------------------------------------------------
void CInputSystemWiiU::ReportPolls()
{
    const int nPct = m_nPolls > 0 ? ( m_nNoSample * 100 / m_nPolls ) : 0;
    Msg( "HL2U: input: %d poll(s), %d with no new sample (%d%%), "
         "%d with a button held, %d event(s) queued\n",
         m_nPolls, m_nNoSample, nPct, m_nPollsWithButton, m_nEventsQueued );
}

static CInputSystemWiiU g_InputSystemWiiU;

//-----------------------------------------------------------------------------
// The client's cue to bind the pad.
//
// Valve's input system defines this cvar (inputsystem.cpp) and sets it when
// XInput finds a controller. The client's CInput::Joystick_Advanced looks it
// up by name and, when it is 1 and "joystick" is on, executes
// 360controller.cfg - the file that binds A to +jump, the triggers to attack
// and maps the sticks. This input system replaces Valve's, so the cvar went
// with it: "ConVarRef joy_xcontroller_found doesn't point to an existing
// ConVar", and no button was bound to anything on the engine path.
//
// Always 1: the console always has a pad, and every pad here is reported with
// the Xbox codes that file binds.
//-----------------------------------------------------------------------------
ConVar joy_xcontroller_found( "joy_xcontroller_found", "1", FCVAR_HIDDEN,
                              "Automatically set to 1 if an xcontroller has been detected." );

//-----------------------------------------------------------------------------
// The census, reachable without the concrete type.
//
// IInputSystem has no method for this and should not grow one - it is a
// vendored interface, and the count is a property of THIS implementation's
// relationship with VPAD rather than of input in general. A free function
// declared where it is called is the same arrangement sky_draw.cpp uses for
// gl_warp's three entry points.
//-----------------------------------------------------------------------------
void HL2U_ReportInputPolls()
{
    g_InputSystemWiiU.ReportPolls();
}

EXPOSE_SINGLE_INTERFACE_GLOBALVAR(CInputSystemWiiU, IInputSystem,
                                  INPUTSYSTEM_INTERFACE_VERSION, g_InputSystemWiiU)

// HL2U: on-screen hints name keyboard keys while a USB keyboard is plugged in
// (Key_WiiUNameForBinding, engine/keys.cpp).
extern "C" bool HL2U_UsbKeyboardAttached( void )
{
    return __atomic_load_n( &s_nKbdAttachedCount, __ATOMIC_ACQUIRE ) > 0;
}
