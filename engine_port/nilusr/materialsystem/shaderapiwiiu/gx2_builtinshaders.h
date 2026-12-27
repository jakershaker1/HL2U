//=============================================================================
// The shaders compiled into the executable.
//
// Purpose:
//   Latte has no runtime compiler, so shaders are assembled on the host and
//   embedded in the RPX (see engine_port/CMakeLists.txt). This is the one
//   place that includes those generated blobs, so they are not duplicated into
//   every translation unit that wants to draw.
//
//   Loading is separated from the blob because the same program is used with
//   different vertex layouts: the bring-up triangle packs a 16-byte vertex,
//   while meshes coming from the material system use CGX2Mesh's superset
//   layout. Same microcode, different attribute offsets and stride, so the
//   caller supplies the attribute table.
//
//   When there are enough shaders to need keying by name and combo index,
//   this grows into the resolver described in docs/RENDERER.md section 5.4.
//=============================================================================

#pragma once

#include "gx2_program.h"

namespace gx2
{
    // HL2U: the height-fog variant of each world and model program
    // (tools/gen_heightfog_programs.py), as X( base enumerator, file, symbol ).
#define HL2U_HEIGHTFOG_PROGRAMS(X) \
    X(LIGHTMAPPED, "lightmapped_hf", g_LightmappedHfShader) \
    X(WORLDVERTEXTRANSITION, "worldvertextransition_hf", g_WorldVertexTransitionHfShader) \
    X(LIGHTMAPPED_DETAIL, "lightmapped_detail_hf", g_LightmappedDetailHfShader) \
    X(LIGHTMAPPED_SI, "lightmapped_si_hf", g_LightmappedSiHfShader) \
    X(LIGHTMAPPED_DETAIL_SI, "lightmapped_detail_si_hf", g_LightmappedDetailSiHfShader) \
    X(VERTEXLIT_ENVMAP, "vertexlitenvmap_hf", g_VertexLitEnvMapHfShader) \
    X(VERTEXLIT, "vertexlit_hf", g_VertexLitHfShader) \
    X(VERTEXLIT_SKINNED, "vertexlitskinned_hf", g_VertexLitSkinnedHfShader) \
    X(VERTEXLIT_WEIGHTED, "vertexlitweighted_hf", g_VertexLitWeightedHfShader) \
    X(VERTEXLIT_BUMP, "vertexlitbump_hf", g_VertexLitBumpHfShader) \
    X(VERTEXLIT_BUMP_SKINNED, "vertexlitbumpskinned_hf", g_VertexLitBumpSkinnedHfShader) \
    X(VERTEXLIT_BUMP_WEIGHTED, "vertexlitbumpweighted_hf", g_VertexLitBumpWeightedHfShader) \
    X(VERTEXLIT_BUMP_ENVMAP, "vertexlitbumpenvmap_hf", g_VertexLitBumpEnvMapHfShader) \
    X(VERTEXLIT_BUMP_ENVMAP_SKINNED, "vertexlitbumpenvmapskinned_hf", g_VertexLitBumpEnvMapSkinnedHfShader) \
    X(VERTEXLIT_BUMP_ENVMAP_WEIGHTED, "vertexlitbumpenvmapweighted_hf", g_VertexLitBumpEnvMapWeightedHfShader) \
    X(VERTEXLIT_ENVMAP_SI, "vertexlitenvmap_si_hf", g_VertexLitEnvMapSiHfShader) \
    X(VERTEXLIT_SI, "vertexlit_si_hf", g_VertexLitSiHfShader) \
    X(VERTEXLIT_SI_SKINNED, "vertexlit_si_skinned_hf", g_VertexLitSiSkinnedHfShader) \
    X(VERTEXLIT_SI_WEIGHTED, "vertexlit_si_weighted_hf", g_VertexLitSiWeightedHfShader) \
    X(VERTEXLIT_BUMP_SI, "vertexlitbump_si_hf", g_VertexLitBumpSiHfShader) \
    X(VERTEXLIT_BUMP_SI_SKINNED, "vertexlitbump_si_skinned_hf", g_VertexLitBumpSiSkinnedHfShader) \
    X(VERTEXLIT_BUMP_SI_WEIGHTED, "vertexlitbump_si_weighted_hf", g_VertexLitBumpSiWeightedHfShader) \
    X(VERTEXLIT_BUMP_ENVMAP_SI, "vertexlitbumpenvmap_si_hf", g_VertexLitBumpEnvMapSiHfShader) \
    X(VERTEXLIT_BUMP_ENVMAP_SI_SKINNED, "vertexlitbumpenvmap_si_skinned_hf", g_VertexLitBumpEnvMapSiSkinnedHfShader) \
    X(VERTEXLIT_BUMP_ENVMAP_SI_WEIGHTED, "vertexlitbumpenvmap_si_weighted_hf", g_VertexLitBumpEnvMapSiWeightedHfShader)

    enum BuiltinShader_t
    {
        // Position + colour, no transform: positions are already in clip
        // space. Needs no constants, which makes it the fallback when the
        // uniform path is what is suspect.
        BUILTIN_SHADER_POS_COL = 0,

        // Position x cModelViewProj (constants C4..C7) + colour.
        BUILTIN_SHADER_TRANSFORM,

        // Position x cModelViewProj + a UV, sampled from texture unit 0.
        BUILTIN_SHADER_TEXTURED,

        // The same, modulated by the vertex colour. This is what UI draws
        // need: VGUI puts a fill's colour in the vertex colour and leaves the
        // texture white.
        BUILTIN_SHADER_TEX_VERTEXCOLOR,

        // Base texture times lightmap, modulated by the vertex colour.
        // Two texture coordinate sets - the second addresses a rectangle
        // of a shared lightmap page.
        BUILTIN_SHADER_LIGHTMAPPED,

        // Two base textures blended by vertex alpha, then the lightmap.
        // Shares the lightmapped vertex program.
        BUILTIN_SHADER_WORLDVERTEXTRANSITION,

        // The lightmapped surface again with a detail texture folded into the
        // base colour. The most common world material option in the game -
        // $detail is on 47.9% of its LightmappedGeneric materials - and it
        // differs from the plain one only in the pixel half.
        BUILTIN_SHADER_LIGHTMAPPED_DETAIL,

        // Base texture lit by the ambient cube, from the vertex normal.
        // The model shader.
        BUILTIN_SHADER_VERTEXLIT,

        // The same, with rigid one-bone skinning: each vertex names a bone
        // and that bone's matrix takes it to world space.
        BUILTIN_SHADER_VERTEXLIT_SKINNED,

        // The same, with up to three bone matrices blended per vertex. What
        // anything that actually deforms needs: one bone per vertex creases
        // and tears at every joint.
        BUILTIN_SHADER_VERTEXLIT_WEIGHTED,

        // The model shader with a cubemap reflection. $envmap is the most
        // common option on model materials in the game, on 44.4% of them, and
        // this is the first thing in the port to sample a cubemap at all.
        BUILTIN_SHADER_VERTEXLIT_ENVMAP,

        // Flat magenta, on the transform vertex shader. What a pass whose
        // program could not be resolved draws instead of nothing - see
        // gx2_programcache.h for why nothing is the worse answer.
        BUILTIN_SHADER_MISSING,

        // HL2U: the programs behind the shaders the engine's own
        // materials need (shaderwiiu/wiiu_shadow.cpp and friends).

        // The blob shadow: five-tap soft edge on the texture's alpha.
        BUILTIN_SHADER_SHADOW,

        // The procedural eye glint: five gaussian spots, clip-space quads.
        BUILTIN_SHADER_EYEGLINT,

        // Render-to-texture shadow build: white, alpha from the texture. One
        // per skinning combo - none, rigid one-bone, up to three bones.
        BUILTIN_SHADER_SHADOWBUILD,
        BUILTIN_SHADER_SHADOWBUILD_SKINNED,
        BUILTIN_SHADER_SHADOWBUILD_WEIGHTED,

        // HL2U: ShadowModel - a render-to-texture shadow projected onto a
        // studio model (kill outside the shadow box, shadow colour). Same
        // three skinning combos.
        BUILTIN_SHADER_SHADOWMODEL,
        BUILTIN_SHADER_SHADOWMODEL_SKINNED,
        BUILTIN_SHADER_SHADOWMODEL_WEIGHTED,

        // DepthWrite's texel (for the alpha test), and with $color_depth the
        // distance over the far plane in red. Same three skinning combos.
        BUILTIN_SHADER_DEPTHWRITE,
        BUILTIN_SHADER_DEPTHWRITE_SKINNED,
        BUILTIN_SHADER_DEPTHWRITE_WEIGHTED,
        BUILTIN_SHADER_DEPTHWRITE_COLOR,
        BUILTIN_SHADER_DEPTHWRITE_COLOR_SKINNED,
        BUILTIN_SHADER_DEPTHWRITE_COLOR_WEIGHTED,

        // The mat_* diagnostic overlays: DebugLuxels (a texture addressed by
        // the lightmap coordinate), Fillrate (a constant additive colour) and
        // DebugDepth (clip z or w as a grey).
        BUILTIN_SHADER_DEBUGLUXEL,
        BUILTIN_SHADER_FILLRATE,
        BUILTIN_SHADER_DEBUGDEPTH,

        // Sprite: texel * vertex colour * constant colour.
        BUILTIN_SHADER_SPRITE,

        // Cable: half-lambert from a normal map, tinted by the rope's light.
        BUILTIN_SHADER_CABLE,

        // WindowImposter: a cubemap looked up along the eye-to-vertex direction.
        BUILTIN_SHADER_WINDOWIMPOSTER,

        // ParticleSphere: env_smokestack's lit sphere-map billboards.
        BUILTIN_SHADER_PARTICLESPHERE,

        // The screen-space effects (wiiu_screenspace.cpp): ssfx.vsh with each of
        // these pixel programs.
        BUILTIN_SHADER_SS_BLOOMADD,
        BUILTIN_SHADER_SS_COPY,
        BUILTIN_SHADER_SS_CONSTANT,
        BUILTIN_SHADER_SS_LUMCOMPARE,
        BUILTIN_SHADER_SS_DOWNSAMPLE_NOHDR,
        BUILTIN_SHADER_SS_DOWNSAMPLE_AVG,
        BUILTIN_SHADER_SS_BLUR,
        BUILTIN_SHADER_SS_ENGINE_POST,
        BUILTIN_SHADER_SS_ENGINE_POST_CC1,
        BUILTIN_SHADER_SS_ENGINE_POST_CC2,
        BUILTIN_SHADER_SS_ENGINE_POST_CC3,
        BUILTIN_SHADER_SS_ENGINE_POST_CC4,
        BUILTIN_SHADER_SS_FLOATCOMBINE,
        BUILTIN_SHADER_SS_MOTION1,
        BUILTIN_SHADER_SS_MOTION2,
        BUILTIN_SHADER_SS_MOTION3,
        BUILTIN_SHADER_SS_INTRO0,
        BUILTIN_SHADER_SS_INTRO1,
        BUILTIN_SHADER_SS_INTRO2,
        BUILTIN_SHADER_SS_INTRO3,
        BUILTIN_SHADER_SS_INTRO4,
        BUILTIN_SHADER_SS_INTRO5,
        BUILTIN_SHADER_SS_INTRO6,
        BUILTIN_SHADER_SS_INTRO7,
        BUILTIN_SHADER_SS_INTRO8,

        // SpriteCard: vertex half (three orientations, plus a dual-sequence
        // one) times pixel half (seven variants) - see wiiu_spritecard.cpp.
        BUILTIN_SHADER_SC_ANIM_0,
        BUILTIN_SHADER_SC_ANIM_1,
        BUILTIN_SHADER_SC_ANIM_2,
        BUILTIN_SHADER_SC_PLAIN_0,
        BUILTIN_SHADER_SC_PLAIN_1,
        BUILTIN_SHADER_SC_PLAIN_2,
        BUILTIN_SHADER_SC_ANIMSELF_0,
        BUILTIN_SHADER_SC_ANIMSELF_1,
        BUILTIN_SHADER_SC_ANIMSELF_2,
        BUILTIN_SHADER_SC_SELF_0,
        BUILTIN_SHADER_SC_SELF_1,
        BUILTIN_SHADER_SC_SELF_2,
        BUILTIN_SHADER_SC_ANIMADD2_0,
        BUILTIN_SHADER_SC_ANIMADD2_1,
        BUILTIN_SHADER_SC_ANIMADD2_2,
        BUILTIN_SHADER_SC_DUALANIM,
        BUILTIN_SHADER_SC_DUALANIMSELF,
        BUILTIN_SHADER_SC_SPLINE,

        // HL2U: Eyes and Teeth, by skinning combo.
        BUILTIN_SHADER_EYES,
        BUILTIN_SHADER_EYES_SKINNED,
        BUILTIN_SHADER_EYES_WEIGHTED,
        BUILTIN_SHADER_TEETH,
        BUILTIN_SHADER_TEETH_SKINNED,
        BUILTIN_SHADER_TEETH_WEIGHTED,
        BUILTIN_SHADER_EYEREFRACT,
        BUILTIN_SHADER_EYEREFRACT_SKINNED,
        BUILTIN_SHADER_EYEREFRACT_WEIGHTED,

        // HL2U: VertexLitGeneric with $bumpmap, without and with $envmap,
        // by skinning combo (vertexlitbump*.vsh / .psh, generated by
        // tools/gen_vertexlitbump_programs.py).
        BUILTIN_SHADER_VERTEXLIT_BUMP,
        BUILTIN_SHADER_VERTEXLIT_BUMP_SKINNED,
        BUILTIN_SHADER_VERTEXLIT_BUMP_WEIGHTED,
        BUILTIN_SHADER_VERTEXLIT_BUMP_ENVMAP,
        BUILTIN_SHADER_VERTEXLIT_BUMP_ENVMAP_SKINNED,
        BUILTIN_SHADER_VERTEXLIT_BUMP_ENVMAP_WEIGHTED,

        // HL2U: the flashlight passes, unshadowed (tools/gen_flashlight_programs.py):
        // the world (lightmappedgeneric_flashlight_vs20 / flashlight_ps2x,
        // plain and WORLDVERTEXTRANSITION) and VertexLitGeneric's FLASHLIGHT
        // combo by skinning combo.
        BUILTIN_SHADER_LM_FLASHLIGHT,
        BUILTIN_SHADER_LM_FLASHLIGHT_WVT,
        BUILTIN_SHADER_VL_FLASHLIGHT,
        BUILTIN_SHADER_VL_FLASHLIGHT_SKINNED,
        BUILTIN_SHADER_VL_FLASHLIGHT_WEIGHTED,

        // HL2U: cheap Water (watercheap_vs20 / watercheap_ps2x, BLEND 0;
        // tools/gen_watercheap_programs.py): one vertex half, the pixel half
        // by FRESNEL + 2 * MULTITEXTURE.
        BUILTIN_SHADER_WATERCHEAP,
        BUILTIN_SHADER_WATERCHEAP_FRESNEL,
        BUILTIN_SHADER_WATERCHEAP_MULTITEXTURE,
        BUILTIN_SHADER_WATERCHEAP_FRESNEL_MULTITEXTURE,

        // HL2U: UnlitTwoTexture (unlittwotexture*.vsh / .psh)
        BUILTIN_SHADER_UNLITTWOTEXTURE,
        BUILTIN_SHADER_UNLITTWOTEXTURE_SKINNED,
        BUILTIN_SHADER_UNLITTWOTEXTURE_WEIGHTED,
        BUILTIN_SHADER_SPRITE_SKINNED,
        BUILTIN_SHADER_SPRITE_WEIGHTED,

        // HL2U: full Water (water.vsh / waterm.vsh / water_*.psh;
        // tools/gen_water_programs.py): 16 static combos.
        BUILTIN_SHADER_WATER_R0_M0_T0_A0,
        BUILTIN_SHADER_WATER_R1_M0_T0_A0,
        BUILTIN_SHADER_WATER_R0_M1_T0_A0,
        BUILTIN_SHADER_WATER_R1_M1_T0_A0,
        BUILTIN_SHADER_WATER_R0_M0_T1_A0,
        BUILTIN_SHADER_WATER_R1_M0_T1_A0,
        BUILTIN_SHADER_WATER_R0_M1_T1_A0,
        BUILTIN_SHADER_WATER_R1_M1_T1_A0,
        BUILTIN_SHADER_WATER_R0_M0_T0_A1,
        BUILTIN_SHADER_WATER_R1_M0_T0_A1,
        BUILTIN_SHADER_WATER_R0_M1_T0_A1,
        BUILTIN_SHADER_WATER_R1_M1_T0_A1,
        BUILTIN_SHADER_WATER_R0_M0_T1_A1,
        BUILTIN_SHADER_WATER_R1_M0_T1_A1,
        BUILTIN_SHADER_WATER_R0_M1_T1_A1,
        BUILTIN_SHADER_WATER_R1_M1_T1_A1,
        BUILTIN_SHADER_SHATTEREDGLASS,
        BUILTIN_SHADER_SHATTEREDGLASS_ENVMAP,
        BUILTIN_SHADER_CORE,
        BUILTIN_SHADER_CORE_SKINNED,
        BUILTIN_SHADER_CORE_WEIGHTED,
        BUILTIN_SHADER_VORTWARP,
        BUILTIN_SHADER_VORTWARP_SKINNED,
        BUILTIN_SHADER_VORTWARP_WEIGHTED,
        BUILTIN_SHADER_EYES_WARP,
        BUILTIN_SHADER_EYES_WARP_SKINNED,
        BUILTIN_SHADER_EYES_WARP_WEIGHTED,
        BUILTIN_SHADER_TEETH_WARP,
        BUILTIN_SHADER_TEETH_WARP_SKINNED,
        BUILTIN_SHADER_TEETH_WARP_WEIGHTED,
        BUILTIN_SHADER_REFRACT_B0_E0,
        BUILTIN_SHADER_REFRACT_B0_E0_SKINNED,
        BUILTIN_SHADER_REFRACT_B0_E0_WEIGHTED,
        BUILTIN_SHADER_REFRACT_B1_E0,
        BUILTIN_SHADER_REFRACT_B1_E0_SKINNED,
        BUILTIN_SHADER_REFRACT_B1_E0_WEIGHTED,
        BUILTIN_SHADER_REFRACT_B0_E1,
        BUILTIN_SHADER_REFRACT_B0_E1_SKINNED,
        BUILTIN_SHADER_REFRACT_B0_E1_WEIGHTED,
        BUILTIN_SHADER_REFRACT_B1_E1,
        BUILTIN_SHADER_REFRACT_B1_E1_SKINNED,
        BUILTIN_SHADER_REFRACT_B1_E1_WEIGHTED,
        BUILTIN_SHADER_PORTALREFRACT_S0,
        BUILTIN_SHADER_PORTALREFRACT_S1,
        BUILTIN_SHADER_PORTALREFRACT_S2,
        BUILTIN_SHADER_PORTAL,
        BUILTIN_SHADER_PORTAL_ALTVIEW,
        // HL2U: VolumeClouds (tools/gen_volumeclouds_programs.py).
        BUILTIN_SHADER_VOLUMECLOUDS,
        BUILTIN_SHADER_VOLUMECLOUDS_SKINNED,
        BUILTIN_SHADER_VOLUMECLOUDS_WEIGHTED,
        // HL2U: Aftershock (tools/gen_aftershock_programs.py).
        BUILTIN_SHADER_AFTERSHOCK,
        BUILTIN_SHADER_AFTERSHOCK_SKINNED,
        BUILTIN_SHADER_AFTERSHOCK_WEIGHTED,
        BUILTIN_SHADER_LIGHTMAPPED_SI,
        BUILTIN_SHADER_LIGHTMAPPED_DETAIL_SI,
        BUILTIN_SHADER_VERTEXLIT_SI,
        BUILTIN_SHADER_VERTEXLIT_SI_SKINNED,
        BUILTIN_SHADER_VERTEXLIT_SI_WEIGHTED,
        BUILTIN_SHADER_VERTEXLIT_ENVMAP_SI,
        BUILTIN_SHADER_VERTEXLIT_BUMP_SI,
        BUILTIN_SHADER_VERTEXLIT_BUMP_SI_SKINNED,
        BUILTIN_SHADER_VERTEXLIT_BUMP_SI_WEIGHTED,
        BUILTIN_SHADER_VERTEXLIT_BUMP_ENVMAP_SI,
        BUILTIN_SHADER_VERTEXLIT_BUMP_ENVMAP_SI_SKINNED,
        BUILTIN_SHADER_VERTEXLIT_BUMP_ENVMAP_SI_WEIGHTED,

#define HL2U_HEIGHTFOG_ENUM(base, file, symbol) BUILTIN_SHADER_##base##_HF,
        HL2U_HEIGHTFOG_PROGRAMS(HL2U_HEIGHTFOG_ENUM)
#undef HL2U_HEIGHTFOG_ENUM

        BUILTIN_SHADER_COUNT
    };

    // False when the port was built without the Latte assembler, in which case
    // the blob is empty.
    bool IsBuiltinShaderAvailable(BuiltinShader_t which);

    // HL2U: the height-fog variant of a program, or BUILTIN_SHADER_COUNT.
    BuiltinShader_t HeightFogVariant(BuiltinShader_t which);

    // Loads one of the built-in blobs into program with the given attribute
    // table. Logs and returns false on failure.
    bool LoadBuiltinProgram(CGX2Program& program, BuiltinShader_t which,
                            const ProgramAttrib_t* pAttribs, int nAttribCount);

}  // namespace gx2
