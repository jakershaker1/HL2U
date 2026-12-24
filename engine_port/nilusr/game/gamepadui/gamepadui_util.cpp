#include "gamepadui_util.h"
#include "gamepadui_interface.h"
#include "gamepadui_glyph.h"

#include "tier0/icommandline.h"
#include "tier1/strtools.h"

// memdbgon must be the last include file in a .cpp file!!!
#include "tier0/memdbgon.h"

// Josh: Unused, but referenced by imageutils.cpp
// SDK2013: not necessary here (Madi)
#ifdef HL2_RETAIL
class IVEngineClient* engine = NULL;
#endif

#if !defined( __WIIU__ ) // HL2U: the engine's is in the same executable
// Josh: Copied verbatim from basically every other module
// we have on this planet.
const char *COM_GetModDirectory()
{
    static char szModDir[ MAX_PATH ] = {};
    if ( V_strlen( szModDir ) == 0 )
    {
        const char *pszGameDir = CommandLine()->ParmValue("-game", CommandLine()->ParmValue( "-defaultgamedir", "hl2" ) );
        V_strncpy( szModDir, pszGameDir, sizeof(szModDir) );
        if ( strchr( szModDir, '/' ) || strchr( szModDir, '\\' ) )
        {
            V_StripLastDir( szModDir, sizeof(szModDir) );
            int nDirLen = V_strlen( szModDir );
            V_strncpy( szModDir, pszGameDir + nDirLen, sizeof(szModDir) - nDirLen );
        }
    }

    return szModDir;
}
#endif

int DrawPrintWrappedText(vgui::HFont font, int pX, int pY, const wchar_t* pszText, int nLength, int nMaxWidth, bool bDraw)
{
    float x = 0.0f;
    int extraY = 0;
    const int nFontTall = vgui::surface()->GetFontTall(font);
    const wchar_t* wszStrStart = pszText;
    const wchar_t* wszLastSpace = NULL;
    const wchar_t* wszEnd = pszText + nLength;

    for (const wchar_t* wsz = pszText; *wsz; wsz++)
    {
        wchar_t ch = *wsz;

        if (ch == L' ' || ch == L'\n')
            wszLastSpace = wsz;

#if USE_GETKERNEDCHARWIDTH
        wchar_t chBefore = 0;
        wchar_t chAfter = 0;
        if (wsz > pszText)
            chBefore = wsz[-1];
        chAfter = wsz[1];
        float flWide = 0.0f, flabcA = 0.0f;
        vgui::surface()->GetKernedCharWidth(font, ch, chBefore, chAfter, flWide, flabcA);
        if (ch == L' ')
            x = ceil(x);

        surface()->DrawSetTextPos(x + px, y + py);
        surface()->DrawUnicodeChar(ch);
        x += floor(flWide + 0.6);
#else
        x += vgui::surface()->GetCharacterWidth(font, ch);
#endif

        if (x >= nMaxWidth || ch == L'\n')
        {
            const wchar_t* wszNewStart = wszLastSpace ? wszLastSpace : wsz;
            if ( bDraw )
            {
                vgui::surface()->DrawSetTextPos(pX, pY);
                vgui::surface()->DrawPrintText(wszStrStart, (int)(intp)(wszNewStart - wszStrStart));
            }
            wszStrStart = wszNewStart + 1;
            wsz = wszStrStart;
            if ( ch == L'\n' )
                wsz--;
            x = 0;
            pY += nFontTall;
            extraY += nFontTall;
        }
    }

    if (wszStrStart != wszEnd && bDraw)
    {
        vgui::surface()->DrawSetTextPos(pX, pY);
        vgui::surface()->DrawPrintText(wszStrStart, (int)(intp)(wszEnd - wszStrStart));
    }

    return extraY;
}

int NextPowerOfTwo( int v )
{
    v--;
    v |= v >> 1;
    v |= v >> 2;
    v |= v >> 4;
    v |= v >> 8;
    v |= v >> 16;
    return ++v;
}

#if defined( __WIIU__ )
// A white shape with soft edges, 64x64; the caller's draw color tints it.
static int GlyphTexture( bool bRound )
{
    static int s_nTextures[ 2 ] = { -1, -1 };
    int &nTexture = s_nTextures[ bRound ];
    if ( nTexture > 0 )
        return nTexture;

    const int kSize = 64;
    static unsigned char s_Pixels[ kSize * kSize * 4 ];
    const float flHalfX = 31.0f, flHalfY = bRound ? 31.0f : 23.0f;
    const float flRadius = bRound ? 31.0f : 12.0f;
    for ( int y = 0; y < kSize; y++ )
    {
        for ( int x = 0; x < kSize; x++ )
        {
            // distance to a rounded box
            const float dx = MAX( fabsf( x - 31.5f ) - ( flHalfX - flRadius ), 0.0f );
            const float dy = MAX( fabsf( y - 31.5f ) - ( flHalfY - flRadius ), 0.0f );
            const float flEdge = flRadius - sqrtf( dx * dx + dy * dy );
            unsigned char *p = &s_Pixels[ ( y * kSize + x ) * 4 ];
            p[ 0 ] = p[ 1 ] = p[ 2 ] = 255;
            p[ 3 ] = (unsigned char)( clamp( flEdge + 0.5f, 0.0f, 1.0f ) * 255.0f );
        }
    }
    nTexture = vgui::surface()->CreateNewTextureID( true );
    vgui::surface()->DrawSetTextureRGBA( nTexture, s_Pixels, kSize, kSize, 1, true );
    return nTexture;
}

static vgui::HFont GlyphFont( int nSize )
{
    static int s_nSizes[ 4 ];
    static vgui::HFont s_hFonts[ 4 ];
    static int s_nNext = 0;
    for ( int i = 0; i < ARRAYSIZE( s_nSizes ); i++ )
    {
        if ( s_nSizes[ i ] == nSize )
            return s_hFonts[ i ];
    }
    const int i = s_nNext;
    s_nNext = ( s_nNext + 1 ) % ARRAYSIZE( s_nSizes );
    if ( !s_hFonts[ i ] )
        s_hFonts[ i ] = vgui::surface()->CreateFont();
    s_nSizes[ i ] = nSize;
    vgui::surface()->SetFontGlyphSet( s_hFonts[ i ], "Noto Sans", nSize * 3 / 4, 700, 0, 0, vgui::ISurface::FONTFLAG_ANTIALIAS );
    return s_hFonts[ i ];
}

void GamepadUIGlyph::PaintGlyph( int nX, int nY, int nSize, int nBaseAlpha )
{
    const int nShape = clamp( nBaseAlpha, 0, 255 );
    vgui::surface()->DrawSetColor( Color( nShape, nShape, nShape, 255 ) );
    vgui::surface()->DrawSetTexture( GlyphTexture( m_bRound ) );
    vgui::surface()->DrawTexturedRect( nX, nY, nX + nSize, nY + nSize );
    vgui::surface()->DrawSetTexture( 0 );

    const vgui::HFont hFont = GlyphFont( nSize );
    const int nWide = vgui::surface()->GetCharacterWidth( hFont, m_wch );
    const int nTall = vgui::surface()->GetFontTall( hFont );
    vgui::surface()->DrawSetTextFont( hFont );
    vgui::surface()->DrawSetTextColor( Color( 255 - nShape, 255 - nShape, 255 - nShape, 255 ) );
    vgui::surface()->DrawSetTextPos( nX + ( nSize - nWide ) / 2, nY + ( nSize - nTall ) / 2 );
    vgui::surface()->DrawPrintText( &m_wch, 1 );
}
#endif // __WIIU__
