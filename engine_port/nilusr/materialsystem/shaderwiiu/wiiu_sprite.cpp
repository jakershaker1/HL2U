//=============================================================================
// Sprite_DX9 - the sprite shader: flashes, glows, smoke puffs, env_sprite.
//
// Valve's stdshaders/sprite_dx9.cpp. The client builds sprite quads on the CPU
// (orientation is already applied by the time they reach a shader:
// $spriteorientation and $spriteorigin matter to the engine, not here) and
// draws them with a material on this shader. The per-render-mode blending is
// the whole of the shader: the materials the engine precaches are the
// "*_rendermode_N" variants, one per kRender* value (const.h):
//
//   0 kRenderNormal            src, opaque, depth-written
//   1 kRenderTransColor        src*a + dest*(1-a)
//   2 kRenderTransTexture      src*a + dest*(1-a)
//   3 kRenderGlow              src*a + dest, no depth test (fixed screen size)
//   4 kRenderTransAlpha        src*srca + dest*(1-srca)
//   5 kRenderTransAdd          src*a + dest, colour/vertex colour constants
//   7 kRenderTransAddFrameBlend  two additive passes blending two animation frames
//   8 kRenderTransAlphaAdd     src*srca + dest*(1-srca), then dest*(1-srca) + src
//   9 kRenderWorldGlow         as Glow (the engine scales it with distance)
//
// Render state per mode is transcribed from Valve unchanged, including the
// second pass of TransAlphaAdd (which starts from SetInitialShadowState) and
// both passes of the frame blend. Valve's materials always draw with culling
// off.
//
// One program serves every mode: tex_vertexcolor.vsh and sprite.psh compute
//
//     texel * vertex colour * constant colour
//
// where a mode that does not use the vertex colour fetches it as constant
// white (static index 1, the same device TexturedWiiU uses) and a mode that does
// not use the constant colour loads white into it. That is exactly Valve's
// VERTEXCOLOR / CONSTANTCOLOR combos folded into data.
//
// Differences from Valve, none of which changes which pixels are covered or
// how they blend:
//   - No sRGB. Valve's $nosrgb defaults to 1 for sprites (set in
//     SHADER_INIT_PARAMS below, as Valve does), so the common case matches; a
//     sprite that opts into sRGB is drawn as if it had not.
//   - No fog. Valve fogs a normal/alpha sprite towards the fog colour and an
//     additive one towards black; the port's world and model shaders fog in the
//     vertex shader and this program does not. Sprites inside fog are brighter
//     (or more opaque) with distance than on PC. FogToFogColor/FogToBlack are
//     kept as Valve's statement of intent.
//   - No HDR colour scale ($hdrcolorscale): the port runs with HDR off.
//   - The constant colour is pixel C1, not Valve's c0: the backend rewrites C0
//     with the fog colour on every draw.
//=============================================================================

#include "shaderlib/cshader.h"
#include "const.h"

// memdbgon must be the last include file in a .cpp file
#include "tier0/memdbgon.h"

#define SPR_VP_PARALLEL_UPRIGHT		0
#define SPR_FACING_UPRIGHT			1
#define SPR_VP_PARALLEL				2
#define SPR_ORIENTED				3
#define SPR_VP_PARALLEL_ORIENTED	4

DEFINE_FALLBACK_SHADER( Sprite, Sprite_DX9 )

BEGIN_SHADER( Sprite_DX9, "Help for Sprite_DX9" )

    BEGIN_SHADER_PARAMS
        SHADER_PARAM( SPRITEORIGIN, SHADER_PARAM_TYPE_VEC3, "[0 0 0]", "sprite origin" )
        SHADER_PARAM( SPRITEORIENTATION, SHADER_PARAM_TYPE_INTEGER, "0", "sprite orientation" )
        SHADER_PARAM( SPRITERENDERMODE, SHADER_PARAM_TYPE_INTEGER, "0", "sprite rendermode" )
        SHADER_PARAM( IGNOREVERTEXCOLORS, SHADER_PARAM_TYPE_BOOL, "1", "ignore vertex colors" )
        SHADER_PARAM( NOSRGB, SHADER_PARAM_TYPE_BOOL, "0", "do not operate in srgb space" )
        SHADER_PARAM( HDRCOLORSCALE, SHADER_PARAM_TYPE_FLOAT, "1.0", "hdr color scale" )
    END_SHADER_PARAMS

    SHADER_INIT_PARAMS()
    {
        if ( !params[ALPHA]->IsDefined() )
        {
            params[ALPHA]->SetFloatValue( 1.0f );
        }

        if ( !params[HDRCOLORSCALE]->IsDefined() )
        {
            params[HDRCOLORSCALE]->SetFloatValue( 1.0f );
        }

        if ( !params[NOSRGB]->IsDefined() )
        {
            params[NOSRGB]->SetIntValue( 1 );
        }

        SET_FLAGS( MATERIAL_VAR_NO_DEBUG_OVERRIDE );
        SET_FLAGS( MATERIAL_VAR_VERTEXCOLOR );
        SET_FLAGS( MATERIAL_VAR_VERTEXALPHA );

        if ( params[SPRITEORIENTATION]->IsDefined() )
        {
            const char *orientationString = params[SPRITEORIENTATION]->GetStringValue();
            if ( Q_stricmp( orientationString, "parallel_upright" ) == 0 )
            {
                params[SPRITEORIENTATION]->SetIntValue( SPR_VP_PARALLEL_UPRIGHT );
            }
            else if ( Q_stricmp( orientationString, "facing_upright" ) == 0 )
            {
                params[SPRITEORIENTATION]->SetIntValue( SPR_FACING_UPRIGHT );
            }
            else if ( Q_stricmp( orientationString, "vp_parallel" ) == 0 )
            {
                params[SPRITEORIENTATION]->SetIntValue( SPR_VP_PARALLEL );
            }
            else if ( Q_stricmp( orientationString, "oriented" ) == 0 )
            {
                params[SPRITEORIENTATION]->SetIntValue( SPR_ORIENTED );
            }
            else if ( Q_stricmp( orientationString, "vp_parallel_oriented" ) == 0 )
            {
                params[SPRITEORIENTATION]->SetIntValue( SPR_VP_PARALLEL_ORIENTED );
            }
            else
            {
                Warning( "error with $spriteOrientation\n" );
                params[SPRITEORIENTATION]->SetIntValue( SPR_VP_PARALLEL_UPRIGHT );
            }
        }
        else
        {
            // The default.
            params[SPRITEORIENTATION]->SetIntValue( SPR_VP_PARALLEL_UPRIGHT );
        }
    }

    SHADER_INIT
    {
        LoadTexture( BASETEXTURE );
    }

#define SHADER_USE_VERTEX_COLOR		1
#define SHADER_USE_CONSTANT_COLOR	2

    void SetSpriteCommonShadowState( unsigned int shaderFlags )
    {
        s_pShaderShadow->EnableTexture( SHADER_SAMPLER0, true );

        unsigned int flags = VERTEX_POSITION;
        if ( shaderFlags & SHADER_USE_VERTEX_COLOR )
        {
            flags |= VERTEX_COLOR;
        }
        int numTexCoords = 1;
        s_pShaderShadow->VertexShaderVertexFormat( flags, numTexCoords, 0, 0 );

        // Static 0 reads the vertex colour, 1 substitutes white.
        const int nStatic = ( shaderFlags & SHADER_USE_VERTEX_COLOR ) ? 0 : 1;
        s_pShaderShadow->SetVertexShader( "wiiu_sprite_vs", nStatic );
        s_pShaderShadow->SetPixelShader( "wiiu_sprite_ps", nStatic );
    }

    // The constant colour the pixel shader multiplies by: $color and $alpha
    // for the modes that use it, white for the rest.
    void SetSpriteColor( unsigned int shaderFlags )
    {
        float c[4] = { 1.0f, 1.0f, 1.0f, 1.0f };
        if ( shaderFlags & SHADER_USE_CONSTANT_COLOR )
        {
            if ( s_ppParams[COLOR]->IsDefined() )
            {
                s_ppParams[COLOR]->GetVecValue( c, 3 );
            }
            c[3] = s_ppParams[ALPHA]->GetFloatValue();
        }
        s_pShaderAPI->SetPixelShaderConstant( 1, c, 1 );
    }

    void SetSpriteCommonDynamicState( unsigned int shaderFlags )
    {
        BindTexture( SHADER_SAMPLER0, BASETEXTURE, FRAME );
        SetSpriteColor( shaderFlags );
        s_pShaderAPI->SetVertexShaderIndex( 0 );
    }

    SHADER_DRAW
    {
        SHADOW_STATE
        {
            pShaderShadow->EnableCulling( false );
        }

        switch ( params[SPRITERENDERMODE]->GetIntValue() )
        {
        case kRenderNormal:
            SHADOW_STATE
            {
                FogToFogColor();

                SetSpriteCommonShadowState( 0 );
            }
            DYNAMIC_STATE
            {
                SetSpriteCommonDynamicState( 0 );
            }
            Draw();
            break;

        case kRenderTransColor:
        case kRenderTransTexture:
            SHADOW_STATE
            {
                pShaderShadow->EnableDepthWrites( false );
                pShaderShadow->EnableBlending( true );
                pShaderShadow->BlendFunc( SHADER_BLEND_SRC_ALPHA, SHADER_BLEND_ONE_MINUS_SRC_ALPHA );

                FogToFogColor();

                SetSpriteCommonShadowState( SHADER_USE_VERTEX_COLOR );
            }
            DYNAMIC_STATE
            {
                SetSpriteCommonDynamicState( SHADER_USE_VERTEX_COLOR );
            }
            Draw();
            break;

        case kRenderGlow:
        case kRenderWorldGlow:
            SHADOW_STATE
            {
                pShaderShadow->EnableDepthWrites( false );
                pShaderShadow->EnableDepthTest( false );
                pShaderShadow->EnableBlending( true );
                pShaderShadow->BlendFunc( SHADER_BLEND_SRC_ALPHA, SHADER_BLEND_ONE );

                FogToBlack();

                SetSpriteCommonShadowState( SHADER_USE_VERTEX_COLOR );
            }
            DYNAMIC_STATE
            {
                SetSpriteCommonDynamicState( SHADER_USE_VERTEX_COLOR );
            }
            Draw();
            break;

        case kRenderTransAlpha:
            SHADOW_STATE
            {
                pShaderShadow->EnableDepthWrites( false );
                pShaderShadow->EnableBlending( true );
                pShaderShadow->BlendFunc( SHADER_BLEND_SRC_ALPHA, SHADER_BLEND_ONE_MINUS_SRC_ALPHA );

                FogToFogColor();

                SetSpriteCommonShadowState( SHADER_USE_VERTEX_COLOR );
            }
            DYNAMIC_STATE
            {
                SetSpriteCommonDynamicState( SHADER_USE_VERTEX_COLOR );
            }
            Draw();
            break;

        case kRenderTransAlphaAdd:
            SHADOW_STATE
            {
                pShaderShadow->EnableDepthWrites( false );
                pShaderShadow->EnableBlending( true );
                pShaderShadow->BlendFunc( SHADER_BLEND_SRC_ALPHA, SHADER_BLEND_ONE_MINUS_SRC_ALPHA );

                FogToFogColor();

                SetSpriteCommonShadowState( SHADER_USE_VERTEX_COLOR );
            }
            DYNAMIC_STATE
            {
                SetSpriteCommonDynamicState( SHADER_USE_VERTEX_COLOR );
            }
            Draw();

            SHADOW_STATE
            {
                SetInitialShadowState();
                pShaderShadow->EnableDepthWrites( false );
                pShaderShadow->EnableBlending( true );
                pShaderShadow->BlendFunc( SHADER_BLEND_ONE_MINUS_SRC_ALPHA, SHADER_BLEND_ONE );

                FogToBlack();

                SetSpriteCommonShadowState( SHADER_USE_VERTEX_COLOR );
            }
            DYNAMIC_STATE
            {
                SetSpriteCommonDynamicState( SHADER_USE_VERTEX_COLOR );
            }
            Draw();
            break;

        case kRenderTransAdd:
            {
                unsigned int flags = SHADER_USE_CONSTANT_COLOR;
                if ( !params[IGNOREVERTEXCOLORS]->GetIntValue() )
                {
                    flags |= SHADER_USE_VERTEX_COLOR;
                }
                SHADOW_STATE
                {
                    pShaderShadow->EnableDepthWrites( false );
                    pShaderShadow->EnableBlending( true );
                    pShaderShadow->BlendFunc( SHADER_BLEND_SRC_ALPHA, SHADER_BLEND_ONE );

                    FogToBlack();

                    SetSpriteCommonShadowState( flags );
                }
                DYNAMIC_STATE
                {
                    SetSpriteCommonDynamicState( flags );
                }
            }
            Draw();
            break;

        case kRenderTransAddFrameBlend:
            {
                float flFrame = params[FRAME]->GetFloatValue();
                float flFade = params[ALPHA]->GetFloatValue();
                unsigned int flags = SHADER_USE_CONSTANT_COLOR;
                if ( !params[IGNOREVERTEXCOLORS]->GetIntValue() )
                {
                    flags |= SHADER_USE_VERTEX_COLOR;
                }
                SHADOW_STATE
                {
                    pShaderShadow->EnableDepthWrites( false );
                    pShaderShadow->EnableBlending( true );
                    pShaderShadow->BlendFunc( SHADER_BLEND_SRC_ALPHA, SHADER_BLEND_ONE );

                    FogToBlack();

                    SetSpriteCommonShadowState( flags );
                }
                DYNAMIC_STATE
                {
                    // This frame, fading out as the fraction advances.
                    float frameBlendAlpha = 1.0f - ( flFrame - (int)flFrame );
                    ITexture *pTexture = params[BASETEXTURE]->GetTextureValue();
                    BindTexture( SHADER_SAMPLER0, pTexture, (int)flFrame );

                    float color[4];
                    color[0] = color[1] = color[2] = flFade * frameBlendAlpha;
                    color[3] = 1.0f;
                    pShaderAPI->SetPixelShaderConstant( 1, color, 1 );
                    pShaderAPI->SetVertexShaderIndex( 0 );
                }
                Draw();

                SHADOW_STATE
                {
                    FogToBlack();

                    SetSpriteCommonShadowState( flags );
                }
                DYNAMIC_STATE
                {
                    // The next frame, fading in.
                    float frameBlendAlpha = ( flFrame - (int)flFrame );
                    ITexture *pTexture = params[BASETEXTURE]->GetTextureValue();
                    int numAnimationFrames = pTexture->GetNumAnimationFrames();
                    BindTexture( SHADER_SAMPLER0, pTexture, ( (int)flFrame + 1 ) % numAnimationFrames );

                    float color[4];
                    color[0] = color[1] = color[2] = flFade * frameBlendAlpha;
                    color[3] = 1.0f;
                    pShaderAPI->SetPixelShaderConstant( 1, color, 1 );
                    pShaderAPI->SetVertexShaderIndex( 0 );
                }
                Draw();
            }
            break;

        default:
            ShaderWarning( "shader Sprite: Unknown sprite render mode\n" );
            break;
        }
    }

END_SHADER
