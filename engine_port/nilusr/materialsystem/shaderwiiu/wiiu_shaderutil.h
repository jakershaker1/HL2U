//=============================================================================
// Small helpers shared by the shaders in this directory that Valve's
// CBaseVSShader (stdshaders/BaseVSShader.cpp) provides and CBaseShader - the
// base these shaders use - does not.
//
// stdshaders is not compiled here (it needs the DX shader binaries), so the
// handful of CBaseVSShader methods a ported shader leans on are transcribed
// as free functions rather than inherited.
//=============================================================================

#pragma once

#include "shaderlib/cshader.h"
#include "mathlib/vmatrix.h"

namespace wiiu_shader
{
    //-------------------------------------------------------------------------
    // CBaseVSShader::SetVertexShaderTextureTransform, as Valve has it: the
    // first two rows of a $...transform matrix variable go to two consecutive
    // vertex constants (the rows a vertex shader dots (u, v, 0, 1) against),
    // and a variable that is not a matrix - because the material did not set
    // one - is the identity.
    //-------------------------------------------------------------------------
    inline void SetVertexShaderTextureTransform( IShaderDynamicAPI *pShaderAPI,
                                                 IMaterialVar **params,
                                                 int nVertexReg, int nTransformVar )
    {
        Vector4D transformation[2];
        IMaterialVar *pTransformationVar = ( nTransformVar >= 0 ) ? params[nTransformVar] : NULL;
        if ( pTransformationVar && ( pTransformationVar->GetType() == MATERIAL_VAR_TYPE_MATRIX ) )
        {
            const VMatrix &mat = pTransformationVar->GetMatrixValue();
            transformation[0].Init( mat[0][0], mat[0][1], mat[0][2], mat[0][3] );
            transformation[1].Init( mat[1][0], mat[1][1], mat[1][2], mat[1][3] );
        }
        else
        {
            transformation[0].Init( 1.0f, 0.0f, 0.0f, 0.0f );
            transformation[1].Init( 0.0f, 1.0f, 0.0f, 0.0f );
        }
        pShaderAPI->SetVertexShaderConstant( nVertexReg, transformation[0].Base(), 2 );
    }

    //-------------------------------------------------------------------------
    // Loads a uniform 2D scale into two vertex shader constant rows for a
    // $detailscale-style float/vector parameter.
    inline void SetVertexShaderTextureScale( IShaderDynamicAPI *pShaderAPI,
                                             IMaterialVar **params,
                                             int nVertexReg, int nScaleVar )
    {
        float scale[2] = { 1.0f, 1.0f };
        IMaterialVar *pScaleVar = ( nScaleVar >= 0 ) ? params[nScaleVar] : NULL;
        if ( pScaleVar )
        {
            if ( pScaleVar->GetType() == MATERIAL_VAR_TYPE_VECTOR )
                pScaleVar->GetVecValue( scale, 2 );
            else if ( pScaleVar->IsDefined() )
                scale[0] = scale[1] = pScaleVar->GetFloatValue();
        }
        Vector4D scaleMatrix[2];
        scaleMatrix[0].Init( scale[0], 0.0f, 0.0f, 0.0f );
        scaleMatrix[1].Init( 0.0f, scale[1], 0.0f, 0.0f );
        pShaderAPI->SetVertexShaderConstant( nVertexReg, scaleMatrix[0].Base(), 2 );
    }

    //-------------------------------------------------------------------------
    // Rows for no transform at all: what DepthWrite uses, because Valve's
    // depthwrite_vs20 passes its texture coordinate through untouched while
    // this port's shared vertex program (depthuv.vsh) always applies one.
    //-------------------------------------------------------------------------
    inline void SetIdentityTextureTransform( IShaderDynamicAPI *pShaderAPI, int nVertexReg )
    {
        const float rows[8] = { 1.0f, 0.0f, 0.0f, 0.0f,
                                0.0f, 1.0f, 0.0f, 0.0f };
        pShaderAPI->SetVertexShaderConstant( nVertexReg, rows, 2 );
    }

    //-------------------------------------------------------------------------
    // The skinning combo the model shaders here select with the dynamic index:
    // 0 unskinned, 1 rigid, 2 and 3 weighted. Clamped to the three bones the
    // vertex format carries - see VertexLitGenericWiiU.
    //-------------------------------------------------------------------------
    inline int SkinningCombo( IShaderDynamicAPI *pShaderAPI )
    {
        int nBones = pShaderAPI->GetCurrentNumBones();
        if ( nBones < 0 )
        {
            nBones = 0;
        }
        return ( nBones > 3 ) ? 3 : nBones;
    }

    //-------------------------------------------------------------------------
    // CBaseVSShader::LoadModelViewMatrixIntoVertexShaderConstant and
    // LoadProjectionMatrixIntoVertexShaderConstant, in this backend's
    // convention: the constants hold the rows a vertex shader dots a position
    // against, i.e. the transpose of Source's matrix product - exactly what
    // CWiiUShaderAPI::CommitViewProjection uploads for cModelViewProj.
    // The model-view is three rows (a 4x3), the projection four.
    //-------------------------------------------------------------------------
    inline void LoadModelViewIntoVertexShaderConstant( IShaderDynamicAPI *pShaderAPI, int nVertexReg )
    {
        VMatrix model, view, modelView, transposed;
        pShaderAPI->GetMatrix( MATERIAL_MODEL, model.Base() );
        pShaderAPI->GetMatrix( MATERIAL_VIEW, view.Base() );
        MatrixMultiply( model, view, modelView );
        MatrixTranspose( modelView, transposed );
        pShaderAPI->SetVertexShaderConstant( nVertexReg, transposed.Base(), 3 );
    }

    //-------------------------------------------------------------------------
    // HL2U: SetFlashLightColorFromState (stdshaders/BaseVSShader.h): the
    // flashlight colour into cFlashlightColor (pixel C28), 2x without HDR,
    // and the no-lambert term ( 0 or 2, added to N.L ) in .w.
    //-------------------------------------------------------------------------
    inline void SetFlashLightColorFromState( FlashlightState_t const &state, IShaderDynamicAPI *pShaderAPI,
                                             int nPSRegister = 28, bool bFlashlightNoLambert = false )
    {
        // Force flashlight to 25% bright always
        float flFlashlightScale = 0.25f;

        if ( !g_pHardwareConfig->GetHDREnabled() )
        {
            // Non-HDR path requires 2.0 flashlight
            flFlashlightScale = 2.0f;
        }

        // DX10 requires some hackery due to sRGB/blend ordering change from DX9
        // HL2U: Valve picks this on UsesSRGBCorrectBlending(), true on every
        // PC GPU with DX10 blending - which is what PC HL2 is played on, and
        // without it the cone is 2.5^(-1/2.2) = 0.66x as bright as PC's.
        // Only the scale is taken: flipping UsesSRGBCorrectBlending itself
        // would also apply $srgbtint to every material's colour modulation,
        // select VMTs' "srgb?" conditionals and "_srgb" fallback blocks,
        // cut the episodic screen overlay alpha to 0.7 and the flashlight
        // shadow attenuation to 0.1 - none of which this gamma-space
        // framebuffer blends like DX10 hardware does.
        if ( true /* g_pHardwareConfig->UsesSRGBCorrectBlending() */ )
        {
            flFlashlightScale *= 2.5f; // Magic number that works well on the NVIDIA 8800
        }

        float const *pFlashlightColor = state.m_Color;
        float vPsConst[4] = { flFlashlightScale * pFlashlightColor[0], flFlashlightScale * pFlashlightColor[1],
                              flFlashlightScale * pFlashlightColor[2], pFlashlightColor[3] };
        vPsConst[3] = bFlashlightNoLambert ? 2.0f : 0.0f; // This will be added to N.L before saturate to force a 1.0 N.L term

        pShaderAPI->SetPixelShaderConstant( nPSRegister, ( float * )vPsConst );
    }

    //-------------------------------------------------------------------------
    // HL2U: CBaseVSShader::SetFlashlightVertexShaderConstants
    // (stdshaders/BaseVSShader.cpp) for the unbumped, undetailed world pass:
    // origin (C48), world-to-texture rows (C49..C52), attenuation (C53) and
    // the $basetexturetransform rows (C54, C55).
    //-------------------------------------------------------------------------
    inline void SetFlashlightVertexShaderConstants( IShaderDynamicAPI *pShaderAPI, IMaterialVar **params,
                                                    int nBaseTextureTransformVar )
    {
        VMatrix worldToTexture;
        const FlashlightState_t &flashlightState = pShaderAPI->GetFlashlightState( worldToTexture );

        // Set the flashlight origin
        float pos[4];
        pos[0] = flashlightState.m_vecLightOrigin[0];
        pos[1] = flashlightState.m_vecLightOrigin[1];
        pos[2] = flashlightState.m_vecLightOrigin[2];
        pos[3] = 1.0f / ( ( 0.6f * flashlightState.m_FarZ ) - flashlightState.m_FarZ );		// DX8 needs this

        pShaderAPI->SetVertexShaderConstant( VERTEX_SHADER_SHADER_SPECIFIC_CONST_0, pos, 1 );

        pShaderAPI->SetVertexShaderConstant( VERTEX_SHADER_SHADER_SPECIFIC_CONST_1, worldToTexture.Base(), 4 );

        // Set the flashlight attenuation factors
        float atten[4];
        atten[0] = flashlightState.m_fConstantAtten;
        atten[1] = flashlightState.m_fLinearAtten;
        atten[2] = flashlightState.m_fQuadraticAtten;
        atten[3] = flashlightState.m_FarZ;
        pShaderAPI->SetVertexShaderConstant( VERTEX_SHADER_SHADER_SPECIFIC_CONST_5, atten, 1 );

        SetVertexShaderTextureTransform( pShaderAPI, params, VERTEX_SHADER_SHADER_SPECIFIC_CONST_6,
                                         nBaseTextureTransformVar );
    }

    inline void LoadProjectionIntoVertexShaderConstant( IShaderDynamicAPI *pShaderAPI, int nVertexReg )
    {
        VMatrix proj, transposed;
        pShaderAPI->GetMatrix( MATERIAL_PROJECTION, proj.Base() );
        MatrixTranspose( proj, transposed );
        pShaderAPI->SetVertexShaderConstant( nVertexReg, transposed.Base(), 4 );
    }
}
