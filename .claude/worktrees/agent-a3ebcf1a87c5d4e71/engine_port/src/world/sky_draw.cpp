//=============================================================================
// sky_draw.cpp - the six-sided sky.
//=============================================================================

#include "sky_draw.h"
#include "bsp_render.h"

#include "materialsystem/imaterial.h"
#include "materialsystem/imaterialsystem.h"
#include "materialsystem/imesh.h"
#include "mathlib/vector.h"
#include "tier0/dbg.h"
#include "tier1/strtools.h"
#include "tier2/tier2.h"

namespace world
{

namespace
{

// The six faces, indexed by axis rather than by name.
//
// Named by axis on purpose. The suffixes are compass-ish names for where a
// piece of sky sits relative to a viewer facing +x, and mapping them onto axes
// by intuition is what put this wrong the first time - "lf" and "rt" were
// swapped, which produced a sky that was continuous everywhere except one
// vertical brightness step, because the ring stayed geometrically closed and
// only the images were stitched in the wrong order.
enum SkyFace_t
{
    SKY_FT = 0,     // +x
    SKY_BK,         // -x
    SKY_PLUS_Y,     // +y - carries the "rt" image, see kSuffix
    SKY_MINUS_Y,    // -y - carries the "lf" image
    SKY_UP,         // +z
    SKY_DN,         // -z
    SKY_FACE_COUNT
};

// Suffix per face. The +y / -y pair is the one worth stating: "lf" and "rt"
// are named for where the sky sits relative to a viewer facing +x, so "rt" -
// the viewer's right - is the -y face, and "lf" is +y.
//
// Getting this pair the wrong way round does not break the box. The geometry
// stays a closed ring with continuous UVs, so it still looks like a sky; the
// only symptom is a brightness step where two faces that were never adjacent
// in the source image are stitched together.
const char *kSuffix[SKY_FACE_COUNT] = { "ft", "bk", "rt", "lf", "up", "dn" };

IMaterial *g_pSkyFace[SKY_FACE_COUNT] = { NULL, NULL, NULL, NULL, NULL, NULL };
bool       g_bSkyLoaded = false;

// Half-extent of the box. The value does not matter for how distant the sky
// looks - depth is not written, so everything covers it regardless - it only
// has to be large enough not to clip against the near plane.
const float kSkySize = 1000.0f;

//-----------------------------------------------------------------------------
// The four corners of each face, as seen from inside the box, in the order
// top-left, top-right, bottom-right, bottom-left. Signs are multiplied by the
// box half-extent at draw time.
//-----------------------------------------------------------------------------
struct FaceQuad_t
{
    float m_Corner[4][3];
};

const FaceQuad_t kFace[SKY_FACE_COUNT] =
{
    // ft (+x): right is -y, up is +z
    { { { 1,  1,  1 }, { 1, -1,  1 }, { 1, -1, -1 }, { 1,  1, -1 } } },
    // bk (-x): right is +y
    { { { -1, -1,  1 }, { -1,  1,  1 }, { -1,  1, -1 }, { -1, -1, -1 } } },
    // +y face: right is +x. Wears the "rt" image - see kSuffix.
    { { { -1,  1,  1 }, {  1,  1,  1 }, {  1,  1, -1 }, { -1,  1, -1 } } },
    // -y face: right is -x. Wears the "lf" image.
    { { {  1, -1,  1 }, { -1, -1,  1 }, { -1, -1, -1 }, {  1, -1, -1 } } },
    // up (+z)
    { { {  1,  1,  1 }, {  1, -1,  1 }, { -1, -1,  1 }, { -1,  1,  1 } } },
    // dn (-z)
    { { { -1,  1, -1 }, { -1, -1, -1 }, {  1, -1, -1 }, {  1,  1, -1 } } },
};

} // namespace

//-----------------------------------------------------------------------------
bool LoadSky( const char *pszSkyName )
{
    UnloadSky();

    if ( !pszSkyName || !pszSkyName[0] || !g_pMaterialSystem )
        return false;

    int nFound = 0;
    for ( int i = 0; i < SKY_FACE_COUNT; ++i )
    {
        char szMaterial[128];
        V_snprintf( szMaterial, sizeof( szMaterial ), "skybox/%s%s",
                    pszSkyName, kSuffix[i] );

        IMaterial *pMat = g_pMaterialSystem->FindMaterial( szMaterial,
                                                           TEXTURE_GROUP_OTHER );

        // FindMaterial never returns NULL - it hands back the error material
        // and says so only through IsErrorMaterial. Treating that as success
        // puts six magenta panels around the camera, which is a worse sky than
        // no sky and looks like a shader fault rather than a missing file.
        if ( pMat && !IsErrorMaterial( pMat ) )
        {
            pMat->IncrementReferenceCount();
            g_pSkyFace[i] = pMat;
            ++nFound;
        }
        else
        {
            Warning( "HL2U: sky: %s missing\n", szMaterial );
        }
    }

    g_bSkyLoaded = ( nFound > 0 );

    Msg( "HL2U: sky: '%s' - %d of %d face(s)\n", pszSkyName, nFound,
         (int)SKY_FACE_COUNT );
    return nFound == SKY_FACE_COUNT;
}

//-----------------------------------------------------------------------------
void DrawSky( IMatRenderContext *pRenderContext )
{
    if ( !pRenderContext || !g_bSkyLoaded )
        return;

    Vector vEye;
    QAngle angUnused;
    GetCamera( vEye, angUnused );

    // No depth read, no depth write. The box is only a few hundred units
    // across and sits on top of the camera; what makes it read as sky is that
    // every later draw covers it unconditionally.
    pRenderContext->OverrideDepthEnable( true, false );

    for ( int i = 0; i < SKY_FACE_COUNT; ++i )
    {
        IMaterial *pMat = g_pSkyFace[i];
        if ( !pMat )
            continue;

        pRenderContext->Bind( pMat );

        IMesh *pMesh = pRenderContext->GetDynamicMesh();
        CMeshBuilder builder;
        builder.Begin( pMesh, MATERIAL_TRIANGLES, 4, 6 );

        static const float kUV[4][2] = { { 0, 0 }, { 1, 0 }, { 1, 1 }, { 0, 1 } };

        for ( int c = 0; c < 4; ++c )
        {
            const Vector vPos(
                vEye.x + kFace[i].m_Corner[c][0] * kSkySize,
                vEye.y + kFace[i].m_Corner[c][1] * kSkySize,
                vEye.z + kFace[i].m_Corner[c][2] * kSkySize );

            builder.Position3fv( vPos.Base() );
            builder.TexCoord2f( 0, kUV[c][0], kUV[c][1] );
            builder.Normal3f( 0.0f, 0.0f, 1.0f );
            builder.Color4ub( 255, 255, 255, 255 );
            builder.AdvanceVertex();
        }

        builder.FastIndex( 0 );
        builder.FastIndex( 1 );
        builder.FastIndex( 2 );
        builder.FastIndex( 0 );
        builder.FastIndex( 2 );
        builder.FastIndex( 3 );

        builder.End();
        pMesh->Draw();
    }

    pRenderContext->OverrideDepthEnable( false, true );
}

//-----------------------------------------------------------------------------
void UnloadSky()
{
    for ( int i = 0; i < SKY_FACE_COUNT; ++i )
    {
        if ( g_pSkyFace[i] )
        {
            g_pSkyFace[i]->DecrementReferenceCount();
            g_pSkyFace[i] = NULL;
        }
    }
    g_bSkyLoaded = false;
}

} // namespace world
