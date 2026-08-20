//=============================================================================
// Minimal IInputSystem for the Wii U port.
//
// vguimatsurface hard-requires this interface: CMatSystemSurface::RunFrame()
// dereferences g_pInputSystem on its very first line, every frame, with no
// null check. Without it vgui cannot be pumped at all.
//
// Source's real implementation (inputsystem/) is built on SDL plus an
// ILauncherMgr, neither of which exists here - and it is the wrong shape
// anyway, since Wii U input comes from VPAD (GamePad) and WPAD (Wii Remote).
// So this is a stub that satisfies the contract vgui depends on:
//
//   GetPollCount()  must advance every frame, or CMatSystemSurface::RunFrame
//                   early-returns forever and vgui never ticks.
//   PollInputState() is what advances it.
//   GetEventCount()/GetEventData() report an empty queue for now.
//
// Everything else is inert. Real VPAD/WPAD reading belongs here later; the
// interface is already the right place for it.
//=============================================================================

#include "inputsystem/iinputsystem.h"
#include "tier1/interface.h"
#include "tier2/tier2.h"

class CInputSystemWiiU : public IInputSystem
{
public:
    virtual ~CInputSystemWiiU() {}

    //--- the handful vgui actually uses -----------------------------------
    virtual void PollInputState() override { ++m_nPollCount; }
    virtual int  GetPollCount() const override { return m_nPollCount; }
    virtual int  GetPollTick() const override { return m_nPollCount; }
    virtual int  GetEventCount() const override { return 0; }
    virtual const InputEvent_t *GetEventData() const override { return NULL; }
    virtual void SetCursorPosition(int x, int y) override { m_nCursorX = x; m_nCursorY = y; }

    //--- IAppSystem -------------------------------------------------------
    virtual bool Connect(CreateInterfaceFn factory) override { return true; }
    virtual void Disconnect() override {}
    virtual void *QueryInterface(const char *pInterfaceName) override { return NULL; }
    virtual InitReturnVal_t Init() override { return INIT_OK; }
    virtual void Shutdown() override {}

private:
    int m_nPollCount = 1;   // starts at 1 so the first RunFrame() does work
    int m_nCursorX = 0;
    int m_nCursorY = 0;

public:
    //--- generated inert defaults -----------------------------------------
    virtual void AttachToWindow(void* hWnd) override { }
    virtual void DetachFromWindow() override { }
    virtual void EnableInput(bool bEnable) override { }
    virtual void EnableMessagePump(bool bEnable) override { }
    virtual bool IsButtonDown(ButtonCode_t code) const override { return false; }
    virtual int GetButtonPressedTick(ButtonCode_t code) const override { return 0; }
    virtual int GetButtonReleasedTick(ButtonCode_t code) const override { return 0; }
    virtual int GetAnalogValue(AnalogCode_t code) const override { return 0; }
    virtual int GetAnalogDelta(AnalogCode_t code) const override { return 0; }
    virtual void PostUserEvent(const InputEvent_t &event) override { }
    virtual int GetJoystickCount() const override { return 0; }
    virtual void EnableJoystickInput(int nJoystick, bool bEnable) override { }
    virtual void EnableJoystickDiagonalPOV(int nJoystick, bool bEnable) override { }
    virtual void SampleDevices(void) override { }
    virtual void SetRumble(float fLeftMotor, float fRightMotor, int userId) override { }
    virtual void StopRumble(void) override { }
    virtual void ResetInputState() override { }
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

static CInputSystemWiiU g_InputSystemWiiU;
EXPOSE_SINGLE_INTERFACE_GLOBALVAR(CInputSystemWiiU, IInputSystem,
                                  INPUTSYSTEM_INTERFACE_VERSION, g_InputSystemWiiU)
