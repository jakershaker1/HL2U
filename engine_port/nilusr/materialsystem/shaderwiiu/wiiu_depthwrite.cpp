//=============================================================================
// DepthWrite - geometry drawn for its depth alone.
//
// Valve's stdshaders/depthwrite.cpp. StudioRender and the client create it as
// the procedural materials __depthwrite00..11 (flashlight shadow depth maps,
// via IMaterialSystem), __colordepthwrite00..11 (the SSAO depth prepass) and
// __particlesdepthwrite. Every one is the same shader with a different pair of
// flags: $alphatest (clip by the base texture's alpha) and $nocull, and
// $color_depth (write the depth into the colour buffer instead of only the
// depth buffer).
//
// Render state is Valve's:
//   - $color_depth 0: colour and alpha writes off, and a slope-scaled depth
//     bias (SHADER_POLYOFFSET_SHADOW_BIAS) so the filtering shader that later
//     samples the depth does not need its own constant bias.
//   - $color_depth 1: colour writes on, no bias, alpha writes off.
//   - Culling only for alpha-clipped geometry that is not $nocull; plain
//     depth passes draw both faces, because a flashlight's near plane can clip
//     a closed mesh open.
//   - Alpha clip: base texture sampled, pixel dropped under the threshold
//     (0.7, or $alphatestreference when set).
//
// Programs: the vertex half is depthuv.vsh (and its skinned and weighted
// versions); the pixel halves are depthwrite.psh and depthwrite_color.psh.
// The skinning combo is the dynamic index, as in VertexLitGenericWiiU.
//
// Differences from Valve:
//   - The alpha clip is the pass's hardware alpha test (GEQUAL against the
//     threshold) rather than a clip() in the pixel shader. Same condition.
//     With $color_depth the program's output alpha is the texel's, so the test
//     has something to compare; alpha writes are off, so it is never stored.
//   - Vertex compression and the SM3 vertex-texture morph path are not used:
//     this backend has neither. Flexed (morphed) vertices are skinned
//     on the CPU by StudioRender before they get here.
//   - The 4000-unit far plane for $color_depth is Valve's arbitrary constant,
//     passed in c1.y as it does; the near constant (c1.x, 7) is set for
//     parity but no program reads it.
//   - sRGB read of the base texture is not done (this backend has no sRGB).
//     Only the alpha channel is used, which is never sRGB.
//=============================================================================

#include "shaderlib/cshader.h"
#include "wiiu_shaderutil.h"

// memdbgon must be the last include file in a .cpp file
#include "tier0/memdbgon.h"

BEGIN_SHADER_FLAGS( DepthWrite, "Help for Depth Write", SHADER_NOT_EDITABLE )

    BEGIN_SHADER_PARAMS
        SHADER_PARAM( ALPHATESTREFERENCE, SHADER_PARAM_TYPE_FLOAT, "", "Alpha reference value" )
        SHADER_PARAM( COLOR_DEPTH, SHADER_PARAM_TYPE_BOOL, "0", "Write depth as color" )
    END_SHADER_PARAMS

    SHADER_INIT_PARAMS()
    {
        SET_FLAGS2( MATERIAL_VAR2_SUPPORTS_HW_SKINNING );
    }

    SHADER_INIT
    {
        // Valve's DepthWrite loads nothing: its callers (StudioRender's
        // per-mesh draw, the client's depth passes) hand it the caster's
        // texture with SetTextureValue before each draw. A material that names
        // $basetexture in its own VMT is a different caller and needs the
        // texture loaded - and loading it is a no-op for the other kind, whose
        // variable is already a texture.
        if ( params[BASETEXTURE]->IsDefined() && !params[BASETEXTURE]->IsTexture() )
        {
            LoadTexture( BASETEXTURE );
        }
    }

    SHADER_DRAW
    {
        const bool bAlphaClip = IS_FLAG_SET( MATERIAL_VAR_ALPHATEST );
        const int nColorDepth = params[COLOR_DEPTH]->IsDefined() ? params[COLOR_DEPTH]->GetIntValue() : 0;

        SHADOW_STATE
        {
            unsigned int flags = VERTEX_POSITION | VERTEX_FORMAT_COMPRESSED;
            int nTexCoordCount = 1;
            int userDataSize = 0;
            pShaderShadow->VertexShaderVertexFormat( flags, nTexCoordCount, NULL, userDataSize );

            if ( nColorDepth == 0 )
            {
                // Bias primitives when rendering into a shadow map so we get
                // slope-scaled depth bias rather than a constant one later.
                pShaderShadow->EnablePolyOffset( SHADER_POLYOFFSET_SHADOW_BIAS );
            }

            // Only the depth texture is sampled later, so colour is off - for
            // the double-speed fill that buys on hardware that has it.
            pShaderShadow->EnableColorWrites( nColorDepth == 1 );
            pShaderShadow->EnableAlphaWrites( false );

            // Don't backface-cull unless alpha clipping: the geometry can be
            // clipped open by the flashlight's near plane. A material already
            // marked $nocull is left unculled.
            pShaderShadow->EnableCulling( bAlphaClip && !IS_FLAG_SET( MATERIAL_VAR_NOCULL ) );

            // The programs always sample sampler 0 (the pixel shader's texel
            // is the alpha test's input); a pass without alpha clip binds
            // white in the dynamic state and leaves the test off.
            pShaderShadow->EnableTexture( SHADER_SAMPLER0, true );
            if ( bAlphaClip )
            {
                float flRef = params[ALPHATESTREFERENCE]->GetFloatValue();
                if ( flRef <= 0.0f )
                {
                    flRef = 0.7f;
                }
                pShaderShadow->EnableAlphaTest( true );
                pShaderShadow->AlphaFunc( SHADER_ALPHAFUNC_GEQUAL, flRef );
            }

            pShaderShadow->SetVertexShader( "wiiu_depthwrite_vs", nColorDepth ? 1 : 0 );
            pShaderShadow->SetPixelShader( "wiiu_depthwrite_ps", nColorDepth ? 1 : 0 );
        }

        DYNAMIC_STATE
        {
            if ( bAlphaClip && params[BASETEXTURE]->IsTexture() )
            {
                BindTexture( SHADER_SAMPLER0, BASETEXTURE, FRAME );
            }
            else
            {
                pShaderAPI->BindStandardTexture( SHADER_SAMPLER0, TEXTURE_WHITE );
            }

            // Valve passes the texture coordinate straight through.
            wiiu_shader::SetIdentityTextureTransform( pShaderAPI, VERTEX_SHADER_SHADER_SPECIFIC_CONST_0 );

            pShaderAPI->SetVertexShaderIndex( wiiu_shader::SkinningCombo( pShaderAPI ) );

            // Arbitrary near and far, as the real ones are too far (30,000).
            float vParms[4] = { 7.0f, 4000.0f, 0.0f, 0.0f };
            pShaderAPI->SetPixelShaderConstant( 1, vParms, 1 );
        }

        Draw();
    }

END_SHADER
