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
