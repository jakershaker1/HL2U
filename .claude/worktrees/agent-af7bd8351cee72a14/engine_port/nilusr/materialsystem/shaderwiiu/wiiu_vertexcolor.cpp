//=============================================================================
// VertexColorWiiU - the port's first IShader.
//
// Purpose:
//   Until this existed, no material could draw at all: the shader dictionary
//   was empty, so every material resolved to the error material and every
//   IMesh::Draw ran a material with zero passes. This is the smallest thing
//   that makes the whole material path real - bind a material, take a
//   snapshot, run a pass, submit geometry.
//
//   It draws vertex colours with no texture and no lighting, which is exactly
//   what the built-in debug_transform program does. Textures, and the Source
//   shaders that need them (UnlitGeneric first), come with the rest of M2 -
//   see docs/RENDERER.md section 5.6.
//
// On the shader name:
//   Deliberately not "UnlitGeneric". Claiming a Source shader name means
//   inheriting its parameter contract - $basetexture, $vertexalpha,
//   $translucent and the rest - and quietly ignoring most of it. A distinct
//   name keeps "the material path works" separate from "UnlitGeneric works",
//   which are different claims.
//
// Registration:
//   END_SHADER leaves a file-scope instance whose constructor calls
//   GetShaderDLL()->InsertShader(). Nothing references that object by symbol,
//   so this translation unit MUST be linked with --whole-archive or the
//   linker drops it and the shader silently does not exist. See
//   HL2U_WHOLE_ARCHIVE_LIBS in engine_port/CMakeLists.txt.
//=============================================================================

#include "shaderlib/cshader.h"

// memdbgon must be the last include file in a .cpp file
#include "tier0/memdbgon.h"

BEGIN_SHADER( VertexColorWiiU,
              "Vertex-coloured, untextured. Bring-up shader for the Wii U GX2 backend." )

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
            // Screen-space geometry for now: depth testing would compare
            // against a depth buffer nothing else writes.
            pShaderShadow->EnableDepthTest( false );
            pShaderShadow->EnableDepthWrites( false );

            // No culling, so winding order cannot make a quad invisible while
            // the rest of the path is being brought up.
            pShaderShadow->EnableCulling( false );

            pShaderShadow->EnableAlphaTest( false );
            pShaderShadow->EnableBlending( false );

            // Position and colour only. This is what the material system uses
            // to size vertices, so it has to match what the shader reads.
            pShaderShadow->VertexShaderVertexFormat(
                VERTEX_POSITION | VERTEX_COLOR, 0, NULL, 0 );

            // The GX2 backend resolves these names to a built-in program; the
            // names are what a real resolver will key on later.
            pShaderShadow->SetVertexShader( "wiiu_vertexcolor_vs", 0 );
            pShaderShadow->SetPixelShader( "wiiu_vertexcolor_ps", 0 );
        }

        DYNAMIC_STATE
        {
            // Nothing per-draw yet. cModelViewProj is uploaded by the backend
            // from the matrix stacks, the same way shaderapidx9 does it, so
            // there is no shader-specific constant to set here.
        }

        Draw();
    }

END_SHADER
