#include "platform_wiiu.h"
#include <whb/log.h>

#include <mathlib/mathlib.h>
#include <mathlib/vector.h>
#include <tier0/dbg.h>
#include <tier0/icommandline.h>
#include <tier0/memalloc.h>
#include <tier0/threadtools.h>
#include <tier1/KeyValues.h>
#include <tier1/interface.h>
#include <tier1/utlbuffer.h>
#include <tier1/utlvector.h>
#include <filesystem.h>
#include <icvar.h>
#include <materialsystem/imaterial.h>
#include <materialsystem/imaterialsystem.h>
#include <materialsystem/imesh.h>
#include <materialsystem/itexture.h>          // ITexture, ITextureRegenerator
#include <vtf/vtf.h>                          // IVTFTexture, for the regenerator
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

// From platform/wiiu/inputsystem_wiiu.cpp. Declared rather than included: the
// input system has no header, and one function does not justify inventing one.
extern void HL2U_ReportInputPolls();

// From src/engine/engine_launcher.cpp: Valve's engine start-up, the
// default unless hl2u_map.txt says "legacy". One function; same reasoning as above.
extern int HL2U_RunEngine(bool bParkAfterHostInit, const char* pszMap);

// The scripted pad for that path: "padscript <file>" in hl2u_map.txt
// (platform/wiiu/inputsystem_wiiu.cpp, docs/TESTING.md section 4.1).
extern bool HL2U_LoadPadScript(const char* pszName);

// Timed console commands for that path: "cmdscript <file>" in hl2u_map.txt
// (same file, same section of the docs).
extern bool HL2U_LoadCmdScript(const char* pszName);

#include "audio/snd_wiiu.h"
#include "audio/snd_wiiu.h"
#include "VGuiMatSurface/IMatSystemSurface.h"
#include <inputsystem/iinputsystem.h>

// The GX2 backend's bring-up draw path (milestone M1). Called directly rather
// than through the material system: it is proving the GPU pipeline itself, so
// routing it through the layer that is not written yet would defeat the point.
#include "gx2_debugdraw.h"

// The world module. See docs/WORLD.md.
//   bsp_probe - describes a map without loading it (Phase 0)
//   bsp_load  - reads it into Valve's worldbrushdata_t (Phase 1)
#include "world/bsp_probe.h"
#include "world/bsp_load.h"
#include "world/bsp_render.h"
#include "world/mdl_anim.h"
#include "world/mdl_load.h"
#include "world/ent_load.h"
#include "world/sky_draw.h"

// Valve's gameui - the real Half-Life 2 main menu - and the slice of
// "engine" it has to be hosted by. See engine_port/src/engine/engine_host.h.
#include "engine/engine_host.h"
#include "engine/appsystem_group.h"
#include "physics/phys_smoke.h"
#include "appframework/IAppSystemGroup.h"

#include <whb/sdcard.h>

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>

// Owned by materialsystem (colorspace.cpp), whose header is not on this
// target's include path. Read once, to log that ColorSpace::SetGamma has run:
// CMaterialSystem::OverrideConfig's no-device branch builds it during ModInit.
extern float g_LinearToVertex[4096];

namespace {

// Route Source's spew (Msg/Warning/Error) into the Wii U log so engine
// output shows up in Cemu's log window and over UDP on hardware.
//
// The '%' escaping is not paranoia. tier0 has already run vsnprintf by the
// time a message reaches here, so pMsg holds literal text - but WHBLogPrintf
// formats it into its own buffer and then hands that buffer to OSReport as a
// *format string*, so a surviving '%' is reinterpreted there. The symptom is
// the message being truncated at the '%' and the next one concatenated onto
// it, with the newline lost too.
//
// Escaping here rather than at every call site, because the messages that hit
// this are mostly Valve's, not the port's - and a percentage in a diagnostic
// is exactly the kind of thing nobody thinks to check.
SpewRetval_t HL2USpewOutput(SpewType_t type, const tchar* pMsg) {
    if (pMsg && strchr(pMsg, '%')) {
        char szEscaped[2048];
        size_t o = 0;
        for (const char* p = pMsg; *p && o + 2 < sizeof(szEscaped); ++p) {
            szEscaped[o++] = *p;
            if (*p == '%') {
                szEscaped[o++] = '%';
            }
        }
        szEscaped[o] = '\0';
        WHBLogPrintf("%s", szEscaped);
    } else {
        WHBLogPrintf("%s", pMsg);
    }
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
// Draw the M1/M2.5 bring-up geometry - the spinning triangle and the
// checkerboard quad - which submit directly to GX2 rather than through the
// material system. Off by default now that the material path is well covered;
// turn it on to separate a GPU fault from a material system fault.
const bool kDrawBringUpGeometry = false;

// Where the test lightmap ended up inside its page, as texture coordinates.
//
// A lightmap page is shared by many surfaces and the packer decides where each
// one lands, so a surface addresses its own rectangle purely through texcoord
// 1. Nothing derives these from the base UVs - that is the whole reason the
// second coordinate set exists.
int   g_nLightmapPage = -1;
float g_flLightmapU0 = 0.0f, g_flLightmapV0 = 0.0f;
float g_flLightmapU1 = 1.0f, g_flLightmapV1 = 1.0f;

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

    // Which lightmap page the next draws sample. The engine sets this per
    // batch as it walks surfaces sorted by page; here there is one page.
    if (g_nLightmapPage >= 0) {
        pRC->BindLightmapPage(g_nLightmapPage);
    }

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

            // Texcoord 1 walks the rectangle this surface was given inside the
            // shared page, not the whole page. Every face gets the same
            // rectangle here, so all six should show the same gradient - which
            // is what makes a wrong page offset obvious rather than plausible.
            builder.TexCoord2f(
                1,
                g_flLightmapU0 + kUV[v][0] * (g_flLightmapU1 - g_flLightmapU0),
                g_flLightmapV0 + kUV[v][1] * (g_flLightmapV1 - g_flLightmapV0));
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

//-----------------------------------------------------------------------------
// A quad that blends between two materials across its width.
//
// WorldVertexTransition stores the blend weight per vertex, in the alpha
// channel, so this ramps alpha 0 to 1 left to right: the left edge should be
// entirely $basetexture, the right entirely $basetexture2, with a smooth mix
// between. A shader that ignored the second texture would show the first
// everywhere and look perfectly reasonable, which is why the ramp runs across
// the whole quad rather than switching at the midpoint.
//
// Lit by the same lightmap rectangle as the cube, so a blend that worked but
// lost the lightmap would be visible as a brightness difference between them.
//-----------------------------------------------------------------------------
void DrawTransitionQuad(IMatRenderContext* pRC, IMaterial* pMaterial, float flAngleDeg) {
    if (!pMaterial) {
        return;
    }

    int nWidth = 0, nHeight = 0;
    pRC->GetRenderTargetDimensions(nWidth, nHeight);
    if (nWidth <= 0 || nHeight <= 0) {
        return;
    }

    VMatrix proj, view, model, spin;
    MatrixBuildPerspectiveX(proj, 65.0f,
                            (float)nWidth / (float)nHeight, 1.0f, 4096.0f);
    MatrixBuildTranslation(view, 0.0f, 0.0f, -400.0f);

    // Off to one side of the cube, and deliberately not rotating. The cube
    // already proves the transform; what this quad is for is the blend ramp
    // across its surface, and a spinning test surface spends most frames too
    // oblique to read - which makes the test worse, not more thorough.
    (void)flAngleDeg;
    (void)spin;
    MatrixBuildTranslation(model, -190.0f, 0.0f, 0.0f);

    pRC->MatrixMode(MATERIAL_PROJECTION);
    pRC->LoadMatrix(proj);
    pRC->MatrixMode(MATERIAL_VIEW);
    pRC->LoadMatrix(view);
    pRC->MatrixMode(MATERIAL_MODEL);
    pRC->LoadMatrix(model);

    if (g_nLightmapPage >= 0) {
        pRC->BindLightmapPage(g_nLightmapPage);
    }
    pRC->Bind(pMaterial);

    IMesh* pMesh = pRC->GetDynamicMesh(true, nullptr, nullptr, pMaterial);
    if (!pMesh) {
        return;
    }

    const float s = 70.0f;
    // Wound to match the cube's front faces - counter clockwise seen from
    // outside, which on a quad facing the camera reads clockwise on screen.
    // The obvious ordering is the other way round and is back-facing, which
    // with culling on means the quad is simply not there. It was visible
    // while this still rotated, on the frames that showed its back.
    //
    // The blend ramp is derived from the corner position rather than the
    // vertex index, so reordering these does not move it.
    static const float kCorner[4][2] = { { -1, 1 }, { 1, 1 }, { 1, -1 }, { -1, -1 } };

    CMeshBuilder builder;
    builder.Begin(pMesh, MATERIAL_TRIANGLES, 4, 6);

    for (int v = 0; v < 4; ++v) {
        const float u = (kCorner[v][0] + 1.0f) * 0.5f;
        const float t = (kCorner[v][1] + 1.0f) * 0.5f;

        builder.Position3f(kCorner[v][0] * s, kCorner[v][1] * s, 0.0f);
        builder.TexCoord2f(0, u, t);
        builder.TexCoord2f(
            1,
            g_flLightmapU0 + u * (g_flLightmapU1 - g_flLightmapU0),
            g_flLightmapV0 + t * (g_flLightmapV1 - g_flLightmapV0));

        // White, so the blend and the lightmap are the only things shading it.
        // Alpha is the blend weight, not opacity.
        builder.Color4ub(255, 255, 255, (unsigned char)(u * 255.0f));
        builder.AdvanceVertex();
    }

    builder.FastIndex(0); builder.FastIndex(1); builder.FastIndex(2);
    builder.FastIndex(0); builder.FastIndex(2); builder.FastIndex(3);

    builder.End();
    pMesh->Draw();
}

//-----------------------------------------------------------------------------
// Generates a texture whose alpha channel has holes in it.
//
// Alpha test needs a texture carrying alpha, and no particular HL2 material is
// guaranteed to be installed - a test that silently passes because the material
// it wanted was missing is worse than no test. So the pattern is generated:
// opaque rings separated by fully transparent gaps, which under an alpha test
// become solid rings with holes between them, and under blending become a
// smooth falloff. Both readings are distinguishable at a glance, which is the
// point of choosing rings over a checkerboard.
//
// This is also the first time the port drives the procedural texture path from
// outside vgui: CreateProceduralTexture, a regenerator, and a Download that
// lands in TexImageFromVTF.
//-----------------------------------------------------------------------------
class CHL2UAlphaPattern : public ITextureRegenerator {
public:
    virtual void RegenerateTextureBits(ITexture* pTexture, IVTFTexture* pVTFTexture,
                                       Rect_t* pRect) override {
        (void)pTexture;
        (void)pRect;

        const int nWidth = pVTFTexture->Width();
        const int nHeight = pVTFTexture->Height();
        unsigned char* pBits = pVTFTexture->ImageData(0, 0, 0);
        if (!pBits || nWidth <= 0 || nHeight <= 0) {
            return;
        }

        // Written a byte at a time rather than through a packed int: this is
        // the same trap CPixelWriter fell into, and on a big-endian CPU an
        // (r<<24)|(g<<16)... store lands in the opposite order.
        const int nStride = pVTFTexture->RowSizeInBytes(0);
        for (int y = 0; y < nHeight; ++y) {
            unsigned char* pRow = pBits + y * nStride;
            for (int x = 0; x < nWidth; ++x) {
                const float dx = (float)x / (float)(nWidth - 1) - 0.5f;
                const float dy = (float)y / (float)(nHeight - 1) - 0.5f;
                const float r = sqrtf(dx * dx + dy * dy) * 6.0f;

                // A smooth radial ripple rather than hard bands, so the two
                // features it is used to test are distinguishable: an alpha
                // test cuts it into hard rings at the reference value, while
                // blending shows the falloff itself. A binary pattern would
                // look identical either way and prove neither.
                const float a = sinf(r * 3.14159265f) * 0.5f + 0.5f;

                unsigned char* p = pRow + x * 4;
                p[0] = 255;
                p[1] = 220;
                p[2] = 90;
                p[3] = (unsigned char)(a * 255.0f);
            }
        }
    }

    virtual void Release() override {}
};

CHL2UAlphaPattern g_AlphaPattern;

//-----------------------------------------------------------------------------
// A quad drawn with whatever material is handed in, beside the cube.
//-----------------------------------------------------------------------------
void DrawFlatQuad(IMatRenderContext* pRC, IMaterial* pMaterial,
                  float flOffsetX, float flOffsetZ = 0.0f) {
    if (!pMaterial) {
        return;
    }

    int nWidth = 0, nHeight = 0;
    pRC->GetRenderTargetDimensions(nWidth, nHeight);
    if (nWidth <= 0 || nHeight <= 0) {
        return;
    }

    VMatrix proj, view, model;
    MatrixBuildPerspectiveX(proj, 65.0f,
                            (float)nWidth / (float)nHeight, 1.0f, 4096.0f);
    MatrixBuildTranslation(view, 0.0f, 0.0f, -400.0f);
    MatrixBuildTranslation(model, flOffsetX, 0.0f, flOffsetZ);

    pRC->MatrixMode(MATERIAL_PROJECTION);
    pRC->LoadMatrix(proj);
    pRC->MatrixMode(MATERIAL_VIEW);
    pRC->LoadMatrix(view);
    pRC->MatrixMode(MATERIAL_MODEL);
    pRC->LoadMatrix(model);

    if (g_nLightmapPage >= 0) {
        pRC->BindLightmapPage(g_nLightmapPage);
    }
    pRC->Bind(pMaterial);

    IMesh* pMesh = pRC->GetDynamicMesh(true, nullptr, nullptr, pMaterial);
    if (!pMesh) {
        return;
    }

    const float s = 70.0f;
    // Same winding as the cube's front faces; the obvious order is back-facing.
    static const float kCorner[4][2] = { { -1, 1 }, { 1, 1 }, { 1, -1 }, { -1, -1 } };

    CMeshBuilder builder;
    builder.Begin(pMesh, MATERIAL_TRIANGLES, 4, 6);
    for (int v = 0; v < 4; ++v) {
        const float u = (kCorner[v][0] + 1.0f) * 0.5f;
        const float t = (1.0f - kCorner[v][1]) * 0.5f;
        builder.Position3f(kCorner[v][0] * s, kCorner[v][1] * s, 0.0f);
        builder.TexCoord2f(0, u, t);
        builder.TexCoord2f(
            1,
            g_flLightmapU0 + u * (g_flLightmapU1 - g_flLightmapU0),
            g_flLightmapV0 + t * (g_flLightmapV1 - g_flLightmapV0));
        builder.Color4ub(255, 255, 255, 255);
        builder.AdvanceVertex();
    }
    builder.FastIndex(0); builder.FastIndex(1); builder.FastIndex(2);
    builder.FastIndex(0); builder.FastIndex(2); builder.FastIndex(3);
    builder.End();
    pMesh->Draw();
}

//-----------------------------------------------------------------------------
// A static cube lit by the ambient cube.
//
// Deliberately not rotating, and deliberately drawn with a distinctly coloured
// ambient cube per axis. A model shader that ignored the normal, or that got
// the sign selection backwards, would still produce a plausible-looking solid
// - so the test is that the six faces come out as six *different, predictable*
// colours. Red on +X, green on +Y, blue on +Z, and dimmer complements on the
// negative axes.
//
// Rotating it would defeat that: with the normal used in object space the
// lighting would turn with the cube and every face would keep its colour, which
// is exactly the failure this is meant to catch.
//-----------------------------------------------------------------------------
void DrawLitCube(IMatRenderContext* pRC, IMaterial* pMaterial,
                 float flOffsetX, float flAngleDeg) {
    if (!pMaterial) {
        return;
    }

    int nWidth = 0, nHeight = 0;
    pRC->GetRenderTargetDimensions(nWidth, nHeight);
    if (nWidth <= 0 || nHeight <= 0) {
        return;
    }

    VMatrix proj, view, model, spinY, spinX;
    MatrixBuildPerspectiveX(proj, 65.0f,
                            (float)nWidth / (float)nHeight, 1.0f, 4096.0f);
    MatrixBuildTranslation(view, 0.0f, 0.0f, -400.0f);

    // A fixed tilt so three faces are visible at once, applied as a translation
    // only - the vertices are pre-rotated below rather than the matrix doing it,
    // because the shader reads the normal in object space.
    // Bottom centre. MatrixBuildPerspectiveX takes a *horizontal* field of
    // view, so at this distance the visible half-height is only about 143
    // units against 255 across - the first placement put this cube off the
    // top of the screen on that mistake.
    //
    // It rotates now, and that is the test. The normal is transformed into
    // world space in the shader, so the lighting should stay put while the cube
    // turns through it: a face that was catching the light should lose it, and
    // the ambient colours should slide across the faces. If the transform were
    // missing the lighting would ride along and a spinning cube would look
    // completely static in colour.
    MatrixBuildRotationAboutAxis(spinY, Vector(0.0f, 1.0f, 0.0f),
                                 fmodf(flAngleDeg * 0.8f, 360.0f));
    MatrixBuildRotationAboutAxis(spinX, Vector(1.0f, 0.0f, 0.0f), 20.0f);
    MatrixMultiply(spinY, spinX, model);
    MatrixSetColumn(model, 3, Vector(flOffsetX, -100.0f, 0.0f));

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

    const float s = 38.0f;

    // Face order +x, -x, +y, -y, +z, -z, wound counter clockwise seen from
    // outside - the same convention the brick cube uses.
    static const float kFaces[6][4][3] = {
        { {  1,  1, -1 }, {  1, -1, -1 }, {  1, -1,  1 }, {  1,  1,  1 } },
        { { -1, -1, -1 }, { -1,  1, -1 }, { -1,  1,  1 }, { -1, -1,  1 } },
        { { -1,  1, -1 }, {  1,  1, -1 }, {  1,  1,  1 }, { -1,  1,  1 } },
        { {  1, -1, -1 }, { -1, -1, -1 }, { -1, -1,  1 }, {  1, -1,  1 } },
        { { -1,  1,  1 }, {  1,  1,  1 }, {  1, -1,  1 }, { -1, -1,  1 } },
        { { -1, -1, -1 }, {  1, -1, -1 }, {  1,  1, -1 }, { -1,  1, -1 } },
    };
    static const float kNormals[6][3] = {
        {  1,  0,  0 }, { -1,  0,  0 },
        {  0,  1,  0 }, {  0, -1,  0 },
        {  0,  0,  1 }, {  0,  0, -1 },
    };
    static const float kUV[4][2] = { { 0, 0 }, { 1, 0 }, { 1, 1 }, { 0, 1 } };

    CMeshBuilder builder;
    builder.Begin(pMesh, MATERIAL_TRIANGLES, 24, 36);
    for (int f = 0; f < 6; ++f) {
        for (int v = 0; v < 4; ++v) {
            builder.Position3f(kFaces[f][v][0] * s,
                               kFaces[f][v][1] * s,
                               kFaces[f][v][2] * s);
            builder.Normal3f(kNormals[f][0], kNormals[f][1], kNormals[f][2]);
            builder.TexCoord2f(0, kUV[v][0], kUV[v][1]);

            // White: the ambient cube is the only thing colouring this, so a
            // tint here would muddy exactly the signal being read.
            builder.Color4ub(255, 255, 255, 255);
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

//-----------------------------------------------------------------------------
// A two-segment bar, one segment per bone.
//
// Rigid skinning: each vertex names a bone and is carried to world space by
// that bone's matrix. Bone 0 holds still and bone 1 rotates about the joint
// between them, so the upper segment should swing while the lower one does not.
//
// That asymmetry is the whole test. A shader that ignored the bone index would
// transform every vertex by whichever matrix it happened to read - both
// segments would move together, or neither would - and either way the bar would
// stay straight. Only a per-vertex matrix lookup can bend it.
//-----------------------------------------------------------------------------
void DrawSkinnedBar(IMatRenderContext* pRC, IMaterial* pMaterial,
                    float flOffsetX, float flOffsetY, float flAngleDeg) {
    if (!pMaterial) {
        return;
    }

    int nWidth = 0, nHeight = 0;
    pRC->GetRenderTargetDimensions(nWidth, nHeight);
    if (nWidth <= 0 || nHeight <= 0) {
        return;
    }

    VMatrix proj, view;
    MatrixBuildPerspectiveX(proj, 65.0f,
                            (float)nWidth / (float)nHeight, 1.0f, 4096.0f);
    MatrixBuildTranslation(view, 0.0f, 0.0f, -400.0f);

    pRC->MatrixMode(MATERIAL_PROJECTION);
    pRC->LoadMatrix(proj);
    pRC->MatrixMode(MATERIAL_VIEW);
    pRC->LoadMatrix(view);

    // The model matrix is not used by the skinned path - a bone matrix is
    // already object-to-world - but the fog factor still comes from the clip
    // position, so the view and projection above do matter.
    VMatrix identity;
    identity.Identity();
    pRC->MatrixMode(MATERIAL_MODEL);
    pRC->LoadMatrix(identity);

    // Bone 0: the joint position, no rotation. Bone 1: the same position with a
    // rotation about it, which is what makes the upper segment swing rather
    // than orbit.
    matrix3x4_t bone0, bone1;
    AngleMatrix(QAngle(0.0f, 0.0f, 0.0f), Vector(flOffsetX, flOffsetY, 0.0f), bone0);
    // Yaw, not roll. QAngle is (pitch, yaw, roll) and roll turns about X, which
    // for a shape lying in the XY plane tips it out of the screen instead of
    // swinging it across. It still looks like sideways motion, because the end
    // that moves towards the camera projects further from centre - a shift
    // proportional to how far off-axis the object sits, which silently makes
    // two objects at different x incomparable. Yaw turns about Z and keeps
    // everything at one depth.
    AngleMatrix(QAngle(0.0f, flAngleDeg, 0.0f), Vector(flOffsetX, flOffsetY, 0.0f),
                bone1);
    pRC->LoadBoneMatrix(0, bone0);
    pRC->LoadBoneMatrix(1, bone1);

    // Non-zero is what makes VertexLitGenericWiiU ask for the skinned combo.
    pRC->SetNumBoneWeights(1);

    pRC->Bind(pMaterial);

    IMesh* pMesh = pRC->GetDynamicMesh(true, nullptr, nullptr, pMaterial);
    if (!pMesh) {
        pRC->SetNumBoneWeights(0);
        return;
    }

    const float w = 22.0f;
    const float h = 46.0f;

    // Two quads sharing the joint at y = 0: the lower on bone 0, upper on bone 1.
    // Wound to match the cube's front faces.
    struct Seg { float y0, y1; int bone; };
    static const Seg kSegs[2] = { { -h, 0.0f, 0 }, { 0.0f, h, 1 } };

    CMeshBuilder builder;
    builder.Begin(pMesh, MATERIAL_TRIANGLES, 8, 12);
    for (int seg = 0; seg < 2; ++seg) {
        const float y0 = kSegs[seg].y0;
        const float y1 = kSegs[seg].y1;
        const float corner[4][2] = { { -w, y1 }, { w, y1 }, { w, y0 }, { -w, y0 } };
        for (int v = 0; v < 4; ++v) {
            builder.Position3f(corner[v][0], corner[v][1], 0.0f);
            builder.Normal3f(0.0f, 0.0f, 1.0f);
            builder.TexCoord2f(0, (corner[v][0] + w) / (2.0f * w),
                               (v < 2) ? 0.0f : 1.0f);
            // Tinted per bone, because which segment moved is the entire
            // question and a uniformly coloured bar cannot answer it: in the
            // rest pose the two segments are flush and indistinguishable.
            if (kSegs[seg].bone == 0) {
                builder.Color4ub(255, 80, 80, 255);
            } else {
                builder.Color4ub(96, 128, 255, 255);
            }

            // The whole point: which matrix this vertex is transformed by.
            builder.BoneMatrix(0, kSegs[seg].bone);
            builder.AdvanceVertex();
        }
    }
    for (int seg = 0; seg < 2; ++seg) {
        const int b = seg * 4;
        builder.FastIndex(b + 0); builder.FastIndex(b + 1); builder.FastIndex(b + 2);
        builder.FastIndex(b + 0); builder.FastIndex(b + 2); builder.FastIndex(b + 3);
    }
    builder.End();
    pMesh->Draw();

    // Back to unskinned, or every later draw would ask for the skinned combo.
    pRC->SetNumBoneWeights(0);
}

//-----------------------------------------------------------------------------
// A three-row strip whose middle row is shared equally between two bones.
//
// Rigid skinning gives each vertex one bone, which is why a rigidly skinned
// character tears open at every joint: the two sides of the seam follow
// different matrices and nothing holds them together. Weighted skinning gives
// the seam vertices a share of both.
//
// The strip stands on the pivot and runs upward. Bone 0 holds still, bone 1
// rotates about the pivot, and the rows are weighted 1/0, then half and half,
// then 0/1. The blend is linear in the matrix, so the prediction is exact
// rather than qualitative: at 40 degrees the top row swings 45.0 units
// sideways and the middle row - which would swing 22.5 if it belonged wholly
// to bone 1 - swings half of that, 11.2.
//
// That ratio is the test. One quarter of the top row's displacement means the
// weights were applied; one half means the middle row took bone 1 whole and
// this is still rigid skinning wearing a different shader.
//-----------------------------------------------------------------------------
void DrawWeightedStrip(IMatRenderContext* pRC, IMaterial* pMaterial,
                       float flOffsetX, float flOffsetY, float flAngleDeg,
                       bool bWeighted) {
    if (!pMaterial) {
        return;
    }

    int nWidth = 0, nHeight = 0;
    pRC->GetRenderTargetDimensions(nWidth, nHeight);
    if (nWidth <= 0 || nHeight <= 0) {
        return;
    }

    VMatrix proj, view;
    MatrixBuildPerspectiveX(proj, 65.0f,
                            (float)nWidth / (float)nHeight, 1.0f, 4096.0f);
    MatrixBuildTranslation(view, 0.0f, 0.0f, -400.0f);

    pRC->MatrixMode(MATERIAL_PROJECTION);
    pRC->LoadMatrix(proj);
    pRC->MatrixMode(MATERIAL_VIEW);
    pRC->LoadMatrix(view);

    // Both bones sit at the pivot; only one of them turns.
    matrix3x4_t bone0, bone1;
    AngleMatrix(QAngle(0.0f, 0.0f, 0.0f), Vector(flOffsetX, flOffsetY, 0.0f), bone0);
    // Yaw, not roll. QAngle is (pitch, yaw, roll) and roll turns about X, which
    // for a shape lying in the XY plane tips it out of the screen instead of
    // swinging it across. It still looks like sideways motion, because the end
    // that moves towards the camera projects further from centre - a shift
    // proportional to how far off-axis the object sits, which silently makes
    // two objects at different x incomparable. Yaw turns about Z and keeps
    // everything at one depth.
    AngleMatrix(QAngle(0.0f, flAngleDeg, 0.0f), Vector(flOffsetX, flOffsetY, 0.0f),
                bone1);
    pRC->LoadBoneMatrix(0, bone0);
    pRC->LoadBoneMatrix(1, bone1);

    // Two weights selects the weighted combo; one selects the rigid one, which
    // reads only the first bone index and ignores the weights entirely.
    pRC->SetNumBoneWeights(bWeighted ? 2 : 1);

    pRC->Bind(pMaterial);

    IMesh* pMesh = pRC->GetDynamicMesh(true, nullptr, nullptr, pMaterial);
    if (!pMesh) {
        pRC->SetNumBoneWeights(0);
        return;
    }

    const float w = 20.0f;

    // Bottom row is bone 0's alone, top row is bone 1's alone, and the middle
    // row is the seam. Tinted so the three are distinguishable in a capture.
    struct Row { float y, w0, w1; unsigned char r, g, b; };
    static const Row kRows[3] = {
        {  0.0f, 1.0f, 0.0f, 255,  80,  80 },
        { 35.0f, 0.5f, 0.5f, 220, 120, 255 },
        { 70.0f, 0.0f, 1.0f,  96, 128, 255 },
    };

    CMeshBuilder builder;
    builder.Begin(pMesh, MATERIAL_TRIANGLES, 6, 12);
    for (int row = 0; row < 3; ++row) {
        const float corner[2] = { -w, w };
        for (int v = 0; v < 2; ++v) {
            builder.Position3f(corner[v], kRows[row].y, 0.0f);
            builder.Normal3f(0.0f, 0.0f, 1.0f);
            builder.TexCoord2f(0, (float)v, kRows[row].y / 92.0f);
            builder.Color4ub(kRows[row].r, kRows[row].g, kRows[row].b, 255);

            builder.BoneWeight(0, kRows[row].w0);
            builder.BoneWeight(1, kRows[row].w1);

            // The rigid shader reads only the first index, so for it the seam
            // row has to pick a side - it takes bone 1, which is the closest
            // rigid skinning can get to a shared vertex. That is the whole
            // difference being measured: the seam row swings the full arc
            // there and half of it under weighting.
            if (bWeighted) {
                builder.BoneMatrix(0, 0);
                builder.BoneMatrix(1, 1);
            } else {
                builder.BoneMatrix(0, kRows[row].w1 > 0.0f ? 1 : 0);
                builder.BoneMatrix(1, 1);
            }

            // Never weighted - w2 is 1 - w0 - w1, which these rows leave at
            // zero - but it still addresses the constant file, so it names a
            // real matrix rather than whatever the vertex happened to contain.
            builder.BoneMatrix(2, 0);
            builder.AdvanceVertex();
        }
    }
    for (int quad = 0; quad < 2; ++quad) {
        const int b = quad * 2;
        builder.FastIndex(b + 0); builder.FastIndex(b + 2); builder.FastIndex(b + 3);
        builder.FastIndex(b + 0); builder.FastIndex(b + 3); builder.FastIndex(b + 1);
    }
    builder.End();
    pMesh->Draw();

    pRC->SetNumBoneWeights(0);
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
// The cvar system and the filesystem: the base app system group
// (src/engine/appsystem_group.cpp), started here.
//
// The group owns Connect and Init for both, and its PreInit mounts the search
// paths - the three path IDs, the five VPKs and the platform/ tree. The SD
// card has to be mounted first: PreInit builds every path from its mount
// point, and there is nothing else on this console to mount instead.
//
// The cvar system is in this group, and first in it, because it has to be
// Connected before anything registers a ConVar - CBaseFileSystem::Init() is
// the first thing that does, in bulk. appsystem_group.cpp's Create() has the
// reason (the ConVar query interface).
//
// Returns the filesystem, or null if the card or the group did not come up.
//-----------------------------------------------------------------------------
bool g_bBaseAppSystemsStarted = false;
bool g_bAppSystemsStarted = false;

IFileSystem* BringUpFileSystem() {
    if (!WHBMountSdCard()) {
        Warning("HL2U: failed to mount SD card; skipping filesystem bring-up\n");
        return nullptr;
    }

    const char* pszMount = WHBGetSdCardMountPath();
    Msg("HL2U: SD card mounted at %s\n", pszMount);

    CAppSystemGroup* pBase = HL2U_BaseAppSystemGroup();
    g_bBaseAppSystemsStarted = true;
    pBase->Startup();
    if (pBase->GetErrorStage() != CAppSystemGroup::NONE) {
        // The group has already named the system and the stage.
        Warning("HL2U: base app system group (cvar, filesystem) failed to start\n");
        return nullptr;
    }
    Msg("HL2U: cvar system connected\n");

    IFileSystem* pFS = static_cast<IFileSystem*>(
        HL2U_AppSystemFactory()(FILESYSTEM_INTERFACE_VERSION, nullptr));
    if (!pFS) {
        Warning("HL2U: %s did not resolve through the app system group\n",
                FILESYSTEM_INTERFACE_VERSION);
        return nullptr;
    }

    // Round-trip a file to confirm real reads and writes work.
    const char* pszProbe = "hl2u_fs_probe.txt";
    FileHandle_t hWrite = pFS->Open(pszProbe, "wb", "GAME");
    if (hWrite == FILESYSTEM_INVALID_HANDLE) {
        Warning("HL2U: filesystem write open FAILED (is %s/" HL2U_SD_DIR " present?)\n",
                pszMount);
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

// Bring the material system's GX2 device up.
//
// Connect and Init are not here: they are the main app system group's
// (src/engine/appsystem_group.cpp), which selects "shaderapiwiiu" with
// SetShaderAPI in its Create() and has run by the time this is called. That
// name is not a file to load: Sys_LoadModule is static on this platform and
// hands back this image's own factory, which already has shaderapiwiiu's
// interfaces registered.
//
// Init alone is not enough to get a usable device. It connects the
// interfaces and runs ShaderSystem/TextureManager init, but never calls
// IShaderAPI::SetMode — which is where the GX2 backend allocates its
// framebuffer, texture and shader managers. Without the SetMode below,
// every GX2 resource stays null and the backend silently no-ops every draw.
IMaterialSystem* BringUpMaterialSystem(IFileSystem* pFileSystem) {
    IMaterialSystem* pMaterials = static_cast<IMaterialSystem*>(
        HL2U_AppSystemFactory()(MATERIAL_SYSTEM_INTERFACE_VERSION, nullptr));
    if (!pMaterials) {
        Warning("HL2U: %s did not resolve through the app system group\n",
                MATERIAL_SYSTEM_INTERFACE_VERSION);
        return nullptr;
    }
    Msg("HL2U: materialsystem connected on shaderapiwiiu (GX2 backend)\n");

    // Keep the material system synchronous for bring-up. Once the GX2 device
    // reports itself ready (CanDownloadTextures), queued rendering becomes
    // eligible and the material system would start driving the backend from a
    // second thread — which none of the GX2 layer is ready for yet.
    pMaterials->AllowThreading(false, -1);

    // The engine's material-system startup, in the engine's order, as far as
    // it reaches the material system. Three steps, three owners:
    //
    //   1. CEngineAPI::OnStartup (engine/sys_dll2.cpp): materials->ModInit(),
    //      then InitMaterialSystemConfig() (engine/matsys_interface.cpp).
    //   2. CEngineAPI::ModInit -> videomode->CreateGameWindow ->
    //      CVideoMode_MaterialSystem::SetMode (engine/sys_getmodes.cpp):
    //      materials->SetMode with a copy of g_pMaterialSystemConfig.
    //   3. Host_Init -> InitMaterialSystem -> UpdateMaterialSystemConfig:
    //      materials->UpdateConfig(false).
    //
    // matsys_interface.cpp and sys_getmodes.cpp are not on this image's link
    // line yet, so the material-system calls they make are spelled out below
    // and nothing else is. This block is a placeholder for those files, to be
    // deleted when task 9 (docs/ENGINE_BRINGUP.md section 9.4) reaches
    // Host_Init.
    //
    // ModInit/UpdateConfig used to be skipped here: they "crashed six
    // different ways in a row". The cause was the GX2 backend reporting
    // IsUsingGraphics() == true before SetMode, which sent the first config
    // update down the live-device path (reload every material, draw a
    // triangle per texture) with no device. With the backend answering
    // honestly, the first config update takes OverrideConfig's no-device
    // branch, and SetMode's first-mode-set branch allocates the standard
    // textures. docs/ENGINE_BRINGUP.md section 9.9 has the reconstruction.

    // 1a. ModInit: GenerateConfigFromConfigKeyValues + UpdateConfig(false) +
    //     ShaderSystem()->ModInit().
    pMaterials->ModInit();

    // 1b. InitMaterialSystemConfig( false ). Its registry reads and writes
    //     (ReadVideoConfigInt and friends) and the command-line overrides
    //     have no meaning on this console and are left out; what reaches the
    //     material system is the following.
    const MaterialSystem_Config_t* pSystemConfig =
        &pMaterials->GetCurrentConfigForVideoCard();
    {
        MaterialSystem_Config_t config = *pSystemConfig;

        // OverrideMaterialSystemConfig: the mod decides flashlight support
        // when mat_supportflashlight is still -1. hl2 is not in the list
        // that disables it.
        ConVarRef mat_supportflashlight("mat_supportflashlight");
        if (mat_supportflashlight.GetInt() == -1) {
            mat_supportflashlight.SetValue(true);
        }
        config.m_bSupportFlashlight = mat_supportflashlight.GetBool();
        pMaterials->OverrideConfig(config, false);

        // "Force the convars to update -- need this due to threading".
        g_pCVar->ProcessQueuedMaterialThreadConVarSets();

        // UpdateMaterialSystemConfig().
        pMaterials->UpdateConfig(false);
    }
    Msg("HL2U: material system ModInit + config done (dxlevel %d, %s)\n",
        pSystemConfig->dxSupportLevel,
        g_LinearToVertex[1024] != 0.0f ? "colour space tables built"
                                       : "colour space tables EMPTY");

    // 2. The mode set. The TV surface is the single source of truth for size.
    //
    // CGX2Framebuffer does not allocate a backbuffer, it borrows WHBGfx's,
    // whose size follows the scan mode WHBGfxInit() reads. Hardcoding 720p
    // here once did not make anything render at 720p; it just made the
    // material system's idea of the screen disagree with the surface it was
    // drawing into, while vgui laid out against the surface via
    // GetScreenSize(). Two different answers to "how big is the screen" is a
    // bug waiting for the first piece of UI that has to be positioned.
    //
    // The surface itself is 1280x720 now: the link wraps
    // GX2GetSystemTVScanMode (HL2U_RENDER_HEIGHT, docs/RENDERER.md section
    // 3.5), so WHBGfx allocates a 720p back buffer whatever mode the console
    // is in. This code still asks rather than assumes.
    int nModeWidth = 1280, nModeHeight = 720;
    if (wiiu::getTVSize(nModeWidth, nModeHeight)) {
        Msg("HL2U: TV surface is %dx%d\n", nModeWidth, nModeHeight);
    } else {
        Warning("HL2U: TV size unavailable, assuming %dx%d\n",
                nModeWidth, nModeHeight);
    }

    // CVideoMode_MaterialSystem::SetMode starts from the generated config,
    // not from a default-constructed one. That matters: SetMode writes the
    // config it is given back into the mat_* convars, so a config that
    // disagreed with g_config would make step 3's UpdateConfig see a change
    // and take the live-device path after all.
    MaterialSystem_Config_t config = *pSystemConfig;
    config.m_VideoMode.m_Width = nModeWidth;
    config.m_VideoMode.m_Height = nModeHeight;
    config.m_VideoMode.m_Format = IMAGE_FORMAT_RGBA8888;
    config.m_VideoMode.m_RefreshRate = 60;
    config.SetFlag(MATSYS_VIDCFG_FLAGS_WINDOWED, false);

    // hwnd is meaningless on CafeOS; the GX2 backend ignores it and takes its
    // surfaces from WHBGfx.
    //
    // This is also where the standard textures (white, black, grey, flat
    // normal, the fullbright lightmaps, the gamma tables) are created: it is
    // the first mode set, so CMaterialSystem::SetMode restores the textures
    // made before it and calls AllocateStandardTextures. The backend logs each
    // one ("standard texture [...]").
    if (!pMaterials->SetMode(nullptr, config)) {
        Warning("HL2U: IMaterialSystem::SetMode FAILED - no GX2 device\n");
        return nullptr;
    }
    Msg("HL2U: GX2 device up at %dx%d\n",
        config.m_VideoMode.m_Width, config.m_VideoMode.m_Height);

    // 3. Host_Init's UpdateMaterialSystemConfig(). Expected to find nothing
    //    to change: SetMode wrote g_config back into the convars.
    const bool bLightmapsChanged = pMaterials->UpdateConfig(false);
    Msg("HL2U: UpdateConfig after SetMode -> %s\n",
        bLightmapsChanged ? "lightmaps need reloading" : "no change");

    // Which named textures exist now. The first six are the texture
    // manager's own. _rt_FullScreen is the material system's only render
    // target, and it exists only with MATERIAL_INIT_ALLOCATE_FULLSCREEN_TEXTURE,
    // which the engine's videomode asks for and this port does not. The
    // _rt_* targets shaders sample (_rt_PowerOfTwoFB, _rt_FullFrameFB, ...)
    // are the engine's InitWellKnownRenderTargets, run by Host_Init's
    // InitMaterialSystem - so "no" is the expected answer for those here.
    {
        static const char* const s_ppTextures[] = {
            "error", "white", "black", "grey", "greyalphazero", "normalize",
            "_rt_FullScreen", "_rt_PowerOfTwoFB", "_rt_FullFrameFB",
        };
        char szLine[512];
        int nLen = 0;
        for (const char* pName : s_ppTextures) {
            nLen += V_snprintf(szLine + nLen, sizeof(szLine) - nLen, " %s=%s",
                               pName, pMaterials->IsTextureLoaded(pName) ? "yes" : "no");
        }
        Msg("HL2U: textures after mode set:%s\n", szLine);
    }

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
// and vgui_controls supplies the widgets. vgui_controls' own interface list
// (VGui_InitInterfacesList, below) still resolves through the static factory.
//
// Connect and Init of vgui2 and vguimatsurface are the main app system
// group's (src/engine/appsystem_group.cpp): the surface is before vgui2 in
// its list, and the surface's own CTier3AppSystem::Connect runs
// ConnectTier3Libraries with the group's factory - which is what populates
// g_pVGuiPanel (CMatSystemSurface::Connect hard-fails without it) and, through
// the group's QueryInterface fallback, g_pMatSystemSurface.
//
// What is left here is ordered too: the surface needs an embedded (root)
// panel before it can lay anything out; vgui's own IVGui::Start() does not
// create one.
//
// Returns the root panel, or 0 if the stack did not come up.
//-----------------------------------------------------------------------------
// A scripted GamePad sequence, for proving the menu with no controller bound.
//
// Enabled by the word "uitest" in hl2u_map.txt. What it exercises is the whole
// real path: PostUserEvent puts the press in the same queue PollInputState
// fills, ISurface::RunFrame drains it, vgui resolves focus, Button::DoClick
// fires, and the map request comes back out at the top of the next frame. The
// only link it does not cover is the VPAD read itself, and the log line in
// inputsystem_wiiu.cpp covers that one.
//
// Two down-presses then A: from the first item that lands on the third map in
// the list, which is a different map from the one loaded at boot - so "the
// menu loaded a map" and "the boot map is still up" cannot be confused.
//
// The frame numbers are spaced so each step is visible in a screenshot and so
// a press and its release are never in the same frame; a button that goes down
// and up within one poll produces two events vgui sees in one RunFrame, which
// is not what a real press looks like.
//-----------------------------------------------------------------------------
bool g_bUiSelfTest = false;

void RunUiSelfTest(uint32_t frame) {
    if (!g_bUiSelfTest || !g_pInputSystem) {
        return;
    }

    struct Step_t { uint32_t frame; ButtonCode_t code; bool bDown; };
    static const Step_t kScript[] = {
        // One step down from the top item, then A. On the stock HL2 menu that
        // is NEW GAME, and activating it should open gameui's chapter picker -
        // which is the useful thing to prove, because a dialog opening
        // exercises the whole chain: focus, activation, the dialog's own .res
        // file, its fonts, and its layout.
        //
        // Deliberately stops there. Anything after would move the selection
        // again before there is a chance to look at it.
        { 150, KEY_XBUTTON_DOWN, true  },
        { 158, KEY_XBUTTON_DOWN, false },
        { 210, KEY_XBUTTON_A,    true  },
        { 218, KEY_XBUTTON_A,    false },

        // A again, now inside the chapter picker. CNewGameDialog handles
        // KEY_XBUTTON_A as its Play command, which on PC runs
        // "disconnect / deathmatch 0 / progress_enable / exec chapter1.cfg" -
        // and that config is what carries the actual map change.
        { 330, KEY_XBUTTON_A,    true  },
        { 338, KEY_XBUTTON_A,    false },
    };

    for (int i = 0; i < (int)(sizeof(kScript) / sizeof(kScript[0])); ++i) {
        if (kScript[i].frame != frame) {
            continue;
        }

        InputEvent_t e;
        memset(&e, 0, sizeof(e));
        e.m_nType = kScript[i].bDown ? IE_ButtonPressed : IE_ButtonReleased;
        e.m_nTick = g_pInputSystem->GetPollTick();
        e.m_nData = kScript[i].code;
        e.m_nData2 = kScript[i].code;   // the virtual key; what vgui reads
        g_pInputSystem->PostUserEvent(e);

        Msg("HL2U: uitest: frame %u, code %d %s\n", frame,
            (int)kScript[i].code, kScript[i].bDown ? "down" : "up");
    }
}

// Ask the world renderer to print its per-frame stats once, a little after a
// map change.
//
// Two corrections live in this counter. The stats used to be gated on the same
// one-shot flag as the startup breadcrumbs, so they were only ever printed for
// whatever map booted - a map loaded from the menu reported nothing, and the
// numbers on screen belonged to a different level.
//
// And it is a delay, not "next frame", because the frame straight after a load
// is not representative: it carries the first upload of every texture and the
// first build of every dynamic mesh. Measured on that frame, background01
// reported 36 ms of world+prop work while actually running at 60 FPS - a
// number that cannot be true, and that would send anyone reading it after the
// wrong thing.
// Model-name substring from hl2u_map.txt's "lookat", applied once the map
// is loaded and its props are known.
char g_szLookAtProp[128] = { 0 };

int g_nReportFrameCountdown = 0;
const int kReportAfterFrames = 120;

//-----------------------------------------------------------------------------
// Where the frame actually goes.
//
// The world renderer's own timers account for under 4 ms of a 100 ms frame on
// a real level (docs/WORLD.md 8.7.8), so the cost is in a stage nothing was
// measuring. This brackets the rest of the loop: the clear, the vgui paint,
// the material system's EndFrame, and the present.
//
// Averaged over a window rather than sampled once. A single frame is the
// mistake that produced the 36 ms figure that could not be true - one sample
// catches whatever one-time work happened to land in it.
//-----------------------------------------------------------------------------
struct FrameProfile_t {
    double m_flPlatformBegin = 0.0;
    double m_flClear   = 0.0;
    double m_flWorld   = 0.0;
    double m_flVGui    = 0.0;
    double m_flMatEnd  = 0.0;
    double m_flPresent = 0.0;
    double m_flTotal   = 0.0;
    int    m_nFrames   = 0;

    void Reset() { *this = FrameProfile_t(); }

    void Report(const char* pszWhen) {
        if (m_nFrames <= 0) {
            return;
        }
        const double k = 1000.0 / (double)m_nFrames;
        Msg("HL2U: frame [%s] over %d frames, ms/frame:\n", pszWhen, m_nFrames);
        Msg("HL2U: frame   platform %.2f  clear %.2f  world %.2f  vgui %.2f\n",
            m_flPlatformBegin * k, m_flClear * k, m_flWorld * k, m_flVGui * k);
        Msg("HL2U: frame   matEndFrame %.2f  present %.2f  TOTAL %.2f\n",
            m_flMatEnd * k, m_flPresent * k, m_flTotal * k);
    }
};

FrameProfile_t g_FrameProfile;

//-----------------------------------------------------------------------------
// Everything about a loaded map that takes a live material system.
//
// Split out from the load itself, and that split is deliberate: world::LoadBsp
// needs nothing but the filesystem, so a fault inside it is unambiguously a
// BSP fault. This half needs materials, textures and lightmap pages, and is
// where content problems surface instead. Keeping them apart is what makes
// "the map is broken" and "the content is missing" different log lines.
//
// Shared by the boot path and by the menu, so a map loaded from the menu goes
// through exactly the same sequence as the one loaded at startup - a menu that
// loaded maps a slightly different way would be a second thing to debug.
//
// bReloadTextures is false at boot only, where the caller reloads once for the
// whole image a few lines later; a second full reload there costs seconds and
// buys nothing.
//-----------------------------------------------------------------------------
void FinishMapLoad(IFileSystem* pFileSystem, IMaterialSystem* pMaterialSystem,
                   bool bReloadTextures) {
    if (!pMaterialSystem || !world::WorldBrush()) {
        return;
    }

    // Phase 2: resolve the world's materials and report what they resolved to.
    world::ResolveMaterials();

    // Static prop models. Loading is filesystem-only, but the material resolve
    // needs a live material system, so both happen here rather than during the
    // BSP load.
    int nLoaded = 0, nFailed = 0;
    for (int i = 0; i < world::StaticPropModelCount(); ++i) {
        const char* pszModel = world::StaticPropModelName(i);
        if (!pszModel || !pszModel[0]) {
            continue;
        }
        if (world::LoadModel(pFileSystem, pszModel)) {
            ++nLoaded;
        } else {
            ++nFailed;
        }
    }
    Msg("HL2U: world: prop models %d loaded, %d failed\n", nLoaded, nFailed);
    world::ResolveModelMaterials();

    // Resolve each prop's model pointer once. Without this the draw path looks
    // every prop's model up by name every frame.
    world::BuildPropModelCache();

    // The other half of what a map places: entities. Static props are the
    // scenery that never moves; doors, physics props and every NPC live in
    // the entity lump instead, and none of them are in worldbrushdata_t.
    world::ParseEntities();
    world::ReportEntities();

    // The map's ambient beds, which is most of what a level sounds like: a
    // train idling, wind over a platform, the hum of a shield wall.
    //
    // Only the ones the map starts itself. Everything else is held behind
    // spawnflag 16 (START_SILENT) waiting for a trigger, and triggers are game
    // DLL logic - starting those anyway would play every one-shot in the level
    // at once, on the first frame.
    //
    // Anything still playing from the previous map goes first; the channels
    // hold pointers into a sound table the next map may reuse.
    snd::StopAll();
    {
        int nStarted = 0, nHeld = 0, nFailed = 0;
        for (int i = 0; i < world::AmbientCount(); ++i) {
            const world::MapAmbient_t* pAmb = world::Ambient(i);
            if (!pAmb) continue;

            if (pAmb->StartsSilent()) { ++nHeld; continue; }

            // SF_AMBIENT_SOUND_EVERYWHERE means no falloff and no pan, which
            // is attenuation 0 in this mixer's terms. Otherwise let the
            // soundscript's own soundlevel decide how far it carries - the
            // map's "radius" is Source's older spelling of the same thing and
            // the script is the more specific answer.
            const float flAttn = pAmb->IsEverywhere() ? 0.0f : 1.0f;

            const int nGuid = snd::PlayLooping(pAmb->m_Sound.Get(),
                                               pAmb->m_flVolume, flAttn,
                                               pAmb->m_vOrigin);
            if (nGuid) ++nStarted; else ++nFailed;
        }
        Msg("HL2U: snd: ambients - %d started, %d held for a trigger, "
            "%d failed, of %d\n",
            nStarted, nHeld, nFailed, world::AmbientCount());
    }

    // The map names its own sky in worldspawn, so this needs the entity
    // lump parsed first.
    world::LoadSky(world::SkyName());
    world::BuildEntityModelCache(pFileSystem);

    // Pose the skeletons BEFORE the geometry is uploaded.
    //
    // Not because the upload depends on it - the pose changes no vertex data,
    // only what the bone matrices mean - but because doing it here keeps the
    // direction of travel one-way: models load, then pose, then upload, then
    // draw. A pose applied later would be a mutation of something already
    // considered finished.
    world::ApplyIdlePose(pFileSystem);
    world::ReportPoses();

    // Upload every model's geometry once, now that they are all loaded. This
    // is what takes props and entity models out of the per-frame dynamic
    // budget entirely.
    if (IMatRenderContext* pStaticRC = pMaterialSystem->GetRenderContext()) {
        world::BuildStaticMeshes(pStaticRC);

    }

    // Entity models resolve through the same cache the props use, so their
    // materials come up in the same pass.
    world::ResolveModelMaterials();

    // Report AFTER the entity models are in, not before.
    //
    // Reporting between the props and the entities said "0 models with a
    // skeleton" on a map full of citizens, because every static prop is rigid
    // and the skeletal models had not loaded yet. A summary that runs halfway
    // through loading describes half the models and reads as a finding.
    world::ReportModelGeometry();

    // Phase 3: the world's lightmaps.
    //
    // Fullbright first, deliberately, when bringing a new map up.
    // docs/WORLD.md section 5.4: "the level is there but unlit" is a far
    // better place to debug from than "the level is not there", and the two
    // differ by one argument.
    static const bool kWorldFullbright = false;
    if (world::AllocateLightmaps()) {
        world::UploadLightmaps(kWorldFullbright);
    }

    // Terrain, tessellated once. Deliberately AFTER the lightmaps: the
    // tessellation bakes each grid vertex's lightmap coordinate from its base
    // surface, and those coordinates do not exist until AllocateLightmaps has
    // assigned the surface a page and an offset. Built before, every
    // displacement gets coordinates into a page that had not been decided yet
    // - terrain that is lit, but lit wrongly, which reads as a lightmap bug
    // rather than an ordering one.
    if (IMatRenderContext* pDispRC = pMaterialSystem
            ? pMaterialSystem->GetRenderContext() : NULL) {
        world::BuildDisplacements(pDispRC);
    }

    // Place the camera here rather than leaving it to the first UpdateCamera.
    // UpdateCamera does place it when it has not been placed, but the menu now
    // suppresses UpdateCamera while it is up - so a map loaded with the menu
    // open would render from the origin, which in background01 is outside the
    // level and draws nothing at all. "The map loaded and nothing appeared" is
    // exactly the symptom that sends you looking at the loader.
    world::ResetCameraToPlayerStart();

    if (bReloadTextures) {
        // See the boot-path call for why ReloadTextures and not
        // CacheUsedMaterials: a material that has already precached will not
        // precache again, and a file-backed texture never uploads itself.
        Msg("HL2U: reloading textures...\n");
        pMaterialSystem->ReloadTextures();
        Msg("HL2U: reloading textures ok\n");
    }

    // Measure a settled frame of whatever just loaded. Armed here rather than
    // in ChangeMap so the boot map is profiled identically - comparing one map
    // that was measured against another that was not is not a comparison.
    wiiu::reportMemory("after map load");

    g_nReportFrameCountdown = kReportAfterFrames;
    g_FrameProfile.Reset();

    // Park the camera on a named prop, if one was asked for. After the load,
    // because it needs the prop list.
    if (g_szLookAtProp[0]) {
        world::PointCameraAtProp(g_szLookAtProp);
    }

    // The vphysics smoke test, when hl2u_map.txt asks for it. Last, because
    // it borrows prop_physics entities and moves the camera (docs/PHYSICS.md).
    physics::SmokeTestMapLoaded(pFileSystem, world::LoadedMapName());
}

//-----------------------------------------------------------------------------
// Is this one of the maps the main menu runs behind itself?
//
// HL2 ships background01..background07 for exactly this. The distinction is
// not cosmetic: gameui asks IsLevelMainMenuBackground() to decide whether it
// is a menu over scenery or a menu over a running game, and it builds a
// different menu for each - New Game versus Resume/Save/Disconnect. Getting it
// wrong shows the in-game menu at the main menu, which reads as a gameui bug
// rather than a wrong answer from the engine side.
//-----------------------------------------------------------------------------

//-----------------------------------------------------------------------------
bool IsBackgroundMap(const char* pszMapName) {
    return pszMapName && !V_strnicmp(pszMapName, "background", 10);
}

//-----------------------------------------------------------------------------
// Tear down whatever map is loaded and bring up another one.
//
// Only ever called between frames. A map change frees every surface, vertex
// and lightmap page the renderer is holding and allocates a new set; doing
// that from inside a vgui command handler would do it in the middle of a frame
// the material system has already opened, and the draw that followed would be
// reading freed memory. That is why the menu posts a request instead of
// calling this.
//-----------------------------------------------------------------------------
bool ChangeMap(IFileSystem* pFileSystem, IMaterialSystem* pMaterialSystem,
               const char* pszMapName) {
    if (!pFileSystem || !pszMapName || !pszMapName[0]) {
        return false;
    }

    Msg("HL2U: world: changing map to '%s'\n", pszMapName);

    // Models first: they hold no reference to the BSP, but the prop list they
    // were loaded for does, and unloading in the other order would leave the
    // model cache keyed to instances that no longer exist.
    physics::SmokeTestShutdown();
    world::UnloadModels();
    world::UnloadBsp();

    if (!world::LoadBsp(pFileSystem, pszMapName)) {
        Warning("HL2U: world: load of '%s' FAILED\n", pszMapName);
        return false;
    }

    world::BspValidateWorld();

    // Places the camera as well, which a map change needs: the camera
    // remembers that it was placed, so without it the view stays wherever the
    // previous map left it - usually inside a wall.
    FinishMapLoad(pFileSystem, pMaterialSystem, true);

    // Tell the engine side what is running. gameui reads this back through
    // IVEngineClient::IsConnected and IsLevelMainMenuBackground, and those two
    // decide which menu it shows: a background map means "main menu over
    // scenery", anything else means "in a game", with Resume and Disconnect
    // instead of New Game.
    enginehost::SetLoadedMap(pszMapName, IsBackgroundMap(pszMapName));

    return true;
}

//-----------------------------------------------------------------------------
// Run one console command from gameui.
//
// This is the port's stand-in for the engine's command dispatch, and it is
// deliberately a short list: gameui issues a lot of commands, and silently
// swallowing the ones that are not implemented would make a dead menu button
// indistinguishable from a working one. Anything not handled says so.
//-----------------------------------------------------------------------------
void RunEngineCommand(IFileSystem* pFileSystem, IMaterialSystem* pMaterialSystem,
                      const char* pszCommand) {
    if (!pszCommand || !pszCommand[0]) {
        return;
    }

    // "map <name>" and "maps <name>" - the New Game / chapter buttons and the
    // background-map switch both come through here.
    if (!V_strnicmp(pszCommand, "map ", 4)) {
        const char* pszMap = pszCommand + 4;
        while (*pszMap == ' ') ++pszMap;

        char szMap[64];
        V_strncpy(szMap, pszMap, sizeof(szMap));

        // The command may carry arguments after the map name; the name ends
        // at the first whitespace. Compared against ' ' rather than spelled
        // out as tab/CR/LF so there is nothing here for an escape to get
        // wrong - every control character sorts below space.
        for (char* p = szMap; *p; ++p) {
            if ((unsigned char)*p <= ' ') { *p = 0; break; }
        }

        if (szMap[0]) {
            ChangeMap(pFileSystem, pMaterialSystem, szMap);
            enginehost::HideGameUI();
        }
        return;
    }

    // "exec <file>" - run a config file from cfg/.
    //
    // This is the whole New Game path, and it is not obvious: on PC,
    // CNewGameDialog::StartGame does NOT issue "map". It builds
    // "disconnect / deathmatch 0 / progress_enable / exec chapter1.cfg", and
    // cfg/chapter1.cfg is what holds "map d1_trainstation_01". Without exec,
    // New Game runs three no-ops and stops, with nothing to say why.
    //
    // The contents go back through the queue rather than being run here, so a
    // config that execs another config, or that changes map, takes exactly the
    // same between-frames path as anything else.
    if (!V_strnicmp(pszCommand, "exec ", 5)) {
        const char* pszFile = pszCommand + 5;
        while (*pszFile == ' ') ++pszFile;

        char szPath[MAX_PATH];
        V_snprintf(szPath, sizeof(szPath), "cfg/%s", pszFile);

        CUtlBuffer buf(0, 0, CUtlBuffer::TEXT_BUFFER);
        if (pFileSystem && pFileSystem->ReadFile(szPath, "GAME", buf)) {
            // ReadFile does not null-terminate for us.
            buf.PutChar(0);
            Msg("HL2U: enginehost: exec %s (%d bytes)\n", szPath,
                buf.TellPut() - 1);
            enginehost::QueueCommandText((const char*)buf.Base());
        } else {
            Warning("HL2U: enginehost: exec %s - not found\n", szPath);
        }
        return;
    }

    // Convar-ish commands gameui issues around a map change. There is no game
    // sim and no multiplayer, so these have nothing to do - handled explicitly
    // rather than falling through to the "not implemented" warning, which they
    // would print on every New Game.
    if (!V_strnicmp(pszCommand, "deathmatch", 10) ||
        !V_strnicmp(pszCommand, "progress_enable", 15) ||
        !V_strnicmp(pszCommand, "sv_cheats", 9) ||
        !V_strnicmp(pszCommand, "commentary", 10)) {
        return;
    }

    // The engine pauses the game sim while the menu is up. There is no game
    // sim yet, so these are genuinely nothing to do - but they are handled
    // explicitly rather than falling through to the "not implemented" warning,
    // which they would print on every menu open and close.
    if (!V_stricmp(pszCommand, "setpause") || !V_stricmp(pszCommand, "unpause")) {
        return;
    }

    if (!V_stricmp(pszCommand, "disconnect")) {
        // No game session to end yet; the world stays up as menu scenery.
        enginehost::SetLoadedMap(world::LoadedMapName(), true);
        enginehost::ActivateGameUI();
        return;
    }

    if (!V_stricmp(pszCommand, "quit") || !V_stricmp(pszCommand, "quit_x360")) {
        Msg("HL2U: enginehost: quit requested\n");
        wiiu::requestExit();
        return;
    }

    if (!V_stricmp(pszCommand, "gamemenucommand OpenGameMenu")) {
        enginehost::ActivateGameUI();
        return;
    }

    Msg("HL2U: enginehost: command '%s' is not implemented\n", pszCommand);
}

vgui::VPANEL BringUpVGui(IFileSystem* pFileSystem) {
    CreateInterfaceFn factory = Sys_GetFactoryThis();

    // Set by ConnectTier3Libraries during the group's Connect stage. vgui2's
    // *internal* g_pSurface and g_pIPanel - separate from these, and needed
    // by the first panel constructed (CVGui::PanelCreated) - are set by
    // CVGui::Connect, also the group's.
    if (!g_pVGui || !g_pVGuiPanel || !g_pVGuiSurface || !g_pVGuiSchemeManager) {
        Warning("HL2U: VGUI interfaces missing (ivgui=%p panel=%p surface=%p scheme=%p)\n",
                (void*)g_pVGui, (void*)g_pVGuiPanel,
                (void*)g_pVGuiSurface, (void*)g_pVGuiSchemeManager);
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

    // The embedded panel is what vgui *paints*; this is what vgui
    // *navigates*. They are separate settings, and only the first was ever
    // made - which is why no panel in this port has ever held key focus.
    // CInputSystem::CalculateNewKeyFocus() walks down from the input
    // context's root panel, and with no root there it returns NULL every
    // time; every button press then reached PostKeyMessage(), found no
    // focus, and deleted the message. Nothing logs that.
    g_pVGuiSurface->SetPanelForInput(pRoot->GetVPanel());

    Msg("HL2U: vgui up, root panel %dx%d\n", nWidth, nHeight);

    // Where every menu click, rollover and dialog-open sound comes from.
    //
    // vgui does not play sounds itself: Panel::PlayButtonReleasedSound and
    // friends call ISurface::PlaySound, which forwards to a function
    // pointer the host installs and does nothing at all when that pointer
    // is null (MatSystemSurface.cpp). In the engine it is VGui_PlaySound;
    // here it is the port mixer. Without this the menu is silent even
    // with a working sound device, and nothing anywhere says so.
    //
    // tier3's g_pMatSystemSurface, the pointer the engine uses. The static
    // factory cannot produce it - vguimatsurface registers only
    // VGUI_SURFACE_INTERFACE_VERSION and answers MatSystemSurface008 from its
    // own QueryInterface override - but the app system group's factory falls
    // back to QueryInterface, and ConnectTier3Libraries was handed that one.
    if (g_pMatSystemSurface) {
        g_pMatSystemSurface->InstallPlaySoundFunc(snd::VGuiPlaySound);
        Msg("HL2U: vgui sound hook installed\n");
    } else {
        Warning("HL2U: %s did not resolve; the menu will be silent\n",
                MAT_SYSTEM_SURFACE_INTERFACE_VERSION);
    }

    // Scheme drives fonts and colours. SourceScheme.res lives in the game
    // content, so this is expected to fail until content is mounted - report
    // it rather than treating it as fatal.
    vgui::HScheme scheme = g_pVGuiSchemeManager->LoadSchemeFromFile(
        "resource/SourceScheme.res", "SourceScheme");
    Msg("HL2U: LoadSchemeFromFile(resource/SourceScheme.res) -> %s\n",
        scheme ? "ok" : "FAILED (content not mounted?)");

    // The vgui bring-up panel: three overlapping rectangles and a line of
    // text, which is how the scheme, the font rasteriser and the surface's
    // draw path were first proved.
    //
    // Off now that the menu draws through the same path and says more.
    // Kept and gated rather than deleted, on the same reasoning as the
    // bring-up triangle: when vgui next paints nothing, this answers "is
    // the surface working at all" in one build, with no dependency on
    // scheme fonts, content, or input.
    static const bool kDrawVGuiTestPanel = false;
    if (kDrawVGuiTestPanel) {
        new CHL2UTestPanel(pRoot, scheme);
    }

    // The engine's panel layer tree, then Valve's gameui inside it.
    //
    // Order matters and is not obvious: gameui parents its CBasePanel into the
    // layer it gets back from IEngineVGui::GetPanel(PANEL_GAMEUIDLL) during
    // Initialize, so the layers have to exist before gameui starts. A layer
    // that is not there yet yields a panel parented to nothing, which lays out
    // at 0x0 and never draws - with nothing anywhere to say why.
    enginehost::CreatePanelLayers(nWidth, nHeight);
    enginehost::StartGameUI(pFileSystem);

    g_pVGui->Start();
    return pRoot->GetVPanel();
}

}

// Everything main() does after the platform layer is up. With core2main it
// runs on the engine thread (core 2); otherwise on the default thread.
static int HL2UMainBody(int argc, char** argv) {
    // HL2U: core2main - tier0's main-thread identity (ThreadInMainThread,
    // captured at static init on the default thread) is the engine thread's.
    if (wiiu::servantActive()) {
        DeclareCurrentThreadIsMainThread();
        ThreadSetDebugName("MainThrd");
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

    // The cvar system and the filesystem, as the base app system group - the
    // cvar system first in it, because CBaseFileSystem::Init() calls
    // ConVar_Register(), the first thing in the port to register ConVars in
    // bulk.
    wiiu::reportMemory("before filesystem");
    IFileSystem* pFileSystem = BringUpFileSystem();

    // Valve's engine start-up is the default boot path (CEngineAPI ->
    // RunListenServer -> CModAppSystemGroup -> Sys_InitGame -> Host_Init).
    // If sd:/wiiu/hl2u/hl2u_map.txt is missing or has no map token, boot
    // directly into the Half-Life 2 main menu. An explicit whole-word "legacy"
    // (or legacy-only harness tokens "uitest", "lookat", "phys") selects the
    // older standalone world renderer below.
    auto hasWholeWord = [](const char* pszHaystack, const char* pszWord) -> bool {
        if (!pszHaystack || !pszWord || !*pszWord) return false;
        const size_t nWordLen = strlen(pszWord);
        const char* psz = pszHaystack;
        while ((psz = Q_stristr(psz, pszWord)) != NULL) {
            const bool bStart = (psz == pszHaystack) || ((unsigned char)psz[-1] <= ' ');
            const bool bEnd = (psz[nWordLen] == 0) || ((unsigned char)psz[nWordLen] <= ' ');
            if (bStart && bEnd) return true;
            psz += nWordLen;
        }
        return false;
    };

    if (!pFileSystem) {
        const char* pszErr =
            "The SD card could not be read.\n\n"
            "Insert a FAT32 SD card that is not write-protected, with these\n"
#if defined(HL2U_GAME_PORTAL)
            "folders from the PC version of Portal on it:\n\n"
            "portal\tsd:/" HL2U_SD_DIR "/portal\n"
#else
            "folders from the PC version of Half-Life 2 (steam_legacy) on it:\n\n"
#endif
            "hl2\tsd:/" HL2U_SD_DIR "/hl2\n"
            "platform\tsd:/" HL2U_SD_DIR "/platform";
        HL2U_WriteFatalCrash("MissingSD", pszErr);
        gx2::DebugShowErrorScreen("SD CARD ERROR", pszErr);
        if (g_bBaseAppSystemsStarted) {
            HL2U_BaseAppSystemGroup()->Shutdown();
        }
        wiiu::shutdown();
        return 1;
    }

    if (pFileSystem) {
        char szMapFileBuf[512] = { 0 };
        bool bHasMapFile = false;
        if (const char* pszMount = WHBGetSdCardMountPath()) {
            char szMapPath[256];
            snprintf(szMapPath, sizeof(szMapPath), "%s/" HL2U_SD_DIR "/hl2u_map.txt", pszMount);
            if (FILE* fp = fopen(szMapPath, "rb")) {
                const size_t nRead = fread(szMapFileBuf, 1, sizeof(szMapFileBuf) - 1, fp);
                szMapFileBuf[nRead] = '\0';
                fclose(fp);
                bHasMapFile = true;
            }
        }
        const char* pszFile = szMapFileBuf;
        if ((unsigned char)pszFile[0] == 0xEF &&
            (unsigned char)pszFile[1] == 0xBB &&
            (unsigned char)pszFile[2] == 0xBF) {
            pszFile += 3;
        }

        const bool bWantLegacy = bHasMapFile &&
            (hasWholeWord(pszFile, "legacy") ||
             hasWholeWord(pszFile, "uitest") ||
             hasWholeWord(pszFile, "lookat") ||
             hasWholeWord(pszFile, "phys"));

        if (!bWantLegacy) {
            // Pre-flight check: verify Half-Life 2's core VPKs and platform/
            // tree are actually mounted before handing off to Host_Init (which
            // otherwise exits to the Wii U Menu via Sys_Error with no message
            // on the TV or GamePad).
#if defined(HL2U_GAME_PORTAL)
            // Only hl2_misc_dir.vpk has this one: Portal has its own surfaceproperties_manifest.txt.
            const bool bHasHl2Misc = pFileSystem->FileExists("particles/train_steam.pcf", "GAME");
#else
            const bool bHasHl2Misc = pFileSystem->FileExists("scripts/surfaceproperties_manifest.txt", "GAME");
#endif
#if defined(HL2U_GAME_PORTAL)
            const bool bHasHl2Pak  = pFileSystem->FileExists("scripts/weapon_portalgun.txt", "GAME");
#else
            const bool bHasHl2Pak  = pFileSystem->FileExists("scenes/scenes.image", "GAME");
#endif
            const bool bHasPlat    = pFileSystem->FileExists("resource/SourceSchemeBase.res", "GAME");
            if (!bHasHl2Misc || !bHasHl2Pak || !bHasPlat) {
                char szMissing[768];
#if defined(HL2U_GAME_PORTAL)
                V_snprintf(szMissing, sizeof(szMissing),
                    "Some Portal files are not on the SD card.\n\n"
                    "Portal files\tsd:/" HL2U_SD_DIR "/portal/portal_pak_*.vpk\t%s\n"
                    "Half-Life 2 base files\tsd:/" HL2U_SD_DIR "/hl2/hl2_misc_*.vpk\t%s\n"
                    "Platform files\tsd:/" HL2U_SD_DIR "/platform\t%s\n\n"
                    "Copy the whole portal, hl2 and platform folders from Portal on your PC.",
                    bHasHl2Pak  ? "Found" : "Missing",
                    bHasHl2Misc ? "Found" : "Missing",
                    bHasPlat    ? "Found" : "Missing");
#else
                V_snprintf(szMissing, sizeof(szMissing),
                    "Some Half-Life 2 files are not on the SD card.\n\n"
                    "Half-Life 2 base files\tsd:/" HL2U_SD_DIR "/hl2/hl2_misc_*.vpk\t%s\n"
                    "Half-Life 2 scenes\tsd:/" HL2U_SD_DIR "/hl2/hl2_pak_*.vpk\t%s\n"
                    "Platform files\tsd:/" HL2U_SD_DIR "/platform\t%s\n\n"
                    "Copy the whole hl2 and platform folders from Half-Life 2 on your PC.\n"
                    "In Steam, choose the steam_legacy beta first.",
                    bHasHl2Misc ? "Found" : "Missing",
                    bHasHl2Pak  ? "Found" : "Missing",
                    bHasPlat    ? "Found" : "Missing");
#endif
                Warning("HL2U: %s\n", szMissing);
                HL2U_WriteFatalCrash("MissingAssets", szMissing);
                gx2::DebugShowErrorScreen("FILES MISSING", szMissing);
                if (g_bBaseAppSystemsStarted) {
                    HL2U_BaseAppSystemGroup()->Shutdown();
                }
                wiiu::shutdown();
                return 1;
            }

#if defined( HL2U_GAME_EP1 ) || defined( HL2U_GAME_EP2 )
            // The episode's own two halves: its loose maps and its VPK. The
            // check above passes on Half-Life 2's files alone.
#if defined( HL2U_GAME_EP2 )
            const char* pszEpName = "Episode Two";
            const char* pszEpDir = "ep2";
            const bool bHasEpMaps = pFileSystem->FileExists("maps/ep2_outland_01.bsp", "GAME");
            const bool bHasEpPak  = pFileSystem->FileExists("models/hunter.mdl", "GAME");
            const bool bHasEp1Pak = pFileSystem->FileExists("models/ep1_combine_wall.mdl", "GAME");
#else
            const char* pszEpName = "Episode One";
            const char* pszEpDir = "episodic";
            const bool bHasEpMaps = pFileSystem->FileExists("maps/ep1_citadel_00.bsp", "GAME");
            const bool bHasEpPak  = pFileSystem->FileExists("models/ep1_combine_wall.mdl", "GAME");
            const bool bHasEp1Pak = bHasEpPak;
#endif
            if (!bHasEpMaps || !bHasEpPak || !bHasEp1Pak) {
                char szMissing[768];
                V_snprintf(szMissing, sizeof(szMissing),
                    "Some Half-Life 2: %s files are not on the SD card.\n\n"
                    "%s maps\tsd:/wiiu/hl2u/%s/maps\t%s\n"
                    "%s models\tsd:/wiiu/hl2u/%s/*.vpk\t%s\n"
                    "Episode One models\tsd:/wiiu/hl2u/episodic/*.vpk\t%s\n\n"
                    "Copy the hl2, episodic, ep2 and platform folders from Steam's\n"
                    "Half-Life 2 folder. Episode Two needs all four.",
                    pszEpName,
                    pszEpName, pszEpDir, bHasEpMaps ? "Found" : "Missing",
                    pszEpName, pszEpDir, bHasEpPak ? "Found" : "Missing",
                    bHasEp1Pak ? "Found" : "Missing");
                Warning("HL2U: %s\n", szMissing);
                HL2U_WriteFatalCrash("MissingAssets", szMissing);
                gx2::DebugShowErrorScreen("FILES MISSING", szMissing);
                if (g_bBaseAppSystemsStarted) {
                    HL2U_BaseAppSystemGroup()->Shutdown();
                }
                wiiu::shutdown();
                return 1;
            }
#endif

            Msg("HL2U: engine: hl2u_map.txt = '%s'\n", bHasMapFile ? pszFile : "<absent>");

            char szMap[64] = { 0 };
            const char* pszTok = pszFile;
            while (*pszTok && (unsigned char)*pszTok <= ' ') {
                ++pszTok;
            }
            V_strncpy(szMap, pszTok, sizeof(szMap));
            for (char* p = szMap; *p; ++p) {
                if ((unsigned char)*p <= ' ') { *p = 0; break; }
            }

            static const char* const kOptionKeywords[] = {
                "engine", "enginepark", "debug", "qms", "htm",
                "core2main", "coremove", "nodim", "gputest", "nogputest",
                "padscript", "cmdscript", "rcon", "norcon",
                "sdlog", "nosdlog", "nowatchdog", "nocrashhandler",
                "fscore0"
            };
            bool bFirstIsOption = (szMap[0] == 0);
            for (size_t i = 0; !bFirstIsOption && i < sizeof(kOptionKeywords) / sizeof(kOptionKeywords[0]); ++i) {
                if (!Q_stricmp(szMap, kOptionKeywords[i])) {
                    bFirstIsOption = true;
                }
            }

            if (const char* pszScript = Q_stristr(pszFile, "padscript ")) {
                char szScript[64] = { 0 };
                V_strncpy(szScript, pszScript + 10, sizeof(szScript));
                for (char* p = szScript; *p; ++p) {
                    if ((unsigned char)*p <= ' ') { *p = 0; break; }
                }
                HL2U_LoadPadScript(szScript);
            }
            if (const char* pszScript = Q_stristr(pszFile, "cmdscript ")) {
                char szScript[64] = { 0 };
                V_strncpy(szScript, pszScript + 10, sizeof(szScript));
                for (char* p = szScript; *p; ++p) {
                    if ((unsigned char)*p <= ' ') { *p = 0; break; }
                }
                HL2U_LoadCmdScript(szScript);
            }
            if (hasWholeWord(pszFile, "debug")) {
                CommandLine()->AppendParm("+hl2u_debug_overlay", "1");
            }
            if (hasWholeWord(pszFile, "qms")) {
                CommandLine()->AppendParm("-hl2u_qms", "");
            }
            if (hasWholeWord(pszFile, "htm")) {
                CommandLine()->AppendParm("+host_thread_mode", "1");
            }
            if (wiiu::servantActive()) {
                CommandLine()->AppendParm("-hl2u_core2main", "");
            }
            if (Q_stristr(pszFile, "cmdscript ") || Q_stristr(pszFile, "padscript ") ||
                hasWholeWord(pszFile, "nodim")) {
                wiiu::holdPowerForTestRun("hl2u_map.txt");
            }
            if (hasWholeWord(pszFile, "nogputest")) {
                CommandLine()->AppendParm("-hl2u_nogputest", "");
            } else if (hasWholeWord(pszFile, "gputest")) {
                CommandLine()->AppendParm("-hl2u_gputest", "");
            }

            const int nRet = HL2U_RunEngine(hasWholeWord(pszFile, "enginepark"),
                                            bFirstIsOption ? "" : szMap);
            if (g_bBaseAppSystemsStarted) {
                HL2U_BaseAppSystemGroup()->Shutdown();
            }
            wiiu::shutdown();
            return nRet;
        }
    }

    // Sound, as soon as there is a filesystem for it to read from.
    //
    // Before the material system on purpose: AX is a separate piece of
    // hardware from GX2 and nothing about it depends on the renderer, so
    // bringing it up first keeps a failure here unambiguously an audio
    // failure. It is also what lets a sound play during the level load
    // that follows.
    snd::Init(pFileSystem);

    // World bring-up, phase 0: prove the BSP byteswap before anything depends
    // on it. This reads a header and a single lump; it loads nothing and
    // renders nothing.
    //
    // Runs here, before the material system, because it needs only the
    // filesystem - so a fault in it is unambiguously a BSP fault rather than
    // something that happened to surface after the device came up.
    //
    // There is no usable command line on this platform - the Homebrew Launcher
    // passes a path and nothing else - so the default has to do something
    // useful unaided: list what is on the card and probe the smallest map.
    // That is also the map docs/WORLD.md section 11 says to start from.
    // -bspprobe <mapname> overrides it under Cemu, where a command line exists.
    if (pFileSystem) {
        const char* pszProbeMap = CommandLine()->ParmValue("-bspprobe",
                                                           (const char*)nullptr);

        // On hardware there is no command line at all, so the map also comes
        // from a one-line file on the card: sd:/wiiu/hl2u/hl2u_map.txt holding
        // a bare map name. That is the only way to change map without a
        // rebuild on this platform, and it is worth having well before there
        // is a menu to do it from.
        //
        // The file is "<mapname> [nocull] [freeze]". Two extra words rather
        // than two more files: the culling A/B in docs/WORLD.md section 7 needs
        // the same build run twice with one flag different and the camera at a
        // repeatable pose, and on this platform the only way to change either
        // without a rebuild is a file on the card.
        char szFromFile[128] = { 0 };
        if (!pszProbeMap) {
            CUtlBuffer buf(0, 0, CUtlBuffer::TEXT_BUFFER);
            if (pFileSystem->ReadFile("hl2u_map.txt", "GAME", buf)) {
                const char* pszRaw = (const char*)buf.Base();

                // Skip a UTF-8 BOM. Every Windows text editor and PowerShell's
                // own -Encoding utf8 writes one, and it is invisible: the file
                // reads as "d2_coast_01" and the map name becomes three bytes
                // of nothing followed by d2_coast_01, so the open fails and
                // the port silently falls back to the smallest map on the
                // card. That cost a full run to spot.
                if ((unsigned char)pszRaw[0] == 0xEF &&
                    (unsigned char)pszRaw[1] == 0xBB &&
                    (unsigned char)pszRaw[2] == 0xBF) {
                    pszRaw += 3;
                }

                V_strncpy(szFromFile, pszRaw, sizeof(szFromFile));

                if (Q_stristr(szFromFile, "nofrustum")) {
                    world::SetFrustumCullEnabled(false);
                    Msg("HL2U: bsp: frustum culling DISABLED (reference)\n");
                }
                if (Q_stristr(szFromFile, "nopvs")) {
                    world::SetPvsEnabled(false);
                    Msg("HL2U: bsp: PVS DISABLED\n");
                }
                if (const char* pszProbe = Q_stristr(szFromFile, "boneprobe ")) {
                    const float flUnits = (float)atof(pszProbe + 10);
                    world::SetBoneProbe(flUnits);
                    Msg("HL2U: bsp: bone probe %.1f units on table slot 0\n",
                        flUnits);
                }
                // "slotprobe <slot> <units>" - boneprobe on any slot. Parsed
                // after boneprobe so the more specific word wins if both are
                // present.
                if (const char* pszSlotProbe =
                        Q_stristr(szFromFile, "slotprobe ")) {
                    const char* p = pszSlotProbe + 10;
                    const int nSlot = atoi(p);
                    while (*p && (unsigned char)*p > ' ') ++p;
                    while (*p && (unsigned char)*p <= ' ') ++p;
                    const float flUnits = (float)atof(p);
                    world::SetSlotProbe(nSlot, flUnits);
                    Msg("HL2U: bsp: slot probe %.1f units on table slot %d\n",
                        flUnits, nSlot);
                }
                if (const char* pszForce = Q_stristr(szFromFile, "forceslot ")) {
                    const int nSlot = atoi(pszForce + 10);
                    world::SetForceSlot(nSlot);
                    Msg("HL2U: bsp: FORCED bone slot %d on every vertex\n",
                        nSlot);
                }
                if (Q_stristr(szFromFile, "nopose")) {
                    world::SetPoseEnabled(false);
                    Msg("HL2U: bsp: idle posing DISABLED (bind pose)\n");
                }
                if (Q_stristr(szFromFile, "noanim")) {
                    world::SetAnimateEnabled(false);
                    Msg("HL2U: bsp: animation FROZEN at cycle 0\n");
                }
                if (Q_stristr(szFromFile, "dumppose")) {
                    world::SetDumpPose(true);
                    Msg("HL2U: bsp: cycle-0 skeleton dump ENABLED\n");
                }
                {
                    const bool bFlatB = Q_stristr(szFromFile, "flatbones") != NULL;
                    const bool bFlatW = Q_stristr(szFromFile, "flatweights") != NULL;
                    if (bFlatB || bFlatW) {
                        world::SetFlatSkin(bFlatB, bFlatW);
                        Msg("HL2U: bsp: FLAT skin - bones %s, weights %s\n",
                            bFlatB ? "slot 0" : "real", bFlatW ? "1,0" : "real");
                    }
                }
                if (Q_stristr(szFromFile, "dumpskin")) {
                    world::SetDumpSkin(true);
                    world::SetSkinCensus(true);
                    Msg("HL2U: bsp: bone slot dump ENABLED\n");
                }
                if (Q_stristr(szFromFile, "noskin")) {
                    world::SetSkinningEnabled(false);
                    Msg("HL2U: bsp: skinning DISABLED (rigid reference)\n");
                }
                if (Q_stristr(szFromFile, "nosky3d")) {
                    world::SetSky3DEnabled(false);
                    Msg("HL2U: bsp: 3D skybox pass DISABLED\n");
                }
                if (Q_stristr(szFromFile, "freeze")) {
                    world::SetCameraFrozen(true);
                    Msg("HL2U: bsp: camera frozen\n");
                }
                if (const char* pszLook = Q_stristr(szFromFile, "lookat ")) {
                    V_strncpy(g_szLookAtProp, pszLook + 7, sizeof(g_szLookAtProp));
                    // The keyword takes one word; stop at the next separator.
                    for (char* q = g_szLookAtProp; *q; ++q) {
                        if ((unsigned char)*q <= ' ') { *q = 0; break; }
                    }
                    Msg("HL2U: bsp: lookat '%s'\n", g_szLookAtProp);
                }
                // "physics" / "physicsall" / "physslow <n>": the vphysics
                // smoke test (docs/PHYSICS.md).
                if (Q_stristr(szFromFile, "physics")) {
                    const char* pszSlow = Q_stristr(szFromFile, "physslow ");
                    physics::SetSmokeTest(true,
                        Q_stristr(szFromFile, "physicsall") != NULL,
                        pszSlow ? atoi(pszSlow + 9) : 1);
                    Msg("HL2U: bsp: physics smoke test ARMED\n");
                }
                if (Q_stristr(szFromFile, "uitest")) {
                    g_bUiSelfTest = true;
                    Msg("HL2U: bsp: menu self-test ARMED\n");
                }
                if (Q_stristr(szFromFile, "vguimessages")) {
                    // vgui's own message trace, which prints every message as
                    // it is dispatched. CVGui reads this parm in Init(), which
                    // has not run yet - the main app system group starts
                    // below. (One reason it is a separate group from the
                    // filesystem's: appsystem_group.cpp.)
                    CommandLine()->AppendParm("-vguimessages", "");
                    Msg("HL2U: bsp: vgui message trace ON\n");
                }

                // The map name is the first token.
                for (char* p = szFromFile; *p; ++p) {
                    if (*p == '\r' || *p == '\n' || *p == ' ' || *p == '\t') {
                        *p = '\0';
                        break;
                    }
                }
                if (szFromFile[0]) {
                    Msg("HL2U: bsp: map from hl2u_map.txt = '%s'\n", szFromFile);
                    pszProbeMap = szFromFile;
                }
            }
        }

        char szSmallest[64] = { 0 };
        if (!pszProbeMap) {
            world::BspListMaps(pFileSystem, 20, szSmallest, sizeof(szSmallest));
            if (szSmallest[0]) {
                pszProbeMap = szSmallest;
            }
        }
        if (pszProbeMap) {
            world::BspProbe(pFileSystem, pszProbeMap);

            // Phase 1: read it into Valve's worldbrushdata_t and check the
            // result structurally. Nothing renders from this yet - the
            // materials it needs are Phase 2 and the draw is Phase 4.
            if (world::LoadBsp(pFileSystem, pszProbeMap)) {
                world::BspValidateWorld();

                // Before gameui starts, so the first menu it builds is the
                // right one: a background map means the main menu, anything
                // else means the in-game menu with Resume and Disconnect.
                enginehost::SetLoadedMap(pszProbeMap, IsBackgroundMap(pszProbeMap));
            }
        }
    }

    IMaterialSystem* pMaterialSystem = nullptr;
    vgui::VPANEL vguiRoot = 0;
    if (pFileSystem) {
        // Null unless the device actually came up, so the render loop below
        // falls back to the platform clear rather than driving a dead device.
        wiiu::reportMemory("before material system");

        // Connect and Init for input, materials, vguimatsurface and vgui2
        // (and, in a -DHL2U_FULL_ENGINE=ON image, datacache, studiorender and
        // vphysics): the main app system group, parented to the base group.
        // What the material system needs after Init is BringUpMaterialSystem;
        // what vgui needs after it is BringUpVGui.
        CAppSystemGroup* pGroup = HL2U_AppSystemGroup();
        g_bAppSystemsStarted = true;
        pGroup->Startup();
        const bool bGroupUp = pGroup->GetErrorStage() == CAppSystemGroup::NONE;
        if (!bGroupUp) {
            // The group has already named the system and the stage.
            Warning("HL2U: main app system group failed to start\n");
        }
        Msg("HL2U: app system group %s: g_pMatSystemSurface=%p g_pInputSystem=%p "
            "g_pDataCache=%p g_pMDLCache=%p g_pStudioRender=%p g_pPhysicsCollision=%p\n",
            bGroupUp ? "up" : "FAILED", (void*)g_pMatSystemSurface,
            (void*)g_pInputSystem, (void*)g_pDataCache, (void*)g_pMDLCache,
            (void*)g_pStudioRender, (void*)g_pPhysicsCollision);

        if (bGroupUp) {
            pMaterialSystem = BringUpMaterialSystem(pFileSystem);
        }
        wiiu::reportMemory("after material system (dynamic mesh allocated)");
        if (pMaterialSystem) {
            vguiRoot = BringUpVGui(pFileSystem);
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
            // First choice carries a $detail texture, which is the most common
            // option on world materials in the game - so the surface the test
            // scene shows exercises the combo most of a real level would use.
            // $detailscale 6.783, $detailblendfactor 0.8.
            "plaster/plasterwallpaper006a_c17",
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

    // The same model shader with a cubemap reflection - $envmap is on 44.4% of
    // the game's VertexLitGeneric materials, the most common option they carry.
    //
    // Deliberately a separate material from the one the skinned tests use.
    // $envmap selects static combo 1 and skinning selects a dynamic combo, and
    // there is no program registered at (static 1, dynamic >= 1) - a material
    // that was both reflective and skinned would resolve to the magenta marker.
    // That hole is real and worth seeing on its own terms rather than through a
    // test that quietly triggers it.
    IMaterial* pEnvMapMaterial = nullptr;
    if (pMaterialSystem) {
        KeyValues* pVMT = new KeyValues("VertexLitGeneric");
        pVMT->SetString("$basetexture", "brick/brickwall003a");
        pVMT->SetString("$envmap", "engine/defaultcubemap");
        pVMT->SetString("$envmaptint", "[1 1 1]");
        pEnvMapMaterial = pMaterialSystem->CreateMaterial("__hl2u_envmap", pVMT);
        if (pEnvMapMaterial) {
            pEnvMapMaterial->IncrementReferenceCount();
            Msg("HL2U: envmap material shader = %s\n",
                pEnvMapMaterial->GetShaderName());
        }
    }

    // A model material. VertexLitGeneric is what every prop in the game names.
    IMaterial* pModelMaterial = nullptr;
    if (pMaterialSystem) {
        KeyValues* pVMT = new KeyValues("VertexLitGeneric");
        pVMT->SetString("$basetexture", "brick/brickwall003a");
        pModelMaterial = pMaterialSystem->CreateMaterial("__hl2u_model", pVMT);
        Msg("HL2U: model material shader = %s\n",
            pModelMaterial ? pModelMaterial->GetShaderName() : "none");
    }

    // An alpha-tested material over a generated texture.
    IMaterial* pAlphaTestMaterial = nullptr;
    IMaterial* pTranslucentMaterial = nullptr;
    if (pMaterialSystem) {
        // Force a real cubemap through the load path. Every reflective surface
        // in the game samples one, and until now only the first of its six
        // faces was ever written.
        //
        // This is a load probe, not a reflection test: it proves the six faces
        // are uploaded and land in the right slices, which is what the
        // addressing arithmetic can be checked against. Whether they are in
        // the right ORDER and orientation cannot be seen until something
        // samples a cubemap, which needs a pixel shader built on the CUBE
        // instruction - the opcode is in the assembler's table, so the path
        // exists, but it is not written yet.
        {
            static const char* const kCubemaps[] = {
                "engine/defaultcubemap",
                "editor/cubemap",
                "skybox/sky_day01_01",
            };
            for (int i = 0; i < (int)(sizeof(kCubemaps) / sizeof(kCubemaps[0])); ++i) {
                ITexture* pCube = pMaterialSystem->FindTexture(
                    kCubemaps[i], TEXTURE_GROUP_CUBE_MAP, false);
                if (pCube && !pCube->IsError()) {
                    Msg("HL2U: cubemap '%s' loaded: %dx%d, %s\n", kCubemaps[i],
                        pCube->GetActualWidth(), pCube->GetActualHeight(),
                        pCube->IsCubeMap() ? "is a cubemap" : "NOT a cubemap");
                    pCube->IncrementReferenceCount();
                } else {
                    Msg("HL2U: cubemap '%s' not found\n", kCubemaps[i]);
                }
            }
        }

        // Which shader each of the game's material types actually resolves to.
        // A material naming a shader the port does not provide becomes the
        // error material, so this is the difference between a surface that
        // renders wrong and one that renders magenta. Names taken from the
        // content itself via tools/vmt_shader_census.py, not from memory.
        {
            static const char* const kProbe[] = {
                "skybox/sky_day03_06b_hdrup",       // sky            2.5%
                "decals/metal/shot5",               // decalmodulate  1.1%
                "vgui/screens/vgui_overlay",        // modulate       0.3%
                "overlays/shorewave002a",           // unlittwotexture 1.3%
                "dev/ocean",                        // water          0.9%
                "nature/water_dx70",                // water fallback chain
            };
            for (int i = 0; i < (int)(sizeof(kProbe) / sizeof(kProbe[0])); ++i) {
                IMaterial* pMat = pMaterialSystem->FindMaterial(
                    kProbe[i], TEXTURE_GROUP_OTHER, true);
                if (pMat) {
                    Msg("HL2U: [shader probe] %-32s -> %s%s\n",
                        kProbe[i], pMat->GetShaderName(),
                        pMat->IsErrorMaterial() ? "  (ERROR MATERIAL)" : "");
                }
            }
        }

        ITexture* pAlphaTex = pMaterialSystem->CreateProceduralTexture(
            "__hl2u_alphapattern", TEXTURE_GROUP_OTHER, 64, 64,
            IMAGE_FORMAT_RGBA8888,
            TEXTUREFLAGS_CLAMPS | TEXTUREFLAGS_CLAMPT | TEXTUREFLAGS_NOMIP |
            TEXTUREFLAGS_NOLOD | TEXTUREFLAGS_PROCEDURAL |
            TEXTUREFLAGS_SINGLECOPY);

        if (pAlphaTex) {
            pAlphaTex->SetTextureRegenerator(&g_AlphaPattern);
            pAlphaTex->Download();

            KeyValues* pVMT = new KeyValues("LightmappedGeneric");
            pVMT->SetString("$basetexture", "__hl2u_alphapattern");
            pVMT->SetInt("$alphatest", 1);
            pVMT->SetFloat("$alphatestreference", 0.5f);
            pAlphaTestMaterial =
                pMaterialSystem->CreateMaterial("__hl2u_alphatest", pVMT);
            Msg("HL2U: alpha test material shader = %s\n",
                pAlphaTestMaterial ? pAlphaTestMaterial->GetShaderName() : "none");

            // The same texture, blended instead of tested. Drawn in front of
            // the cube rather than beside it: translucency is about what shows
            // through, so a translucent surface with nothing behind it proves
            // nothing. Depth writes are off for it, which is what stops it
            // from hiding the cube it is meant to reveal.
            KeyValues* pBlendVMT = new KeyValues("LightmappedGeneric");
            pBlendVMT->SetString("$basetexture", "__hl2u_alphapattern");
            pBlendVMT->SetInt("$translucent", 1);
            pTranslucentMaterial =
                pMaterialSystem->CreateMaterial("__hl2u_translucent", pBlendVMT);
            Msg("HL2U: translucent material shader = %s\n",
                pTranslucentMaterial ? pTranslucentMaterial->GetShaderName() : "none");
        } else {
            Warning("HL2U: could not create the alpha pattern texture\n");
        }
    }

    // A blended material, built in code.
    //
    // No stock HL2 VMT is guaranteed to be present and name two textures we can
    // rely on, and the point here is the shader rather than the content, so the
    // pairing is chosen rather than discovered. Both names are ordinary HL2
    // materials; if either fails to load the shader binds white for it, which
    // shows up as one half of the quad going flat rather than as nothing.
    IMaterial* pBlendMaterial = nullptr;
    if (pMaterialSystem) {
        KeyValues* pVMT = new KeyValues("WorldVertexTransition");
        pVMT->SetString("$basetexture", "brick/brickwall003a");
        pVMT->SetString("$basetexture2", "concrete/concretefloor001a");
        pBlendMaterial = pMaterialSystem->CreateMaterial("__hl2u_blend", pVMT);
        Msg("HL2U: blend material shader = %s\n",
            pBlendMaterial ? pBlendMaterial->GetShaderName() : "none");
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
    //
    // Skipped once a world is loaded. BeginLightmapAllocation *resets* the
    // packer, so whichever allocation runs last owns the pages - the world's
    // and this one cannot both be live, and the world's is the real thing.
    if (pMaterialSystem && pCubeMaterial && !world::WorldBrush()) {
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

            // Convert the rectangle to page-relative texture coordinates for
            // the cube to sample. The page is wider than the lightmap - the
            // packer fits many of them side by side - so this is not 0..1.
            int nPageW = 0, nPageH = 0;
            pMaterialSystem->GetLightmapPageSize(nPageID, &nPageW, &nPageH);
            if (nPageW > 0 && nPageH > 0) {
                g_nLightmapPage = nPageID;
                g_flLightmapU0 = (float)nOffset[0] / (float)nPageW;
                g_flLightmapV0 = (float)nOffset[1] / (float)nPageH;
                g_flLightmapU1 = (float)(nOffset[0] + kLightmapSize) / (float)nPageW;
                g_flLightmapV1 = (float)(nOffset[1] + kLightmapSize) / (float)nPageH;
                Msg("HL2U: lightmap page %d is %dx%d, rect u %f..%f v %f..%f\n",
                    nPageID, nPageW, nPageH,
                    g_flLightmapU0, g_flLightmapU1,
                    g_flLightmapV0, g_flLightmapV1);
            }
            Msg("HL2U: lightmap page %d updated (%dx%d)\n",
                nPageID, kLightmapSize, kLightmapSize);
        } else {
            Warning("HL2U: no lightmap page for sort id %d\n", nSortID);
        }
    }

    // Phase 2 and 3 for the map loaded above, now that there is a material
    // system to resolve materials and allocate lightmap pages against.
    //
    // After the test allocation above rather than instead of it, so the two
    // stay independent - with no map on the card the test path still exercises
    // the same plumbing. The world's allocation supersedes the test one, which
    // is why this order and not the other.
    //
    // No texture reload here: the whole-image ReloadTextures a few lines down
    // covers it, and doing it twice at boot costs seconds.
    FinishMapLoad(pFileSystem, pMaterialSystem, false);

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
        // Skinning A/B (see DrawSkinnedBar).
        //
        // Every animated quantity in the scene is frozen and the moving bone is
        // square-waved between two angles, so any pixel that differs between
        // two captures taken at different times belongs to the part of the bar
        // that bone drives - and nothing else can contribute a difference.
        //
        // That is what makes the comparison mean something. The bar has one
        // segment per bone and only bone 1 rotates, so a correct per-vertex
        // matrix lookup changes the upper segment and leaves the lower one
        // untouched. A shader that ignored the bone index would transform every
        // vertex by the same matrix and move both segments together, which the
        // "lower segment unchanged" half of the test catches and which simply
        // looking at the bar would not.
        // Off: the bone sweeps smoothly and the rest of the scene animates.
        // Turn it on to re-run the comparison described above.
        static const bool kSkinningABTest = false;
        static const uint32_t kABPoseFrames = 120;  // ~2s per pose at 60Hz

        const bool bBentPose =
            kSkinningABTest && ((frame / kABPoseFrames) & 1u) != 0;

        const float t = kSkinningABTest ? 120.0f
                                        : static_cast<float>(frame) * 0.5f;

        const QAngle spin(0.0f, fmodf(t, 360.0f), 0.0f);
        const Vector axis(1.0f, 0.0f, 0.0f);
        Vector rotated;
        VectorRotate(axis, spin, rotated);

        const Vector color = (rotated + Vector(1.0f, 1.0f, 1.0f)) * 0.5f;

        // One input poll per frame, through IInputSystem - the same door vgui
        // and the client DLL read from. It has to happen before anything
        // consumes input, which now includes the world camera.
        if (g_pInputSystem) {
            g_pInputSystem->PollInputState();
        }

        // Stage trace, armed with the self-test and confined to the frames
        // around a scripted press. A hang inside the vgui frame and a hang
        // inside the world draw look identical from outside - the log simply
        // stops - and this is what tells them apart.
        const bool bTrace = g_bUiSelfTest && frame >= 118 && frame <= 132;
        auto HL2U_TRACE = [&](const char* pszStage) { if (bTrace) { Msg("HL2U: trace %u %s\n", frame, pszStage); } };

        HL2U_TRACE("poll done");

        // Scripted input, when armed. Has to land after PollInputState (which
        // clears the queue) and before anything reads it.
        RunUiSelfTest(frame);
        HL2U_TRACE("selftest done");

        // gameui's own frame. Advances its animations and its notion of what
        // should be visible, and decays the vgui navigation latches.
        enginehost::RunFrame();

        // START toggles the menu. This is the one binding handled outside
        // vgui: it has to work while the menu is hidden, and a hidden panel
        // receives nothing.
        if (g_pInputSystem) {
            const int nEvents = g_pInputSystem->GetEventCount();
            const InputEvent_t* pEvents = g_pInputSystem->GetEventData();
            for (int i = 0; i < nEvents; ++i) {
                if (pEvents[i].m_nType != IE_ButtonPressed) continue;

                // The first few presses, reported with the one fact that
                // decides whether they can possibly do anything.
                //
                // "The pad is read" and "vgui acts on it" are different
                // claims, and the port has only ever proved the first one
                // from a log line. vgui delivers a key press to the panel
                // holding keyboard focus and to nothing else
                // (CInputSystem::PostKeyMessage), so a null focus silently
                // discards every press while the menu still draws, animates
                // and highlights - indistinguishable from a dead controller
                // unless the focus is named. Cheap, and it stops after a
                // handful of presses.
                static int s_nPressesLogged = 0;
                if (s_nPressesLogged < 8) {
                    ++s_nPressesLogged;
                    vgui::VPANEL hFocus = vgui::input()
                        ? vgui::input()->GetFocus() : 0;
                    Msg("HL2U: input: press code %d -> vgui focus '%s'%s\n",
                        (int)pEvents[i].m_nData2,
                        (hFocus && g_pVGuiPanel)
                            ? g_pVGuiPanel->GetName(hFocus) : "(none)",
                        enginehost::IsGameUIVisible() ? "" : " [menu hidden]");
                }

                if (pEvents[i].m_nData2 != KEY_XBUTTON_START) continue;
                if (enginehost::IsGameUIVisible()) {
                    enginehost::HideGameUI();
                } else {
                    enginehost::ActivateGameUI();
                }
                break;
            }
        }

        // Console commands gameui issued this frame. Drained here and not
        // where they were issued: a map change frees and reallocates
        // everything the renderer holds, and the material system has no frame
        // open at this point. See engine_host.h and ChangeMap.
        while (const char* pszCommand = enginehost::NextCommand()) {
            char szCommand[256];
            V_strncpy(szCommand, pszCommand, sizeof(szCommand));
            enginehost::PopCommand();
            RunEngineCommand(pFileSystem, pMaterialSystem, szCommand);
        }

        HL2U_TRACE("map request done");

        const double flFrameT0 = Plat_FloatTime();
        wiiu::beginFrame();
        const double flAfterPlatformBegin = Plat_FloatTime();
        g_FrameProfile.m_flPlatformBegin += flAfterPlatformBegin - flFrameT0;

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
                const double flAfterClear = Plat_FloatTime();
                g_FrameProfile.m_flClear += flAfterClear - flAfterPlatformBegin;

                // Fog, set per frame the way the engine does at the start of a
                // view. Latte has no fixed-function fog, so this is state the
                // backend hands to the shaders as constants and the microcode
                // does the blend - see CommitFog in shaderapiwiiu.cpp.
                //
                // The range is deliberately tight around the test geometry: the
                // cube sits 400 units out and is 120 across, so a 300..520 ramp
                // puts its near face nearly clear and its far face nearly gone.
                // Fog that only reached the far clip plane would be indistinct
                // from no fog at all in a screenshot.
                //
                // The fog colour matches nothing else on screen, so a surface
                // that is fogged is obvious and one that is not is equally so.
                //
                // Only for the test scene. This range is tuned to a cube 400
                // units away; a world is thousands of units across, so every
                // surface past 520 units comes out solid fog green. That is
                // exactly what the first world frame looked like - the
                // pavement under the camera was correct and everything beyond
                // it was a flat green wall.
                if (!world::WorldBrush()) {
                    pRC->FogMode(MATERIAL_FOG_LINEAR);
                    pRC->FogStart(300.0f);
                    pRC->FogEnd(520.0f);
                    pRC->FogColor3f(0.10f, 0.45f, 0.30f);
                } else {
                    // The map's own fog. This used to be FOG_NONE, which is
                    // why nothing in any level has ever been fogged: the
                    // backend and every world shader support linear fog and
                    // always have, and no code read fogstart/fogend/fogcolor
                    // off the map's env_fog_controller to drive them.
                    world::ApplyWorldFog(pRC);
                }

                // First real geometry in the port. Drawn after the clear and
                // before vgui, straight into the TV pass the material system
                // opened in BeginFrame.
                // Spun through the same angle that drives the clear colour,
                // so one glance says whether the uniform upload is live: a
                // still triangle over a changing background means the
                // constants are not reaching the GPU.
                // The bring-up draws go straight to GX2, bypassing the
                // material system entirely, and they are the only test that
                // isolates the GPU path from Source. That made them essential
                // through M1 and makes them noise now that six material-system
                // objects are competing for the same screen.
                //
                // Kept and gated rather than deleted: when the material path
                // next produces nothing, being able to turn these back on
                // answers "is the GPU working at all" in one build.
                if (bDebugTriangle && kDrawBringUpGeometry) {
                    const float flSpin = DEG2RAD(fmodf(t, 360.0f));
                    gx2::DebugDrawTriangle(flSpin);
                    gx2::DebugDrawTexturedQuad(flSpin);
                }

                // With a map loaded the world owns the frame; the test
                // scene is built in camera space at the origin and would be
                // buried inside the level.
                const bool bDrawTestScene = !world::WorldBrush();

                // The world, first and on its own.
                //
                // When a map is loaded it owns the frame: the test scene's
                // geometry sits at the origin in camera space and would be
                // buried inside the level, and its lightmap page was never
                // allocated (the world's allocation supersedes it). Drawing
                // both would make "is the world right" impossible to answer
                // by looking.
                if (world::WorldBrush()) {
                    // The menu owns the GamePad while it is up. Driving the
                    // camera from the same stick that is walking the menu
                    // would make both look broken.
                    if (!enginehost::IsGameUIVisible()) {
                        world::UpdateCamera(1.0f / 60.0f);
                    }
                    HL2U_TRACE("camera done");

                    // One reset for the frame, not one per DrawWorld - the
                    // 3D skybox pass below calls DrawWorld a second time and
                    // shares its dynamic vertex budget.
                    world::BeginWorldFrame();

                    // Step the physics smoke test, if armed, before anything
                    // reads the entity poses it drives.
                    physics::SmokeTestFrame();

                    // Sky first: it writes no depth and tests none, so
                    // everything after it covers it. Drawing it last would put
                    // a box around the camera on top of the level.
                    world::DrawSky(pRC);

                    // Then the miniature, over the 2D box and under the world.
                    // Clears depth on its way out, so nothing it drew can
                    // occlude the real level.
                    world::DrawSky3D(pRC);
                    HL2U_TRACE("sky done");

                    // Step the idles. Before anything draws, because the
                    // bone matrices it writes are what the draw uploads.
                    world::AdvancePoses(Plat_FloatTime());

                    // Where the listener is, for panning and falloff. The
                    // camera is the listener: there is no player entity to be
                    // one, and the two are the same thing in first person
                    // anyway.
                    {
                        Vector vSndOrigin;
                        QAngle angSndAngles;
                        world::GetCamera(vSndOrigin, angSndAngles);
                        Vector vFwd, vRight, vUp;
                        AngleVectors(angSndAngles, &vFwd, &vRight, &vUp);
                        snd::SetListener(vSndOrigin, vFwd, vRight);
                    }

                    world::DrawWorld(pRC);
                    world::DrawBrushEntities(pRC);
                    world::DrawDisplacements(pRC);
                    HL2U_TRACE("world done");
                    world::DrawStaticProps(pRC);
                    g_FrameProfile.m_flWorld += Plat_FloatTime() - flAfterClear;
                    HL2U_TRACE("props done");
                    if (g_nReportFrameCountdown > 0 &&
                        --g_nReportFrameCountdown == 0) {
                        world::ReportLastFrame();
                        world::ReportAnimation();
                        HL2U_ReportInputPolls();
                        snd::Report();
                        g_FrameProfile.Report(world::LoadedMapName());
                        g_FrameProfile.Reset();
                    } else if (!bLoggedStages) {
                        world::ReportLastFrame();
                        // Also here, so there are two samples of the pose
                        // checksum at two different cycles to compare.
                        world::ReportAnimation();
                    }
                }

                // 3D first: it writes depth, and the flat overlays after it
                // do not test against it.
                if (pCubeMaterial && bDrawTestScene) {
                    DrawTestCube(pRC, pCubeMaterial, t);
                }

                if (pBlendMaterial && bDrawTestScene) {
                    DrawTransitionQuad(pRC, pBlendMaterial, t);
                }

                if (pAlphaTestMaterial && bDrawTestScene) {
                    DrawFlatQuad(pRC, pAlphaTestMaterial, 190.0f);
                }

                // Six distinct colours, one per axis direction. The engine
                // would sample these from a light cache at the object's
                // position; here they are chosen so each face of the test cube
                // is identifiable on sight.
                if (pModelMaterial && bDrawTestScene) {
                    Vector4D ambientCube[6] = {
                        Vector4D(0.90f, 0.15f, 0.15f, 1.0f),   // +x  red
                        Vector4D(0.30f, 0.05f, 0.05f, 1.0f),   // -x  dim red
                        Vector4D(0.15f, 0.90f, 0.15f, 1.0f),   // +y  green
                        Vector4D(0.05f, 0.30f, 0.05f, 1.0f),   // -y  dim green
                        Vector4D(0.20f, 0.30f, 0.95f, 1.0f),   // +z  blue
                        Vector4D(0.05f, 0.08f, 0.30f, 1.0f),   // -z  dim blue
                    };
                    pRC->SetAmbientLightCube(ambientCube);

                    // One directional light, fixed in world space, with the
                    // cube turning under it.
                    // Fixed now. With the cube turning, a moving light would
                    // make it impossible to say which of the two the shading
                    // was following - and the normal transform is what is under
                    // test here, not N dot L again.
                    const float flLightAngle = DEG2RAD(35.0f);
                    LightDesc_t light;
                    memset(&light, 0, sizeof(light));
                    light.m_Type = MATERIAL_LIGHT_DIRECTIONAL;
                    light.m_Color.Init(0.85f, 0.80f, 0.65f);

                    // The direction the light travels, which is what Source
                    // stores; the backend negates it for the shader.
                    light.m_Direction.Init(-cosf(flLightAngle), -0.25f,
                                           -sinf(flLightAngle));
                    VectorNormalize(light.m_Direction);

                    pRC->SetLight(0, light);

                    LightDesc_t off;
                    memset(&off, 0, sizeof(off));
                    off.m_Type = MATERIAL_LIGHT_DISABLE;
                    pRC->SetLight(1, off);

                    DrawLitCube(pRC,
                                pEnvMapMaterial ? pEnvMapMaterial
                                                : pModelMaterial,
                                0.0f, t);

                    // The bone that moves swings through +/- 40 degrees; the
                    // other holds still.
                    const float flBoneAngle =
                        kSkinningABTest
                            ? (bBentPose ? 30.0f : 0.0f)
                            : 40.0f * sinf(DEG2RAD(fmodf(t * 2.0f, 360.0f)));
                    DrawSkinnedBar(pRC, pModelMaterial, 190.0f, -95.0f,
                                   flBoneAngle);

                    // Same bone motion, but the seam row is shared between the
                    // two bones instead of belonging to one of them.
                    // The same strip and the same bone motion twice: the
                    // seam row shared between both bones, and beside it the
                    // rigid version where it belongs to one. Comparing them
                    // to each other needs no projection arithmetic - the
                    // weighted seam has to move exactly half as far.
                    DrawWeightedStrip(pRC, pModelMaterial, -195.0f, -140.0f,
                                      flBoneAngle, true);
                    DrawWeightedStrip(pRC, pModelMaterial, -100.0f, -140.0f,
                                      flBoneAngle, false);
                }

                // Last, and in front. Translucent geometry has to be drawn
                // after whatever it blends over, because with depth writes off
                // it cannot sort itself.
                if (pTranslucentMaterial && bDrawTestScene) {
                    DrawFlatQuad(pRC, pTranslucentMaterial, 0.0f, 130.0f);
                }

                if (pDebugMaterial && bDrawTestScene) {
                    if (!bLoggedStages) Msg("HL2U: [frame] material quad...\n");
                    DrawMaterialQuad(pRC, pDebugMaterial);
                    if (!bLoggedStages) Msg("HL2U: [frame] material quad ok\n");
                }

                // Pump vgui: RunFrame dispatches ticks/messages, then the
                // surface paints the panel tree. PaintTraverse walks from the
                // embedded panel down, so this draws the whole UI.
                if (vguiRoot) {
                    // One call, not two. CVGui::RunFrame calls
                    // ISurface::RunFrame itself - that is what drains
                    // IInputSystem's event queue into
                    // InternalKeyCodePressed - and then dispatches the
                    // messages it posted. Calling the surface separately
                    // first is redundant.
                    //
                    // It early-returns unless the input system's poll count
                    // has advanced, which is why the poll happens once at the
                    // top of the frame; polling again here would take the
                    // count out of step and trip its own "Vgui is losing input
                    // messages" check.
                    const double flVGuiT0 = Plat_FloatTime();
                    g_pVGui->RunFrame();
                    HL2U_TRACE("vgui runframe ok");
                    if (!bLoggedStages) Msg("HL2U: [frame] vgui paint...\n");
                    g_pVGuiSurface->PaintTraverseEx(vguiRoot, true);
                    g_FrameProfile.m_flVGui += Plat_FloatTime() - flVGuiT0;
                    HL2U_TRACE("vgui paint ok");
                    if (!bLoggedStages) Msg("HL2U: [frame] vgui paint ok\n");
                }
            }

            if (!bLoggedStages) {
                Msg("HL2U: [frame] first frame complete\n");
                bLoggedStages = true;
            }

            const double flMatEndT0 = Plat_FloatTime();
            pMaterialSystem->EndFrame();
            g_FrameProfile.m_flMatEnd += Plat_FloatTime() - flMatEndT0;
        }

        if (!bRenderedViaMaterialSystem)
        {
            wiiu::clearScreens(color.x, color.y, color.z, 1.0f);
        }

        const double flPresentT0 = Plat_FloatTime();
        wiiu::endFrame();
        const double flFrameEnd = Plat_FloatTime();
        g_FrameProfile.m_flPresent += flFrameEnd - flPresentT0;
        g_FrameProfile.m_flTotal   += flFrameEnd - flFrameT0;
        ++g_FrameProfile.m_nFrames;
        HL2U_TRACE("frame end");

        ++frame;
    }

    gx2::DebugDrawShutdown();

    // The app system groups, child before parent. Each Shutdown() runs its
    // systems' Shutdown, then Disconnect, in reverse list order - and copes
    // with a Startup() that stopped part-way (OnShutdown skips the stages
    // that never ran).
    if (g_bAppSystemsStarted) {
        HL2U_AppSystemGroup()->Shutdown();
    }
    if (g_bBaseAppSystemsStarted) {
        HL2U_BaseAppSystemGroup()->Shutdown();
    }

    snd::Shutdown();
    wiiu::shutdown();
    return 0;
}

namespace {

// HL2U: is a whole word in the text (start/end at a blank or the ends)?
bool MapFileHasWord(const char* pszText, const char* pszWord) {
    const size_t n = strlen(pszWord);
    for (const char* p = pszText; (p = strstr(p, pszWord)) != NULL; p += n) {
        const bool bStart = p == pszText || (unsigned char)p[-1] <= ' ';
        const bool bEnd = (unsigned char)p[n] <= ' ';
        if (bStart && bEnd) {
            return true;
        }
    }
    return false;
}

// HL2U: "core2main" (alias "coremove") together with "engine" in
// hl2u_map.txt, read straight off the card: the engine thread has to be
// created before anything engine-side runs, so before the filesystem.
bool WantCore2Main() {
    char szPath[256];
    snprintf(szPath, sizeof(szPath), "%s/" HL2U_SD_DIR "/hl2u_map.txt", WHBGetSdCardMountPath());
    FILE* fp = fopen(szPath, "r");
    if (!fp) {
        return false;
    }
    char szMap[512];
    const size_t n = fread(szMap, 1, sizeof(szMap) - 1, fp);
    fclose(fp);
    szMap[n] = '\0';
    for (char* p = szMap; *p; ++p) {
        if (*p >= 'A' && *p <= 'Z') {
            *p = (char)(*p - 'A' + 'a');
        }
    }
    return strstr(szMap, "engine") != NULL &&
           (MapFileHasWord(szMap, "core2main") || MapFileHasWord(szMap, "coremove"));
}

}

int main(int argc, char** argv) {
    if (!wiiu::init()) {
        return 1;
    }
    // HL2U: core2main (docs/RENDERER.md 16): the default thread has done what
    // it must (ProcUI, WHBGfx, logs, the debug kit) and becomes the GX2/ProcUI
    // servant; everything else runs on a thread created on core 2.
    if (WantCore2Main()) {
        WHBLogPrintf("HL2U: core2main: hl2u_map.txt asks for the engine on core 2");
        return wiiu::runOnEngineThread(HL2UMainBody, argc, argv);
    }
    return HL2UMainBody(argc, argv);
}
