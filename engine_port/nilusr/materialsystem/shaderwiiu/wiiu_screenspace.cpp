//=============================================================================
// The screen-space effect shaders: screenspace_general, Downsample[_nohdr],
// BlurFilterX/Y, Engine_Post, floattoscreen, floatcombine, MotionBlur and
// IntroScreenSpaceEffect.
//
// All of them draw one full-screen quad (IMatRenderContext::
// DrawScreenSpaceRectangle, already in clip space) from a render target, and
// are driven by the client's post-processing (game/client/viewpostprocess.cpp)
// and the opening sequence (viewrender.cpp DrawIntro...). Which of them a
// non-HDR HL2 actually executes - and so which are exact transcriptions and
// which are documented stand-ins:
//
//   Executed in HDR_TYPE_NONE (this port), exact:
//     Downsample_nohdr, BlurFilterX, BlurFilterY and screenspace_general's
//     bloomadd_ps20: HL2's non-HDR bloom (Generate8BitBloomTexture:
//     full frame -> _rt_SmallFB0 (downsample), -> _rt_SmallFB1 (blur X),
//     -> _rt_SmallFB0 (blur Y), then dev/bloomadd adds it to the frame).
//     IntroScreenSpaceEffect: the G-Man opening of d1_trainstation_01 (mode 5 with
//     its HSV step, ss_intro5).
//   Executed only on rare paths, simplified:
//     Engine_Post: the client uses it only for colour correction or (360-only)
//     software AA; bloom and colour correction are done, AA is not.
//     MotionBlur: opt-in ($mat_motion_blur_enabled); exact.
//   Reachable only with HDR on (HDR_TYPE_FLOAT / _INTEGER), which this port
//   never selects: Downsample, floattoscreen, floatcombine, and screenspace
//   general's luminance_compare / constant_color (the HDR auto-exposure
//   histogram). They are registered so the materials resolve, as stand-ins:
//   the four-tap average, a copy, the frame plus bloom, and the two helpers
//   without the pixel-shader depth output.
//
// Render state is Valve's per shader. Programs: ssfx.vsh (clip-space quad) and
// the ss_*.psh pixel programs - the static index of "wiiu_ssfx_vs" selects the
// pixel program (the list is in gx2_programcache.cpp).
//
// Differences from Valve, common to all: no sRGB read or write (Valve turns
// them on only for OS X in most of these, and for the intro/post shaders only
// when the material asks); pixel constants are shifted by one register,
// Valve's c0 -> C1, because the backend rewrites C0 with the fog colour every
// draw. The shaders' extra vertex-shader taps are added in the pixel shaders.
//=============================================================================

#include "shaderlib/cshader.h"
#include "convar.h"

// memdbgon must be the last include file in a .cpp file
#include "tier0/memdbgon.h"

// Static index of "wiiu_ssfx_vs" per pixel program - the order of
// ss_names in the generator (gen_ss.py), which is the order of the registry.
enum SSFXProgram_t
{
    SSFX_BLOOMADD = 0,
    SSFX_COPY,
    SSFX_CONSTANT,
    SSFX_LUMCOMPARE,
    SSFX_DOWNSAMPLE_NOHDR,
    SSFX_DOWNSAMPLE_AVG,
    SSFX_BLUR,
    SSFX_ENGINE_POST,
    SSFX_FLOATCOMBINE,
    SSFX_MOTION1,       // 7 samples; 2 and 3 follow (11, 15)
    SSFX_MOTION2,
    SSFX_MOTION3,
    SSFX_INTRO0,        // modes 0..8 follow
};

static ConVar r_bloomtintr( "r_bloomtintr", "0.3" );
static ConVar r_bloomtintg( "r_bloomtintg", "0.59" );
static ConVar r_bloomtintb( "r_bloomtintb", "0.11" );
static ConVar r_bloomtintexponent( "r_bloomtintexponent", "2.2" );
static ConVar mat_motion_blur_percent_of_screen_max( "mat_motion_blur_percent_of_screen_max", "4.0" );

//-----------------------------------------------------------------------------
// screenspace_general: a meta-shader, the pixel program named by $pixshader.
//-----------------------------------------------------------------------------
DEFINE_FALLBACK_SHADER( screenspace_general, screenspace_general_dx9 )
BEGIN_SHADER_FLAGS( screenspace_general_dx9, "Help for screenspace_general", SHADER_NOT_EDITABLE )
    BEGIN_SHADER_PARAMS
        SHADER_PARAM( C0_X, SHADER_PARAM_TYPE_FLOAT, "0", "" )
        SHADER_PARAM( C0_Y, SHADER_PARAM_TYPE_FLOAT, "0", "" )
        SHADER_PARAM( C0_Z, SHADER_PARAM_TYPE_FLOAT, "0", "" )
        SHADER_PARAM( C0_W, SHADER_PARAM_TYPE_FLOAT, "0", "" )
        SHADER_PARAM( C1_X, SHADER_PARAM_TYPE_FLOAT, "0", "" )
        SHADER_PARAM( C1_Y, SHADER_PARAM_TYPE_FLOAT, "0", "" )
        SHADER_PARAM( C1_Z, SHADER_PARAM_TYPE_FLOAT, "0", "" )
        SHADER_PARAM( C1_W, SHADER_PARAM_TYPE_FLOAT, "0", "" )
        SHADER_PARAM( C2_X, SHADER_PARAM_TYPE_FLOAT, "0", "" )
        SHADER_PARAM( C2_Y, SHADER_PARAM_TYPE_FLOAT, "0", "" )
        SHADER_PARAM( C2_Z, SHADER_PARAM_TYPE_FLOAT, "0", "" )
        SHADER_PARAM( C2_W, SHADER_PARAM_TYPE_FLOAT, "0", "" )
        SHADER_PARAM( C3_X, SHADER_PARAM_TYPE_FLOAT, "0", "" )
        SHADER_PARAM( C3_Y, SHADER_PARAM_TYPE_FLOAT, "0", "" )
        SHADER_PARAM( C3_Z, SHADER_PARAM_TYPE_FLOAT, "0", "" )
        SHADER_PARAM( C3_W, SHADER_PARAM_TYPE_FLOAT, "0", "" )
        SHADER_PARAM( PIXSHADER, SHADER_PARAM_TYPE_STRING, "", "Name of the pixel shader to use" )
        SHADER_PARAM( DISABLE_COLOR_WRITES, SHADER_PARAM_TYPE_INTEGER, "0", "" )
        SHADER_PARAM( ALPHATESTED, SHADER_PARAM_TYPE_FLOAT, "0", "" )
        SHADER_PARAM( ALPHA_BLEND_COLOR_OVERLAY, SHADER_PARAM_TYPE_INTEGER, "0", "" )
        SHADER_PARAM( ALPHA_BLEND, SHADER_PARAM_TYPE_INTEGER, "0", "" )
        SHADER_PARAM( TEXTURE1, SHADER_PARAM_TYPE_TEXTURE, "", "" )
        SHADER_PARAM( TEXTURE2, SHADER_PARAM_TYPE_TEXTURE, "", "" )
        SHADER_PARAM( TEXTURE3, SHADER_PARAM_TYPE_TEXTURE, "", "" )
        SHADER_PARAM( LINEARREAD_BASETEXTURE, SHADER_PARAM_TYPE_INTEGER, "0", "" )
        SHADER_PARAM( LINEARREAD_TEXTURE1, SHADER_PARAM_TYPE_INTEGER, "0", "" )
        SHADER_PARAM( LINEARREAD_TEXTURE2, SHADER_PARAM_TYPE_INTEGER, "0", "" )
        SHADER_PARAM( LINEARREAD_TEXTURE3, SHADER_PARAM_TYPE_INTEGER, "0", "" )
        SHADER_PARAM( LINEARWRITE, SHADER_PARAM_TYPE_INTEGER, "0", "" )
        SHADER_PARAM( X360APPCHOOSER, SHADER_PARAM_TYPE_INTEGER, "0", "Needed for movies in 360 launcher" )
        SHADER_PARAM( COPYALPHA, SHADER_PARAM_TYPE_INTEGER, "0", "" )
    END_SHADER_PARAMS

    SHADER_INIT
    {
        if ( params[BASETEXTURE]->IsDefined() )
        {
            LoadTexture( BASETEXTURE );
        }
        if ( params[TEXTURE1]->IsDefined() )
        {
            LoadTexture( TEXTURE1 );
        }
        if ( params[TEXTURE2]->IsDefined() )
        {
            LoadTexture( TEXTURE2 );
        }
        if ( params[TEXTURE3]->IsDefined() )
        {
            LoadTexture( TEXTURE3 );
        }
    }

    // The pixel programs HL2 names: bloomadd_ps20, constant_color_ps20 and
    // luminance_compare_ps20. The appchooser and light-preview programs are
    // 360 and editor features.
    int ProgramFor( const char *pszName )
    {
        if ( pszName )
        {
            if ( !Q_stricmp( pszName, "bloomadd_ps20" ) || !Q_stricmp( pszName, "bloomadd_ps20b" ) )
            {
                return SSFX_BLOOMADD;
            }
            if ( !Q_stricmp( pszName, "constant_color_ps20" ) || !Q_stricmp( pszName, "constant_color_ps20b" ) )
            {
                return SSFX_CONSTANT;
            }
            if ( !Q_stricmp( pszName, "luminance_compare_ps20" ) || !Q_stricmp( pszName, "luminance_compare_ps20b" ) )
            {
                return SSFX_LUMCOMPARE;
            }
        }
        Warning( "shader screenspace_general: pixel shader '%s' is not ported, drawing a copy\n",
                       pszName ? pszName : "" );
        return SSFX_COPY;
    }

    SHADER_DRAW
    {
        SHADOW_STATE
        {
            pShaderShadow->EnableDepthWrites( false );

            if ( params[BASETEXTURE]->IsDefined() )
            {
                pShaderShadow->EnableTexture( SHADER_SAMPLER0, true );
            }
            if ( params[TEXTURE1]->IsDefined() )
            {
                pShaderShadow->EnableTexture( SHADER_SAMPLER1, true );
            }
            if ( params[TEXTURE2]->IsDefined() )
            {
                pShaderShadow->EnableTexture( SHADER_SAMPLER2, true );
            }
            if ( params[TEXTURE3]->IsDefined() )
            {
                pShaderShadow->EnableTexture( SHADER_SAMPLER3, true );
            }

            pShaderShadow->VertexShaderVertexFormat( VERTEX_POSITION, 1, 0, 0 );

            if ( params[DISABLE_COLOR_WRITES]->GetIntValue() )
            {
                pShaderShadow->EnableColorWrites( false );
            }
            {
                pShaderShadow->EnableAlphaTest( true );
                pShaderShadow->AlphaFunc( SHADER_ALPHAFUNC_GREATER, 0.0f );
            }
            if ( IS_FLAG_SET( MATERIAL_VAR_ADDITIVE ) )
            {
                EnableAlphaBlending( SHADER_BLEND_ONE, SHADER_BLEND_ONE );
            }
            if ( params[ALPHA_BLEND_COLOR_OVERLAY]->GetIntValue() )
            {
                EnableAlphaBlending( SHADER_BLEND_ONE, SHADER_BLEND_ONE_MINUS_SRC_ALPHA );
            }
            if ( params[ALPHA_BLEND]->GetIntValue() )
            {
                EnableAlphaBlending( SHADER_BLEND_SRC_ALPHA, SHADER_BLEND_ONE_MINUS_SRC_ALPHA );
            }

            if ( params[COPYALPHA]->GetIntValue() )
            {
                pShaderShadow->EnableBlending( false );
                pShaderShadow->AlphaFunc( SHADER_ALPHAFUNC_ALWAYS, 0.0f );
            }

            const int nProgram = ProgramFor( params[PIXSHADER]->GetStringValue() );
            pShaderShadow->SetVertexShader( "wiiu_ssfx_vs", nProgram );
            pShaderShadow->SetPixelShader( "wiiu_ssfx_ps", nProgram );
        }

        DYNAMIC_STATE
        {
            if ( params[BASETEXTURE]->IsDefined() )
            {
                BindTexture( SHADER_SAMPLER0, BASETEXTURE, -1 );

                ITexture *pTarget = params[BASETEXTURE]->GetTextureValue();
                float vPixelSize[4] = { 1.0f / pTarget->GetActualWidth(), 1.0f / pTarget->GetActualHeight(), 0.0f, 0.0f };
                pShaderAPI->SetPixelShaderConstant( 5, vPixelSize, 1 );
            }

            if ( params[TEXTURE1]->IsDefined() )
            {
                BindTexture( SHADER_SAMPLER1, TEXTURE1, -1 );
            }
            if ( params[TEXTURE2]->IsDefined() )
            {
                BindTexture( SHADER_SAMPLER2, TEXTURE2, -1 );
            }
            if ( params[TEXTURE3]->IsDefined() )
            {
                BindTexture( SHADER_SAMPLER3, TEXTURE3, -1 );
            }

            // Valve's c0..c3, here C1..C4.
            float c0[16] = {
                params[C0_X]->GetFloatValue(), params[C0_Y]->GetFloatValue(), params[C0_Z]->GetFloatValue(), params[C0_W]->GetFloatValue(),
                params[C1_X]->GetFloatValue(), params[C1_Y]->GetFloatValue(), params[C1_Z]->GetFloatValue(), params[C1_W]->GetFloatValue(),
                params[C2_X]->GetFloatValue(), params[C2_Y]->GetFloatValue(), params[C2_Z]->GetFloatValue(), params[C2_W]->GetFloatValue(),
                params[C3_X]->GetFloatValue(), params[C3_Y]->GetFloatValue(), params[C3_Z]->GetFloatValue(), params[C3_W]->GetFloatValue() };
            pShaderAPI->SetPixelShaderConstant( 1, c0, 4 );
        }

        Draw();
    }
END_SHADER

//-----------------------------------------------------------------------------
// Downsample_nohdr: the bloom source in non-HDR HL2.
//-----------------------------------------------------------------------------
BEGIN_SHADER_FLAGS( Downsample_nohdr, "Help for Downsample_nohdr", SHADER_NOT_EDITABLE )
    BEGIN_SHADER_PARAMS
        SHADER_PARAM( BLOOMTINTENABLE, SHADER_PARAM_TYPE_INTEGER, "1", "" )
        SHADER_PARAM( CSTRIKE, SHADER_PARAM_TYPE_INTEGER, "0", "" )
    END_SHADER_PARAMS

    SHADER_INIT_PARAMS()
    {
        if ( !params[BLOOMTINTENABLE]->IsDefined() )
        {
            params[BLOOMTINTENABLE]->SetIntValue( 1 );
        }
    }

    SHADER_INIT
    {
        LoadTexture( BASETEXTURE );
    }

    SHADER_DRAW
    {
        SHADOW_STATE
        {
            pShaderShadow->EnableDepthWrites( false );
            pShaderShadow->EnableAlphaWrites( true );
            pShaderShadow->EnableTexture( SHADER_SAMPLER0, true );
            pShaderShadow->VertexShaderVertexFormat( VERTEX_POSITION, 1, 0, 0 );

            pShaderShadow->SetVertexShader( "wiiu_ssfx_vs", SSFX_DOWNSAMPLE_NOHDR );
            pShaderShadow->SetPixelShader( "wiiu_ssfx_ps", SSFX_DOWNSAMPLE_NOHDR );
        }

        DYNAMIC_STATE
        {
            BindTexture( SHADER_SAMPLER0, BASETEXTURE, -1 );

            int width, height;
            pShaderAPI->GetBackBufferDimensions( width, height );

            float v[16];
            float dX = 1.0f / width;
            float dY = 1.0f / height;

            v[0] = .5f * dX;  v[1] = .5f * dY;  v[2] = 0.0f; v[3] = 0.0f;
            v[4] = 2.5f * dX; v[5] = .5f * dY;  v[6] = 0.0f; v[7] = 0.0f;
            v[8] = .5f * dX;  v[9] = 2.5f * dY; v[10] = 0.0f; v[11] = 0.0f;
            v[12] = 2.5f * dX; v[13] = 2.5f * dY; v[14] = 0.0f; v[15] = 0.0f;
            pShaderAPI->SetPixelShaderConstant( 1, v, 4 );

            float flPixelShaderParams[4] = { r_bloomtintr.GetFloat(),
                                             r_bloomtintg.GetFloat(),
                                             r_bloomtintb.GetFloat(),
                                             r_bloomtintexponent.GetFloat() };
            if ( params[BLOOMTINTENABLE]->GetIntValue() == 0 )
            {
                flPixelShaderParams[0] = 0.333f;
                flPixelShaderParams[1] = 0.333f;
                flPixelShaderParams[2] = 0.333f;
                flPixelShaderParams[3] = 1.0f;
            }
            pShaderAPI->SetPixelShaderConstant( 5, flPixelShaderParams, 1 );
        }

        Draw();
    }
END_SHADER

//-----------------------------------------------------------------------------
// Downsample: the HDR variant, stood in for by the four-tap average.
//-----------------------------------------------------------------------------
BEGIN_SHADER_FLAGS( Downsample, "Help for Downsample", SHADER_NOT_EDITABLE )
    BEGIN_SHADER_PARAMS
    END_SHADER_PARAMS

    SHADER_INIT
    {
        LoadTexture( BASETEXTURE );
    }

    SHADER_DRAW
    {
        SHADOW_STATE
        {
            pShaderShadow->EnableDepthWrites( false );
            pShaderShadow->EnableAlphaWrites( true );
            pShaderShadow->EnableTexture( SHADER_SAMPLER0, true );
            pShaderShadow->VertexShaderVertexFormat( VERTEX_POSITION, 1, 0, 0 );

            pShaderShadow->SetVertexShader( "wiiu_ssfx_vs", SSFX_DOWNSAMPLE_AVG );
            pShaderShadow->SetPixelShader( "wiiu_ssfx_ps", SSFX_DOWNSAMPLE_AVG );
        }

        DYNAMIC_STATE
        {
            BindTexture( SHADER_SAMPLER0, BASETEXTURE, -1 );

            int width, height;
            pShaderAPI->GetBackBufferDimensions( width, height );

            float dX = 1.0f / width;
            float dY = 1.0f / height;
            float v[16] = { -dX, -dY, 0.0f, 0.0f,
                            -dX, dY, 0.0f, 0.0f,
                            dX, -dY, 0.0f, 0.0f,
                            dX, dY, 0.0f, 0.0f };
            pShaderAPI->SetPixelShaderConstant( 1, v, 4 );
        }

        Draw();
    }
END_SHADER

//-----------------------------------------------------------------------------
// BlurFilterX / BlurFilterY.
//-----------------------------------------------------------------------------
static const float s_flBlurOffsets[6] = { 1.3366f, 3.4295f, 5.4264f, 7.4359f, 9.4436f, 11.4401f };

BEGIN_SHADER_FLAGS( BlurFilterX, "Help for BlurFilterX", SHADER_NOT_EDITABLE )
    BEGIN_SHADER_PARAMS
    END_SHADER_PARAMS

    SHADER_INIT
    {
        if ( params[BASETEXTURE]->IsDefined() )
        {
            LoadTexture( BASETEXTURE );
        }
    }

    SHADER_DRAW
    {
        SHADOW_STATE
        {
            pShaderShadow->EnableDepthWrites( false );
            pShaderShadow->EnableAlphaWrites( true );
            pShaderShadow->EnableTexture( SHADER_SAMPLER0, true );
            pShaderShadow->VertexShaderVertexFormat( VERTEX_POSITION, 1, 0, 0 );

            pShaderShadow->SetVertexShader( "wiiu_ssfx_vs", SSFX_BLUR );
            pShaderShadow->SetPixelShader( "wiiu_ssfx_ps", SSFX_BLUR );

            if ( IS_FLAG_SET( MATERIAL_VAR_ADDITIVE ) )
            {
                EnableAlphaBlending( SHADER_BLEND_ONE, SHADER_BLEND_ONE );
            }
        }

        DYNAMIC_STATE
        {
            BindTexture( SHADER_SAMPLER0, BASETEXTURE, -1 );

            ITexture *src_texture = params[BASETEXTURE]->GetTextureValue();
            float dX = 1.0f / src_texture->GetActualWidth();

            float v[28];
            for ( int i = 0; i < 6; ++i )
            {
                v[i * 4 + 0] = s_flBlurOffsets[i] * dX;
                v[i * 4 + 1] = 0.0f;
                v[i * 4 + 2] = 0.0f;
                v[i * 4 + 3] = 0.0f;
            }
            v[24] = v[25] = v[26] = v[27] = 1.0f;
            pShaderAPI->SetPixelShaderConstant( 1, v, 7 );
        }

        Draw();
    }
END_SHADER

BEGIN_SHADER_FLAGS( BlurFilterY, "Help for BlurFilterY", SHADER_NOT_EDITABLE )
    BEGIN_SHADER_PARAMS
        SHADER_PARAM( BLOOMAMOUNT, SHADER_PARAM_TYPE_FLOAT, "1.0", "" )
        SHADER_PARAM( FRAMETEXTURE, SHADER_PARAM_TYPE_TEXTURE, "_rt_SmallHDR0", "" )
    END_SHADER_PARAMS

    SHADER_INIT_PARAMS()
    {
        if ( !( params[BLOOMAMOUNT]->IsDefined() ) )
        {
            params[BLOOMAMOUNT]->SetFloatValue( 1.0f );
        }
    }

    SHADER_INIT
    {
        if ( params[BASETEXTURE]->IsDefined() )
        {
            LoadTexture( BASETEXTURE );
        }
    }

    SHADER_DRAW
    {
        SHADOW_STATE
        {
            pShaderShadow->EnableDepthWrites( false );
            pShaderShadow->EnableAlphaWrites( true );
            pShaderShadow->EnableTexture( SHADER_SAMPLER0, true );
            pShaderShadow->VertexShaderVertexFormat( VERTEX_POSITION, 1, 0, 0 );

            pShaderShadow->SetVertexShader( "wiiu_ssfx_vs", SSFX_BLUR );
            pShaderShadow->SetPixelShader( "wiiu_ssfx_ps", SSFX_BLUR );

            if ( IS_FLAG_SET( MATERIAL_VAR_ADDITIVE ) )
            {
                EnableAlphaBlending( SHADER_BLEND_ONE, SHADER_BLEND_ONE );
            }
        }

        DYNAMIC_STATE
        {
            BindTexture( SHADER_SAMPLER0, BASETEXTURE, -1 );

            ITexture *src_texture = params[BASETEXTURE]->GetTextureValue();
            // Valve divides by the texture's width here, not its height
            // (BlurFilterY.cpp "int height = ...->GetActualWidth()"); the
            // bloom targets are 16:9, so a vertical step of 1/width is 9/16 of
            // a texel. Kept, because it is what the original draws.
            float dY = 1.0f / src_texture->GetActualWidth();

            float v[28];
            for ( int i = 0; i < 6; ++i )
            {
                v[i * 4 + 0] = 0.0f;
                v[i * 4 + 1] = s_flBlurOffsets[i] * dY;
                v[i * 4 + 2] = 0.0f;
                v[i * 4 + 3] = 0.0f;
            }
            v[24] = v[25] = v[26] = params[BLOOMAMOUNT]->GetFloatValue();
            v[27] = 1.0f;
            pShaderAPI->SetPixelShaderConstant( 1, v, 7 );
        }

        Draw();
    }
END_SHADER

//-----------------------------------------------------------------------------
// Engine_Post: bloom (the frame plus the bloom texture) and colour correction.
//-----------------------------------------------------------------------------
DEFINE_FALLBACK_SHADER( Engine_Post, Engine_Post_dx9 )
BEGIN_SHADER_FLAGS( Engine_Post_dx9, "Engine post-processing effects (software anti-aliasing, bloom, color-correction", SHADER_NOT_EDITABLE )
    BEGIN_SHADER_PARAMS
        SHADER_PARAM( FBTEXTURE, SHADER_PARAM_TYPE_TEXTURE, "_rt_FullFrameFB", "Full framebuffer texture" )
        SHADER_PARAM( AAENABLE, SHADER_PARAM_TYPE_BOOL, "0", "Enable software anti-aliasing" )
        SHADER_PARAM( AAINTERNAL1, SHADER_PARAM_TYPE_VEC4, "[0 0 0 0]", "Internal anti-aliasing values set via material proxy" )
        SHADER_PARAM( AAINTERNAL2, SHADER_PARAM_TYPE_VEC4, "[0 0 0 0]", "Internal anti-aliasing values set via material proxy" )
        SHADER_PARAM( AAINTERNAL3, SHADER_PARAM_TYPE_VEC4, "[0 0 0 0]", "Internal anti-aliasing values set via material proxy" )
        SHADER_PARAM( BLOOMENABLE, SHADER_PARAM_TYPE_BOOL, "1", "Enable bloom" )
    END_SHADER_PARAMS

    SHADER_INIT_PARAMS()
    {
        if ( !params[AAENABLE]->IsDefined() )
        {
            params[AAENABLE]->SetIntValue( 0 );
        }
        if ( !params[AAINTERNAL1]->IsDefined() )
        {
            params[AAINTERNAL1]->SetVecValue( 0, 0, 0, 0 );
        }
        if ( !params[AAINTERNAL2]->IsDefined() )
        {
            params[AAINTERNAL2]->SetVecValue( 0, 0, 0, 0 );
        }
        if ( !params[AAINTERNAL3]->IsDefined() )
        {
            params[AAINTERNAL3]->SetVecValue( 0, 0, 0, 0 );
        }
        if ( !params[BLOOMENABLE]->IsDefined() )
        {
            params[BLOOMENABLE]->SetIntValue( 1 );
        }
        SET_FLAGS2( MATERIAL_VAR2_NEEDS_FULL_FRAME_BUFFER_TEXTURE );
    }

    SHADER_INIT
    {
        if ( params[BASETEXTURE]->IsDefined() )
        {
            LoadTexture( BASETEXTURE );
        }
        if ( params[FBTEXTURE]->IsDefined() )
        {
            LoadTexture( FBTEXTURE );
        }
    }

    SHADER_DRAW
    {
        SHADOW_STATE
        {
            pShaderShadow->EnableBlending( false );

            pShaderShadow->EnableTexture( SHADER_SAMPLER0, true );
            pShaderShadow->EnableTexture( SHADER_SAMPLER1, true );

            // Up to 4 colour-correction lookups.
            pShaderShadow->EnableTexture( SHADER_SAMPLER2, true );
            pShaderShadow->EnableTexture( SHADER_SAMPLER3, true );
            pShaderShadow->EnableTexture( SHADER_SAMPLER4, true );
            pShaderShadow->EnableTexture( SHADER_SAMPLER5, true );

            pShaderShadow->VertexShaderVertexFormat( VERTEX_POSITION, 1, NULL, 0 );

            pShaderShadow->SetVertexShader( "wiiu_ssfx_vs", SSFX_ENGINE_POST );
            pShaderShadow->SetPixelShader( "wiiu_ssfx_ps", SSFX_ENGINE_POST );
        }

        DYNAMIC_STATE
        {
            BindTexture( SHADER_SAMPLER0, BASETEXTURE, -1 );
            BindTexture( SHADER_SAMPLER1, FBTEXTURE, -1 );

            // c2 -> C3: the uv transform from the bloom texture's uv to the frame's.
            const float *pAA2 = params[AAINTERNAL2]->GetVecValue();
            float uvTrans[4] = { pAA2[0], pAA2[1], pAA2[3], pAA2[2] };
            pShaderAPI->SetPixelShaderConstant( 3, uvTrans, 1 );

            // c5 -> C6: BloomFactor.
            const float flBloomFactor = ( params[BLOOMENABLE]->GetIntValue() == 0 ) ? 0.0f : 1.0f;
            float bloomConstant[4] = { flBloomFactor, flBloomFactor, flBloomFactor, flBloomFactor };
            pShaderAPI->SetPixelShaderConstant( 6, bloomConstant, 1 );

            // c3, c4 -> C4, C5: the colour-correction weights.
            ShaderColorCorrectionInfo_t ccInfo;
            pShaderAPI->GetCurrentColorCorrection( &ccInfo );
            const int nLookups = ccInfo.m_nLookupCount;
            for ( int i = 0; i < nLookups; i++ )
            {
                pShaderAPI->BindStandardTexture( (Sampler_t)( SHADER_SAMPLER2 + i ),
                    (StandardTextureId_t)( TEXTURE_COLOR_CORRECTION_VOLUME_0 + i ) );
            }
            const float defaultWeight[4] = { ccInfo.m_flDefaultWeight, 0.0f, 0.0f, 0.0f };
            pShaderAPI->SetPixelShaderConstant( 4, defaultWeight, 1 );
            pShaderAPI->SetPixelShaderConstant( 5, ccInfo.m_pLookupWeights, 1 );

            // COL_CORRECT_NUM_LOOKUPS.
            pShaderAPI->SetVertexShaderIndex( ccInfo.m_bIsEnabled ? nLookups : 0 );
        }

        Draw();
    }
END_SHADER

//-----------------------------------------------------------------------------
// floattoscreen: HDR's copy of the full frame to the screen, here a plain copy.
//-----------------------------------------------------------------------------
BEGIN_SHADER_FLAGS( floattoscreen, "Help for floattoscreen", SHADER_NOT_EDITABLE )
    BEGIN_SHADER_PARAMS
        SHADER_PARAM( FBTEXTURE, SHADER_PARAM_TYPE_TEXTURE, "", "" )
        SHADER_PARAM( PIXSHADER, SHADER_PARAM_TYPE_STRING, "floattoscreen_ps20", "Name of the pixel shader to use" )
    END_SHADER_PARAMS

    SHADER_INIT
    {
        if ( params[FBTEXTURE]->IsDefined() )
        {
            LoadTexture( FBTEXTURE );
        }
    }

    SHADER_DRAW
    {
        SHADOW_STATE
        {
            pShaderShadow->EnableDepthWrites( false );

            pShaderShadow->EnableTexture( SHADER_SAMPLER0, true );
            pShaderShadow->VertexShaderVertexFormat( VERTEX_POSITION, 1, 0, 0 );

            pShaderShadow->SetVertexShader( "wiiu_ssfx_vs", SSFX_COPY );
            pShaderShadow->SetPixelShader( "wiiu_ssfx_ps", SSFX_COPY );
        }

        DYNAMIC_STATE
        {
            BindTexture( SHADER_SAMPLER0, FBTEXTURE, -1 );
        }

        Draw();
    }
END_SHADER

//-----------------------------------------------------------------------------
// floatcombine: HDR's tone-mapped combine, here the frame plus bloom * amount.
//-----------------------------------------------------------------------------
BEGIN_SHADER_FLAGS( floatcombine, "Help for floatcombine", SHADER_NOT_EDITABLE )
    BEGIN_SHADER_PARAMS
        SHADER_PARAM( BLOOMTEXTURE, SHADER_PARAM_TYPE_TEXTURE, "", "" )
        SHADER_PARAM( SHARPNESS, SHADER_PARAM_TYPE_FLOAT, "1", "" )
        SHADER_PARAM( WOODCUT, SHADER_PARAM_TYPE_FLOAT, "0", "" )
        SHADER_PARAM( VIGNETTE_MIN_BRIGHT, SHADER_PARAM_TYPE_FLOAT, "1", "" )
        SHADER_PARAM( VIGNETTE_POWER, SHADER_PARAM_TYPE_FLOAT, "4", "" )
        SHADER_PARAM( EDGE_SOFTNESS, SHADER_PARAM_TYPE_FLOAT, "0", "" )
        SHADER_PARAM( BLOOMAMOUNT, SHADER_PARAM_TYPE_FLOAT, "1.0", "" )
        SHADER_PARAM( BLOOMEXPONENT, SHADER_PARAM_TYPE_FLOAT, "2.0", "" )
        SHADER_PARAM( ALPHASHARPENFACTOR, SHADER_PARAM_TYPE_FLOAT, "0.0", "" )
    END_SHADER_PARAMS

    SHADER_INIT
    {
        if ( params[BASETEXTURE]->IsDefined() )
        {
            LoadTexture( BASETEXTURE );
        }
        if ( params[BLOOMTEXTURE]->IsDefined() )
        {
            LoadTexture( BLOOMTEXTURE );
        }
    }

    SHADER_DRAW
    {
        SHADOW_STATE
        {
            pShaderShadow->EnableDepthWrites( false );

            pShaderShadow->EnableTexture( SHADER_SAMPLER0, true );
            pShaderShadow->EnableTexture( SHADER_SAMPLER1, true );
            pShaderShadow->VertexShaderVertexFormat( VERTEX_POSITION, 1, 0, 0 );

            pShaderShadow->SetVertexShader( "wiiu_ssfx_vs", SSFX_FLOATCOMBINE );
            pShaderShadow->SetPixelShader( "wiiu_ssfx_ps", SSFX_FLOATCOMBINE );
        }

        DYNAMIC_STATE
        {
            float c0[4] = { params[SHARPNESS]->GetFloatValue(), params[WOODCUT]->GetFloatValue(),
                            params[BLOOMAMOUNT]->GetFloatValue(), params[ALPHASHARPENFACTOR]->GetFloatValue() };
            pShaderAPI->SetPixelShaderConstant( 1, c0, 1 );
            BindTexture( SHADER_SAMPLER0, BASETEXTURE, -1 );
            BindTexture( SHADER_SAMPLER1, BLOOMTEXTURE, -1 );
        }

        Draw();
    }
END_SHADER

//-----------------------------------------------------------------------------
// MotionBlur.
//-----------------------------------------------------------------------------
DEFINE_FALLBACK_SHADER( MotionBlur, MotionBlur_dx9 )
BEGIN_SHADER_FLAGS( MotionBlur_dx9, "Motion Blur", SHADER_NOT_EDITABLE )
    BEGIN_SHADER_PARAMS
        SHADER_PARAM( MOTIONBLURINTERNAL, SHADER_PARAM_TYPE_VEC4, "[0 0 0 0]", "Internal motion blur value set by proxy" )
    END_SHADER_PARAMS

    SHADER_INIT_PARAMS()
    {
    }

    SHADER_INIT
    {
        if ( params[BASETEXTURE]->IsDefined() )
        {
            LoadTexture( BASETEXTURE );
        }
    }

    SHADER_DRAW
    {
        // Valve picks the pixel program's QUALITY (1, 2 or 3 -> 7, 11 or 15
        // samples) in the dynamic state from the source texture's height, and
        // QUALITY 0 (a plain copy) when there is no motion at all. The source
        // is the full-frame texture, whose height does not change, and a zero
        // blur vector samples the same texel every time, which is a copy: so
        // the quality is chosen once, here.
        SHADOW_STATE
        {
            pShaderShadow->VertexShaderVertexFormat( VERTEX_POSITION, 1, 0, 0 );

            pShaderShadow->EnableTexture( SHADER_SAMPLER0, true );

            pShaderShadow->EnableDepthWrites( false );
            pShaderShadow->EnableAlphaWrites( false );

            // Quality from the back buffer's height: Valve reads the source
            // texture's, which is the full frame and so the same.
            int nW = 0, nH = 0;
            if ( params[BASETEXTURE]->IsTexture() )
            {
                nH = params[BASETEXTURE]->GetTextureValue()->GetActualHeight();
            }
            int nQuality = ( nH >= 1080 ) ? 3 : ( nH >= 720 ) ? 2 : 1;
            (void)nW;

            pShaderShadow->SetVertexShader( "wiiu_ssfx_vs", SSFX_MOTION1 + nQuality - 1 );
            pShaderShadow->SetPixelShader( "wiiu_ssfx_ps", SSFX_MOTION1 + nQuality - 1 );
        }

        DYNAMIC_STATE
        {
            BindTexture( SHADER_SAMPLER0, BASETEXTURE );

            // c0 -> C1: the maximum blur length, as a fraction of the screen.
            float vConst[4] = { mat_motion_blur_percent_of_screen_max.GetFloat() / 100.0f, 0.0f, 0.0f, 0.0f };
            pShaderAPI->SetPixelShaderConstant( 1, vConst, 1 );

            // c1 -> C2: the blur vector terms set by the MotionBlur proxy.
            pShaderAPI->SetPixelShaderConstant( 2, params[MOTIONBLURINTERNAL]->GetVecValue(), 1 );
        }

        Draw();
    }
END_SHADER

//-----------------------------------------------------------------------------
// IntroScreenSpaceEffect: the opening sequence's blends of the player's view
// and the G-Man camera.
//-----------------------------------------------------------------------------
BEGIN_SHADER_FLAGS( IntroScreenSpaceEffect, "Help for IntroScreenSpaceEffect", SHADER_NOT_EDITABLE )
    BEGIN_SHADER_PARAMS
        SHADER_PARAM( MODE, SHADER_PARAM_TYPE_INTEGER, "0", "" )
        SHADER_PARAM( ENABLESRGB, SHADER_PARAM_TYPE_BOOL, "0", "" )
    END_SHADER_PARAMS

    SHADER_INIT_PARAMS()
    {
        SET_FLAGS2( MATERIAL_VAR2_NEEDS_FULL_FRAME_BUFFER_TEXTURE );

        if ( !params[ENABLESRGB]->IsDefined() )
        {
            params[ENABLESRGB]->SetIntValue( 0 );
        }
    }

    SHADER_INIT
    {
    }

    SHADER_DRAW
    {
        SHADOW_STATE
        {
            pShaderShadow->EnableTexture( SHADER_SAMPLER0, true );
            pShaderShadow->EnableTexture( SHADER_SAMPLER1, true );

            pShaderShadow->VertexShaderVertexFormat( VERTEX_POSITION, 1, 0, 0 );

            pShaderShadow->EnableBlending( true );
            pShaderShadow->BlendFunc( SHADER_BLEND_SRC_ALPHA, SHADER_BLEND_ONE );

            // The mode selects the pixel program; it is the dynamic index in
            // Valve (a dynamic pixel combo), so every mode's program is one
            // registry row of the same static state.
            pShaderShadow->SetVertexShader( "wiiu_ssfx_intro_vs", 0 );
            pShaderShadow->SetPixelShader( "wiiu_ssfx_intro_ps", 0 );
        }

        DYNAMIC_STATE
        {
            pShaderAPI->BindStandardTexture( SHADER_SAMPLER0, TEXTURE_FRAME_BUFFER_FULL_TEXTURE_0 );
            pShaderAPI->BindStandardTexture( SHADER_SAMPLER1, TEXTURE_FRAME_BUFFER_FULL_TEXTURE_1 );

            int nMode = params[MODE]->GetIntValue();
            if ( nMode < 0 || nMode > 9 )
            {
                nMode = 6;
            }
            pShaderAPI->SetVertexShaderIndex( nMode );

            // g_Alpha: c0 -> C1.x.
            float c[4] = { params[ALPHA]->GetFloatValue(), 0.0f, 0.0f, 0.0f };
            pShaderAPI->SetPixelShaderConstant( 1, c, 1 );
        }

        Draw();
    }
END_SHADER
