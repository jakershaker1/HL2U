//=============================================================================
// ShadowModel_DX9 - a render-to-texture shadow projected onto a studio model.
//
// Valve's stdshaders/shadowmodel_dx9.cpp (PC version). decals/rendermodelshadow,
// the "model material" the client's shadow manager hands the engine with every
// render-to-texture shadow (clientshadowmgr.cpp, m_RenderModelShadow), names
// it; the material's ShadowModel proxy fills in the shadow's world-to-texture
// matrix, texture rectangle and falloff each bind. The engine draws it over a
// model a shadow lands on (shadowmgr.cpp SetModelShadowState -> studiorender
// AddShadow). In HL2 only flashlight shadows are added to studio models
// (CClientShadowMgr::AddShadowToReceiver), and those pass a NULL material, so
// this shader is normally loaded but not drawn - Valve's own note says it is
// "unused". Without it the material fails with "uses unknown shader
// ShadowModel" as soon as r_shadowrendertotexture is 1.
//
// What it draws (shadowmodel_vs20.fxc / shadowmodel_ps20.fxc): the model's
// world position in shadow-texture space; pixels outside the shadow's box,
// past its distance or facing away from it are killed, the rest output the
// modulation colour (the shadow colour), fogged to white, multiplied into the
// framebuffer (DST_COLOR, ZERO). The shadow texture is bound, as Valve does,
// but Valve's pixel shader never samples it.
//
// Programs: shadowmodel.vsh / shadowmodelskinned.vsh / shadowmodelweighted.vsh
// with shadowmodel.psh, by skinning combo like ShadowBuild. Differences from
// Valve:
//   - No DOWATERFOG combo; linear vertex fog only (as WindowImposter).
//   - T0.a, which Valve's VS leaves unwritten and its PS reads, is 1 (D3D9's
//     default for an unwritten texcoord w); see shadowmodel.vsh.
//   - The DX8 fallback is not registered; this backend reports DX 9.0.
//   - The modulation colour goes to VERTEX_SHADER_MODULATION_COLOR (C47)
//     directly, as in wiiu_shadowbuild.cpp (no CBaseVSShader here).
//=============================================================================

#include "shaderlib/cshader.h"
#include "wiiu_shaderutil.h"
#include "mathlib/vmatrix.h"

// memdbgon must be the last include file in a .cpp file
#include "tier0/memdbgon.h"

DEFINE_FALLBACK_SHADER( ShadowModel, ShadowModel_DX9 )

BEGIN_SHADER_FLAGS( ShadowModel_DX9, "Help for ShadowModel", SHADER_NOT_EDITABLE )

    BEGIN_SHADER_PARAMS
        SHADER_PARAM( BASETEXTUREOFFSET, SHADER_PARAM_TYPE_VEC2, "[0 0]", "$baseTexture texcoord offset" )
        SHADER_PARAM( BASETEXTURESCALE, SHADER_PARAM_TYPE_VEC2, "[1 1]", "$baseTexture texcoord scale" )
        SHADER_PARAM( FALLOFFOFFSET, SHADER_PARAM_TYPE_FLOAT, "0", "Distance at which shadow starts to fade" )
        SHADER_PARAM( FALLOFFDISTANCE, SHADER_PARAM_TYPE_FLOAT, "100", "Max shadow distance" )
        SHADER_PARAM( FALLOFFAMOUNT, SHADER_PARAM_TYPE_FLOAT, "0.9", "Amount to brighten the shadow at max dist" )
    END_SHADER_PARAMS

    SHADER_INIT_PARAMS()
    {
        if ( !params[BASETEXTURESCALE]->IsDefined() )
        {
            Vector2D scale( 1, 1 );
            params[BASETEXTURESCALE]->SetVecValue( scale.Base(), 2 );
        }

        if ( !params[FALLOFFDISTANCE]->IsDefined() )
            params[FALLOFFDISTANCE]->SetFloatValue( 100.0f );

        if ( !params[FALLOFFAMOUNT]->IsDefined() )
            params[FALLOFFAMOUNT]->SetFloatValue( 0.9f );
    }

    SHADER_INIT
    {
        if ( params[BASETEXTURE]->IsDefined() )
        {
            LoadTexture( BASETEXTURE );
        }
    }

    // CBaseVSShader::SetVertexShaderConstant( reg, var ): a vector's four
    // components, or a scalar splatted.
    void SetVertexConstantFromVar( IShaderDynamicAPI *pShaderAPI, IMaterialVar **params,
                                   int nReg, int nVar )
    {
        float val[4];
        IMaterialVar *pVar = params[nVar];
        if ( pVar->GetType() == MATERIAL_VAR_TYPE_VECTOR )
            pVar->GetVecValue( val, 4 );
        else
            val[0] = val[1] = val[2] = val[3] = pVar->GetFloatValue();
        pShaderAPI->SetVertexShaderConstant( nReg, val );
    }

    SHADER_DRAW
    {
        SHADOW_STATE
        {
            // Base texture on stage 0
            pShaderShadow->EnableTexture( SHADER_SAMPLER0, true );

            // Multiplicative blending state...
            EnableAlphaBlending( SHADER_BLEND_DST_COLOR, SHADER_BLEND_ZERO );

            int fmt = VERTEX_POSITION | VERTEX_NORMAL;
            pShaderShadow->VertexShaderVertexFormat( fmt, 1, 0, 0 );

            pShaderShadow->SetVertexShader( "wiiu_shadowmodel_vs", 0 );
            pShaderShadow->SetPixelShader( "wiiu_shadowmodel_ps", 0 );

            // We need to fog to *white* regardless of overbrighting...
            FogToWhite();
        }

        DYNAMIC_STATE
        {
            if ( params[BASETEXTURE]->IsTexture() )
            {
                BindTexture( SHADER_SAMPLER0, BASETEXTURE, FRAME );
            }
            else
            {
                pShaderAPI->BindStandardTexture( SHADER_SAMPLER0, TEXTURE_WHITE );
            }

            // SetVertexShaderMatrix3x4( CONST_0, BASETEXTURETRANSFORM ): the
            // first three rows of the world-to-shadow matrix.
            if ( params[BASETEXTURETRANSFORM]->GetType() == MATERIAL_VAR_TYPE_MATRIX )
            {
                pShaderAPI->SetVertexShaderConstant( VERTEX_SHADER_SHADER_SPECIFIC_CONST_0,
                    &params[BASETEXTURETRANSFORM]->GetMatrixValue()[0][0], 3 );
            }
            else
            {
                VMatrix matrix;
                MatrixSetIdentity( matrix );
                pShaderAPI->SetVertexShaderConstant( VERTEX_SHADER_SHADER_SPECIFIC_CONST_0,
                    &matrix[0][0], 3 );
            }

            SetVertexConstantFromVar( pShaderAPI, params, VERTEX_SHADER_SHADER_SPECIFIC_CONST_3, BASETEXTUREOFFSET );
            SetVertexConstantFromVar( pShaderAPI, params, VERTEX_SHADER_SHADER_SPECIFIC_CONST_4, BASETEXTURESCALE );

            Vector4D shadow;
            shadow[0] = params[FALLOFFOFFSET]->GetFloatValue();
            shadow[1] = params[FALLOFFDISTANCE]->GetFloatValue() + shadow[0];
            if ( shadow[1] != 0.0f )
                shadow[1] = 1.0f / shadow[1];
            shadow[2] = params[FALLOFFAMOUNT]->GetFloatValue();
            shadow[3] = 0.0f;
            pShaderAPI->SetVertexShaderConstant( VERTEX_SHADER_SHADER_SPECIFIC_CONST_5, shadow.Base(), 1 );

            // The constant color is the shadow color...
            // (SetModulationVertexShaderDynamicState: cModulationColor.)
            float color[4];
            ComputeModulationColor( color );
            pShaderAPI->SetVertexShaderConstant( VERTEX_SHADER_MODULATION_COLOR, color, 1 );

            pShaderAPI->SetVertexShaderIndex( wiiu_shader::SkinningCombo( pShaderAPI ) );
        }

        Draw();
    }

END_SHADER
