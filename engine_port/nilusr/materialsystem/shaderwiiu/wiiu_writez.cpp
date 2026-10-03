//=============================================================================
// WriteZ_DX9 - geometry that writes depth and nothing else.
//
// Valve's stdshaders/writez_dx9.cpp. The engine loads engine/writez
// (matsys_interface.cpp g_pMaterialWriteZ, view.cpp g_material_WriteZ,
// c_vguiscreen.cpp and the jeep's radar panel) to stamp a surface into the
// depth buffer without touching the colour buffer: an invisible occluder, or
// the back of a VGUI screen that must hide what is behind it.
//
// Render state is Valve's, unchanged: colour and alpha writes off, everything
// else as SetInitialShadowState leaves it (depth test and writes on, backface
// culling, honouring $ignorez / $nocull).
//
// The program is the port's vertex-colour one. Valve's writez_vs20 is
// "oPos = mul( vPos, cModelViewProj )" and nothing else, which is exactly what
// wiiu_vertexcolor_vs does for the position; its colour output goes to a pass
// whose colour writes are off. That is the "render state over a standard
// program" case, so there is no new Latte source.
//
// Differences from Valve, none of which changes what is drawn:
//   - No fog combo (DOWATERFOG). Valve's vertex shader computes no fog for
//     this shader either; the combo only picks the shader permutation.
//   - Vertex compression is not requested at runtime: this backend's
//     meshes are uncompressed (VERTEX_FORMAT_COMPRESSED is stripped in
//     gx2_shadowstate.cpp), so the COMPRESSED_VERTS combo has nothing to pick.
//   - Valve's pixel shader (white_ps20) is only bound on platforms that
//     demand one; GX2 does, and the vertex-colour pixel shader plays that
//     part. With colour writes off it is never observable.
//=============================================================================

#include "shaderlib/cshader.h"

// memdbgon must be the last include file in a .cpp file
#include "tier0/memdbgon.h"

DEFINE_FALLBACK_SHADER( WriteZ, WriteZ_DX9 )

BEGIN_SHADER_FLAGS( WriteZ_DX9, "Help for WriteZ", SHADER_NOT_EDITABLE )

    BEGIN_SHADER_PARAMS
    END_SHADER_PARAMS

    SHADER_INIT_PARAMS()
    {
    }

    SHADER_INIT
    {
    }

    SHADER_DRAW
    {
        SHADOW_STATE
        {
            pShaderShadow->EnableColorWrites( false );
            pShaderShadow->EnableAlphaWrites( false );

            // Valve's stream format: position only (the compression flag and
            // the unused texcoord count are as it states them).
            unsigned int flags = VERTEX_POSITION | VERTEX_FORMAT_COMPRESSED;
            int nTexCoordCount = 1;
            int userDataSize = 0;
            pShaderShadow->VertexShaderVertexFormat( flags, nTexCoordCount, NULL, userDataSize );

            pShaderShadow->SetVertexShader( "wiiu_vertexcolor_vs", 0 );
            pShaderShadow->SetPixelShader( "wiiu_vertexcolor_ps", 0 );
        }

        DYNAMIC_STATE
        {
        }

        Draw();
    }

END_SHADER
