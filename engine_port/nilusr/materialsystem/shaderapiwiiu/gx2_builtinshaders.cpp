//=============================================================================
// Built-in shader blobs.
//=============================================================================

#include "gx2_builtinshaders.h"

// Generated at build time from shaders/latte/*.{vsh,psh} by
// tools/latte-assembler. Each defines <symbol> and <symbol>Size; when the
// assembler is not installed the array is empty and the size is 0, which
// callers are expected to check rather than the build failing.
#include "shaders/debug_pos_col_gsh.h"
#include "shaders/debug_transform_gsh.h"
#include "shaders/debug_textured_gsh.h"
#include "shaders/tex_vertexcolor_gsh.h"
#include "shaders/lightmapped_gsh.h"
#include "shaders/worldvertextransition_gsh.h"
#include "shaders/vertexlit_gsh.h"
#include "shaders/vertexlitskinned_gsh.h"
#include "shaders/vertexlitweighted_gsh.h"
#include "shaders/lightmapped_detail_gsh.h"
#include "shaders/vertexlitenvmap_gsh.h"
#include "shaders/debug_magenta_gsh.h"
#include "shaders/shadow_gsh.h"
#include "shaders/eyeglint_gsh.h"
#include "shaders/shadowbuild_gsh.h"
#include "shaders/shadowbuildskinned_gsh.h"
#include "shaders/shadowbuildweighted_gsh.h"
#include "shaders/shadowmodel_gsh.h"
#include "shaders/shadowmodelskinned_gsh.h"
#include "shaders/shadowmodelweighted_gsh.h"
#include "shaders/depthwrite_gsh.h"
#include "shaders/depthwriteskinned_gsh.h"
#include "shaders/depthwriteweighted_gsh.h"
#include "shaders/depthwritecolor_gsh.h"
#include "shaders/depthwritecolorskinned_gsh.h"
#include "shaders/depthwritecolorweighted_gsh.h"
#include "shaders/debugluxel_gsh.h"
#include "shaders/fillrate_gsh.h"
#include "shaders/debugdepth_gsh.h"
#include "shaders/sprite_gsh.h"
#include "shaders/cable_gsh.h"
#include "shaders/windowimposter_gsh.h"
#include "shaders/particlesphere_gsh.h"
#include "shaders/ss_bloomadd_gsh.h"
#include "shaders/ss_copy_gsh.h"
#include "shaders/ss_constant_gsh.h"
#include "shaders/ss_lumcompare_gsh.h"
#include "shaders/ss_downsample_nohdr_gsh.h"
#include "shaders/ss_downsample_avg_gsh.h"
#include "shaders/ss_blur_gsh.h"
#include "shaders/ss_engine_post_gsh.h"
#include "shaders/ss_engine_post_cc1_gsh.h"
#include "shaders/ss_engine_post_cc2_gsh.h"
#include "shaders/ss_engine_post_cc3_gsh.h"
#include "shaders/ss_engine_post_cc4_gsh.h"
#include "shaders/ss_floatcombine_gsh.h"
#include "shaders/ss_motion1_gsh.h"
#include "shaders/ss_motion2_gsh.h"
#include "shaders/ss_motion3_gsh.h"
#include "shaders/ss_intro0_gsh.h"
#include "shaders/ss_intro1_gsh.h"
#include "shaders/ss_intro2_gsh.h"
#include "shaders/ss_intro3_gsh.h"
#include "shaders/ss_intro4_gsh.h"
#include "shaders/ss_intro5_gsh.h"
#include "shaders/ss_intro6_gsh.h"
#include "shaders/ss_intro7_gsh.h"
#include "shaders/ss_intro8_gsh.h"
#include "shaders/sc_anim_0_gsh.h"
#include "shaders/sc_anim_1_gsh.h"
#include "shaders/sc_anim_2_gsh.h"
#include "shaders/sc_plain_0_gsh.h"
#include "shaders/sc_plain_1_gsh.h"
#include "shaders/sc_plain_2_gsh.h"
#include "shaders/sc_animself_0_gsh.h"
#include "shaders/sc_animself_1_gsh.h"
#include "shaders/sc_animself_2_gsh.h"
#include "shaders/sc_self_0_gsh.h"
#include "shaders/sc_self_1_gsh.h"
#include "shaders/sc_self_2_gsh.h"
#include "shaders/sc_animadd2_0_gsh.h"
#include "shaders/sc_animadd2_1_gsh.h"
#include "shaders/sc_animadd2_2_gsh.h"
#include "shaders/sc_dualanim_gsh.h"
#include "shaders/sc_dualanimself_gsh.h"
#include "shaders/sc_spline_gsh.h"
#include "shaders/eyes_gsh.h"
#include "shaders/eyesskinned_gsh.h"
#include "shaders/eyesweighted_gsh.h"
#include "shaders/teeth_gsh.h"
#include "shaders/teethskinned_gsh.h"
#include "shaders/teethweighted_gsh.h"
#include "shaders/eyerefract_gsh.h"
#include "shaders/eyerefractskinned_gsh.h"
#include "shaders/eyerefractweighted_gsh.h"
// HL2U: VertexLitGeneric with $bumpmap.
#include "shaders/vertexlitbump_gsh.h"
#include "shaders/vertexlitbumpskinned_gsh.h"
#include "shaders/vertexlitbumpweighted_gsh.h"
#include "shaders/vertexlitbumpenvmap_gsh.h"
#include "shaders/vertexlitbumpenvmapskinned_gsh.h"
#include "shaders/vertexlitbumpenvmapweighted_gsh.h"
// HL2U: the flashlight passes.
#include "shaders/lmflashlight_gsh.h"
#include "shaders/lmflashlightwvt_gsh.h"
#include "shaders/vlflashlight_gsh.h"
#include "shaders/vlflashlightskinned_gsh.h"
#include "shaders/vlflashlightweighted_gsh.h"
#include "shaders/watercheap_gsh.h"
#include "shaders/watercheapf_gsh.h"
#include "shaders/watercheapm_gsh.h"
#include "shaders/watercheapfm_gsh.h"
#include "shaders/unlittwotexture_gsh.h"
#include "shaders/unlittwotextureskinned_gsh.h"
#include "shaders/unlittwotextureweighted_gsh.h"
#include "shaders/spriteskinned_gsh.h"
#include "shaders/spriteweighted_gsh.h"
#include "shaders/water_r0_m0_t0_a0_gsh.h"
#include "shaders/water_r1_m0_t0_a0_gsh.h"
#include "shaders/water_r0_m1_t0_a0_gsh.h"
#include "shaders/water_r1_m1_t0_a0_gsh.h"
#include "shaders/water_r0_m0_t1_a0_gsh.h"
#include "shaders/water_r1_m0_t1_a0_gsh.h"
#include "shaders/water_r0_m1_t1_a0_gsh.h"
#include "shaders/water_r1_m1_t1_a0_gsh.h"
#include "shaders/water_r0_m0_t0_a1_gsh.h"
#include "shaders/water_r1_m0_t0_a1_gsh.h"
#include "shaders/water_r0_m1_t0_a1_gsh.h"
#include "shaders/water_r1_m1_t0_a1_gsh.h"
#include "shaders/water_r0_m0_t1_a1_gsh.h"
#include "shaders/water_r1_m0_t1_a1_gsh.h"
#include "shaders/water_r0_m1_t1_a1_gsh.h"
#include "shaders/water_r1_m1_t1_a1_gsh.h"
#include "shaders/shatteredglass_gsh.h"
#include "shaders/shatteredglass_envmap_gsh.h"
#include "shaders/core_gsh.h"
#include "shaders/coreskinned_gsh.h"
#include "shaders/coreweighted_gsh.h"
#include "shaders/vortwarp_gsh.h"
#include "shaders/vortwarpskinned_gsh.h"
#include "shaders/vortwarpweighted_gsh.h"
#include "shaders/eyeswarp_gsh.h"
#include "shaders/eyeswarpskinned_gsh.h"
#include "shaders/eyeswarpweighted_gsh.h"
#include "shaders/teethwarp_gsh.h"
#include "shaders/teethwarpskinned_gsh.h"
#include "shaders/teethwarpweighted_gsh.h"
#include "shaders/refract_b0_e0_gsh.h"
#include "shaders/refract_b0_e0_skinned_gsh.h"
#include "shaders/refract_b0_e0_weighted_gsh.h"
#include "shaders/refract_b1_e0_gsh.h"
#include "shaders/refract_b1_e0_skinned_gsh.h"
#include "shaders/refract_b1_e0_weighted_gsh.h"
#include "shaders/refract_b0_e1_gsh.h"
#include "shaders/refract_b0_e1_skinned_gsh.h"
#include "shaders/refract_b0_e1_weighted_gsh.h"
#include "shaders/refract_b1_e1_gsh.h"
#include "shaders/refract_b1_e1_skinned_gsh.h"
#include "shaders/refract_b1_e1_weighted_gsh.h"
#include "shaders/portalrefract_s0_gsh.h"
#include "shaders/portalrefract_s1_gsh.h"
#include "shaders/portalrefract_s2_gsh.h"
#include "shaders/portal_gsh.h"
#include "shaders/portalaltview_gsh.h"
#include "shaders/volumeclouds_gsh.h"
#include "shaders/volumecloudsskinned_gsh.h"
#include "shaders/volumecloudsweighted_gsh.h"
#include "shaders/aftershock_gsh.h"
#include "shaders/aftershockskinned_gsh.h"
#include "shaders/aftershockweighted_gsh.h"
#include "shaders/lightmapped_si_gsh.h"
#include "shaders/lightmapped_detail_si_gsh.h"
#include "shaders/vertexlit_si_gsh.h"
#include "shaders/vertexlit_si_skinned_gsh.h"
#include "shaders/vertexlit_si_weighted_gsh.h"
#include "shaders/vertexlitenvmap_si_gsh.h"
#include "shaders/vertexlitbump_si_gsh.h"
#include "shaders/vertexlitbump_si_skinned_gsh.h"
#include "shaders/vertexlitbump_si_weighted_gsh.h"
#include "shaders/vertexlitbumpenvmap_si_gsh.h"
#include "shaders/vertexlitbumpenvmap_si_skinned_gsh.h"
#include "shaders/vertexlitbumpenvmap_si_weighted_gsh.h"
#include "shaders/lightmapped_hf_gsh.h"
#include "shaders/worldvertextransition_hf_gsh.h"
#include "shaders/lightmapped_detail_hf_gsh.h"
#include "shaders/lightmapped_si_hf_gsh.h"
#include "shaders/lightmapped_detail_si_hf_gsh.h"
#include "shaders/vertexlitenvmap_hf_gsh.h"
#include "shaders/vertexlit_hf_gsh.h"
#include "shaders/vertexlitskinned_hf_gsh.h"
#include "shaders/vertexlitweighted_hf_gsh.h"
#include "shaders/vertexlitbump_hf_gsh.h"
#include "shaders/vertexlitbumpskinned_hf_gsh.h"
#include "shaders/vertexlitbumpweighted_hf_gsh.h"
#include "shaders/vertexlitbumpenvmap_hf_gsh.h"
#include "shaders/vertexlitbumpenvmapskinned_hf_gsh.h"
#include "shaders/vertexlitbumpenvmapweighted_hf_gsh.h"
#include "shaders/vertexlitenvmap_si_hf_gsh.h"
#include "shaders/vertexlit_si_hf_gsh.h"
#include "shaders/vertexlit_si_skinned_hf_gsh.h"
#include "shaders/vertexlit_si_weighted_hf_gsh.h"
#include "shaders/vertexlitbump_si_hf_gsh.h"
#include "shaders/vertexlitbump_si_skinned_hf_gsh.h"
#include "shaders/vertexlitbump_si_weighted_hf_gsh.h"
#include "shaders/vertexlitbumpenvmap_si_hf_gsh.h"
#include "shaders/vertexlitbumpenvmap_si_skinned_hf_gsh.h"
#include "shaders/vertexlitbumpenvmap_si_weighted_hf_gsh.h"

#include <whb/log.h>

namespace gx2
{
    namespace
    {
        struct BuiltinShaderBlob_t
        {
            const char*    m_pszName;
            const uint8_t* m_pData;
            uint32_t       m_nSize;
        };

        const BuiltinShaderBlob_t s_Blobs[BUILTIN_SHADER_COUNT] =
        {
            { "debug_pos_col",   g_DebugPosColShader,   g_DebugPosColShaderSize   },
            { "debug_transform", g_DebugTransformShader, g_DebugTransformShaderSize },
            { "debug_textured",  g_DebugTexturedShader,  g_DebugTexturedShaderSize  },
            { "tex_vertexcolor", g_TexVertexColorShader, g_TexVertexColorShaderSize },
            { "lightmapped",     g_LightmappedShader,    g_LightmappedShaderSize    },
            { "worldvertextransition", g_WorldVertexTransitionShader,
              g_WorldVertexTransitionShaderSize },
            { "lightmapped_detail", g_LightmappedDetailShader,
              g_LightmappedDetailShaderSize },
            { "vertexlit",       g_VertexLitShader,      g_VertexLitShaderSize      },
            { "vertexlitskinned", g_VertexLitSkinnedShader,
              g_VertexLitSkinnedShaderSize },
            { "vertexlitweighted", g_VertexLitWeightedShader,
              g_VertexLitWeightedShaderSize },
            { "vertexlitenvmap", g_VertexLitEnvMapShader,
              g_VertexLitEnvMapShaderSize },
            { "debug_magenta",   g_DebugMagentaShader,   g_DebugMagentaShaderSize   },
            { "shadow",          g_ShadowShader,         g_ShadowShaderSize         },
            { "eyeglint",        g_EyeGlintShader,       g_EyeGlintShaderSize       },
            { "shadowbuild",     g_ShadowBuildShader,    g_ShadowBuildShaderSize    },
            { "shadowbuildskinned", g_ShadowBuildSkinnedShader,
              g_ShadowBuildSkinnedShaderSize },
            { "shadowbuildweighted", g_ShadowBuildWeightedShader,
              g_ShadowBuildWeightedShaderSize },
            { "shadowmodel",     g_ShadowModelShader,    g_ShadowModelShaderSize    },
            { "shadowmodelskinned", g_ShadowModelSkinnedShader,
              g_ShadowModelSkinnedShaderSize },
            { "shadowmodelweighted", g_ShadowModelWeightedShader,
              g_ShadowModelWeightedShaderSize },
            { "depthwrite",      g_DepthWriteShader,     g_DepthWriteShaderSize     },
            { "depthwriteskinned", g_DepthWriteSkinnedShader,
              g_DepthWriteSkinnedShaderSize },
            { "depthwriteweighted", g_DepthWriteWeightedShader,
              g_DepthWriteWeightedShaderSize },
            { "depthwritecolor", g_DepthWriteColorShader, g_DepthWriteColorShaderSize },
            { "depthwritecolorskinned", g_DepthWriteColorSkinnedShader,
              g_DepthWriteColorSkinnedShaderSize },
            { "depthwritecolorweighted", g_DepthWriteColorWeightedShader,
              g_DepthWriteColorWeightedShaderSize },
            { "debugluxel",      g_DebugLuxelShader,     g_DebugLuxelShaderSize     },
            { "fillrate",        g_FillrateShader,       g_FillrateShaderSize       },
            { "debugdepth",      g_DebugDepthShader,     g_DebugDepthShaderSize     },
            { "sprite",          g_SpriteShader,         g_SpriteShaderSize         },
            { "cable",           g_CableShader,          g_CableShaderSize          },
            { "windowimposter",  g_WindowImposterShader, g_WindowImposterShaderSize },
            { "particlesphere",  g_ParticleSphereShader, g_ParticleSphereShaderSize },
            { "ss_bloomadd", g_SsBloomaddShader, g_SsBloomaddShaderSize },
            { "ss_copy", g_SsCopyShader, g_SsCopyShaderSize },
            { "ss_constant", g_SsConstantShader, g_SsConstantShaderSize },
            { "ss_lumcompare", g_SsLumcompareShader, g_SsLumcompareShaderSize },
            { "ss_downsample_nohdr", g_SsDownsampleNohdrShader, g_SsDownsampleNohdrShaderSize },
            { "ss_downsample_avg", g_SsDownsampleAvgShader, g_SsDownsampleAvgShaderSize },
            { "ss_blur", g_SsBlurShader, g_SsBlurShaderSize },
            { "ss_engine_post", g_SsEnginePostShader, g_SsEnginePostShaderSize },
            { "ss_engine_post_cc1", g_SsEnginePostCc1Shader, g_SsEnginePostCc1ShaderSize },
            { "ss_engine_post_cc2", g_SsEnginePostCc2Shader, g_SsEnginePostCc2ShaderSize },
            { "ss_engine_post_cc3", g_SsEnginePostCc3Shader, g_SsEnginePostCc3ShaderSize },
            { "ss_engine_post_cc4", g_SsEnginePostCc4Shader, g_SsEnginePostCc4ShaderSize },
            { "ss_floatcombine", g_SsFloatcombineShader, g_SsFloatcombineShaderSize },
            { "ss_motion1", g_SsMotion1Shader, g_SsMotion1ShaderSize },
            { "ss_motion2", g_SsMotion2Shader, g_SsMotion2ShaderSize },
            { "ss_motion3", g_SsMotion3Shader, g_SsMotion3ShaderSize },
            { "ss_intro0", g_SsIntro0Shader, g_SsIntro0ShaderSize },
            { "ss_intro1", g_SsIntro1Shader, g_SsIntro1ShaderSize },
            { "ss_intro2", g_SsIntro2Shader, g_SsIntro2ShaderSize },
            { "ss_intro3", g_SsIntro3Shader, g_SsIntro3ShaderSize },
            { "ss_intro4", g_SsIntro4Shader, g_SsIntro4ShaderSize },
            { "ss_intro5", g_SsIntro5Shader, g_SsIntro5ShaderSize },
            { "ss_intro6", g_SsIntro6Shader, g_SsIntro6ShaderSize },
            { "ss_intro7", g_SsIntro7Shader, g_SsIntro7ShaderSize },
            { "ss_intro8", g_SsIntro8Shader, g_SsIntro8ShaderSize },
            { "sc_anim_0", g_SC_anim_0, g_SC_anim_0Size },
            { "sc_anim_1", g_SC_anim_1, g_SC_anim_1Size },
            { "sc_anim_2", g_SC_anim_2, g_SC_anim_2Size },
            { "sc_plain_0", g_SC_plain_0, g_SC_plain_0Size },
            { "sc_plain_1", g_SC_plain_1, g_SC_plain_1Size },
            { "sc_plain_2", g_SC_plain_2, g_SC_plain_2Size },
            { "sc_animself_0", g_SC_animself_0, g_SC_animself_0Size },
            { "sc_animself_1", g_SC_animself_1, g_SC_animself_1Size },
            { "sc_animself_2", g_SC_animself_2, g_SC_animself_2Size },
            { "sc_self_0", g_SC_self_0, g_SC_self_0Size },
            { "sc_self_1", g_SC_self_1, g_SC_self_1Size },
            { "sc_self_2", g_SC_self_2, g_SC_self_2Size },
            { "sc_animadd2_0", g_SC_animadd2_0, g_SC_animadd2_0Size },
            { "sc_animadd2_1", g_SC_animadd2_1, g_SC_animadd2_1Size },
            { "sc_animadd2_2", g_SC_animadd2_2, g_SC_animadd2_2Size },
            { "sc_dualanim", g_SC_dualanim, g_SC_dualanimSize },
            { "sc_dualanimself", g_SC_dualanimself, g_SC_dualanimselfSize },
            { "sc_spline", g_SC_spline, g_SC_splineSize },
            { "eyes",            g_EyesShader,           g_EyesShaderSize           },
            { "eyesskinned",     g_EyesSkinnedShader,    g_EyesSkinnedShaderSize    },
            { "eyesweighted",    g_EyesWeightedShader,   g_EyesWeightedShaderSize   },
            { "teeth",           g_TeethShader,          g_TeethShaderSize          },
            { "teethskinned",    g_TeethSkinnedShader,   g_TeethSkinnedShaderSize   },
            { "teethweighted",   g_TeethWeightedShader,  g_TeethWeightedShaderSize  },
            { "eyerefract",      g_EyeRefractShader,     g_EyeRefractShaderSize     },
            { "eyerefractskinned", g_EyeRefractSkinnedShader, g_EyeRefractSkinnedShaderSize },
            { "eyerefractweighted", g_EyeRefractWeightedShader, g_EyeRefractWeightedShaderSize },
            { "vertexlitbump", g_VertexLitBumpShader, g_VertexLitBumpShaderSize },
            { "vertexlitbumpskinned", g_VertexLitBumpSkinnedShader, g_VertexLitBumpSkinnedShaderSize },
            { "vertexlitbumpweighted", g_VertexLitBumpWeightedShader, g_VertexLitBumpWeightedShaderSize },
            { "vertexlitbumpenvmap", g_VertexLitBumpEnvMapShader, g_VertexLitBumpEnvMapShaderSize },
            { "vertexlitbumpenvmapskinned", g_VertexLitBumpEnvMapSkinnedShader, g_VertexLitBumpEnvMapSkinnedShaderSize },
            { "vertexlitbumpenvmapweighted", g_VertexLitBumpEnvMapWeightedShader, g_VertexLitBumpEnvMapWeightedShaderSize },
            { "lmflashlight", g_LmFlashlightShader, g_LmFlashlightShaderSize },
            { "lmflashlightwvt", g_LmFlashlightWvtShader, g_LmFlashlightWvtShaderSize },
            { "vlflashlight", g_VlFlashlightShader, g_VlFlashlightShaderSize },
            { "vlflashlightskinned", g_VlFlashlightSkinnedShader, g_VlFlashlightSkinnedShaderSize },
            { "vlflashlightweighted", g_VlFlashlightWeightedShader, g_VlFlashlightWeightedShaderSize },
            { "watercheap", g_WaterCheapShader, g_WaterCheapShaderSize },
            { "watercheapf", g_WaterCheapFShader, g_WaterCheapFShaderSize },
            { "watercheapm", g_WaterCheapMShader, g_WaterCheapMShaderSize },
            { "watercheapfm", g_WaterCheapFMShader, g_WaterCheapFMShaderSize },
            { "unlittwotexture", g_UnlitTwoTextureShader, g_UnlitTwoTextureShaderSize },
            { "unlittwotextureskinned", g_UnlitTwoTextureSkinnedShader, g_UnlitTwoTextureSkinnedShaderSize },
            { "unlittwotextureweighted", g_UnlitTwoTextureWeightedShader, g_UnlitTwoTextureWeightedShaderSize },
            { "spriteskinned", g_SpriteSkinnedShader, g_SpriteSkinnedShaderSize },
            { "spriteweighted", g_SpriteWeightedShader, g_SpriteWeightedShaderSize },
            { "water_r0_m0_t0_a0", g_Water_R0_M0_T0_A0Shader, g_Water_R0_M0_T0_A0ShaderSize },
            { "water_r1_m0_t0_a0", g_Water_R1_M0_T0_A0Shader, g_Water_R1_M0_T0_A0ShaderSize },
            { "water_r0_m1_t0_a0", g_Water_R0_M1_T0_A0Shader, g_Water_R0_M1_T0_A0ShaderSize },
            { "water_r1_m1_t0_a0", g_Water_R1_M1_T0_A0Shader, g_Water_R1_M1_T0_A0ShaderSize },
            { "water_r0_m0_t1_a0", g_Water_R0_M0_T1_A0Shader, g_Water_R0_M0_T1_A0ShaderSize },
            { "water_r1_m0_t1_a0", g_Water_R1_M0_T1_A0Shader, g_Water_R1_M0_T1_A0ShaderSize },
            { "water_r0_m1_t1_a0", g_Water_R0_M1_T1_A0Shader, g_Water_R0_M1_T1_A0ShaderSize },
            { "water_r1_m1_t1_a0", g_Water_R1_M1_T1_A0Shader, g_Water_R1_M1_T1_A0ShaderSize },
            { "water_r0_m0_t0_a1", g_Water_R0_M0_T0_A1Shader, g_Water_R0_M0_T0_A1ShaderSize },
            { "water_r1_m0_t0_a1", g_Water_R1_M0_T0_A1Shader, g_Water_R1_M0_T0_A1ShaderSize },
            { "water_r0_m1_t0_a1", g_Water_R0_M1_T0_A1Shader, g_Water_R0_M1_T0_A1ShaderSize },
            { "water_r1_m1_t0_a1", g_Water_R1_M1_T0_A1Shader, g_Water_R1_M1_T0_A1ShaderSize },
            { "water_r0_m0_t1_a1", g_Water_R0_M0_T1_A1Shader, g_Water_R0_M0_T1_A1ShaderSize },
            { "water_r1_m0_t1_a1", g_Water_R1_M0_T1_A1Shader, g_Water_R1_M0_T1_A1ShaderSize },
            { "water_r0_m1_t1_a1", g_Water_R0_M1_T1_A1Shader, g_Water_R0_M1_T1_A1ShaderSize },
            { "water_r1_m1_t1_a1", g_Water_R1_M1_T1_A1Shader, g_Water_R1_M1_T1_A1ShaderSize },
            { "shatteredglass", g_ShatteredGlassShader, g_ShatteredGlassShaderSize },
            { "shatteredglass_envmap", g_ShatteredGlassEnvMapShader, g_ShatteredGlassEnvMapShaderSize },
            { "core", g_CoreShader, g_CoreShaderSize },
            { "coreskinned", g_CoreSkinnedShader, g_CoreSkinnedShaderSize },
            { "coreweighted", g_CoreWeightedShader, g_CoreWeightedShaderSize },
            { "vortwarp", g_VortWarpShader, g_VortWarpShaderSize },
            { "vortwarpskinned", g_VortWarpSkinnedShader, g_VortWarpSkinnedShaderSize },
            { "vortwarpweighted", g_VortWarpWeightedShader, g_VortWarpWeightedShaderSize },
            { "eyeswarp", g_EyesWarpShader, g_EyesWarpShaderSize },
            { "eyeswarpskinned", g_EyesWarpSkinnedShader, g_EyesWarpSkinnedShaderSize },
            { "eyeswarpweighted", g_EyesWarpWeightedShader, g_EyesWarpWeightedShaderSize },
            { "teethwarp", g_TeethWarpShader, g_TeethWarpShaderSize },
            { "teethwarpskinned", g_TeethWarpSkinnedShader, g_TeethWarpSkinnedShaderSize },
            { "teethwarpweighted", g_TeethWarpWeightedShader, g_TeethWarpWeightedShaderSize },
            { "refract_b0_e0", g_RefractB0E0Shader, g_RefractB0E0ShaderSize },
            { "refract_b0_e0_skinned", g_RefractB0E0SkinnedShader, g_RefractB0E0SkinnedShaderSize },
            { "refract_b0_e0_weighted", g_RefractB0E0WeightedShader, g_RefractB0E0WeightedShaderSize },
            { "refract_b1_e0", g_RefractB1E0Shader, g_RefractB1E0ShaderSize },
            { "refract_b1_e0_skinned", g_RefractB1E0SkinnedShader, g_RefractB1E0SkinnedShaderSize },
            { "refract_b1_e0_weighted", g_RefractB1E0WeightedShader, g_RefractB1E0WeightedShaderSize },
            { "refract_b0_e1", g_RefractB0E1Shader, g_RefractB0E1ShaderSize },
            { "refract_b0_e1_skinned", g_RefractB0E1SkinnedShader, g_RefractB0E1SkinnedShaderSize },
            { "refract_b0_e1_weighted", g_RefractB0E1WeightedShader, g_RefractB0E1WeightedShaderSize },
            { "refract_b1_e1", g_RefractB1E1Shader, g_RefractB1E1ShaderSize },
            { "refract_b1_e1_skinned", g_RefractB1E1SkinnedShader, g_RefractB1E1SkinnedShaderSize },
            { "refract_b1_e1_weighted", g_RefractB1E1WeightedShader, g_RefractB1E1WeightedShaderSize },
            { "portalrefract_s0", g_PortalRefractS0Shader, g_PortalRefractS0ShaderSize },
            { "portalrefract_s1", g_PortalRefractS1Shader, g_PortalRefractS1ShaderSize },
            { "portalrefract_s2", g_PortalRefractS2Shader, g_PortalRefractS2ShaderSize },
            { "portal", g_PortalShader, g_PortalShaderSize },
            { "portalaltview", g_PortalAltViewShader, g_PortalAltViewShaderSize },
            { "volumeclouds", g_VolumeCloudsShader, g_VolumeCloudsShaderSize },
            { "volumecloudsskinned", g_VolumeCloudsSkinnedShader, g_VolumeCloudsSkinnedShaderSize },
            { "volumecloudsweighted", g_VolumeCloudsWeightedShader, g_VolumeCloudsWeightedShaderSize },
            { "aftershock", g_AftershockShader, g_AftershockShaderSize },
            { "aftershockskinned", g_AftershockSkinnedShader, g_AftershockSkinnedShaderSize },
            { "aftershockweighted", g_AftershockWeightedShader, g_AftershockWeightedShaderSize },
            { "lightmapped_si", g_LightmappedSiShader, g_LightmappedSiShaderSize },
            { "lightmapped_detail_si", g_LightmappedDetailSiShader, g_LightmappedDetailSiShaderSize },
            { "vertexlit_si", g_VertexLitSiShader, g_VertexLitSiShaderSize },
            { "vertexlit_si_skinned", g_VertexLitSiSkinnedShader, g_VertexLitSiSkinnedShaderSize },
            { "vertexlit_si_weighted", g_VertexLitSiWeightedShader, g_VertexLitSiWeightedShaderSize },
            { "vertexlitenvmap_si", g_VertexLitEnvMapSiShader, g_VertexLitEnvMapSiShaderSize },
            { "vertexlitbump_si", g_VertexLitBumpSiShader, g_VertexLitBumpSiShaderSize },
            { "vertexlitbump_si_skinned", g_VertexLitBumpSiSkinnedShader, g_VertexLitBumpSiSkinnedShaderSize },
            { "vertexlitbump_si_weighted", g_VertexLitBumpSiWeightedShader, g_VertexLitBumpSiWeightedShaderSize },
            { "vertexlitbumpenvmap_si", g_VertexLitBumpEnvMapSiShader, g_VertexLitBumpEnvMapSiShaderSize },
            { "vertexlitbumpenvmap_si_skinned", g_VertexLitBumpEnvMapSiSkinnedShader, g_VertexLitBumpEnvMapSiSkinnedShaderSize },
            { "vertexlitbumpenvmap_si_weighted", g_VertexLitBumpEnvMapSiWeightedShader, g_VertexLitBumpEnvMapSiWeightedShaderSize },
#define HL2U_HEIGHTFOG_BLOB(base, file, symbol) { file, symbol, symbol##Size },
            HL2U_HEIGHTFOG_PROGRAMS(HL2U_HEIGHTFOG_BLOB)
#undef HL2U_HEIGHTFOG_BLOB
        };
    }

    bool IsBuiltinShaderAvailable(BuiltinShader_t which)
    {
        if (which < 0 || which >= BUILTIN_SHADER_COUNT)
        {
            return false;
        }
        return s_Blobs[which].m_nSize != 0;
    }

    BuiltinShader_t HeightFogVariant(BuiltinShader_t which)
    {
        switch (which)
        {
#define HL2U_HEIGHTFOG_CASE(base, file, symbol) \
        case BUILTIN_SHADER_##base: return BUILTIN_SHADER_##base##_HF;
        HL2U_HEIGHTFOG_PROGRAMS(HL2U_HEIGHTFOG_CASE)
#undef HL2U_HEIGHTFOG_CASE
        default:
            return BUILTIN_SHADER_COUNT;
        }
    }

    bool LoadBuiltinProgram(CGX2Program& program, BuiltinShader_t which,
                            const ProgramAttrib_t* pAttribs, int nAttribCount)
    {
        if (which < 0 || which >= BUILTIN_SHADER_COUNT)
        {
            WHBLogPrintf("HL2U: unknown built-in shader %d", (int)which);
            return false;
        }

        const BuiltinShaderBlob_t& blob = s_Blobs[which];
        if (blob.m_nSize == 0)
        {
            WHBLogPrintf("HL2U: built-in shader '%s' was not compiled in - build "
                         "with tools/latte-assembler installed (see docs/BUILD.md)",
                         blob.m_pszName);
            return false;
        }

        if (!program.Load(blob.m_pData, blob.m_nSize, pAttribs, nAttribCount))
        {
            WHBLogPrintf("HL2U: built-in shader '%s' failed to load", blob.m_pszName);
            return false;
        }

        WHBLogPrintf("HL2U: built-in shader '%s' ready", blob.m_pszName);
        return true;
    }

}  // namespace gx2
