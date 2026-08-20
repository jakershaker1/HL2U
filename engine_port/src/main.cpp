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
#include <materialsystem/imaterial.h>
#include <materialsystem/imaterialsystem.h>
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

#include <whb/sdcard.h>

#include <cmath>
#include <cstdint>

namespace {

// Route Source's spew (Msg/Warning/Error) into the Wii U log so engine
// output shows up in Cemu's log window and over UDP on hardware.
SpewRetval_t HL2USpewOutput(SpewType_t type, const tchar* pMsg) {
    WHBLogPrintf("%s", pMsg);
    return type == SPEW_ASSERT ? SPEW_DEBUGGER : SPEW_CONTINUE;
}

// Mount the SD card and stand up Source's filesystem on top of it.
// Resolving it through CreateInterface also exercises the static
// InterfaceReg registry that stands in for dlopen on this platform.
// Returns null if the filesystem could not be brought up.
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
    config.m_VideoMode.m_Width = 1280;
    config.m_VideoMode.m_Height = 720;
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
                    g_pVGuiSurface->PaintTraverseEx(vguiRoot, true);
                }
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

    if (pFileSystem) {
        pFileSystem->Shutdown();
    }

    wiiu::shutdown();
    return 0;
}
