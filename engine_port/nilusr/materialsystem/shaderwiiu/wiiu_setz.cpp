//=============================================================================
// SetZ - sets the depth buffer without testing the old values and without
// writing colour or alpha (Valve's SetZ.cpp, SetZ_DX6; its material is Portal's
// engine/setz.vmt).
//
// Render state is Valve's. The program is the port's vertex-colour one, for the
// reasons given in wiiu_writez.cpp.
//=============================================================================

#include "shaderlib/cshader.h"

// memdbgon must be the last include file in a .cpp file
#include "tier0/memdbgon.h"

BEGIN_SHADER_FLAGS( SetZ, "Help for SetZ", SHADER_NOT_EDITABLE )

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
			pShaderShadow->DepthFunc( SHADER_DEPTHFUNC_ALWAYS );

			pShaderShadow->VertexShaderVertexFormat( VERTEX_POSITION, 1, NULL, 0 );
			pShaderShadow->SetVertexShader( "wiiu_vertexcolor_vs", 0 );
			pShaderShadow->SetPixelShader( "wiiu_vertexcolor_ps", 0 );
		}
		DYNAMIC_STATE
		{
		}
		Draw();
	}

END_SHADER
