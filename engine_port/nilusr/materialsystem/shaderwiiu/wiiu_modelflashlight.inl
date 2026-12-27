//=============================================================================
// HL2U: VertexLitGeneric's flashlight pass, shared by the model shaders that
// use it (wiiu_vertexlit.cpp, wiiu_vortwarp.cpp).
//
// Included INSIDE a BEGIN_SHADER ... END_SHADER block, as wiiu_flashlight.inl
// is, so that it is a member of that shader.
//=============================================================================

    // HL2U: Valve's flashlight pass (DrawVertexLitGeneric_DX9_Internal
    // with bHasFlashlight; vertexlit_and_unlit_generic_vs20 / _ps2x,
    // FLASHLIGHT 1, FLASHLIGHTSHADOWS 0): in the flashlight snapshot the
    // material draws only the additive projected-cookie pass - no envmap,
    // no self-illumination (Valve drops both under FLASHLIGHT). Static
    // index 4 of wiiu_vertexlit_vs / _ps, the programs from
    // tools/gen_flashlight_programs.py. Not ported: the bumped variant
    // (vertexlit_and_unlit_generic_bump_ps2x FLASHLIGHT 1 lights by the
    // normal map; here a bumped material is lit by its vertex normal).
    void DrawModelFlashlight( IMaterialVar **params, IShaderDynamicAPI *pShaderAPI,
                              IShaderShadow *pShaderShadow, bool bMakeActualDrawCall = true )
    {
        SHADOW_STATE
        {
            const bool bIsAlphaTested = IS_FLAG_SET( MATERIAL_VAR_ALPHATEST );
            pShaderShadow->EnableAlphaTest( bIsAlphaTested );
            if ( params[ALPHATESTREFERENCE]->GetFloatValue() > 0.0f )
            {
                pShaderShadow->AlphaFunc( SHADER_ALPHAFUNC_GEQUAL, params[ALPHATESTREFERENCE]->GetFloatValue() );
            }

            if ( params[BASETEXTURE]->IsTexture() )
            {
                SetAdditiveBlendingShadowState( BASETEXTURE, true );
            }
            else
            {
                SetAdditiveBlendingShadowState( ENVMAPMASK, false );
            }

            if ( bIsAlphaTested )
            {
                // disable alpha test and use the zfunc zequals since alpha isn't guaranteed to
                // be the same on both the regular pass and the flashlight pass.
                pShaderShadow->EnableAlphaTest( false );
                pShaderShadow->DepthFunc( SHADER_DEPTHFUNC_EQUAL );
            }

            // Be sure not to write to dest alpha
            pShaderShadow->EnableAlphaWrites( false );

            pShaderShadow->EnableBlending( true );
            pShaderShadow->EnableDepthWrites( false );

            pShaderShadow->EnableTexture( SHADER_SAMPLER0, true );	// basetexture
            pShaderShadow->EnableTexture( SHADER_SAMPLER7, true );	// Flashlight cookie

            // Valve declares the 4D user data here for every material
            // (its flashlight shaders take the bump path's layout); the
            // port's unbumped programs do not read it, so it is kept to
            // the materials whose base pass declares it already, and the
            // model's vertex format is the same with the flashlight on.
            int nTexCoordDims = 2;
            pShaderShadow->VertexShaderVertexFormat(
                VERTEX_POSITION | VERTEX_NORMAL | VERTEX_COLOR,
                1, &nTexCoordDims, params[BUMPMAP]->IsTexture() ? 4 : 0 );

            pShaderShadow->SetVertexShader( "wiiu_vertexlit_vs", 4 );
            pShaderShadow->SetPixelShader( "wiiu_vertexlit_ps", 4 );

            FogToBlack();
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

            // cBaseTexCoordTransform (vertex C48, C49).
            wiiu_shader::SetVertexShaderTextureTransform( pShaderAPI, params,
                VERTEX_SHADER_SHADER_SPECIFIC_CONST_0, BASETEXTURETRANSFORM );

            // flashlightfixme: put this in common code.
            VMatrix worldToTexture;
            const FlashlightState_t &flashlightState = pShaderAPI->GetFlashlightState( worldToTexture );
            wiiu_shader::SetFlashLightColorFromState( flashlightState, pShaderAPI, 28,
                                                      params[FLASHLIGHTNOLAMBERT]->GetIntValue() != 0 );

            BindTexture( SHADER_SAMPLER7, flashlightState.m_pSpotlightTexture, flashlightState.m_nSpotlightTextureFrame );

            float atten_pos[8];
            atten_pos[0] = flashlightState.m_fConstantAtten;			// Set the flashlight attenuation factors
            atten_pos[1] = flashlightState.m_fLinearAtten;
            atten_pos[2] = flashlightState.m_fQuadraticAtten;
            atten_pos[3] = flashlightState.m_FarZ;
            atten_pos[4] = flashlightState.m_vecLightOrigin[0];			// Set the flashlight origin
            atten_pos[5] = flashlightState.m_vecLightOrigin[1];
            atten_pos[6] = flashlightState.m_vecLightOrigin[2];
            atten_pos[7] = 1.0f;
            pShaderAPI->SetPixelShaderConstant( 22, atten_pos, 2 );

            pShaderAPI->SetPixelShaderConstant( 24, worldToTexture.Base(), 4 );

            pShaderAPI->SetVertexShaderIndex( wiiu_shader::SkinningCombo( pShaderAPI ) );
        }
        Draw( bMakeActualDrawCall );
    }
