#include "platform_wiiu.h"
#include <whb/log.h>

#include <mathlib/mathlib.h>
#include <mathlib/vector.h>
#include <tier0/dbg.h>
#include <tier0/icommandline.h>
#include <tier0/memalloc.h>
#include <tier1/KeyValues.h>
#include <tier1/interface.h>
#include <tier1/utlbuffer.h>
#include <tier1/utlvector.h>
#include <filesystem.h>
#include <icvar.h>
#include <materialsystem/imaterial.h>
#include <materialsystem/imaterialsystem.h>
#include <materialsystem/imesh.h>
#include <materialsystem/materialsystem_config.h>
#include <tier3/tier3.h>
#include <vgui/IVGui.h>
#include <vgui/ISurface.h>
#include <vgui/IPanel.h>
#include <vgui/IScheme.h>
#include <vgui/ILocalize.h>
#include <vgui/ISystem.h>
#include <vgui/IInput.h>
#include <vgui_controls/Panel.h>
#include <vgui_controls/Controls.h>
#include <inputsystem/iinputsystem.h>

// The GX2 backend's bring-up draw path (milestone M1). Called directly rather
// than through the material system: it is proving the GPU pipeline itself, so
// routing it through the layer that is not written yet would defeat the point.
#include "gx2_debugdraw.h"

#include <whb/sdcard.h>

#include <cmath>
#include <cstdint>

// Owned by materialsystem, whose header is not on this target's include path.
// Declared rather than included so the one call below does not require opening
// that directory up.
extern float g_LinearToVertex[4096];
namespace ColorSpace
{
    void SetGamma(float screenGamma, float texGamma,
                  float overbright, bool allowCheats, bool linearFrameBuffer);
}

namespace {

// Route Source's spew (Msg/Warning/Error) into the Wii U log so engine
// output shows up in Cemu's log window and over UDP on hardware.
SpewRetval_t HL2USpewOutput(SpewType_t type, const tchar* pMsg) {
    WHBLogPrintf("%s", pMsg);
    return type == SPEW_ASSERT ? SPEW_DEBUGGER : SPEW_CONTINUE;
}

//-----------------------------------------------------------------------------
// A rotating cube, in perspective, depth tested.
//
// The first thing in the port that is actually three dimensional. What it
// exercises that nothing before it did:
//
//   - The full matrix stack. Model, view and projection are all set and all
//     different, so the composition order in CommitViewProjection is under
//     test for the first time; the flat draws all used identity, which is the
//     one case where getting the order wrong still looks right.
//   - A real projection matrix, so w is no longer 1 and the perspective divide
//     does something.
//   - The depth buffer, which nothing has written to or read from before.
//   - Winding order, now that back faces are culled.
//
// On the matrix convention: CMatRenderContext::LoadMatrix transposes before it
// reaches the backend, which then multiplies model x view x projection and
// transposes the product - exactly what shaderapidx9 does. Working through it,
// the constants the shader dots against end up being the rows of
// (Proj * View * Model), so the matrices handed in here are ordinary
// column-vector VMatrices and no transposing is needed on this side.
//-----------------------------------------------------------------------------
void DrawTestCube(IMatRenderContext* pRC, IMaterial* pMaterial, float flAngleDeg) {
    int nWidth = 0, nHeight = 0;
    pRC->GetRenderTargetDimensions(nWidth, nHeight);
    if (nWidth <= 0 || nHeight <= 0) {
        return;
    }

    VMatrix proj, view, model;

    MatrixBuildPerspectiveX(proj, 65.0f,
                            (float)nWidth / (float)nHeight, 1.0f, 4096.0f);

    // MatrixBuildPerspectiveX's bottom row is [0 0 -1 0], so w = -z_camera:
    // camera space has x right, y up and the view direction down -z, and the
    // depth range it builds is [0,1]. That is D3D's convention, not Source's
    // x-forward world convention - Source reaches it by folding a basis change
    // into its view matrix, which a test with no world to speak of does not
    // need. So the cube just moves down -z to sit in front of the camera.
    MatrixBuildTranslation(view, 0.0f, 0.0f, -400.0f);

    // Spin about two axes, so faces come and go and the depth test has
    // something to do.
    // Each axis wraps on its own. Wrapping the angle once and then scaling it
    // for the second axis makes that axis jump by the leftover whenever the
    // first wraps - which reads as the animation stuttering and the cube
    // snapping round at one point in the cycle.
    VMatrix spinY, spinX;
    MatrixBuildRotationAboutAxis(spinY, Vector(0.0f, 1.0f, 0.0f),
                                 fmodf(flAngleDeg, 360.0f));
    MatrixBuildRotationAboutAxis(spinX, Vector(1.0f, 0.0f, 0.0f),
                                 fmodf(flAngleDeg * 0.6f, 360.0f));
    MatrixMultiply(spinY, spinX, model);

    pRC->MatrixMode(MATERIAL_PROJECTION);
    pRC->LoadMatrix(proj);
    pRC->MatrixMode(MATERIAL_VIEW);
    pRC->LoadMatrix(view);
    pRC->MatrixMode(MATERIAL_MODEL);
    pRC->LoadMatrix(model);

    pRC->Bind(pMaterial);

    IMesh* pMesh = pRC->GetDynamicMesh(true, nullptr, nullptr, pMaterial);
    if (!pMesh) {
        return;
    }

    const float s = 60.0f;

    // Face order: +x, -x, +y, -y, +z, -z. Each is four corners wound counter
    // clockwise seen from outside, which is what the culling state expects -
    // get one backwards and that single face vanishes while the rest stay,
    // which is a readable failure.
    static const float kFaces[6][4][3] = {
        { {  1,  1, -1 }, {  1, -1, -1 }, {  1, -1,  1 }, {  1,  1,  1 } },  // +x
        { { -1, -1, -1 }, { -1,  1, -1 }, { -1,  1,  1 }, { -1, -1,  1 } },  // -x
        { { -1,  1, -1 }, {  1,  1, -1 }, {  1,  1,  1 }, { -1,  1,  1 } },  // +y
        { {  1, -1, -1 }, { -1, -1, -1 }, { -1, -1,  1 }, {  1, -1,  1 } },  // -y
        { { -1,  1,  1 }, {  1,  1,  1 }, {  1, -1,  1 }, { -1, -1,  1 } },  // +z
        { { -1, -1, -1 }, {  1, -1, -1 }, {  1,  1, -1 }, { -1,  1, -1 } },  // -z
    };

    // A distinct tint per face. With a texture bound this modulates it, so the
    // faces stay tellable apart and a face drawn in the wrong place is obvious.
    static const unsigned char kFaceTint[6][3] = {
        { 255, 190, 190 }, { 190, 255, 190 }, { 190, 190, 255 },
        { 255, 255, 190 }, { 255, 190, 255 }, { 190, 255, 255 },
    };

    static const float kUV[4][2] = { { 0, 0 }, { 1, 0 }, { 1, 1 }, { 0, 1 } };

    CMeshBuilder builder;
    builder.Begin(pMesh, MATERIAL_TRIANGLES, 24, 36);

    for (int f = 0; f < 6; ++f) {
        for (int v = 0; v < 4; ++v) {
            builder.Position3f(kFaces[f][v][0] * s,
                               kFaces[f][v][1] * s,
                               kFaces[f][v][2] * s);
            builder.TexCoord2f(0, kUV[v][0], kUV[v][1]);
            builder.Color4ub(kFaceTint[f][0], kFaceTint[f][1], kFaceTint[f][2], 255);
            builder.AdvanceVertex();
        }
    }

    for (int f = 0; f < 6; ++f) {
        const int nBase = f * 4;
        builder.FastIndex(nBase + 0);
        builder.FastIndex(nBase + 1);
        builder.FastIndex(nBase + 2);
        builder.FastIndex(nBase + 0);
        builder.FastIndex(nBase + 2);
        builder.FastIndex(nBase + 3);
    }

    builder.End();
    pMesh->Draw();
}

// Mount the SD card and stand up Source's filesystem on top of it.
// Resolving it through CreateInterface also exercises the static
// InterfaceReg registry that stands in for dlopen on this platform.
// Returns null if the filesystem could not be brought up.
//-----------------------------------------------------------------------------
// Draws a quad through the material system, in clip space.
//
// All three matrices are set to identity so the vertices go straight through:
// this is testing the draw path, and a projection set up wrongly would look
// exactly like a draw path that does not work. The quad sits in the top-left
// so it cannot be confused with the direct-to-GX2 triangle in the middle.
//-----------------------------------------------------------------------------
void DrawMaterialQuad(IMatRenderContext* pRC, IMaterial* pMaterial) {
    pRC->MatrixMode(MATERIAL_MODEL);
    pRC->LoadIdentity();
    pRC->MatrixMode(MATERIAL_VIEW);
    pRC->LoadIdentity();
    pRC->MatrixMode(MATERIAL_PROJECTION);
    pRC->LoadIdentity();

    pRC->Bind(pMaterial);

    IMesh* pMesh = pRC->GetDynamicMesh(true, nullptr, nullptr, pMaterial);
    if (!pMesh) {
        return;
    }

    CMeshBuilder builder;
    builder.Begin(pMesh, MATERIAL_TRIANGLES, 4, 6);

    const float flLeft = -0.95f, flRight = -0.45f;
    const float flTop = 0.95f, flBottom = 0.45f;

    builder.Position3f(flLeft, flTop, 0.0f);
    builder.Color4ub(255, 0, 0, 255);
    builder.AdvanceVertex();

    builder.Position3f(flRight, flTop, 0.0f);
    builder.Color4ub(0, 255, 0, 255);
    builder.AdvanceVertex();

    builder.Position3f(flRight, flBottom, 0.0f);
    builder.Color4ub(0, 0, 255, 255);
    builder.AdvanceVertex();

    builder.Position3f(flLeft, flBottom, 0.0f);
    builder.Color4ub(255, 255, 0, 255);
    builder.AdvanceVertex();

    builder.FastIndex(0);
    builder.FastIndex(1);
    builder.FastIndex(2);
    builder.FastIndex(0);
    builder.FastIndex(2);
    builder.FastIndex(3);

    builder.End();
    pMesh->Draw();
}

//-----------------------------------------------------------------------------
// Connects the cvar system.
//
// Source's app framework does this for every system it owns; this port stands
// systems up by hand, so it has to do it explicitly - and it has to happen
// before anything registers a ConVar.
//
// What Connect() provides that matters here is the ConVar *query* interface.
// CCvar::RegisterConCommand consults it when it finds a second ConVar with a
// name that is already taken, to decide whether the two may be linked as
// child and parent. Upstream that case is normal: each DLL had its own cvar
// list, and shaderlib's BaseShader.cpp and materialsystem's
// cmaterialsystem.cpp both define mat_fullbright quite deliberately. In one
// image they land in one list, so the linkage path runs for real - and with no
// query installed it dereferences a null pointer.
//
// Connect() falls back to a built-in default query when the factory has none,
// which is exactly what this port wants; there is no engine here to supply one.
//
// This was latent from the start. It only became reachable when the first
// IShader was linked, because until then no duplicate ConVar name existed in
// the image.
//-----------------------------------------------------------------------------
void BringUpCvarSystem(CreateInterfaceFn factory) {
    ICvar* pCVar = static_cast<ICvar*>(factory(CVAR_INTERFACE_VERSION, nullptr));
    if (!pCVar) {
        Warning("HL2U: CreateInterface(%s) returned null - ConVars will not work\n",
                CVAR_INTERFACE_VERSION);
        return;
    }

    pCVar->Connect(factory);
    pCVar->Init();
    Msg("HL2U: cvar system connected\n");
}

IFileSystem* BringUpFileSystem() {
    if (!WHBMountSdCard()) {
        Warning("HL2U: failed to mount SD card; skipping filesystem bring-up\n");
        return nullptr;
    }

    const char* pszMount = WHBGetSdCardMountPath();
    Msg("HL2U: SD card mounted at %s\n", pszMount);

    CreateInterfaceFn factory = Sys_GetFactoryThis();
    IFileSystem* pFS = static_cast<IFileSystem*>(
        factory(FILESYSTEM_INTERFACE_VERSION, nullptr));
    if (!pFS) {
        Warning("HL2U: CreateInterface(%s) returned null\n",
                FILESYSTEM_INTERFACE_VERSION);
        return nullptr;
    }

    pFS->Connect(factory);
    pFS->Init();

    char szGameDir[512];
    V_snprintf(szGameDir, sizeof(szGameDir), "%s/wiiu/hl2u", pszMount);
    pFS->AddSearchPath(szGameDir, "GAME");
    pFS->AddSearchPath(szGameDir, "MOD");
    pFS->AddSearchPath(szGameDir, "EXECUTABLE_PATH");
    Msg("HL2U: filesystem search path -> %s\n", szGameDir);

    // Mount the VPKs.
    //
    // Loose files are already searched (the directory above), and they take
    // priority because they were added first - which matches how a Source
    // install behaves and means a file dropped on the SD card overrides the
    // packed one.
    //
    // AddSearchPath recognises a .vpk path and routes it to AddVPKFile;
    // CPackedStore then strips "_dir" and reopens the set, picking up the
    // numbered parts alongside it. So the directory file is the right thing to
    // name here, not the basename.
    //
    // The sound VPKs are deliberately not mounted: there is no audio path, and
    // they are the largest thing on the card by some margin.
    //
    // This is also the first time VPK reading runs at scale on this target.
    // The directory is byte-swapped in place on load (see the endianness notes
    // in README.md); if something is going to go wrong with that, it goes
    // wrong here.
    static const char* const kVPKNames[] =
    {
        "hl2_misc",       // resource/, materials/vgui, models, scripts
        "hl2_textures",   // the bulk of the world and model textures
        "hl2_pak",        // maps' embedded content
    };

    for (size_t i = 0; i < ARRAYSIZE(kVPKNames); ++i) {
        char szVPK[512];
        V_snprintf(szVPK, sizeof(szVPK), "%s/%s_dir.vpk", szGameDir, kVPKNames[i]);

        // Checked rather than assumed: AddSearchPath on a missing VPK is
        // silent, and a missing pack would otherwise show up much later as
        // materials that will not resolve.
        if (!pFS->FileExists(szVPK)) {
            Warning("HL2U: VPK not found, skipping: %s\n", szVPK);
            continue;
        }

        pFS->AddSearchPath(szVPK, "GAME", PATH_ADD_TO_TAIL);
        Msg("HL2U: mounted %s_dir.vpk\n", kVPKNames[i]);
    }

    // The platform tree, searched under the same "GAME" path ID.
    //
    // A Source install is two trees, not one: the mod's own directory and the
    // shared `platform` directory, both listed as game search paths by
    // gameinfo.txt. That is easy to miss because everything visible in a game
    // lives in the mod tree - until a resource file includes something from
    // the other one.
    //
    // Which is exactly what the UI does. hl2/resource/SourceScheme.res is
    // thirty bytes long and consists of a single `#base
    // "SourceSchemeBase.res"` line, and the file it names lives in
    // platform/resource/. Without this path the scheme still loads, and still
    // reports success, because KeyValues treats a missing #base as a warning
    // rather than a failure - it just comes back with no fonts, no colours and
    // no borders in it.
    {
        char szPlatformDir[512];
        V_snprintf(szPlatformDir, sizeof(szPlatformDir), "%s/platform", szGameDir);

        if (pFS->IsDirectory(szPlatformDir)) {
            pFS->AddSearchPath(szPlatformDir, "GAME", PATH_ADD_TO_TAIL);
            Msg("HL2U: platform search path -> %s\n", szPlatformDir);

            char szPlatformVPK[512];
            V_snprintf(szPlatformVPK, sizeof(szPlatformVPK),
                       "%s/platform_misc_dir.vpk", szPlatformDir);
            if (pFS->FileExists(szPlatformVPK)) {
                pFS->AddSearchPath(szPlatformVPK, "GAME", PATH_ADD_TO_TAIL);
                Msg("HL2U: mounted platform_misc_dir.vpk\n");
            }
        } else {
            Warning("HL2U: no platform/ directory at %s - the UI scheme will "
                    "load empty (see the #base note above)\n", szPlatformDir);
        }
    }

    // Round-trip a file to confirm real reads and writes work.
    const char* pszProbe = "hl2u_fs_probe.txt";
    FileHandle_t hWrite = pFS->Open(pszProbe, "wb", "GAME");
    if (hWrite == FILESYSTEM_INVALID_HANDLE) {
        Warning("HL2U: filesystem write open FAILED (is %s present?)\n",
                szGameDir);
        return pFS;
    }

    const char szPayload[] = "hl2u filesystem online";
    pFS->Write(szPayload, sizeof(szPayload) - 1, hWrite);
    pFS->Close(hWrite);

    char szRead[64] = {};
    FileHandle_t hRead = pFS->Open(pszProbe, "rb", "GAME");
    if (hRead == FILESYSTEM_INVALID_HANDLE) {
        Warning("HL2U: filesystem read-back FAILED\n");
        return pFS;
    }

    const int nSize = pFS->Size(hRead);
    pFS->Read(szRead, MIN(nSize, (int)sizeof(szRead) - 1), hRead);
    pFS->Close(hRead);
    Msg("HL2U: filesystem round-trip ok, %d bytes: \"%s\"\n", nSize, szRead);
    return pFS;
}

//-----------------------------------------------------------------------------
// A panel that draws, so there is something for VGUI to paint.
//
// Until this existed the port built a root panel and stopped. VGUI traversed
// it every frame and painted nothing, because nothing had been constructed -
// which looks identical to a broken renderer and wasted a round of debugging
// saying so.
//
// It is a diagnostic, not a menu. What it proves, in order of how hard each
// was to get right:
//
//   - Solid fills reach the GPU through the material system, which means
//     UnlitGeneric resolved, TexturedWiiU ran, and the procedural white
//     texture was bound (a fill is a white texture modulated by a colour).
//   - The scheme's fonts rasterise through freetype and land in a texture
//     that the same path samples. Text is the first thing here that depends
//     on a texture the port did not generate itself.
//   - Many small draws in one frame stay correct, which is what the
//     slice-rotating dynamic mesh allocator is for.
//-----------------------------------------------------------------------------
class CHL2UTestPanel : public vgui::Panel
{
public:
    CHL2UTestPanel(vgui::Panel* pParent, vgui::HScheme scheme)
        : vgui::Panel(pParent, "HL2UTestPanel"), m_hFont(vgui::INVALID_FONT)
    {
        SetBounds(40, 40, 620, 260);
        SetPaintBackgroundEnabled(false);
        SetVisible(true);

        // Fonts come from the scheme, so this only works once
        // SourceScheme.res has loaded. "Default" is the one face every Source
        // scheme defines.
        if (scheme != 0) {
            vgui::IScheme* pScheme = g_pVGuiSchemeManager->GetIScheme(scheme);
            if (pScheme) {
                m_hFont = pScheme->GetFont("Default");

                if (m_hFont == vgui::INVALID_FONT) {
                    // Report what the scheme *does* have rather than only that
                    // the lookup missed. Two unrelated failures look identical
                    // from here: no fonts parsed at all, versus fonts parsed
                    // under names this does not ask for.
                    const int nCount = pScheme->GetFontCount();
                    Warning("HL2U: no 'Default' font; scheme has %d font(s)\n",
                            nCount);

                    for (int i = 0; i < nCount && i < 12; ++i) {
                        const vgui::HFont hFont = pScheme->GetFontAtIndex(i);
                        Msg("HL2U:   font[%d] = '%s' (handle %d)\n",
                            i, pScheme->GetFontName(hFont), (int)hFont);
                    }

                    // Last resort: take whatever the scheme did define, so
                    // that text is testable even when the alias is not the one
                    // expected.
                    if (nCount > 0) {
                        m_hFont = pScheme->GetFontAtIndex(0);
                        Msg("HL2U: falling back to font index 0\n");
                    }
                }
            }
        }

        Msg("HL2U: test panel created, font handle %d\n", (int)m_hFont);
    }

    virtual void Paint() override
    {
        // Three overlapping fills. Overlap is deliberate: each is its own
        // draw, so if the dynamic mesh allocator were handing out memory the
        // GPU still had in flight, these would flicker against each other
        // rather than stack cleanly.
        vgui::surface()->DrawSetColor(200, 60, 40, 255);
        vgui::surface()->DrawFilledRect(0, 0, 300, 120);

        vgui::surface()->DrawSetColor(40, 120, 200, 255);
        vgui::surface()->DrawFilledRect(60, 40, 360, 160);

        // Partly transparent, to exercise the blend state the shader sets.
        vgui::surface()->DrawSetColor(240, 220, 80, 140);
        vgui::surface()->DrawFilledRect(140, 80, 440, 200);

        if (m_hFont == vgui::INVALID_FONT) {
            return;
        }

        vgui::surface()->DrawSetTextFont(m_hFont);
        vgui::surface()->DrawSetTextColor(255, 255, 255, 255);
        vgui::surface()->DrawSetTextPos(10, 210);

        const wchar_t szText[] = L"HL2U: vgui text on Wii U";
        vgui::surface()->DrawPrintText(szText,
                                 (int)(sizeof(szText) / sizeof(szText[0])) - 1);
    }

private:
    vgui::HFont m_hFont;
};

// Stand up the material system on the GX2 shader API.
//
// shaderapiwiiu implements IShaderAPI/IShaderDevice with GX2 rendering for
// Wii U. This brings up the material system with real rendering capabilities.
//
// The "shaderapiwiiu" name is not a file to load: Sys_LoadModule is
// static on this platform and hands back this image's own factory, which
// already has shaderapiwiiu's interfaces registered.
//
// Init() alone is not enough to get a usable device. It connects the
// interfaces and runs ShaderSystem/TextureManager init, but never calls
// IShaderAPI::SetMode — which is where the GX2 backend allocates its
// framebuffer, texture and shader managers. Without the full
// Init -> ModInit -> UpdateConfig -> SetMode sequence below, every GX2
// resource stays null and the backend silently no-ops every draw.
IMaterialSystem* BringUpMaterialSystem(IFileSystem* pFileSystem) {
    CreateInterfaceFn factory = Sys_GetFactoryThis();
    IMaterialSystem* pMaterials = static_cast<IMaterialSystem*>(
        factory(MATERIAL_SYSTEM_INTERFACE_VERSION, nullptr));
    if (!pMaterials) {
        Warning("HL2U: CreateInterface(%s) returned null\n",
                MATERIAL_SYSTEM_INTERFACE_VERSION);
        return nullptr;
    }

    if (!pMaterials->Init("shaderapiwiiu", nullptr, factory)) {
        Warning("HL2U: IMaterialSystem::Init FAILED\n");
        return nullptr;
    }
    Msg("HL2U: materialsystem connected on shaderapiwiiu (GX2 backend)\n");

    // Keep the material system synchronous for bring-up. Once the GX2 device
    // reports itself ready (CanDownloadTextures), queued rendering becomes
    // eligible and the material system would start driving the backend from a
    // second thread — which none of the GX2 layer is ready for yet.
    pMaterials->AllowThreading(false, -1);

    // NOT calling ModInit()/UpdateConfig() here, deliberately.
    //
    // Both funnel into ReadConfigFromConVars() -> ReloadMaterials(), which
    // uncaches and rebuilds every material and texture. That is a response to
    // a config change *at runtime*; at first boot there is nothing to reload -
    // no material has ever been loaded. Running it walks the texture manager's
    // bookkeeping in a state upstream never sees (zero content mounted, so
    // every standard texture is unreferenced the moment it is created), and it
    // crashed six different ways in a row, each fix moving the fault a few
    // instructions further along the same call chain.
    //
    // SetMode() below is what actually brings the device up, and it does not
    // need any of that. The MaterialSystem_Config_t constructor already
    // supplies sane defaults, so build one directly rather than asking for the
    // generated config. The m_bGeneratedConfig asserts this skips are all
    // compiled out in release.
    MaterialSystem_Config_t config;

    // The TV surface is the single source of truth for size.
    //
    // CGX2Framebuffer does not allocate a backbuffer, it borrows WHBGfx's,
    // whose size is whatever scan mode the console is in - 1080p under Cemu's
    // default. Hardcoding 720p here did not make anything render at 720p; it
    // just made the material system's idea of the screen disagree with the
    // surface it was drawing into, while vgui laid out against the surface via
    // GetScreenSize(). Two different answers to "how big is the screen" is a
    // bug waiting for the first piece of UI that has to be positioned.
    //
    // Rendering at 720p for performance is a separate question and a real one
    // (docs/RENDERER.md section 3.5), but it needs control over the TV scan
    // mode - WHBGfxInit() takes no parameters and picks the system's. Until
    // then, agreeing with the hardware beats disagreeing with it.
    int nModeWidth = 1280, nModeHeight = 720;
    if (wiiu::getTVSize(nModeWidth, nModeHeight)) {
        Msg("HL2U: TV surface is %dx%d\n", nModeWidth, nModeHeight);
    } else {
        Warning("HL2U: TV size unavailable, assuming %dx%d\n",
                nModeWidth, nModeHeight);
    }

    config.m_VideoMode.m_Width = nModeWidth;
    config.m_VideoMode.m_Height = nModeHeight;
    config.m_VideoMode.m_Format = IMAGE_FORMAT_RGBA8888;
    config.m_VideoMode.m_RefreshRate = 60;
    config.SetFlag(MATSYS_VIDCFG_FLAGS_WINDOWED, false);

    // hwnd is meaningless on CafeOS; the GX2 backend ignores it and takes its
    // surfaces from WHBGfx.
    if (!pMaterials->SetMode(nullptr, config)) {
        Warning("HL2U: IMaterialSystem::SetMode FAILED - no GX2 device\n");
        return nullptr;
    }
    Msg("HL2U: GX2 device up at %dx%d\n",
        config.m_VideoMode.m_Width, config.m_VideoMode.m_Height);

    // Build the colour-space tables.
    //
    // ColorSpace::LinearToLightmap converts every lightmap texel through
    // g_LinearToVertex, and that table is filled by ColorSpace::SetGamma and
    // nothing else. SetGamma is reached only from OverrideConfig, and only
    // when it decides textures or lightmaps need redownloading - so the table
    // stayed all zeros here and every lightmap texel converted to black.
    // Uniformly black, with no error anywhere, which in a lit level reads as a
    // lighting bug rather than a missing initialisation.
    //
    // Called directly rather than through OverrideConfig: the config path
    // reaches this as a side effect of decisions about reloading, and a forced
    // config update to get one table built is a large lever for a small job.
    // Declared here rather than including materialsystem's private header,
    // which is not on this target's include path.
    {
        ColorSpace::SetGamma(2.2f, 2.2f, OVERBRIGHT, false, false);
        Msg("HL2U: colour space tables built (g_LinearToVertex[1024] = %f)\n",
            g_LinearToVertex[1024]);
    }

    // Force the standard textures into existence.
    //
    // white, black, grey, flat-normal and the fullbright lightmap are created
    // by CMaterialSystem::AllocateStandardTextures, which is private and is
    // only reached from the device-restore and config-update paths - the same
    // ModInit()/UpdateConfig() machinery this port deliberately skips, because
    // both funnel into a full material reload that is unsafe with no content
    // mounted.
    //
    // EndLightmapAllocation() calls it, and that is public. This is what the
    // engine does at level load, so it is the intended route rather than a way
    // round the encapsulation.
    //
    // Without it m_WhiteTextureHandle stays INVALID_SHADERAPI_TEXTURE_HANDLE,
    // so BindStandardTexture(TEXTURE_WHITE) binds nothing at all - and a
    // sampler with nothing bound does not read white, it reads whatever
    // texture the previous draw left in that unit. Every VGUI fill then comes
    // out modulated by a stray texel of some unrelated image.
    pMaterials->BeginLightmapAllocation();
    pMaterials->EndLightmapAllocation();
    Msg("HL2U: standard textures allocated\n");

    // Ask for a material that will not resolve, to confirm the material
    // dictionary and VMT lookup path run and fall back cleanly rather
    // than crashing when content is absent.
    IMaterial* pMaterial = pMaterials->FindMaterial(
        "debug/debugempty", TEXTURE_GROUP_OTHER, false);
    Msg("HL2U: FindMaterial -> %s (error material: %s)\n",
        pMaterial ? pMaterial->GetName() : "null",
        pMaterial && pMaterial->IsErrorMaterial() ? "yes" : "no");

    return pMaterials;
}

// Stand up VGUI on top of the material system.
//
// This is the stack the main menu is built from: vgui2 owns panels and
// schemes, vguimatsurface implements ISurface against the material system,
// and vgui_controls supplies the widgets. Everything resolves through the
// same static factory as the rest of the port.
//
// Ordering matters and is not obvious:
//   - ConnectTier3Libraries() populates g_pVGuiPanel / g_pVGuiSurface / etc.
//     CMatSystemSurface::Connect() hard-fails without g_pVGuiPanel, so tier3
//     has to be connected before the surface is.
//   - The surface needs an embedded (root) panel before it can lay anything
//     out; vgui's own IVGui::Start() does not create one.
//
// Returns the root panel, or 0 if the stack did not come up.
vgui::VPANEL BringUpVGui() {
    CreateInterfaceFn factory = Sys_GetFactoryThis();

    // One factory serves every subsystem in this image.
    CreateInterfaceFn factories[1] = { factory };
    ConnectTier3Libraries(factories, 1);

    if (!g_pVGui || !g_pVGuiPanel || !g_pVGuiSurface || !g_pVGuiSchemeManager) {
        Warning("HL2U: VGUI interfaces missing (ivgui=%p panel=%p surface=%p scheme=%p)\n",
                (void*)g_pVGui, (void*)g_pVGuiPanel,
                (void*)g_pVGuiSurface, (void*)g_pVGuiSchemeManager);
        return 0;
    }

    // CVGui::Connect() is what calls VGui_InternalLoadInterfaces(), which
    // populates vgui2's *internal* g_pSurface and g_pIPanel. Those are
    // separate from tier3's g_pVGuiSurface/g_pVGuiPanel, and nothing else
    // sets them. Skip this and the first panel constructed dereferences a
    // null g_pSurface in CVGui::PanelCreated().
    //
    // Only IVGui and ISurface are app systems here; the scheme manager,
    // system and input implementations are plain interfaces with no
    // Connect/Init of their own.
    if (!g_pVGui->Connect(factory)) {
        Warning("HL2U: IVGui::Connect FAILED\n");
        return 0;
    }
    if (!g_pVGuiSurface->Connect(factory)) {
        Warning("HL2U: ISurface::Connect FAILED\n");
        return 0;
    }

    if (g_pVGui->Init() != INIT_OK) {
        Warning("HL2U: IVGui::Init FAILED\n");
        return 0;
    }
    if (g_pVGuiSurface->Init() != INIT_OK) {
        Warning("HL2U: ISurface::Init FAILED\n");
        return 0;
    }

    // Validates that every interface vgui_controls needs resolved, and sets
    // the C locale bits iswprint() depends on.
    if (!vgui::VGui_InitInterfacesList("HL2U", &factory, 1)) {
        Warning("HL2U: VGui_InitInterfacesList FAILED\n");
        return 0;
    }
    Msg("HL2U: vgui interfaces connected\n");

    // Root panel. Everything the menu draws hangs off this. VPANELs are
    // created by constructing a vgui::Panel (vgui_controls), not through
    // IPanel - IPanel is the accessor interface onto an existing one.
    int nWidth = 0, nHeight = 0;
    g_pVGuiSurface->GetScreenSize(nWidth, nHeight);

    vgui::Panel* pRoot = new vgui::Panel(NULL, "HL2URoot");
    pRoot->SetBounds(0, 0, nWidth, nHeight);
    pRoot->SetPaintBackgroundEnabled(false);
    pRoot->SetVisible(true);
    g_pVGuiSurface->SetEmbeddedPanel(pRoot->GetVPanel());

    Msg("HL2U: vgui up, root panel %dx%d\n", nWidth, nHeight);

    // Scheme drives fonts and colours. SourceScheme.res lives in the game
    // content, so this is expected to fail until content is mounted - report
    // it rather than treating it as fatal.
    vgui::HScheme scheme = g_pVGuiSchemeManager->LoadSchemeFromFile(
        "resource/SourceScheme.res", "SourceScheme");
    Msg("HL2U: LoadSchemeFromFile(resource/SourceScheme.res) -> %s\n",
        scheme ? "ok" : "FAILED (content not mounted?)");

    // Give VGUI something to paint. Parented to the root, so
    // PaintTraverseEx reaches it without any extra plumbing.
    new CHL2UTestPanel(pRoot, scheme);

    g_pVGui->Start();
    return pRoot->GetVPanel();
}

}

int main(int argc, char** argv) {
    if (!wiiu::init()) {
        return 1;
    }

#ifdef HL2U_HAS_NILUSR_VENDOR
    WHBLogPrintf("HL2U: Nilusr vendor tree detected by CMake.");
#else
    WHBLogPrintf("HL2U: Nilusr vendor tree not wired.");
#endif

    SpewOutputFunc(HL2USpewOutput);
    CommandLine()->CreateCmdLine(argc, argv);

    // Exercise tier0 for real: spew through the Source logging path and
    // round-trip an allocation through Valve's allocator (g_pMemAlloc),
    // rather than only proving tier0 links.
    const CPUInformation* pCPU = GetCPUInformation();
    Msg("HL2U: tier0 spew online, cpu=%s cores=%d\n",
        pCPU->m_szProcessorID, pCPU->m_nPhysicalProcessors);
    Msg("HL2U: command line: %s\n", CommandLine()->GetCmdLine());

    void* pTest = g_pMemAlloc->Alloc(4096);
    Msg("HL2U: tier0 allocator returned %p (size %d)\n", pTest,
        pTest ? g_pMemAlloc->GetSize(pTest) : 0);
    g_pMemAlloc->Free(pTest);

    // Exercise tier1: parse a KeyValues document (the format every Source
    // config, VMT, and VGUI resource file uses) and round-trip a UtlVector.
    {
        KeyValues* pKV = new KeyValues("HL2U");
        const char* pszDoc =
            "HL2U { platform \"wiiu\" resolution { width 1280 height 720 } }";
        if (pKV->LoadFromBuffer("hl2u_smoketest", pszDoc)) {
            Msg("HL2U: tier1 KeyValues parsed, platform=%s %dx%d\n",
                pKV->GetString("platform", "?"),
                pKV->GetInt("resolution/width", 0),
                pKV->GetInt("resolution/height", 0));
        } else {
            Warning("HL2U: tier1 KeyValues parse FAILED\n");
        }
        pKV->deleteThis();

        CUtlVector<int> vec;
        for (int i = 0; i < 8; ++i)
            vec.AddToTail(i * i);
        Msg("HL2U: tier1 CUtlVector count=%d last=%d\n", vec.Count(), vec.Tail());
    }

    // Before the filesystem: CBaseFileSystem::Init() calls ConVar_Register(),
    // which is the first thing in the port to register ConVars in bulk.
    BringUpCvarSystem(Sys_GetFactoryThis());

    IFileSystem* pFileSystem = BringUpFileSystem();
    IMaterialSystem* pMaterialSystem = nullptr;
    vgui::VPANEL vguiRoot = 0;
    if (pFileSystem) {
        // Null unless the device actually came up, so the render loop below
        // falls back to the platform clear rather than driving a dead device.
        pMaterialSystem = BringUpMaterialSystem(pFileSystem);
        if (pMaterialSystem) {
            vguiRoot = BringUpVGui();
        }
    }

    // Load the bring-up shader and its geometry. GX2 has been up since
    // wiiu::init(), so this does not depend on the material system - a
    // failure here still leaves the clear-colour loop running below.
    const bool bDebugTriangle = gx2::DebugDrawInit();

    // A material built in code, with no content mounted and no VMT on disk.
    // This is what exercises the material-driven draw path: Bind -> snapshot
    // -> pass -> submit (docs/RENDERER.md section 1). The shader name has to
    // be one the port actually registers; if it is not found the material
    // system silently substitutes the error material, so the log line below
    // reports what was resolved.
    IMaterial* pDebugMaterial = nullptr;
    if (pMaterialSystem) {
        KeyValues* pVMT = new KeyValues("VertexColorWiiU");
        pDebugMaterial = pMaterialSystem->CreateMaterial("__hl2u_debugquad", pVMT);
        if (pDebugMaterial) {
            Msg("HL2U: debug material shader = %s\n", pDebugMaterial->GetShaderName());
        } else {
            Warning("HL2U: CreateMaterial for the debug quad FAILED\n");
        }
    }

    // The cube's material.
    //
    // First choice is a real HL2 material off the mounted VPKs. That is a much
    // bigger test than it looks: resolving one means the VMT parsed, the
    // shader name in it mapped to something this port registers, and the VTF
    // it names was found, byte-swapped, decoded and uploaded. None of that
    // path has carried real content before.
    //
    // Several candidates are tried because a name that is missing resolves to
    // the error material rather than failing, and the log then says which one
    // was actually used. If none resolve, a material is built in code with the
    // port's own 3D shader so the geometry is still testable - a cube that
    // does not appear should mean the transform or the depth buffer is wrong,
    // not that a texture was missing.
    IMaterial* pCubeMaterial = nullptr;
    if (pMaterialSystem) {
        static const char* const kCandidates[] = {
            "brick/brickwall003a",
            "concrete/concretewall001a",
            "metal/metalwall001a",
        };

        for (size_t i = 0; i < ARRAYSIZE(kCandidates); ++i) {
            IMaterial* pTry = pMaterialSystem->FindMaterial(kCandidates[i],
                                                            TEXTURE_GROUP_OTHER);

            // IsErrorMaterial() is not enough. A VMT naming a shader this port
            // does not register still produces a material, and one that
            // answers false here - it is only the shader that failed, and the
            // substitute is "shader_error". Using it silently means none of
            // the render state the intended shader sets is ever applied, which
            // surfaces as depth and culling appearing not to work.
            const char* pszShader = pTry ? pTry->GetShaderName() : NULL;
            const bool bUsable = pTry && !pTry->IsErrorMaterial() &&
                                 pszShader && !Q_stristr(pszShader, "error");

            if (bUsable) {
                pCubeMaterial = pTry;

                // FindMaterial hands back a material whose reference count
                // is zero, and CMatRenderContext::Bind silently substitutes
                // the error material for anything at zero
                // (cmatrendercontext.cpp:2233). CreateMaterial takes a
                // reference of its own, which is why the debug quad drew
                // correctly and this one did not: none of the render state
                // World3DWiiU sets was ever applied, so depth and culling
                // looked broken while the real fault was the bind.
                pCubeMaterial->IncrementReferenceCount();

                Msg("HL2U: cube material = '%s' (shader %s)\n",
                    kCandidates[i], pTry->GetShaderName());
                break;
            }
            Msg("HL2U: '%s' did not resolve\n", kCandidates[i]);
        }

        if (!pCubeMaterial) {
            KeyValues* pVMT = new KeyValues("World3DWiiU");
            pCubeMaterial = pMaterialSystem->CreateMaterial("__hl2u_cube", pVMT);
            Msg("HL2U: cube falling back to a material built in code (shader %s)\n",
                pCubeMaterial ? pCubeMaterial->GetShaderName() : "none");
        }
    }

    // Drive one lightmap page through the real allocation and update path.
    //
    // M4 is "the world", and the world is lit by lightmap pages. Those do not
    // arrive through any of the texture paths already proven: cmatlightmaps.cpp
    // locks a page, walks it with a CPixelWriter and unlocks, which is the only
    // upload in the material system that writes into GPU memory directly rather
    // than handing over a finished buffer. Both halves of that were generated
    // stubs - TexLock returned false, so InitLightmapBits gave up immediately
    // and every page would have stayed as allocated.
    //
    // Loading a BSP is a long way off, but nothing about this path needs one:
    // allocate a page, fill it, and the lock/update/unlock sequence is exactly
    // what a level load performs. Doing it now means the lightmap plumbing is
    // known-good before there is a map to blame.
    if (pMaterialSystem && pCubeMaterial) {
        const int kLightmapSize = 32;
        int nOffset[2] = { 0, 0 };

        pMaterialSystem->BeginLightmapAllocation();
        const int nSortID = pMaterialSystem->AllocateLightmap(
            kLightmapSize, kLightmapSize, nOffset, pCubeMaterial);
        pMaterialSystem->EndLightmapAllocation();

        // AllocateLightmap hands back a sort id, not a page id; the mapping
        // between them is what GetSortInfo is for.
        int nPageID = -1;
        const int nSortIDs = pMaterialSystem->GetNumSortIDs();
        if (nSortID >= 0 && nSortIDs > 0) {
            MaterialSystem_SortInfo_t* pSortInfo =
                new MaterialSystem_SortInfo_t[nSortIDs];
            pMaterialSystem->GetSortInfo(pSortInfo);
            if (nSortID < nSortIDs) {
                nPageID = pSortInfo[nSortID].lightmapPageID;
            }
            delete[] pSortInfo;
        }

        Msg("HL2U: lightmap sort id %d -> page %d (of %d sort ids), offset %d,%d\n",
            nSortID, nPageID, nSortIDs, nOffset[0], nOffset[1]);

        if (nPageID >= 0) {
            // Four floats per texel - Vector4D, RGB plus alpha - tightly
            // packed, which is what LightmapBitsToPixelWriter_LDR walks.
            // A gradient rather than a flat value: a page that uploaded but
            // landed at the wrong stride still looks uniform if every texel
            // is the same, and says nothing.
            const int nFloats = kLightmapSize * kLightmapSize * 4;
            float* pImage = new float[nFloats];
            for (int y = 0; y < kLightmapSize; ++y) {
                for (int x = 0; x < kLightmapSize; ++x) {
                    float* p = pImage + (y * kLightmapSize + x) * 4;
                    p[0] = (float)x / (float)(kLightmapSize - 1);
                    p[1] = (float)y / (float)(kLightmapSize - 1);
                    p[2] = 0.5f;
                    p[3] = 1.0f;
                }
            }

            int nSize[2] = { kLightmapSize, kLightmapSize };
            pMaterialSystem->UpdateLightmap(nPageID, nSize, nOffset,
                                            pImage, NULL, NULL, NULL);
            delete[] pImage;
            Msg("HL2U: lightmap page %d updated (%dx%d)\n",
                nPageID, kLightmapSize, kLightmapSize);
        } else {
            Warning("HL2U: no lightmap page for sort id %d\n", nSortID);
        }
    }

    // Pull the bits of every referenced material's textures onto the GPU.
    //
    // FindMaterial and CreateMaterial build the material and its ITexture
    // objects, but a file-backed texture never uploads itself. CTexture
    // downloads from Precache(), and Precache() early-outs on a material
    // that is already precached - which every material here is by the time
    // it has drawn once. So CacheUsedMaterials() is the wrong lever: it
    // precaches, and precaching is exactly what has already happened.
    //
    // ReloadTextures() goes at the texture list directly
    // (RestoreNonRenderTargetTextures -> Download on every entry), which is
    // what mat_reloadtextures does in a running game. Without it every
    // $basetexture binds as handle 0 and the backend substitutes white,
    // which looks exactly like a broken sampler.
    if (pMaterialSystem) {
        Msg("HL2U: reloading textures...\n");
        pMaterialSystem->ReloadTextures();
        Msg("HL2U: reloading textures ok\n");
    }

    // Engine initialization and Nilusr integration will go here. For now,
    // spin a Vector through real compiled Nilusr mathlib (AngleMatrix +
    // VectorRotate, from mathlib_base.cpp) each frame and use it as the
    // screen clear color, as a smoke test that mathlib runs correctly on
    // device, not just that it links.
    uint32_t frame = 0;
    while (wiiu::isRunning()) {
        const float t = static_cast<float>(frame) * 0.5f;

        const QAngle spin(0.0f, fmodf(t, 360.0f), 0.0f);
        const Vector axis(1.0f, 0.0f, 0.0f);
        Vector rotated;
        VectorRotate(axis, spin, rotated);

        const Vector color = (rotated + Vector(1.0f, 1.0f, 1.0f)) * 0.5f;

        wiiu::beginFrame();

        // Drive the frame through the material system when the device came
        // up, and fall back to the platform layer only when it did not.
        // Doing both would mean the raw clearScreens() overwrote whatever the
        // material system just rendered.
        bool bRenderedViaMaterialSystem = false;
        if (pMaterialSystem)
        {
            // BeginFrame/EndFrame are what reach IShaderAPI::BeginFrame on the
            // GX2 backend; without them the backend never sees frame
            // boundaries at all.
            // Frame-stage breadcrumbs, logged once. Two things became live at
            // the same time: the material quad, and vgui's own draws, which
            // until now were discarded because CGX2Mesh::Draw did nothing.
            // Knowing which one a fault lands in is the whole question. See
            // docs/TESTING.md section 6.
            static bool bLoggedStages = false;

            pMaterialSystem->BeginFrame(0.0f);

            IMatRenderContext* pRC = pMaterialSystem->GetRenderContext();
            if (pRC)
            {
                // Clear color has to be set *before* the clear that consumes
                // it; the other order leaves the first frame black and every
                // later frame one frame stale.
                pRC->ClearColor4ub(
                    (unsigned char)(color.x * 255.0f),
                    (unsigned char)(color.y * 255.0f),
                    (unsigned char)(color.z * 255.0f),
                    255
                );
                pRC->ClearBuffers(true, true, false);
                bRenderedViaMaterialSystem = true;

                // First real geometry in the port. Drawn after the clear and
                // before vgui, straight into the TV pass the material system
                // opened in BeginFrame.
                // Spun through the same angle that drives the clear colour,
                // so one glance says whether the uniform upload is live: a
                // still triangle over a changing background means the
                // constants are not reaching the GPU.
                if (bDebugTriangle) {
                    const float flSpin = DEG2RAD(fmodf(t, 360.0f));
                    gx2::DebugDrawTriangle(flSpin);
                    gx2::DebugDrawTexturedQuad(flSpin);
                }

                // 3D first: it writes depth, and the flat overlays after it
                // do not test against it.
                if (pCubeMaterial) {
                    DrawTestCube(pRC, pCubeMaterial, t);
                }

                if (pDebugMaterial) {
                    if (!bLoggedStages) Msg("HL2U: [frame] material quad...\n");
                    DrawMaterialQuad(pRC, pDebugMaterial);
                    if (!bLoggedStages) Msg("HL2U: [frame] material quad ok\n");
                }

                // Pump vgui: RunFrame dispatches ticks/messages, then the
                // surface paints the panel tree. PaintTraverse walks from the
                // embedded panel down, so this draws the whole UI.
                if (vguiRoot) {
                    // CMatSystemSurface::RunFrame() early-returns unless the
                    // input system's poll count has advanced, so pump it or
                    // vgui never ticks.
                    if (g_pInputSystem) {
                        g_pInputSystem->PollInputState();
                    }
                    g_pVGui->RunFrame();
                    if (!bLoggedStages) Msg("HL2U: [frame] vgui paint...\n");
                    g_pVGuiSurface->PaintTraverseEx(vguiRoot, true);
                    if (!bLoggedStages) Msg("HL2U: [frame] vgui paint ok\n");
                }
            }

            if (!bLoggedStages) {
                Msg("HL2U: [frame] first frame complete\n");
                bLoggedStages = true;
            }

            pMaterialSystem->EndFrame();
        }

        if (!bRenderedViaMaterialSystem)
        {
            wiiu::clearScreens(color.x, color.y, color.z, 1.0f);
        }

        wiiu::endFrame();

        ++frame;
    }

    gx2::DebugDrawShutdown();

    if (pFileSystem) {
        pFileSystem->Shutdown();
    }

    wiiu::shutdown();
    return 0;
}
