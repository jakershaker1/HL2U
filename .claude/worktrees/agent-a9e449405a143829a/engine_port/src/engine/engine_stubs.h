//=============================================================================
// No-op stub bases for the engine interfaces gameui talks to.
//
// GENERATED FILE - do not edit by hand.
//   Regenerate with: python tools/gen_engine_stubs/gen_engine_stubs.py
//
// Why this file exists:
//   Valve's gameui expects to be hosted by the engine, and reaches it through
//   IVEngineClient (~227 pure virtuals), IEngineVGui, IGameUIFuncs,
//   IXboxSystem, IEngineSound and friends. This port has no engine, so it has
//   to supply them. Miss a single pure virtual and the class stays abstract
//   and cannot be instantiated at all; get one signature subtly wrong and the
//   `override` silently becomes an overload.
//
//   These bases provide inert defaults across the whole surface. The real
//   classes in engine_port/src/engine/ derive from them and override only what
//   they genuinely implement, so what the port actually answers stays readable.
//   If a method is overridden there, it does something.
//
//   Generated from the *preprocessed* headers using the real build flags:
//   parts of these interfaces sit behind _X360 / POSIX conditionals, so parsing
//   raw header text yields methods that do not exist in this configuration.
//
//   IEngineVGui (2 methods) and IGameUIFuncs (7) are small enough to be worth
//   reading in full, so they are hand-written next to their implementations
//   rather than generated here.
//=============================================================================

#pragma once

#include "mathlib/vmatrix.h"
#include "cdll_int.h"
#include "ixboxsystem.h"
#include "engine/IEngineSound.h"
#include "engine/imatchmaking.h"
#include "iachievementmgr.h"

//-----------------------------------------------------------------------------
// IVEngineClient (and its IVEngineClient013 base) - the big one, and the
// only interface gameui leans on heavily. About 38 of these are actually
// called from gameui; the rest exist so the vtable has the right shape.
// CEngineClientWiiU overrides the ones with real answers.
//-----------------------------------------------------------------------------
class CEngineClientStubs : public IVEngineClient
{
public:
    virtual ~CEngineClientStubs() {}

    virtual int GetIntersectingSurfaces(const model_t *model, const Vector &vCenter, const float radius, const bool bOnlyVisibleSurfaces, SurfInfo *pInfos, const int nMaxInfos) override { return 0; }
    virtual Vector GetLightForPoint(const Vector &pos, bool bClamp) override { return Vector(); }
    virtual IMaterial * TraceLineMaterialAndLighting(const Vector &start, const Vector &end, Vector &diffuseLightColor, Vector& baseColor) override { return NULL; }
    virtual const char * ParseFile(const char *data, char *token, int maxlen) override { return NULL; }
    virtual bool CopyLocalFile(const char *source, const char *destination) override { return false; }
    virtual void GetScreenSize(int& width, int& height) override { }
    virtual void ServerCmd(const char *szCmdString, bool bReliable) override { }
    virtual void ClientCmd(const char *szCmdString) override { }
    virtual bool GetPlayerInfo(int ent_num, player_info_t *pinfo) override { return false; }
    virtual int GetPlayerForUserID(int userID) override { return 0; }
    virtual client_textmessage_t * TextMessageGet(const char *pName) override { return NULL; }
    virtual bool Con_IsVisible(void) override { return false; }
    virtual int GetLocalPlayer(void) override { return 0; }
    virtual const model_t * LoadModel(const char *pName, bool bProp) override { return NULL; }
    virtual float Time(void) override { return 0.0f; }
    virtual float GetLastTimeStamp(void) override { return 0.0f; }
    virtual CSentence * GetSentence(CAudioSource *pAudioSource) override { return NULL; }
    virtual float GetSentenceLength(CAudioSource *pAudioSource) override { return 0.0f; }
    virtual bool IsStreaming(CAudioSource *pAudioSource) const override { return false; }
    virtual void GetViewAngles(QAngle& va) override { }
    virtual void SetViewAngles(QAngle& va) override { }
    virtual int GetMaxClients(void) override { return 0; }
    virtual const char * Key_LookupBinding(const char *pBinding) override { return NULL; }
    virtual const char * Key_BindingForKey(ButtonCode_t code) override { return NULL; }
    virtual void StartKeyTrapMode(void) override { }
    virtual bool CheckDoneKeyTrapping(ButtonCode_t &code) override { return false; }
    virtual bool IsInGame(void) override { return false; }
    virtual bool IsConnected(void) override { return false; }
    virtual bool IsDrawingLoadingImage(void) override { return false; }
    virtual void Con_NPrintf(int pos, const char *fmt, ...) override { }
    virtual void Con_NXPrintf(const struct con_nprint_s *info, const char *fmt, ...) override { }
    virtual int IsBoxVisible(const Vector& mins, const Vector& maxs) override { return 0; }
    virtual int IsBoxInViewCluster(const Vector& mins, const Vector& maxs) override { return 0; }
    virtual bool CullBox(const Vector& mins, const Vector& maxs) override { return false; }
    virtual void Sound_ExtraUpdate(void) override { }
    virtual const char * GetGameDirectory(void) override { return NULL; }
    virtual const VMatrix& WorldToScreenMatrix() override { static const VMatrix s_default = VMatrix(); return s_default; }
    virtual const VMatrix& WorldToViewMatrix() override { static const VMatrix s_default = VMatrix(); return s_default; }
    virtual int GameLumpVersion(int lumpId) const override { return 0; }
    virtual int GameLumpSize(int lumpId) const override { return 0; }
    virtual bool LoadGameLump(int lumpId, void* pBuffer, int size) override { return false; }
    virtual int LevelLeafCount() const override { return 0; }
    virtual ISpatialQuery* GetBSPTreeQuery() override { return NULL; }
    virtual void LinearToGamma(float* linear, float* gamma) override { }
    virtual float LightStyleValue(int style) override { return 0.0f; }
    virtual void ComputeDynamicLighting(const Vector& pt, const Vector* pNormal, Vector& color) override { }
    virtual void GetAmbientLightColor(Vector& color) override { }
    virtual int GetDXSupportLevel() override { return 0; }
    virtual bool SupportsHDR() override { return false; }
    virtual void Mat_Stub(IMaterialSystem *pMatSys) override { }
    virtual void GetChapterName(char *pchBuff, int iMaxLength) override { }
    virtual char const * GetLevelName(void) override { return NULL; }
    virtual int GetLevelVersion(void) override { return 0; }
    virtual struct IVoiceTweak_s * GetVoiceTweakAPI(void) override { return NULL; }
    virtual void EngineStats_BeginFrame(void) override { }
    virtual void EngineStats_EndFrame(void) override { }
    virtual void FireEvents() override { }
    virtual int GetLeavesArea(int *pLeaves, int nLeaves) override { return 0; }
    virtual bool DoesBoxTouchAreaFrustum(const Vector &mins, const Vector &maxs, int iArea) override { return false; }
    virtual void SetAudioState(const AudioState_t& state) override { }
    virtual int SentenceGroupPick(int groupIndex, char *name, int nameBufLen) override { return 0; }
    virtual int SentenceGroupPickSequential(int groupIndex, char *name, int nameBufLen, int sentenceIndex, int reset) override { return 0; }
    virtual int SentenceIndexFromName(const char *pSentenceName) override { return 0; }
    virtual const char * SentenceNameFromIndex(int sentenceIndex) override { return NULL; }
    virtual int SentenceGroupIndexFromName(const char *pGroupName) override { return 0; }
    virtual const char * SentenceGroupNameFromIndex(int groupIndex) override { return NULL; }
    virtual float SentenceLength(int sentenceIndex) override { return 0.0f; }
    virtual void ComputeLighting(const Vector& pt, const Vector* pNormal, bool bClamp, Vector& color, Vector *pBoxColors) override { }
    virtual void ActivateOccluder(int nOccluderIndex, bool bActive) override { }
    virtual bool IsOccluded(const Vector &vecAbsMins, const Vector &vecAbsMaxs) override { return false; }
    virtual void * SaveAllocMemory(size_t num, size_t size) override { return NULL; }
    virtual void SaveFreeMemory(void *pSaveMem) override { }
    virtual INetChannelInfo * GetNetChannelInfo(void) override { return NULL; }
    virtual void DebugDrawPhysCollide(const CPhysCollide *pCollide, IMaterial *pMaterial, matrix3x4_t& transform, const color32 &color) override { }
    virtual void CheckPoint(const char *pName) override { }
    virtual void DrawPortals() override { }
    virtual bool IsPlayingDemo(void) override { return false; }
    virtual bool IsRecordingDemo(void) override { return false; }
    virtual bool IsPlayingTimeDemo(void) override { return false; }
    virtual int GetDemoRecordingTick(void) override { return 0; }
    virtual int GetDemoPlaybackTick(void) override { return 0; }
    virtual int GetDemoPlaybackStartTick(void) override { return 0; }
    virtual float GetDemoPlaybackTimeScale(void) override { return 0.0f; }
    virtual int GetDemoPlaybackTotalTicks(void) override { return 0; }
    virtual bool IsPaused(void) override { return false; }
    virtual bool IsTakingScreenshot(void) override { return false; }
    virtual bool IsHLTV(void) override { return false; }
    virtual bool IsLevelMainMenuBackground(void) override { return false; }
    virtual void GetMainMenuBackgroundName(char *dest, int destlen) override { }
    virtual void GetVideoModes(int &nCount, vmode_s *&pModes) override { }
    virtual void SetOcclusionParameters(const OcclusionParams_t &params) override { }
    virtual void GetUILanguage(char *dest, int destlen) override { }
    virtual SkyboxVisibility_t IsSkyboxVisibleFromPoint(const Vector &vecPoint) override { return SkyboxVisibility_t(); }
    virtual const char* GetMapEntitiesString() override { return NULL; }
    virtual bool IsInEditMode(void) override { return false; }
    virtual float GetScreenAspectRatio() override { return 0.0f; }
    virtual bool REMOVED_SteamRefreshLogin(const char *password, bool isSecure) override { return false; }
    virtual bool REMOVED_SteamProcessCall(bool & finished) override { return false; }
    virtual unsigned int GetEngineBuildNumber() override { return 0; }
    virtual const char * GetProductVersionString() override { return NULL; }
    virtual void GrabPreColorCorrectedFrame(int x, int y, int width, int height) override { }
    virtual bool IsHammerRunning() const override { return false; }
    virtual void ExecuteClientCmd(const char *szCmdString) override { }
    virtual bool MapHasHDRLighting(void) override { return false; }
    virtual int GetAppID() override { return 0; }
    virtual Vector GetLightForPointFast(const Vector &pos, bool bClamp) override { return Vector(); }
    virtual void ClientCmd_Unrestricted(const char *szCmdString) override { }
    virtual void SetRestrictServerCommands(bool bRestrict) override { }
    virtual void SetRestrictClientCommands(bool bRestrict) override { }
    virtual void SetOverlayBindProxy(int iOverlayID, void *pBindProxy) override { }
    virtual bool CopyFrameBufferToMaterial(const char *pMaterialName) override { return false; }
    virtual void ChangeTeam(const char *pTeamName) override { }
    virtual void ReadConfiguration(const bool readDefault) override { }
    virtual void SetAchievementMgr(IAchievementMgr *pAchievementMgr) override { }
    virtual IAchievementMgr * GetAchievementMgr() override { return NULL; }
    virtual bool MapLoadFailed(void) override { return false; }
    virtual void SetMapLoadFailed(bool bState) override { }
    virtual bool IsLowViolence() override { return false; }
    virtual const char * GetMostRecentSaveGame(void) override { return NULL; }
    virtual void SetMostRecentSaveGame(const char *lpszFilename) override { }
    virtual void StartXboxExitingProcess() override { }
    virtual bool IsSaveInProgress() override { return false; }
    virtual uint OnStorageDeviceAttached(void) override { return uint(); }
    virtual void OnStorageDeviceDetached(void) override { }
    virtual void ResetDemoInterpolation(void) override { }
    virtual void SetGamestatsData(CGamestatsData *pGamestatsData) override { }
    virtual CGamestatsData * GetGamestatsData() override { return NULL; }
    virtual void ServerCmdKeyValues(KeyValues *pKeyValues) override { }
    virtual bool IsSkippingPlayback(void) override { return false; }
    virtual bool IsLoadingDemo(void) override { return false; }
    virtual bool IsPlayingDemoALocallyRecordedDemo() override { return false; }
    virtual const char * Key_LookupBindingExact(const char *pBinding) override { return NULL; }
    virtual void AddPhonemeFile(const char *pszPhonemeFile) override { }
    virtual float GetPausedExpireTime(void) override { return 0.0f; }
    virtual bool StartDemoRecording(const char *pszFilename, const char *pszFolder) override { return false; }
    virtual void StopDemoRecording(void) override { }
    virtual void TakeScreenshot(const char *pszFilename, const char *pszFolder) override { }
    virtual uint GetProtocolVersion() override { return uint(); }
    virtual bool IsWindowedMode() override { return false; }
    virtual void FlashWindow() override { }
    virtual int GetClientVersion() const override { return 0; }
    virtual bool IsActiveApp() override { return false; }
    virtual void DisconnectInternal() override { }
    virtual int GetInstancesRunningCount() override { return 0; }
};

//-----------------------------------------------------------------------------
// IXboxSystem. CGameUI::Initialize() hard-Errors if this does not resolve,
// even off console, so it has to exist - but nothing on this platform
// wants a 360 storage device, so every method here stays inert.
//-----------------------------------------------------------------------------
class CXboxSystemStubs : public IXboxSystem
{
public:
    virtual ~CXboxSystemStubs() {}

    virtual AsyncHandle_t CreateAsyncHandle(void) override { return AsyncHandle_t(); }
    virtual void ReleaseAsyncHandle(AsyncHandle_t handle) override { }
    virtual int GetOverlappedResult(AsyncHandle_t handle, uint *pResultCode, bool bWait) override { return 0; }
    virtual void CancelOverlappedOperation(AsyncHandle_t handle) override { }
    virtual void GetModSaveContainerNames(const char *pchModName, const wchar_t **ppchDisplayName, const char **ppchName) override { }
    virtual uint GetContainerRemainingSpace(void) override { return uint(); }
    virtual bool DeviceCapacityAdequate(DWORD nStorageID, const char *pModName) override { return false; }
    virtual DWORD DiscoverUserData(DWORD nUserID, const char *pModName) override { return DWORD(); }
    virtual bool ShowDeviceSelector(bool bForce, uint *pStorageID, AsyncHandle_t *pHandle) override { return false; }
    virtual void ShowSigninUI(uint nPanes, uint nFlags) override { }
    virtual int UserSetContext(uint nUserIdx, uint nContextID, uint nContextValue, bool bAsync, AsyncHandle_t *pHandle) override { return 0; }
    virtual int UserSetProperty(uint nUserIndex, uint nPropertyId, uint nBytes, const void *pvValue, bool bAsync, AsyncHandle_t *pHandle) override { return 0; }
    virtual int CreateSession(uint nFlags, uint nUserIdx, uint nMaxPublicSlots, uint nMaxPrivateSlots, uint64 *pNonce, void *pSessionInfo, XboxHandle_t *pSessionHandle, bool bAsync, AsyncHandle_t *pAsyncHandle) override { return 0; }
    virtual uint DeleteSession(XboxHandle_t hSession, bool bAsync, AsyncHandle_t *pAsyncHandle) override { return uint(); }
    virtual uint SessionSearch(uint nProcedureIndex, uint nUserIndex, uint nNumResults, uint nNumUsers, uint nNumProperties, uint nNumContexts, XUSER_PROPERTY *pSearchProperties, XUSER_CONTEXT *pSearchContexts, uint *pcbResultsBuffer, XSESSION_SEARCHRESULT_HEADER *pSearchResults, bool bAsync, AsyncHandle_t *pAsyncHandle) override { return uint(); }
    virtual uint SessionStart(XboxHandle_t hSession, uint nFlags, bool bAsync, AsyncHandle_t *pAsyncHandle) override { return uint(); }
    virtual uint SessionEnd(XboxHandle_t hSession, bool bAsync, AsyncHandle_t *pAsyncHandle) override { return uint(); }
    virtual int SessionJoinLocal(XboxHandle_t hSession, uint nUserCount, const uint *pUserIndexes, const bool *pPrivateSlots, bool bAsync, AsyncHandle_t *pAsyncHandle) override { return 0; }
    virtual int SessionJoinRemote(XboxHandle_t hSession, uint nUserCount, const XUID *pXuids, const bool *pPrivateSlots, bool bAsync, AsyncHandle_t *pAsyncHandle) override { return 0; }
    virtual int SessionLeaveLocal(XboxHandle_t hSession, uint nUserCount, const uint *pUserIndexes, bool bAsync, AsyncHandle_t *pAsyncHandle) override { return 0; }
    virtual int SessionLeaveRemote(XboxHandle_t hSession, uint nUserCount, const XUID *pXuids, bool bAsync, AsyncHandle_t *pAsyncHandle) override { return 0; }
    virtual int SessionMigrate(XboxHandle_t hSession, uint nUserIndex, void *pSessionInfo, bool bAsync, AsyncHandle_t *pAsyncHandle) override { return 0; }
    virtual int SessionArbitrationRegister(XboxHandle_t hSession, uint nFlags, uint64 nonce, uint *pBytes, void *pBuffer, bool bAsync, AsyncHandle_t *pAsyncHandle) override { return 0; }
    virtual int WriteStats(XboxHandle_t hSession, XUID xuid, uint nViews, void* pViews, bool bAsync, AsyncHandle_t *pAsyncHandle) override { return 0; }
    virtual int EnumerateAchievements(uint nUserIdx, uint64 xuid, uint nStartingIdx, uint nCount, void *pBuffer, uint nBufferBytes, bool bAsync, AsyncHandle_t *pAsyncHandle) override { return 0; }
    virtual void AwardAchievement(uint nUserIdx, uint nAchievementId) override { }
    virtual void FinishContainerWrites(void) override { }
    virtual uint GetContainerOpenResult(void) override { return uint(); }
    virtual uint OpenContainers(void) override { return uint(); }
    virtual void CloseContainers(void) override { }
};

//-----------------------------------------------------------------------------
// IEngineSound. gameui only calls PrecacheSound (X360) and the menu
// start-up music path; there is no sound system in the port yet, so
// these are present and silent rather than absent and fatal.
//-----------------------------------------------------------------------------
class CEngineSoundStubs : public IEngineSound
{
public:
    virtual ~CEngineSoundStubs() {}

    virtual bool PrecacheSound(const char *pSample, bool bPreload, bool bIsUISound) override { return false; }
    virtual bool IsSoundPrecached(const char *pSample) override { return false; }
    virtual void PrefetchSound(const char *pSample) override { }
    virtual float GetSoundDuration(const char *pSample) override { return 0.0f; }
    virtual void EmitSound(IRecipientFilter& filter, int iEntIndex, int iChannel, const char *pSample, float flVolume, float flAttenuation, int iFlags, int iPitch, int iSpecialDSP, const Vector *pOrigin, const Vector *pDirection, CUtlVector< Vector >* pUtlVecOrigins, bool bUpdatePositions, float soundtime, int speakerentity) override { }
    virtual void EmitSound(IRecipientFilter& filter, int iEntIndex, int iChannel, const char *pSample, float flVolume, soundlevel_t iSoundlevel, int iFlags, int iPitch, int iSpecialDSP, const Vector *pOrigin, const Vector *pDirection, CUtlVector< Vector >* pUtlVecOrigins, bool bUpdatePositions, float soundtime, int speakerentity) override { }
    virtual void EmitSentenceByIndex(IRecipientFilter& filter, int iEntIndex, int iChannel, int iSentenceIndex, float flVolume, soundlevel_t iSoundlevel, int iFlags, int iPitch, int iSpecialDSP, const Vector *pOrigin, const Vector *pDirection, CUtlVector< Vector >* pUtlVecOrigins, bool bUpdatePositions, float soundtime, int speakerentity) override { }
    virtual void StopSound(int iEntIndex, int iChannel, const char *pSample) override { }
    virtual void StopAllSounds(bool bClearBuffers) override { }
    virtual void SetRoomType(IRecipientFilter& filter, int roomType) override { }
    virtual void SetPlayerDSP(IRecipientFilter& filter, int dspType, bool fastReset) override { }
    virtual void EmitAmbientSound(const char *pSample, float flVolume, int iPitch, int flags, float soundtime) override { }
    virtual float GetDistGainFromSoundLevel(soundlevel_t soundlevel, float dist) override { return 0.0f; }
    virtual int GetGuidForLastSoundEmitted() override { return 0; }
    virtual bool IsSoundStillPlaying(int guid) override { return false; }
    virtual void StopSoundByGuid(int guid) override { }
    virtual void SetVolumeByGuid(int guid, float fvol) override { }
    virtual void GetActiveSounds(CUtlVector< SndInfo_t >& sndlist) override { }
    virtual void PrecacheSentenceGroup(const char *pGroupName) override { }
    virtual void NotifyBeginMoviePlayback() override { }
    virtual void NotifyEndMoviePlayback() override { }
};

//-----------------------------------------------------------------------------
// IMatchmaking. Only required non-NULL on X360, but cheap to supply and it
// keeps the session code paths from needing a null check they do not have.
//-----------------------------------------------------------------------------
class CMatchmakingStubs : public IMatchmaking
{
public:
    virtual ~CMatchmakingStubs() {}

    virtual void SessionNotification(const SESSION_NOTIFY notification, const int param) override { }
    virtual void AddSessionProperty(const uint nType, const char *pID, const char *pValue, const char *pValueType) override { }
    virtual void SetSessionProperties(KeyValues *pPropertyKeys) override { }
    virtual void SelectSession(uint idx) override { }
    virtual void ModifySession() override { }
    virtual void UpdateMuteList() override { }
    virtual void StartHost(bool bSystemLink) override { }
    virtual void StartClient(bool bSystemLink) override { }
    virtual bool StartGame() override { return false; }
    virtual bool CancelStartGame() override { return false; }
    virtual void ChangeTeam(const char *pTeamName) override { }
    virtual void TellClientsToConnect() override { }
    virtual void CancelCurrentOperation() override { }
    virtual void KickPlayerFromSession(uint64 id) override { }
    virtual void JoinInviteSession(XSESSION_INFO *pHostInfo) override { }
    virtual void JoinInviteSessionByID(XNKID nSessionID) override { }
    virtual void EndStatsReporting() override { }
    virtual KeyValues * GetSessionProperties() override { return NULL; }
    virtual uint64 PlayerIdToXuid(int playerId) override { return 0; }
    virtual bool IsPlayerMuted(int iUserId, XUID id) override { return false; }
    virtual MM_QOS_t GetQosWithLIVE() override { return MM_QOS_t(); }
    virtual bool PreventFullServerStartup() override { return false; }
};

//-----------------------------------------------------------------------------
// IAchievementMgr, reached through IVEngineClient::GetAchievementMgr().
// Returning NULL there is legal, so this is only here for when the
// achievements dialog is eventually wanted.
//-----------------------------------------------------------------------------
class CAchievementMgrStubs : public IAchievementMgr
{
public:
    virtual ~CAchievementMgrStubs() {}

    virtual IAchievement* GetAchievementByIndex(int index) override { return NULL; }
    virtual CBaseAchievement* GetAchievementByID(int id) override { return NULL; }
    virtual int GetAchievementCount() override { return 0; }
    virtual void InitializeAchievements() override { }
    virtual void AwardAchievement(int iAchievementID) override { }
    virtual void OnMapEvent(const char *pchEventName) override { }
    virtual void DownloadUserData() override { }
    virtual void EnsureGlobalStateLoaded() override { }
    virtual void SaveGlobalStateIfDirty(bool bAsync) override { }
    virtual bool HasAchieved(const char *pchName) override { return false; }
    virtual bool WereCheatsEverOn() override { return false; }
};

