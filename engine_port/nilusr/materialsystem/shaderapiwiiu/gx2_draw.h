//=============================================================================
// GX2 draw call infrastructure.
//
// Purpose:
//   Implements basic drawing primitives for the GX2 backend.
//=============================================================================

#pragma once

#include <stdint.h>

namespace gx2
{
    //------------------------------------------------------------------------
    // Simple draw call context.
    //------------------------------------------------------------------------
    class CGX2DrawCall
    {
    public:
        CGX2DrawCall();
        ~CGX2DrawCall();

        // Draw a simple colored quad (useful for UI/debug rendering)
        void DrawQuad(float x, float y, float width, float height, 
                     float r, float g, float b, float a);

        // Draw a filled rectangle with a color
        void FillRect(float x, float y, float width, float height,
                     float r, float g, float b, float a);

        // Clear screen with a color
        void ClearScreen(float r, float g, float b, float a);

    private:
        bool m_bInitialized;
    };

}  // namespace gx2
