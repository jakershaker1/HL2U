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

    inline void LoadProjectionIntoVertexShaderConstant( IShaderDynamicAPI *pShaderAPI, int nVertexReg )
    {
        VMatrix proj, transposed;
        pShaderAPI->GetMatrix( MATERIAL_PROJECTION, proj.Base() );
        MatrixTranspose( proj, transposed );
        pShaderAPI->SetVertexShaderConstant( nVertexReg, transposed.Base(), 4 );
    }
}
