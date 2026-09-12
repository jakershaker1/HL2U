//=============================================================================
// No-op stub bases for the Wii U shader backend.
//
// GENERATED FILE - do not edit by hand.
//   Regenerate with: python tools/gen_shaderapi_stubs/gen_shaderapi_stubs.py
//
// Why this file exists:
//   IShaderAPI alone is a ~260-method interface, and the backend also has to
//   satisfy IShaderDevice, IHardwareConfigInternal, IDebugTextureInfo,
//   IShaderShadow and IShaderDeviceMgr. Miss a single pure virtual and the
//   class stays abstract and cannot be instantiated at all.
//
//   These bases provide inert defaults across the whole surface. The real
//   classes in shaderapiwiiu.cpp derive from them and override only what they
//   genuinely implement, so the list of actual GX2 work stays readable instead
//   of being buried in hundreds of empty bodies. If a method is overridden
//   there, it does something.
//
//   Generated from the *preprocessed* headers using the real build flags:
//   large parts of these interfaces sit behind _X360 / DX_TO_GL_ABSTRACTION
//   conditionals, so parsing raw header text yields methods that do not exist
//   in this configuration.
//=============================================================================

#pragma once

#include "appframework/IAppSystem.h"
#include "materialsystem/IHardwareConfigInternal.h"
#include "materialsystem/idebugtextureinfo.h"
#include "materialsystem/imaterialsystem.h"
#include "materialsystem/imaterialsystemhardwareconfig.h"
#include "materialsystem/imesh.h"
#include "shaderapi/ishaderapi.h"
#include "shaderapi/ishaderdevice.h"
#include "shaderapi/ishaderdynamic.h"
#include "shaderapi/ishadershadow.h"

//-----------------------------------------------------------------------------
// Every IShaderAPI / IShaderDynamicAPI method, defaulted to a no-op.
//-----------------------------------------------------------------------------
class CShaderAPIWiiUStubs : public IShaderAPI
{
public:
    virtual ~CShaderAPIWiiUStubs() {}

    virtual void SetViewports(int nCount, const ShaderViewport_t* pViewports) override { }
    virtual int GetViewports(ShaderViewport_t* pViewports, int nMax) const override { return 0; }
    virtual double CurrentTime() const override { return 0.0f; }
    virtual void GetLightmapDimensions(int *w, int *h) override { }
    virtual MaterialFogMode_t GetSceneFogMode() override { return MaterialFogMode_t(); }
    virtual void GetSceneFogColor(unsigned char *rgb) override { }
    virtual void MatrixMode(MaterialMatrixMode_t matrixMode) override { }
    virtual void PushMatrix() override { }
    virtual void PopMatrix() override { }
    virtual void LoadMatrix(float *m) override { }
    virtual void MultMatrix(float *m) override { }
    virtual void MultMatrixLocal(float *m) override { }
    virtual void GetMatrix(MaterialMatrixMode_t matrixMode, float *dst) override { }
    virtual void LoadIdentity(void) override { }
    virtual void LoadCameraToWorld(void) override { }
    virtual void Ortho(double left, double right, double bottom, double top, double zNear, double zFar) override { }
    virtual void PerspectiveX(double fovx, double aspect, double zNear, double zFar) override { }
    virtual void PickMatrix(int x, int y, int width, int height) override { }
    virtual void Rotate(float angle, float x, float y, float z) override { }
    virtual void Translate(float x, float y, float z) override { }
    virtual void Scale(float x, float y, float z) override { }
    virtual void ScaleXY(float x, float y) override { }
    virtual void Color3f(float r, float g, float b) override { }
    virtual void Color3fv(float const* pColor) override { }
    virtual void Color4f(float r, float g, float b, float a) override { }
    virtual void Color4fv(float const* pColor) override { }
    virtual void Color3ub(unsigned char r, unsigned char g, unsigned char b) override { }
    virtual void Color3ubv(unsigned char const* pColor) override { }
    virtual void Color4ub(unsigned char r, unsigned char g, unsigned char b, unsigned char a) override { }
    virtual void Color4ubv(unsigned char const* pColor) override { }
    virtual void SetVertexShaderConstant(int var, float const* pVec, int numConst, bool bForce) override { }
    virtual void SetPixelShaderConstant(int var, float const* pVec, int numConst, bool bForce) override { }
    virtual void SetDefaultState() override { }
    virtual void GetWorldSpaceCameraPosition(float* pPos) const override { }
    virtual int GetCurrentNumBones(void) const override { return 0; }
    virtual int GetCurrentLightCombo(void) const override { return 0; }
    virtual MaterialFogMode_t GetCurrentFogType(void) const override { return MaterialFogMode_t(); }
    virtual void SetTextureTransformDimension(TextureStage_t textureStage, int dimension, bool projected) override { }
    virtual void DisableTextureTransform(TextureStage_t textureStage) override { }
    virtual void SetBumpEnvMatrix(TextureStage_t textureStage, float m00, float m01, float m10, float m11) override { }
    virtual void SetVertexShaderIndex(int vshIndex) override { }
    virtual void SetPixelShaderIndex(int pshIndex) override { }
    virtual void GetBackBufferDimensions(int& width, int& height) const override { }
    virtual int GetMaxLights(void) const override { return 0; }
    virtual const LightDesc_t& GetLight(int lightNum) const override { static const LightDesc_t s_default = LightDesc_t(); return s_default; }
    virtual void SetPixelShaderFogParams(int reg) override { }
    virtual void SetVertexShaderStateAmbientLightCube() override { }
    virtual void SetPixelShaderStateAmbientLightCube(int pshReg, bool bForceToBlack) override { }
    virtual void CommitPixelShaderLighting(int pshReg) override { }
    virtual CMeshBuilder* GetVertexModifyBuilder() override { return NULL; }
    virtual bool InFlashlightMode() const override { return false; }
    virtual const FlashlightState_t & GetFlashlightState(VMatrix &worldToTexture) const override { static const FlashlightState_t s_default = FlashlightState_t(); return s_default; }
    virtual bool InEditorMode() const override { return false; }
    virtual MorphFormat_t GetBoundMorphFormat() override { return 0; }
    virtual void BindStandardTexture(Sampler_t sampler, StandardTextureId_t id) override { }
    virtual ITexture * GetRenderTargetEx(int nRenderTargetID) override { return NULL; }
    virtual void SetToneMappingScaleLinear(const Vector &scale) override { }
    virtual const Vector & GetToneMappingScaleLinear(void) const override { static const Vector s_default = Vector(); return s_default; }
    virtual float GetLightMapScaleFactor(void) const override { return 0.0f; }
    virtual void LoadBoneMatrix(int boneIndex, const float *m) override { }
    virtual void PerspectiveOffCenterX(double fovx, double aspect, double zNear, double zFar, double bottom, double top, double left, double right) override { }
    virtual void SetFloatRenderingParameter(int parm_number, float value) override { }
    virtual void SetIntRenderingParameter(int parm_number, int value) override { }
    virtual void SetVectorRenderingParameter(int parm_number, Vector const &value) override { }
    virtual float GetFloatRenderingParameter(int parm_number) const override { return 0.0f; }
    virtual int GetIntRenderingParameter(int parm_number) const override { return 0; }
    virtual Vector GetVectorRenderingParameter(int parm_number) const override { return Vector(); }
    virtual void SetStencilEnable(bool onoff) override { }
    virtual void SetStencilFailOperation(StencilOperation_t op) override { }
    virtual void SetStencilZFailOperation(StencilOperation_t op) override { }
    virtual void SetStencilPassOperation(StencilOperation_t op) override { }
    virtual void SetStencilCompareFunction(StencilComparisonFunction_t cmpfn) override { }
    virtual void SetStencilReferenceValue(int ref) override { }
    virtual void SetStencilTestMask(uint32 msk) override { }
    virtual void SetStencilWriteMask(uint32 msk) override { }
    virtual void ClearStencilBufferRectangle(int xmin, int ymin, int xmax, int ymax, int value) override { }
    virtual void GetDXLevelDefaults(uint &max_dxlevel, uint &recommended_dxlevel) override { }
    virtual const FlashlightState_t & GetFlashlightStateEx(VMatrix &worldToTexture, ITexture **pFlashlightDepthTexture) const override { static const FlashlightState_t s_default = FlashlightState_t(); return s_default; }
    virtual float GetAmbientLightCubeLuminance() override { return 0.0f; }
    virtual void GetDX9LightState(LightState_t *state) const override { }
    virtual int GetPixelFogCombo() override { return 0; }
    virtual void BindStandardVertexTexture(VertexTextureSampler_t sampler, StandardTextureId_t id) override { }
    virtual bool IsHWMorphingEnabled() const override { return false; }
    virtual void GetStandardTextureDimensions(int *pWidth, int *pHeight, StandardTextureId_t id) override { }
    virtual void SetBooleanVertexShaderConstant(int var, BOOL const* pVec, int numBools, bool bForce) override { }
    virtual void SetIntegerVertexShaderConstant(int var, int const* pVec, int numIntVecs, bool bForce) override { }
    virtual void SetBooleanPixelShaderConstant(int var, BOOL const* pVec, int numBools, bool bForce) override { }
    virtual void SetIntegerPixelShaderConstant(int var, int const* pVec, int numIntVecs, bool bForce) override { }
    virtual bool ShouldWriteDepthToDestAlpha(void) const override { return false; }
    virtual void PushDeformation(DeformationBase_t const *Deformation) override { }
    virtual void PopDeformation() override { }
    virtual int GetNumActiveDeformations() const override { return 0; }
    virtual int GetPackedDeformationInformation(int nMaskOfUnderstoodDeformations, float *pConstantValuesOut, int nBufferSize, int nMaximumDeformations, int *pNumDefsOut) const override { return 0; }
    virtual void MarkUnusedVertexFields(unsigned int nFlags, int nTexCoordCount, bool *pUnusedTexCoords) override { }
    virtual void ExecuteCommandBuffer(uint8 *pCmdBuffer) override { }
    virtual void SetStandardTextureHandle(StandardTextureId_t nId, ShaderAPITextureHandle_t nHandle) override { }
    virtual void GetCurrentColorCorrection(ShaderColorCorrectionInfo_t* pInfo) override { }
    virtual void SetPSNearAndFarZ(int pshReg) override { }
    virtual void SetDepthFeatheringPixelShaderConstant(int iConstant, float fDepthBlendScale) override { }
    virtual void ClearBuffers(bool bClearColor, bool bClearDepth, bool bClearStencil, int renderTargetWidth, int renderTargetHeight) override { }
    virtual void ClearColor3ub(unsigned char r, unsigned char g, unsigned char b) override { }
    virtual void ClearColor4ub(unsigned char r, unsigned char g, unsigned char b, unsigned char a) override { }
    virtual void BindVertexShader(VertexShaderHandle_t hVertexShader) override { }
    virtual void BindGeometryShader(GeometryShaderHandle_t hGeometryShader) override { }
    virtual void BindPixelShader(PixelShaderHandle_t hPixelShader) override { }
    virtual void SetRasterState(const ShaderRasterState_t& state) override { }
    virtual bool SetMode(void* hwnd, int nAdapter, const ShaderDeviceInfo_t &info) override { return false; }
    virtual void ChangeVideoMode(const ShaderDeviceInfo_t &info) override { }
    virtual StateSnapshot_t TakeSnapshot() override { return 0; }
    virtual void TexMinFilter(ShaderTexFilterMode_t texFilterMode) override { }
    virtual void TexMagFilter(ShaderTexFilterMode_t texFilterMode) override { }
    virtual void TexWrap(ShaderTexCoordComponent_t coord, ShaderTexWrapMode_t wrapMode) override { }
    virtual void CopyRenderTargetToTexture(ShaderAPITextureHandle_t textureHandle) override { }
    virtual void Bind(IMaterial* pMaterial) override { }
    virtual void FlushBufferedPrimitives() override { }
    virtual IMesh* GetDynamicMesh(IMaterial* pMaterial, int nHWSkinBoneCount, bool bBuffered, IMesh* pVertexOverride, IMesh* pIndexOverride) override { return NULL; }
    virtual IMesh* GetDynamicMeshEx(IMaterial* pMaterial, VertexFormat_t vertexFormat, int nHWSkinBoneCount, bool bBuffered, IMesh* pVertexOverride, IMesh* pIndexOverride) override { return NULL; }
    virtual bool IsTranslucent(StateSnapshot_t id) const override { return false; }
    virtual bool IsAlphaTested(StateSnapshot_t id) const override { return false; }
    virtual bool UsesVertexAndPixelShaders(StateSnapshot_t id) const override { return false; }
    virtual bool IsDepthWriteEnabled(StateSnapshot_t id) const override { return false; }
    virtual VertexFormat_t ComputeVertexFormat(int numSnapshots, StateSnapshot_t* pIds) const override { return 0; }
    virtual VertexFormat_t ComputeVertexUsage(int numSnapshots, StateSnapshot_t* pIds) const override { return 0; }
    virtual void BeginPass(StateSnapshot_t snapshot) override { }
    virtual void RenderPass(int nPass, int nPassCount) override { }
    virtual void SetNumBoneWeights(int numBones) override { }
    virtual void SetLight(int lightNum, const LightDesc_t& desc) override { }
    virtual void SetLightingOrigin(Vector vLightingOrigin) override { }
    virtual void SetAmbientLight(float r, float g, float b) override { }
    virtual void SetAmbientLightCube(Vector4D cube[6]) override { }
    virtual void ShadeMode(ShaderShadeMode_t mode) override { }
    virtual void CullMode(MaterialCullMode_t cullMode) override { }
    virtual void ForceDepthFuncEquals(bool bEnable) override { }
    virtual void OverrideDepthEnable(bool bEnable, bool bDepthEnable) override { }
    virtual void SetHeightClipZ(float z) override { }
    virtual void SetHeightClipMode(enum MaterialHeightClipMode_t heightClipMode) override { }
    virtual void SetClipPlane(int index, const float *pPlane) override { }
    virtual void EnableClipPlane(int index, bool bEnable) override { }
    virtual void SetSkinningMatrices() override { }
    virtual ImageFormat GetNearestSupportedFormat(ImageFormat fmt, bool bFilteringRequired) const override { return ImageFormat(); }
    virtual ImageFormat GetNearestRenderTargetFormat(ImageFormat fmt) const override { return ImageFormat(); }
    virtual bool DoRenderTargetsNeedSeparateDepthBuffer() const override { return false; }
    virtual ShaderAPITextureHandle_t CreateTexture(int width, int height, int depth, ImageFormat dstImageFormat, int numMipLevels, int numCopies, int flags, const char *pDebugName, const char *pTextureGroupName) override { return 0; }
    virtual void DeleteTexture(ShaderAPITextureHandle_t textureHandle) override { }
    virtual ShaderAPITextureHandle_t CreateDepthTexture(ImageFormat renderTargetFormat, int width, int height, const char *pDebugName, bool bTexture) override { return 0; }
    virtual bool IsTexture(ShaderAPITextureHandle_t textureHandle) override { return false; }
    virtual bool IsTextureResident(ShaderAPITextureHandle_t textureHandle) override { return false; }
    virtual void ModifyTexture(ShaderAPITextureHandle_t textureHandle) override { }
    virtual void TexImage2D(int level, int cubeFaceID, ImageFormat dstFormat, int zOffset, int width, int height, ImageFormat srcFormat, bool bSrcIsTiled, void *imageData) override { }
    virtual void TexSubImage2D(int level, int cubeFaceID, int xOffset, int yOffset, int zOffset, int width, int height, ImageFormat srcFormat, int srcStride, bool bSrcIsTiled, void *imageData) override { }
    virtual void TexImageFromVTF(IVTFTexture* pVTF, int iVTFFrame) override { }
    virtual bool TexLock(int level, int cubeFaceID, int xOffset, int yOffset, int width, int height, CPixelWriter& writer) override { return false; }
    virtual void TexUnlock() override { }
    virtual void TexSetPriority(int priority) override { }
    virtual void BindTexture(Sampler_t sampler, ShaderAPITextureHandle_t textureHandle) override { }
    virtual void SetRenderTarget(ShaderAPITextureHandle_t colorTextureHandle, ShaderAPITextureHandle_t depthTextureHandle) override { }
    virtual void ClearBuffersObeyStencil(bool bClearColor, bool bClearDepth) override { }
    virtual void ReadPixels(int x, int y, int width, int height, unsigned char *data, ImageFormat dstFormat) override { }
    virtual void ReadPixels(Rect_t *pSrcRect, Rect_t *pDstRect, unsigned char *data, ImageFormat dstFormat, int nDstStride) override { }
    virtual void FlushHardware() override { }
    virtual void BeginFrame() override { }
    virtual void EndFrame() override { }
    virtual int SelectionMode(bool selectionMode) override { return 0; }
    virtual void SelectionBuffer(unsigned int* pBuffer, int size) override { }
    virtual void ClearSelectionNames() override { }
    virtual void LoadSelectionName(int name) override { }
    virtual void PushSelectionName(int name) override { }
    virtual void PopSelectionName() override { }
    virtual void ForceHardwareSync() override { }
    virtual void ClearSnapshots() override { }
    virtual void FogStart(float fStart) override { }
    virtual void FogEnd(float fEnd) override { }
    virtual void SetFogZ(float fogZ) override { }
    virtual void SceneFogColor3ub(unsigned char r, unsigned char g, unsigned char b) override { }
    virtual void SceneFogMode(MaterialFogMode_t fogMode) override { }
    virtual bool CanDownloadTextures() const override { return false; }
    virtual void ResetRenderState(bool bFullReset) override { }
    virtual int GetCurrentDynamicVBSize(void) override { return 0; }
    virtual void DestroyVertexBuffers(bool bExitingLevel) override { }
    virtual void EvictManagedResources() override { }
    virtual void SetAnisotropicLevel(int nAnisotropyLevel) override { }
    virtual void SyncToken(const char *pToken) override { }
    virtual void SetStandardVertexShaderConstants(float fOverbright) override { }
    virtual ShaderAPIOcclusionQuery_t CreateOcclusionQueryObject(void) override { return 0; }
    virtual void DestroyOcclusionQueryObject(ShaderAPIOcclusionQuery_t) override { }
    virtual void BeginOcclusionQueryDrawing(ShaderAPIOcclusionQuery_t) override { }
    virtual void EndOcclusionQueryDrawing(ShaderAPIOcclusionQuery_t) override { }
    virtual int OcclusionQuery_GetNumPixelsRendered(ShaderAPIOcclusionQuery_t hQuery, bool bFlush) override { return 0; }
    virtual void SetFlashlightState(const FlashlightState_t &state, const VMatrix &worldToTexture) override { }
    virtual void ClearVertexAndPixelShaderRefCounts() override { }
    virtual void PurgeUnusedVertexAndPixelShaders() override { }
    virtual void DXSupportLevelChanged() override { }
    virtual void EnableUserClipTransformOverride(bool bEnable) override { }
    virtual void UserClipTransform(const VMatrix &worldToView) override { }
    virtual MorphFormat_t ComputeMorphFormat(int numSnapshots, StateSnapshot_t* pIds) const override { return 0; }
    virtual void SetRenderTargetEx(int nRenderTargetID, ShaderAPITextureHandle_t colorTextureHandle, ShaderAPITextureHandle_t depthTextureHandle) override { }
    virtual void CopyRenderTargetToTextureEx(ShaderAPITextureHandle_t textureHandle, int nRenderTargetID, Rect_t *pSrcRect, Rect_t *pDstRect) override { }
    virtual void CopyTextureToRenderTargetEx(int nRenderTargetID, ShaderAPITextureHandle_t textureHandle, Rect_t *pSrcRect, Rect_t *pDstRect) override { }
    virtual void HandleDeviceLost() override { }
    virtual void EnableLinearColorSpaceFrameBuffer(bool bEnable) override { }
    virtual void SetFullScreenTextureHandle(ShaderAPITextureHandle_t h) override { }
    virtual void SetFastClipPlane(const float *pPlane) override { }
    virtual void EnableFastClip(bool bEnable) override { }
    virtual void GetMaxToRender(IMesh *pMesh, bool bMaxUntilFlush, int *pMaxVerts, int *pMaxIndices) override { }
    virtual int GetMaxVerticesToRender(IMaterial *pMaterial) override { return 0; }
    virtual int GetMaxIndicesToRender() override { return 0; }
    virtual void DisableAllLocalLights() override { }
    virtual int CompareSnapshots(StateSnapshot_t snapshot0, StateSnapshot_t snapshot1) override { return 0; }
    virtual IMesh * GetFlexMesh() override { return NULL; }
    virtual void SetFlashlightStateEx(const FlashlightState_t &state, const VMatrix &worldToTexture, ITexture *pFlashlightDepthTexture) override { }
    virtual bool SupportsMSAAMode(int nMSAAMode) override { return false; }
    virtual bool OwnGPUResources(bool bEnable) override { return false; }
    virtual void GetFogDistances(float *fStart, float *fEnd, float *fFogZ) override { }
    virtual void BeginPIXEvent(unsigned long color, const char *szName) override { }
    virtual void EndPIXEvent() override { }
    virtual void SetPIXMarker(unsigned long color, const char *szName) override { }
    virtual void EnableAlphaToCoverage() override { }
    virtual void DisableAlphaToCoverage() override { }
    virtual void ComputeVertexDescription(unsigned char* pBuffer, VertexFormat_t vertexFormat, MeshDesc_t& desc) const override { }
    virtual bool SupportsShadowDepthTextures(void) override { return false; }
    virtual void SetDisallowAccess(bool) override { }
    virtual void EnableShaderShaderMutex(bool) override { }
    virtual void ShaderLock() override { }
    virtual void ShaderUnlock() override { }
    virtual ImageFormat GetShadowDepthTextureFormat(void) override { return ImageFormat(); }
    virtual bool SupportsFetch4(void) override { return false; }
    virtual void SetShadowDepthBiasFactors(float fShadowSlopeScaleDepthBias, float fShadowDepthBias) override { }
    virtual void BindVertexBuffer(int nStreamID, IVertexBuffer *pVertexBuffer, int nOffsetInBytes, int nFirstVertex, int nVertexCount, VertexFormat_t fmt, int nRepetitions) override { }
    virtual void BindIndexBuffer(IIndexBuffer *pIndexBuffer, int nOffsetInBytes) override { }
    virtual void Draw(MaterialPrimitiveType_t primitiveType, int nFirstIndex, int nIndexCount) override { }
    virtual void PerformFullScreenStencilOperation(void) override { }
    virtual void SetScissorRect(const int nLeft, const int nTop, const int nRight, const int nBottom, const bool bEnableScissor) override { }
    virtual bool SupportsCSAAMode(int nNumSamples, int nQualityLevel) override { return false; }
    virtual void InvalidateDelayedShaderConstants(void) override { }
    virtual float GammaToLinear_HardwareSpecific(float fGamma) const override { return 0.0f; }
    virtual float LinearToGamma_HardwareSpecific(float fLinear) const override { return 0.0f; }
    virtual void SetLinearToGammaConversionTextures(ShaderAPITextureHandle_t hSRGBWriteEnabledTexture, ShaderAPITextureHandle_t hIdentityTexture) override { }
    virtual ImageFormat GetNullTextureFormat(void) override { return ImageFormat(); }
    virtual void BindVertexTexture(VertexTextureSampler_t nSampler, ShaderAPITextureHandle_t textureHandle) override { }
    virtual void EnableHWMorphing(bool bEnable) override { }
    virtual void SetFlexWeights(int nFirstWeight, int nCount, const MorphWeight_t* pWeights) override { }
    virtual void FogMaxDensity(float flMaxDensity) override { }
    virtual void CreateTextures(ShaderAPITextureHandle_t *pHandles, int count, int width, int height, int depth, ImageFormat dstImageFormat, int numMipLevels, int numCopies, int flags, const char *pDebugName, const char *pTextureGroupName) override { }
    virtual void AcquireThreadOwnership() override { }
    virtual void ReleaseThreadOwnership() override { }
    virtual void EnableBuffer2FramesAhead(bool bEnable) override { }
    virtual void PrintfVA(char *fmt, va_list vargs) override { }
    virtual void Printf(const char *fmt, ...) override { }
    virtual float Knob(char *knobname, float *setvalue) override { return 0.0f; }
    virtual void OverrideAlphaWriteEnable(bool bEnable, bool bAlphaWriteEnable) override { }
    virtual void OverrideColorWriteEnable(bool bOverrideEnable, bool bColorWriteEnable) override { }
    virtual void ClearBuffersObeyStencilEx(bool bClearColor, bool bClearAlpha, bool bClearDepth) override { }
    virtual void CopyRenderTargetToScratchTexture(ShaderAPITextureHandle_t srcRt, ShaderAPITextureHandle_t dstTex, Rect_t *pSrcRect, Rect_t *pDstRect) override { }
    virtual void LockRect(void** pOutBits, int* pOutPitch, ShaderAPITextureHandle_t texHandle, int mipmap, int x, int y, int w, int h, bool bWrite, bool bRead) override { }
    virtual void UnlockRect(ShaderAPITextureHandle_t texHandle, int mipmap) override { }
    virtual void TexLodClamp(int finest) override { }
    virtual void TexLodBias(float bias) override { }
    virtual void CopyTextureToTexture(ShaderAPITextureHandle_t srcTex, ShaderAPITextureHandle_t dstTex) override { }
};

//-----------------------------------------------------------------------------
// IShaderDevice: mode setting, shader/mesh object lifetime, presentation.
//-----------------------------------------------------------------------------
class CShaderDeviceWiiUStubs : public IShaderDevice
{
public:
    virtual ~CShaderDeviceWiiUStubs() {}

    virtual void ReleaseResources() override { }
    virtual void ReacquireResources() override { }
    virtual ImageFormat GetBackBufferFormat() const override { return ImageFormat(); }
    virtual void GetBackBufferDimensions(int& width, int& height) const override { }
    virtual int GetCurrentAdapter() const override { return 0; }
    virtual bool IsUsingGraphics() const override { return false; }
    virtual void SpewDriverInfo() const override { }
    virtual int StencilBufferBits() const override { return 0; }
    virtual bool IsAAEnabled() const override { return false; }
    virtual void Present() override { }
    virtual void GetWindowSize(int &nWidth, int &nHeight) const override { }
    virtual void SetHardwareGammaRamp(float fGamma, float fGammaTVRangeMin, float fGammaTVRangeMax, float fGammaTVExponent, bool bTVEnabled) override { }
    virtual bool AddView(void* hWnd) override { return false; }
    virtual void RemoveView(void* hWnd) override { }
    virtual void SetView(void* hWnd) override { }
    virtual IShaderBuffer* CompileShader(const char *pProgram, size_t nBufLen, const char *pShaderVersion) override { return NULL; }
    virtual VertexShaderHandle_t CreateVertexShader(IShaderBuffer* pShaderBuffer) override { return VertexShaderHandle_t(); }
    virtual void DestroyVertexShader(VertexShaderHandle_t hShader) override { }
    virtual GeometryShaderHandle_t CreateGeometryShader(IShaderBuffer* pShaderBuffer) override { return GeometryShaderHandle_t(); }
    virtual void DestroyGeometryShader(GeometryShaderHandle_t hShader) override { }
    virtual PixelShaderHandle_t CreatePixelShader(IShaderBuffer* pShaderBuffer) override { return PixelShaderHandle_t(); }
    virtual void DestroyPixelShader(PixelShaderHandle_t hShader) override { }
    virtual IMesh* CreateStaticMesh(VertexFormat_t vertexFormat, const char *pTextureBudgetGroup, IMaterial * pMaterial) override { return NULL; }
    virtual void DestroyStaticMesh(IMesh* mesh) override { }
    virtual IVertexBuffer * CreateVertexBuffer(ShaderBufferType_t type, VertexFormat_t fmt, int nVertexCount, const char *pBudgetGroup) override { return NULL; }
    virtual void DestroyVertexBuffer(IVertexBuffer *pVertexBuffer) override { }
    virtual IIndexBuffer * CreateIndexBuffer(ShaderBufferType_t bufferType, MaterialIndexFormat_t fmt, int nIndexCount, const char *pBudgetGroup) override { return NULL; }
    virtual void DestroyIndexBuffer(IIndexBuffer *pIndexBuffer) override { }
    virtual IVertexBuffer * GetDynamicVertexBuffer(int nStreamID, VertexFormat_t vertexFormat, bool bBuffered) override { return NULL; }
    virtual IIndexBuffer * GetDynamicIndexBuffer(MaterialIndexFormat_t fmt, bool bBuffered) override { return NULL; }
    virtual void EnableNonInteractiveMode(MaterialNonInteractiveMode_t mode, ShaderNonInteractiveInfo_t *pInfo) override { }
    virtual void RefreshFrontBufferNonInteractive() override { }
    virtual void HandleThreadEvent(uint32 threadEvent) override { }
    virtual char * GetDisplayDeviceName() override { return NULL; }
};

//-----------------------------------------------------------------------------
// IHardwareConfigInternal - NOT IMaterialSystemHardwareConfig.
// cmaterialsystem.cpp casts the interface registered under
// MATERIALSYSTEM_HARDWARECONFIG_INTERFACE_VERSION straight to
// IHardwareConfigInternal*, so an object lacking that base hands it a vtable
// one slot short and GetHWSpecificShaderDLLName() jumps into nothing.
//-----------------------------------------------------------------------------
class CHardwareConfigWiiUStubs : public IHardwareConfigInternal
{
public:
    virtual ~CHardwareConfigWiiUStubs() {}

    virtual bool HasDestAlphaBuffer() const override { return false; }
    virtual bool HasStencilBuffer() const override { return false; }
    virtual int GetFrameBufferColorDepth() const override { return 0; }
    virtual int GetSamplerCount() const override { return 0; }
    virtual bool HasSetDeviceGammaRamp() const override { return false; }
    virtual bool SupportsCompressedTextures() const override { return false; }
    virtual VertexCompressionType_t SupportsCompressedVertices() const override { return VertexCompressionType_t(); }
    virtual bool SupportsVertexAndPixelShaders() const override { return false; }
    virtual bool SupportsPixelShaders_1_4() const override { return false; }
    virtual bool SupportsStaticControlFlow() const override { return false; }
    virtual bool SupportsPixelShaders_2_0() const override { return false; }
    virtual bool SupportsVertexShaders_2_0() const override { return false; }
    virtual int MaximumAnisotropicLevel() const override { return 0; }
    virtual int MaxTextureWidth() const override { return 0; }
    virtual int MaxTextureHeight() const override { return 0; }
    virtual int TextureMemorySize() const override { return 0; }
    virtual bool SupportsOverbright() const override { return false; }
    virtual bool SupportsCubeMaps() const override { return false; }
    virtual bool SupportsMipmappedCubemaps() const override { return false; }
    virtual bool SupportsNonPow2Textures() const override { return false; }
    virtual int GetTextureStageCount() const override { return 0; }
    virtual int NumVertexShaderConstants() const override { return 0; }
    virtual int NumPixelShaderConstants() const override { return 0; }
    virtual int MaxNumLights() const override { return 0; }
    virtual bool SupportsHardwareLighting() const override { return false; }
    virtual int MaxBlendMatrices() const override { return 0; }
    virtual int MaxBlendMatrixIndices() const override { return 0; }
    virtual int MaxTextureAspectRatio() const override { return 0; }
    virtual int MaxVertexShaderBlendMatrices() const override { return 0; }
    virtual int MaxUserClipPlanes() const override { return 0; }
    virtual bool UseFastClipping() const override { return false; }
    virtual int GetDXSupportLevel() const override { return 0; }
    virtual const char * GetShaderDLLName() const override { return NULL; }
    virtual bool ReadPixelsFromFrontBuffer() const override { return false; }
    virtual bool PreferDynamicTextures() const override { return false; }
    virtual bool SupportsHDR() const override { return false; }
    virtual bool HasProjectedBumpEnv() const override { return false; }
    virtual bool SupportsSpheremapping() const override { return false; }
    virtual bool NeedsAAClamp() const override { return false; }
    virtual bool NeedsATICentroidHack() const override { return false; }
    virtual bool SupportsColorOnSecondStream() const override { return false; }
    virtual bool SupportsStaticPlusDynamicLighting() const override { return false; }
    virtual bool PreferReducedFillrate() const override { return false; }
    virtual int GetMaxDXSupportLevel() const override { return 0; }
    virtual bool SpecifiesFogColorInLinearSpace() const override { return false; }
    virtual bool SupportsSRGB() const override { return false; }
    virtual bool FakeSRGBWrite() const override { return false; }
    virtual bool CanDoSRGBReadFromRTs() const override { return false; }
    virtual bool SupportsGLMixedSizeTargets() const override { return false; }
    virtual bool IsAAEnabled() const override { return false; }
    virtual int GetVertexTextureCount() const override { return 0; }
    virtual int GetMaxVertexTextureDimension() const override { return 0; }
    virtual int MaxTextureDepth() const override { return 0; }
    virtual HDRType_t GetHDRType() const override { return HDRType_t(); }
    virtual HDRType_t GetHardwareHDRType() const override { return HDRType_t(); }
    virtual bool SupportsPixelShaders_2_b() const override { return false; }
    virtual bool SupportsStreamOffset() const override { return false; }
    virtual int StencilBufferBits() const override { return 0; }
    virtual int MaxViewports() const override { return 0; }
    virtual void OverrideStreamOffsetSupport(bool bOverrideEnabled, bool bEnableSupport) override { }
    virtual int GetShadowFilterMode() const override { return 0; }
    virtual int NeedsShaderSRGBConversion() const override { return 0; }
    virtual bool UsesSRGBCorrectBlending() const override { return false; }
    virtual bool SupportsShaderModel_3_0() const override { return false; }
    virtual bool HasFastVertexTextures() const override { return false; }
    virtual int MaxHWMorphBatchCount() const override { return 0; }
    virtual bool ActuallySupportsPixelShaders_2_b() const override { return false; }
    virtual bool SupportsHDRMode(HDRType_t nHDRMode) const override { return false; }
    virtual bool GetHDREnabled(void) const override { return false; }
    virtual void SetHDREnabled(bool bEnable) override { }
    virtual bool SupportsBorderColor(void) const override { return false; }
    virtual bool SupportsFetch4(void) const override { return false; }
    virtual bool CanStretchRectFromTextures(void) const override { return false; }
    virtual const char * GetHWSpecificShaderDLLName() const override { return NULL; }
};

//-----------------------------------------------------------------------------
// IDebugTextureInfo: texture list introspection for the debug overlays.
//-----------------------------------------------------------------------------
class CDebugTextureInfoWiiUStubs : public IDebugTextureInfo
{
public:
    virtual ~CDebugTextureInfoWiiUStubs() {}

    virtual void EnableDebugTextureList(bool bEnable) override { }
    virtual void EnableGetAllTextures(bool bEnable) override { }
    virtual KeyValues* GetDebugTextureList() override { return NULL; }
    virtual int GetTextureMemoryUsed(TextureMemoryType eTextureMemory) override { return 0; }
    virtual bool IsDebugTextureListFresh(int numFramesAllowed) override { return false; }
    virtual bool SetDebugTextureRendering(bool bEnable) override { return false; }
};

//-----------------------------------------------------------------------------
// IShaderShadow: the material system hard-requires this interface to resolve,
// or CMaterialSystem::Connect() bails before the device is ever created.
// Snapshot state is not tracked yet, so these are present but inert.
//-----------------------------------------------------------------------------
class CShaderShadowWiiU : public IShaderShadow
{
public:
    virtual ~CShaderShadowWiiU() {}

    virtual void SetDefaultState() override { }
    virtual void DepthFunc(ShaderDepthFunc_t depthFunc) override { }
    virtual void EnableDepthWrites(bool bEnable) override { }
    virtual void EnableDepthTest(bool bEnable) override { }
    virtual void EnablePolyOffset(PolygonOffsetMode_t nOffsetMode) override { }
    virtual void EnableStencil(bool bEnable) override { }
    virtual void StencilFunc(ShaderStencilFunc_t stencilFunc) override { }
    virtual void StencilPassOp(ShaderStencilOp_t stencilOp) override { }
    virtual void StencilFailOp(ShaderStencilOp_t stencilOp) override { }
    virtual void StencilDepthFailOp(ShaderStencilOp_t stencilOp) override { }
    virtual void StencilReference(int nReference) override { }
    virtual void StencilMask(int nMask) override { }
    virtual void StencilWriteMask(int nMask) override { }
    virtual void EnableColorWrites(bool bEnable) override { }
    virtual void EnableAlphaWrites(bool bEnable) override { }
    virtual void EnableBlending(bool bEnable) override { }
    virtual void BlendFunc(ShaderBlendFactor_t srcFactor, ShaderBlendFactor_t dstFactor) override { }
    virtual void EnableAlphaTest(bool bEnable) override { }
    virtual void AlphaFunc(ShaderAlphaFunc_t alphaFunc, float alphaRef) override { }
    virtual void PolyMode(ShaderPolyModeFace_t face, ShaderPolyMode_t polyMode) override { }
    virtual void EnableCulling(bool bEnable) override { }
    virtual void EnableConstantColor(bool bEnable) override { }
    virtual void VertexShaderVertexFormat(unsigned int nFlags, int nTexCoordCount, int* pTexCoordDimensions, int nUserDataSize) override { }
    virtual void SetVertexShader(const char* pFileName, int nStaticVshIndex) override { }
    virtual void SetPixelShader(const char* pFileName, int nStaticPshIndex) override { }
    virtual void EnableLighting(bool bEnable) override { }
    virtual void EnableSpecular(bool bEnable) override { }
    virtual void EnableSRGBWrite(bool bEnable) override { }
    virtual void EnableSRGBRead(Sampler_t sampler, bool bEnable) override { }
    virtual void EnableVertexBlend(bool bEnable) override { }
    virtual void OverbrightValue(TextureStage_t stage, float value) override { }
    virtual void EnableTexture(Sampler_t sampler, bool bEnable) override { }
    virtual void EnableTexGen(TextureStage_t stage, bool bEnable) override { }
    virtual void TexGen(TextureStage_t stage, ShaderTexGenParam_t param) override { }
    virtual void EnableCustomPixelPipe(bool bEnable) override { }
    virtual void CustomTextureStages(int stageCount) override { }
    virtual void CustomTextureOperation(TextureStage_t stage, ShaderTexChannel_t channel, ShaderTexOp_t op, ShaderTexArg_t arg1, ShaderTexArg_t arg2) override { }
    virtual void DrawFlags(unsigned int drawFlags) override { }
    virtual void EnableAlphaPipe(bool bEnable) override { }
    virtual void EnableConstantAlpha(bool bEnable) override { }
    virtual void EnableVertexAlpha(bool bEnable) override { }
    virtual void EnableTextureAlpha(TextureStage_t stage, bool bEnable) override { }
    virtual void EnableBlendingSeparateAlpha(bool bEnable) override { }
    virtual void BlendFuncSeparateAlpha(ShaderBlendFactor_t srcFactor, ShaderBlendFactor_t dstFactor) override { }
    virtual void FogMode(ShaderFogMode_t fogMode) override { }
    virtual void SetDiffuseMaterialSource(ShaderMaterialSource_t materialSource) override { }
    virtual void SetMorphFormat(MorphFormat_t flags) override { }
    virtual void DisableFogGammaCorrection(bool bDisable) override { }
    virtual void EnableAlphaToCoverage(bool bEnable) override { }
    virtual void SetShadowDepthFiltering(Sampler_t stage) override { }
    virtual void BlendOp(ShaderBlendOp_t blendOp) override { }
    virtual void BlendOpSeparateAlpha(ShaderBlendOp_t blendOp) override { }
};

//-----------------------------------------------------------------------------
// IShaderDeviceMgr (+ its IAppSystem base): adapter and mode enumeration.
//-----------------------------------------------------------------------------
class CShaderDeviceMgrWiiUStubs : public IShaderDeviceMgr
{
public:
    virtual ~CShaderDeviceMgrWiiUStubs() {}

    virtual bool Connect(CreateInterfaceFn factory) override { return false; }
    virtual void Disconnect() override { }
    virtual void * QueryInterface(const char *pInterfaceName) override { return NULL; }
    virtual InitReturnVal_t Init() override { return InitReturnVal_t(); }
    virtual void Shutdown() override { }
    virtual int GetAdapterCount() const override { return 0; }
    virtual void GetAdapterInfo(int nAdapter, MaterialAdapterInfo_t& info) const override { }
    virtual bool GetRecommendedConfigurationInfo(int nAdapter, int nDXLevel, KeyValues *pConfiguration) override { return false; }
    virtual int GetModeCount(int nAdapter) const override { return 0; }
    virtual void GetModeInfo(ShaderDisplayMode_t* pInfo, int nAdapter, int nMode) const override { }
    virtual void GetCurrentModeInfo(ShaderDisplayMode_t* pInfo, int nAdapter) const override { }
    virtual bool SetAdapter(int nAdapter, int nFlags) override { return false; }
    virtual CreateInterfaceFn SetMode(void *hWnd, int nAdapter, const ShaderDeviceInfo_t& mode) override { return CreateInterfaceFn(); }
    virtual void AddModeChangeCallback(ShaderModeChangeCallbackFunc_t func) override { }
    virtual void RemoveModeChangeCallback(ShaderModeChangeCallbackFunc_t func) override { }
};

