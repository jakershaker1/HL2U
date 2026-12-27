//=============================================================================
// SpriteCard - particle cards (smoke, fire, splashes, glows, dust).
//
// Valve's stdshaders/spritecard.cpp, the DX9 branch. Nearly every effect in
// HL2's .pcf particle files draws with a material on this shader: the particle
// system builds one quad per particle (builtin_particle_render_ops.cpp,
// RenderSpriteCard) with every vertex carrying the particle's centre, colour,
// sprite-sheet frame bounds and a corner id, and the vertex shader expands the
// card around the centre in view space.
//
// Render state is Valve's: culling off, alpha writes off, hardware alpha test
// GREATER 0.01 unless the material adds to itself ($addself or
// $addbasetexture2), and blending chosen by the material's flags -
//   $additive                      SRC_ALPHA, ONE
//   $addself / $addbasetexture2 /
//   $addoverblend                  ONE, ONE_MINUS_SRC_ALPHA (premultiplied)
//   otherwise                      SRC_ALPHA, ONE_MINUS_SRC_ALPHA
// all through CBaseShader::EnableAlphaBlending, so depth writes are off.
//
// Programs (shaders/latte/spritecard*.vsh and spritecard_*.psh, generated from
// shaders/latte's generator description in each header): the vertex half in
// three orientations (the dynamic index: 0 camera-facing, 1 turning about z, 2
// flat) plus a dual-sequence one; the pixel half in seven variants. A census of
// every VMT in HL2's packs (81 SpriteCard materials) found these combinations
// and no others: animated frame blend on or off ($blendframes), $addself,
// $addbasetexture2, and $dualsequence with blend mode 1. They are the variants
// built. The static index picks the pixel variant; combinations outside them
// fold to the nearest one (and say so once).
//
// $splinetype (splinecard, the particle system's render_rope: one material,
// particle/bendibeam_cheap) has its own vertex format and vertex half, with the
// plain pixel half: static index 7. $addself and the other pixel options are
// not combined with it, as no material does.
//
// NOT implemented, because no HL2 material asks for it or it cannot work:
//   - $depthblend ("soft particles", set by 51 of the 81 materials). Valve
//     gates it on pixel shader 2b, which this backend does not report, so the
//     original does the same here: DEPTHBLEND is forced to 0 in
//     SHADER_INIT_PARAMS below, exactly as Valve's does for SM2.0.
//   - $ramptexture, $extractgreenalpha, $maxlumframeblend: used by none of
//     HL2's own materials.
// $dualsequence with blend modes 0 and 2 and $overbrightfactor on a dual
// sequence are generated for mode 1 only, which is the only mode HL2 uses.
//
// Differences from Valve: no sRGB (the pixel shaders fold the framebuffer's
// encoding into their scales, spritecard_*.psh explains), no fog.
//=============================================================================

#include "shaderlib/cshader.h"
#include "wiiu_shaderutil.h"

// memdbgon must be the last include file in a .cpp file
#include "tier0/memdbgon.h"

#define SC_INIT_FLOAT_PARM( parm, value ) \
    if ( !params[parm]->IsDefined() ) { params[parm]->SetFloatValue( value ); }

BEGIN_SHADER_FLAGS( Spritecard, "Help for Spritecard", SHADER_NOT_EDITABLE )

    BEGIN_SHADER_PARAMS
        SHADER_PARAM( DEPTHBLEND, SHADER_PARAM_TYPE_INTEGER, "0", "fade at intersection boundaries" )
        SHADER_PARAM( DEPTHBLENDSCALE, SHADER_PARAM_TYPE_FLOAT, "50.0", "Amplify or reduce DEPTHBLEND fading. Lower values make harder edges." )
        SHADER_PARAM( ORIENTATION, SHADER_PARAM_TYPE_INTEGER, "0", "0 = always face camera, 1 = rotate around z, 2= parallel to ground" )
        SHADER_PARAM( ADDBASETEXTURE2, SHADER_PARAM_TYPE_FLOAT, "0.0", "amount to blend second texture into frame by" )
        SHADER_PARAM( OVERBRIGHTFACTOR, SHADER_PARAM_TYPE_FLOAT, "1.0", "overbright factor for texture. For HDR effects." )
        SHADER_PARAM( DUALSEQUENCE, SHADER_PARAM_TYPE_INTEGER, "0", "blend two separate animated sequences." )
        SHADER_PARAM( SEQUENCE_BLEND_MODE, SHADER_PARAM_TYPE_INTEGER, "0", "defines the blend mode between the images un dual sequence particles. 0 = avg, 1=alpha from first, rgb from 2nd, 2= first over second" )
        SHADER_PARAM( MAXLUMFRAMEBLEND1, SHADER_PARAM_TYPE_INTEGER, "0", "instead of blending between animation frames for the first sequence, select pixels based upon max luminance" )
        SHADER_PARAM( MAXLUMFRAMEBLEND2, SHADER_PARAM_TYPE_INTEGER, "0", "instead of blending between animation frames for the 2nd sequence, select pixels based upon max luminance" )
        SHADER_PARAM( RAMPTEXTURE, SHADER_PARAM_TYPE_TEXTURE, "", "if specified, then the red value of the image is used to index this ramp to produce the output color" )
        SHADER_PARAM( ZOOMANIMATESEQ2, SHADER_PARAM_TYPE_FLOAT, "1.0", "amount to gradually zoom between frames on the second sequence. 2.0 will double the size of a frame over its lifetime." )
        SHADER_PARAM( EXTRACTGREENALPHA, SHADER_PARAM_TYPE_INTEGER, "0", "grayscale data sitting in green/alpha channels" )
        SHADER_PARAM( ADDOVERBLEND, SHADER_PARAM_TYPE_INTEGER, "0", "use ONE:INVSRCALPHA blending" )
        SHADER_PARAM( ADDSELF, SHADER_PARAM_TYPE_FLOAT, "0.0", "amount of base texture to additively blend in" )
        SHADER_PARAM( BLENDFRAMES, SHADER_PARAM_TYPE_BOOL, "1", "whether or not to smoothly blend between animated frames" )
        SHADER_PARAM( MINSIZE, SHADER_PARAM_TYPE_FLOAT, "0.0", "minimum screen fractional size of particle" )
        SHADER_PARAM( STARTFADESIZE, SHADER_PARAM_TYPE_FLOAT, "10.0", "screen fractional size to start fading particle out" )
        SHADER_PARAM( ENDFADESIZE, SHADER_PARAM_TYPE_FLOAT, "20.0", "screen fractional size to finish fading particle out" )
        SHADER_PARAM( MAXSIZE, SHADER_PARAM_TYPE_FLOAT, "20.0", "maximum screen fractional size of particle" )
        SHADER_PARAM( USEINSTANCING, SHADER_PARAM_TYPE_BOOL, "1", "whether to use GPU vertex instancing (submit 1 vert per particle quad)" )
        SHADER_PARAM( SPLINETYPE, SHADER_PARAM_TYPE_INTEGER, "0", "spline type 0 = none,  1=ctamull rom" )
        SHADER_PARAM( MAXDISTANCE, SHADER_PARAM_TYPE_FLOAT, "100000.0", "maximum distance to draw particles at" )
        SHADER_PARAM( FARFADEINTERVAL, SHADER_PARAM_TYPE_FLOAT, "400.0", "interval over which to fade out far away particles" )
    END_SHADER_PARAMS

    SHADER_INIT_PARAMS()
    {
        SC_INIT_FLOAT_PARM( MAXDISTANCE, 100000.0f );
        SC_INIT_FLOAT_PARM( FARFADEINTERVAL, 400.0f );
        SC_INIT_FLOAT_PARM( MAXSIZE, 20.0f );
        SC_INIT_FLOAT_PARM( ENDFADESIZE, 20.0f );
        SC_INIT_FLOAT_PARM( STARTFADESIZE, 10.0f );
        SC_INIT_FLOAT_PARM( DEPTHBLENDSCALE, 50.0f );
        SC_INIT_FLOAT_PARM( OVERBRIGHTFACTOR, 1.0f );
        SC_INIT_FLOAT_PARM( ADDBASETEXTURE2, 0.0f );
        SC_INIT_FLOAT_PARM( ADDSELF, 0.0f );
        SC_INIT_FLOAT_PARM( ZOOMANIMATESEQ2, 0.0f );

        // Valve: soft particles only on pixel shader 2b hardware, and this
        // backend reports 2.0 (SupportsPixelShaders_2_b), so off.
        params[DEPTHBLEND]->SetIntValue( 0 );

        if ( !params[DUALSEQUENCE]->IsDefined() )
        {
            params[DUALSEQUENCE]->SetIntValue( 0 );
        }
        if ( !params[MAXLUMFRAMEBLEND1]->IsDefined() )
        {
            params[MAXLUMFRAMEBLEND1]->SetIntValue( 0 );
        }
        if ( !params[MAXLUMFRAMEBLEND2]->IsDefined() )
        {
            params[MAXLUMFRAMEBLEND2]->SetIntValue( 0 );
        }
        if ( !params[EXTRACTGREENALPHA]->IsDefined() )
        {
            params[EXTRACTGREENALPHA]->SetIntValue( 0 );
        }
        if ( !params[ADDOVERBLEND]->IsDefined() )
        {
            params[ADDOVERBLEND]->SetIntValue( 0 );
        }
        if ( !params[BLENDFRAMES]->IsDefined() )
        {
            params[BLENDFRAMES]->SetIntValue( 1 );
        }
        if ( !params[USEINSTANCING]->IsDefined() )
        {
            params[USEINSTANCING]->SetIntValue( 0 );
        }
        SET_FLAGS2( MATERIAL_VAR2_IS_SPRITECARD );
    }

    SHADER_INIT
    {
        SET_FLAGS2( MATERIAL_VAR2_LIGHTING_VERTEX_LIT );

        if ( params[BASETEXTURE]->IsDefined() )
        {
            LoadTexture( BASETEXTURE );
        }
    }

    SHADER_DRAW
    {
        const bool bZoomSeq2 = ( params[ZOOMANIMATESEQ2]->GetFloatValue() ) > 1.0f;
        const bool bAdditive2ndTexture = params[ADDBASETEXTURE2]->GetFloatValue() != 0.0f;
        const int nSplineType = params[SPLINETYPE]->GetIntValue();

        SHADOW_STATE
        {
            const bool bSecondSequence = params[DUALSEQUENCE]->GetIntValue() != 0;
            const bool bAddOverBlend = params[ADDOVERBLEND]->GetIntValue() != 0;
            const bool bBlendFrames = params[BLENDFRAMES]->GetIntValue() != 0;
            const bool bAddSelf = params[ADDSELF]->GetFloatValue() != 0.0f;

            pShaderShadow->EnableCulling( false );

            pShaderShadow->EnableAlphaWrites( false );

            pShaderShadow->EnableTexture( SHADER_SAMPLER0, true );

            if ( bAdditive2ndTexture || bAddSelf )
            {
                pShaderShadow->EnableAlphaTest( false );
            }
            else
            {
                pShaderShadow->EnableAlphaTest( true );
            }
            pShaderShadow->AlphaFunc( SHADER_ALPHAFUNC_GREATER, 0.01f );

            if ( bAdditive2ndTexture || bAddOverBlend || bAddSelf )
            {
                EnableAlphaBlending( SHADER_BLEND_ONE, SHADER_BLEND_ONE_MINUS_SRC_ALPHA );
            }
            else
            {
                if ( IS_FLAG_SET( MATERIAL_VAR_ADDITIVE ) )
                {
                    EnableAlphaBlending( SHADER_BLEND_SRC_ALPHA, SHADER_BLEND_ONE );
                }
                else
                {
                    EnableAlphaBlending( SHADER_BLEND_SRC_ALPHA, SHADER_BLEND_ONE_MINUS_SRC_ALPHA );
                }
            }

            unsigned int flags = VERTEX_POSITION | VERTEX_COLOR;
            static int s_TexCoordSize[8] = { 4,   // 0 = sheet bounding uvs, frame0
                                             4,   // 1 = sheet bounding uvs, frame 1
                                             4,   // 2 = frame blend, rot, radius, yaw
                                             2,   // 3 = corner identifier ( 0/0,1/0,1/1, 1/0 )
                                             4,   // 4 = texture 2 bounding uvs
                                             4,   // 5 = second sequence bounding uvs, frame0
                                             4,   // 6 = second sequence bounding uvs, frame 1
                                             4 }; // 7 = second sequence frame blend, ?,?,?
            int numTexCoords = 5;
            if ( bSecondSequence )
            {
                numTexCoords = 8;
            }
            // Valve declares a fifth texcoord for the spline format as well;
            // nothing writes or reads it, and its bytes hold slot 3 here
            // (gx2_mesh.h).
            static int s_TexCoordSizeSpline[4] = { 4, 4, 4, 4 };    // the control points
            if ( nSplineType )
            {
                pShaderShadow->VertexShaderVertexFormat( flags, 4, s_TexCoordSizeSpline, 0 );
            }
            else
            {
                pShaderShadow->VertexShaderVertexFormat( flags, numTexCoords, s_TexCoordSize, 0 );
            }

            // The pixel variant (static index), see the file header. Indices
            // are the order of PS_VARIANTS in the generator:
            //   0 anim  1 plain  2 anim+self  3 self  4 anim+add2
            //   5 dual+anim  6 dual+anim+self  7 spline
            int nVariant;
            if ( nSplineType )
            {
                nVariant = 7;
            }
            else if ( bSecondSequence )
            {
                nVariant = bAddSelf ? 6 : 5;
            }
            else if ( bAdditive2ndTexture )
            {
                nVariant = 4;
            }
            else if ( bAddSelf )
            {
                nVariant = bBlendFrames ? 2 : 3;
            }
            else
            {
                nVariant = bBlendFrames ? 0 : 1;
            }

            if ( params[RAMPTEXTURE]->IsDefined() || params[EXTRACTGREENALPHA]->GetIntValue() != 0 ||
                 params[MAXLUMFRAMEBLEND1]->GetIntValue() != 0 )
            {
                ShaderWarning( "shader Spritecard: $ramptexture, $extractgreenalpha and "
                               "$maxlumframeblend are not supported, ignored\n" );
            }

            pShaderShadow->SetVertexShader( "wiiu_spritecard_vs", nVariant );
            pShaderShadow->SetPixelShader( "wiiu_spritecard_ps", nVariant );
        }

        DYNAMIC_STATE
        {
            BindTexture( SHADER_SAMPLER0, BASETEXTURE, FRAME );

            int nOrientation = params[ORIENTATION]->GetIntValue();
            nOrientation = clamp( nOrientation, 0, 2 );

            if ( nOrientation == 0 )
            {
                wiiu_shader::LoadModelViewIntoVertexShaderConstant( pShaderAPI, VERTEX_SHADER_SHADER_SPECIFIC_CONST_0 );
                wiiu_shader::LoadProjectionIntoVertexShaderConstant( pShaderAPI, VERTEX_SHADER_SHADER_SPECIFIC_CONST_3 );
            }

            // The second sequence's zoom: Valve sets this only with the ZOOM
            // combo; (1, 1) is "no zoom" for the shared program.
            float C7[4] = { 1.0f, 1.0f, 0.0f, 0.0f };
            if ( bZoomSeq2 )
            {
                float flZScale = 1.0f / ( params[ZOOMANIMATESEQ2]->GetFloatValue() );
                C7[0] = 0.5f * ( 1.0f + flZScale );
                C7[1] = flZScale;
            }
            pShaderAPI->SetVertexShaderConstant( VERTEX_SHADER_SHADER_SPECIFIC_CONST_7, C7, 1 );

            float flMaxDistance = params[MAXDISTANCE]->GetFloatValue();
            float flStartFade = max( 1.0f, flMaxDistance - params[FARFADEINTERVAL]->GetFloatValue() );

            float VC0[8] = { params[MINSIZE]->GetFloatValue(), params[MAXSIZE]->GetFloatValue(),
                             params[STARTFADESIZE]->GetFloatValue(), params[ENDFADESIZE]->GetFloatValue(),
                             flStartFade, (float)( 1.0 / ( flMaxDistance - flStartFade ) ),
                             0.0f, 0.0f };
            pShaderAPI->SetVertexShaderConstant( VERTEX_SHADER_SHADER_SPECIFIC_CONST_8, VC0, 2 );

            // Valve's pixel c0 ( addbasetexture2, overbright, addself ); here
            // c1, with the overbright also supplied as its 1/2.2 power for the
            // scales that act on gamma values and raw for the one that does
            // not (spritecard_*.psh).
            const float flOverbright = params[OVERBRIGHTFACTOR]->GetFloatValue();
            float C0[4] = { params[ADDBASETEXTURE2]->GetFloatValue(),
                            powf( flOverbright > 0.0f ? flOverbright : 0.0f, 1.0f / 2.2f ),
                            params[ADDSELF]->GetFloatValue(),
                            flOverbright };
            pShaderAPI->SetPixelShaderConstant( 1, C0, 1 );

            pShaderAPI->SetVertexShaderIndex( nOrientation );
        }

        Draw();
    }

END_SHADER
