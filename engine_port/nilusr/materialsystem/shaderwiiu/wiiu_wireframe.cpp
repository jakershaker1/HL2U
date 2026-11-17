//=============================================================================
// Wireframe_DX9 - the material system's missing-shader shader.
//
// CMaterial::InitializeShader (materialsystem/cmaterial.cpp) substitutes
// MissingShaderName() - "Wireframe_DX9" on this platform - for any shader name
// the shader DLLs do not register, and on a LINUX build it Error()s if that
// one is missing too ("Shader 'Wireframe' for material 'debug/debugwireframe'
// not found"). The engine's InitMaterialSystem -> InitDebugMaterials loads
// debug/debugwireframe and twenty more debug materials, several of them on
// shaders this port does not have (DepthWrite, WriteZ, ShadowBuild, ...), so
// Host_Init cannot pass that step without it (docs/ENGINE_BRINGUP.md
// section 9.14). With it, an unknown shader degrades to a wireframe, as on PC.
//
// Valve's Wireframe_DX9 (stdshaders/wireframe_dx9.cpp) is VertexLitGeneric
// with three flags: NO_DEBUG_OVERRIDE, NOFOG and WIREFRAME. WIREFRAME is what
// CBaseShader::SetInitialShadowState turns into
// PolyMode( FRONT_AND_BACK, LINE ), which the GX2 backend maps to
// GX2_POLYGON_MODE_LINE (gx2_shadowstate.cpp). The flags are Valve's; the
// lines are drawn with the port's vertex-colour program rather than the
// vertex-lit one, because a debug overlay or a missing-shader stand-in is a
// diagnostic, and an ambient-cube-lit line says nothing a coloured one does
// not.
//
// Registration: like every shader in this directory, from a static
// initializer - nilusr_shaderwiiu is whole-archived (CMakeLists.txt).
//=============================================================================

#include "shaderlib/cshader.h"

// memdbgon must be the last include file in a .cpp file
#include "tier0/memdbgon.h"

DEFINE_FALLBACK_SHADER( Wireframe, Wireframe_DX9 )

BEGIN_SHADER( Wireframe_DX9,
              "Lines in vertex colour. The material system's stand-in for a "
              "shader that does not exist, and the debug wireframe shader." )

    BEGIN_SHADER_PARAMS
    END_SHADER_PARAMS

    SHADER_INIT_PARAMS()
    {
        SET_FLAGS( MATERIAL_VAR_NO_DEBUG_OVERRIDE );
        SET_FLAGS( MATERIAL_VAR_NOFOG );
        SET_FLAGS( MATERIAL_VAR_WIREFRAME );
    }

    SHADER_INIT
    {
    }

    SHADER_DRAW
    {
        SHADOW_STATE
        {
            SetInitialShadowState();

            // Depth test, culling and the line poly mode come from
            // SetInitialShadowState and the material's flags ($ignorez,
            // $nocull, WIREFRAME); nothing here overrides them.
            pShaderShadow->VertexShaderVertexFormat(
                VERTEX_POSITION | VERTEX_COLOR, 0, NULL, 0 );
            pShaderShadow->SetVertexShader( "wiiu_vertexcolor_vs", 0 );
            pShaderShadow->SetPixelShader( "wiiu_vertexcolor_ps", 0 );
        }

        DYNAMIC_STATE
        {
        }

        Draw();
    }

END_SHADER
