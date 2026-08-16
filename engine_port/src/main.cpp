#include "platform_wiiu.h"
#include <whb/log.h>

#include <mathlib/mathlib.h>
#include <mathlib/vector.h>
#include <tier0/dbg.h>
#include <tier0/icommandline.h>
#include <tier0/memalloc.h>
#include <tier1/KeyValues.h>
#include <tier1/utlbuffer.h>
#include <tier1/utlvector.h>

#include <cmath>
#include <cstdint>

namespace {

// Route Source's spew (Msg/Warning/Error) into the Wii U log so engine
// output shows up in Cemu's log window and over UDP on hardware.
SpewRetval_t HL2USpewOutput(SpewType_t type, const tchar* pMsg) {
    WHBLogPrintf("%s", pMsg);
    return type == SPEW_ASSERT ? SPEW_DEBUGGER : SPEW_CONTINUE;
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
        wiiu::clearScreens(color.x, color.y, color.z, 1.0f);
        wiiu::endFrame();

        ++frame;
    }

    wiiu::shutdown();
    return 0;
}
