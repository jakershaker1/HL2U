//=============================================================================
// Name + static index -> program.
//=============================================================================

#include "gx2_programcache.h"

#include "gx2_builtinshaders.h"
#include "gx2_mesh.h"          // VTX_OFFSET_*, the superset vertex layout
#include "gx2_shadowstate.h"   // HashShaderName, ShaderNameFromHash

#include <gx2/enum.h>
#include <gx2/utils.h>    // GX2_SEL_MASK, GX2_SQ_SEL_*

#include <whb/log.h>
#include <string.h>

namespace gx2
{
    namespace
    {
        //--------------------------------------------------------------------
        // Attribute tables.
        //
        // These describe how a program reads CGX2Mesh's fixed superset vertex,
        // so they belong to the program's semantics rather than to the mesh.
        // Two things here are load-bearing on this target and neither is a
        // default worth trusting (docs/RENDERER.md section 6.3):
        //
        //   - floats are written big-endian by the CPU, so they need the
        //     8-in-32 swap;
        //   - CMeshBuilder packs a colour as an int, which lands in memory as
        //     ARGB rather than the BGRA every PC build assumes, so the colour
        //     stream takes no swap and a .yzwx component select instead.
        //--------------------------------------------------------------------
        // Position only: the shader derives everything from it.
        const ProgramAttrib_t kAttribsPos[] =
        {
            {
                "aPosition", 0, VTX_OFFSET_POSITION,
                GX2_ATTRIB_FORMAT_FLOAT_32_32_32,
                GX2_SEL_MASK(GX2_SQ_SEL_X, GX2_SQ_SEL_Y, GX2_SQ_SEL_Z, GX2_SQ_SEL_1),
                GX2_ENDIAN_SWAP_8_IN_32,
            },
        };

        const ProgramAttrib_t kAttribsPosCol[] =
        {
            {
                "aPosition", 0, VTX_OFFSET_POSITION,
                GX2_ATTRIB_FORMAT_FLOAT_32_32_32,
                GX2_SEL_MASK(GX2_SQ_SEL_X, GX2_SQ_SEL_Y, GX2_SQ_SEL_Z, GX2_SQ_SEL_1),
                GX2_ENDIAN_SWAP_8_IN_32,
            },
            {
                "aColour", 0, VTX_OFFSET_COLOR,
                GX2_ATTRIB_FORMAT_UNORM_8_8_8_8,
                GX2_SEL_MASK(GX2_SQ_SEL_Y, GX2_SQ_SEL_Z, GX2_SQ_SEL_W, GX2_SQ_SEL_X),
                GX2_ENDIAN_SWAP_NONE,
            },
        };

        const ProgramAttrib_t kAttribsPosUvCol[] =
        {
            {
                "aPosition", 0, VTX_OFFSET_POSITION,
                GX2_ATTRIB_FORMAT_FLOAT_32_32_32,
                GX2_SEL_MASK(GX2_SQ_SEL_X, GX2_SQ_SEL_Y, GX2_SQ_SEL_Z, GX2_SQ_SEL_1),
                GX2_ENDIAN_SWAP_8_IN_32,
            },
            {
                // Texcoord 0 of the eight the superset layout reserves.
                "aTexCoord", 0, VTX_OFFSET_TEXCOORD,
                GX2_ATTRIB_FORMAT_FLOAT_32_32,
                GX2_SEL_MASK(GX2_SQ_SEL_X, GX2_SQ_SEL_Y, GX2_SQ_SEL_0, GX2_SQ_SEL_1),
                GX2_ENDIAN_SWAP_8_IN_32,
            },
            {
                "aColour", 0, VTX_OFFSET_COLOR,
                GX2_ATTRIB_FORMAT_UNORM_8_8_8_8,
                GX2_SEL_MASK(GX2_SQ_SEL_Y, GX2_SQ_SEL_Z, GX2_SQ_SEL_W, GX2_SQ_SEL_X),
                GX2_ENDIAN_SWAP_NONE,
            },
        };

        // The same program as above, with the colour attribute fetched as a
        // constant opaque white instead of from the vertex.
        //
        // This is for UnlitGeneric materials that do not set $vertexcolor. The
        // pixel shader multiplies the texel by the interpolated colour
        // unconditionally, so something has to supply one - and the vertex
        // buffer cannot, because a caller with no colour in its declared
        // format never wrote those bytes. Valve's own sky path
        // (engine/gl_warp.cpp) is exactly that caller: position and one
        // texcoord, nothing else, which left the sky modulated by whatever the
        // dynamic buffer held from the previous draw.
        //
        // GX2_SQ_SEL_1 substitutes a literal 1.0 per component at fetch time,
        // the same mechanism the tables above already use to pad unused
        // components - so this costs no microcode, no second program and no
        // change to the vertex layout. The offset and format still have to be
        // stated because the fetch instruction is still issued; only its
        // destination select changes.
        const ProgramAttrib_t kAttribsPosUvWhite[] =
        {
            {
                "aPosition", 0, VTX_OFFSET_POSITION,
                GX2_ATTRIB_FORMAT_FLOAT_32_32_32,
                GX2_SEL_MASK(GX2_SQ_SEL_X, GX2_SQ_SEL_Y, GX2_SQ_SEL_Z, GX2_SQ_SEL_1),
                GX2_ENDIAN_SWAP_8_IN_32,
            },
            {
                "aTexCoord", 0, VTX_OFFSET_TEXCOORD,
                GX2_ATTRIB_FORMAT_FLOAT_32_32,
                GX2_SEL_MASK(GX2_SQ_SEL_X, GX2_SQ_SEL_Y, GX2_SQ_SEL_0, GX2_SQ_SEL_1),
                GX2_ENDIAN_SWAP_8_IN_32,
            },
            {
                "aColour", 0, VTX_OFFSET_COLOR,
                GX2_ATTRIB_FORMAT_UNORM_8_8_8_8,
                GX2_SEL_MASK(GX2_SQ_SEL_1, GX2_SQ_SEL_1, GX2_SQ_SEL_1, GX2_SQ_SEL_1),
                GX2_ENDIAN_SWAP_NONE,
            },
        };

        // Rigid 1-bone and weighted 2/3-bone variants for unlit model shaders
        // (UnlitTwoTexture and UnlitGeneric/TexturedWiiU with $model 1).
        const ProgramAttrib_t kAttribsPosUvColBone[] =
        {
            {
                "aPosition", 0, VTX_OFFSET_POSITION,
                GX2_ATTRIB_FORMAT_FLOAT_32_32_32,
                GX2_SEL_MASK(GX2_SQ_SEL_X, GX2_SQ_SEL_Y, GX2_SQ_SEL_Z, GX2_SQ_SEL_1),
                GX2_ENDIAN_SWAP_8_IN_32,
            },
            {
                "aTexCoord", 0, VTX_OFFSET_TEXCOORD,
                GX2_ATTRIB_FORMAT_FLOAT_32_32,
                GX2_SEL_MASK(GX2_SQ_SEL_X, GX2_SQ_SEL_Y, GX2_SQ_SEL_0, GX2_SQ_SEL_1),
                GX2_ENDIAN_SWAP_8_IN_32,
            },
            {
                "aColour", 0, VTX_OFFSET_COLOR,
                GX2_ATTRIB_FORMAT_UNORM_8_8_8_8,
                GX2_SEL_MASK(GX2_SQ_SEL_Y, GX2_SQ_SEL_Z, GX2_SQ_SEL_W, GX2_SQ_SEL_X),
                GX2_ENDIAN_SWAP_NONE,
            },
            {
                "aBoneIndex", 0, VTX_OFFSET_BONE_INDEX,
                GX2_ATTRIB_FORMAT_UNORM_8_8_8_8,
                GX2_SEL_MASK(GX2_SQ_SEL_X, GX2_SQ_SEL_Y, GX2_SQ_SEL_Z, GX2_SQ_SEL_W),
                GX2_ENDIAN_SWAP_NONE,
            },
        };

        const ProgramAttrib_t kAttribsPosUvColBoneWeight[] =
        {
            {
                "aPosition", 0, VTX_OFFSET_POSITION,
                GX2_ATTRIB_FORMAT_FLOAT_32_32_32,
                GX2_SEL_MASK(GX2_SQ_SEL_X, GX2_SQ_SEL_Y, GX2_SQ_SEL_Z, GX2_SQ_SEL_1),
                GX2_ENDIAN_SWAP_8_IN_32,
            },
            {
                "aTexCoord", 0, VTX_OFFSET_TEXCOORD,
                GX2_ATTRIB_FORMAT_FLOAT_32_32,
                GX2_SEL_MASK(GX2_SQ_SEL_X, GX2_SQ_SEL_Y, GX2_SQ_SEL_0, GX2_SQ_SEL_1),
                GX2_ENDIAN_SWAP_8_IN_32,
            },
            {
                "aColour", 0, VTX_OFFSET_COLOR,
                GX2_ATTRIB_FORMAT_UNORM_8_8_8_8,
                GX2_SEL_MASK(GX2_SQ_SEL_Y, GX2_SQ_SEL_Z, GX2_SQ_SEL_W, GX2_SQ_SEL_X),
                GX2_ENDIAN_SWAP_NONE,
            },
            {
                "aBoneIndex", 0, VTX_OFFSET_BONE_INDEX,
                GX2_ATTRIB_FORMAT_UNORM_8_8_8_8,
                GX2_SEL_MASK(GX2_SQ_SEL_X, GX2_SQ_SEL_Y, GX2_SQ_SEL_Z, GX2_SQ_SEL_W),
                GX2_ENDIAN_SWAP_NONE,
            },
            {
                "aBoneWeight", 0, VTX_OFFSET_BONE_WEIGHT,
                GX2_ATTRIB_FORMAT_FLOAT_32_32,
                GX2_SEL_MASK(GX2_SQ_SEL_X, GX2_SQ_SEL_Y, GX2_SQ_SEL_0, GX2_SQ_SEL_1),
                GX2_ENDIAN_SWAP_8_IN_32,
            },
        };

        const ProgramAttrib_t kAttribsPosUvWhiteBone[] =
        {
            {
                "aPosition", 0, VTX_OFFSET_POSITION,
                GX2_ATTRIB_FORMAT_FLOAT_32_32_32,
                GX2_SEL_MASK(GX2_SQ_SEL_X, GX2_SQ_SEL_Y, GX2_SQ_SEL_Z, GX2_SQ_SEL_1),
                GX2_ENDIAN_SWAP_8_IN_32,
            },
            {
                "aTexCoord", 0, VTX_OFFSET_TEXCOORD,
                GX2_ATTRIB_FORMAT_FLOAT_32_32,
                GX2_SEL_MASK(GX2_SQ_SEL_X, GX2_SQ_SEL_Y, GX2_SQ_SEL_0, GX2_SQ_SEL_1),
                GX2_ENDIAN_SWAP_8_IN_32,
            },
            {
                "aColour", 0, VTX_OFFSET_COLOR,
                GX2_ATTRIB_FORMAT_UNORM_8_8_8_8,
                GX2_SEL_MASK(GX2_SQ_SEL_1, GX2_SQ_SEL_1, GX2_SQ_SEL_1, GX2_SQ_SEL_1),
                GX2_ENDIAN_SWAP_NONE,
            },
            {
                "aBoneIndex", 0, VTX_OFFSET_BONE_INDEX,
                GX2_ATTRIB_FORMAT_UNORM_8_8_8_8,
                GX2_SEL_MASK(GX2_SQ_SEL_X, GX2_SQ_SEL_Y, GX2_SQ_SEL_Z, GX2_SQ_SEL_W),
                GX2_ENDIAN_SWAP_NONE,
            },
        };

        const ProgramAttrib_t kAttribsPosUvWhiteBoneWeight[] =
        {
            {
                "aPosition", 0, VTX_OFFSET_POSITION,
                GX2_ATTRIB_FORMAT_FLOAT_32_32_32,
                GX2_SEL_MASK(GX2_SQ_SEL_X, GX2_SQ_SEL_Y, GX2_SQ_SEL_Z, GX2_SQ_SEL_1),
                GX2_ENDIAN_SWAP_8_IN_32,
            },
            {
                "aTexCoord", 0, VTX_OFFSET_TEXCOORD,
                GX2_ATTRIB_FORMAT_FLOAT_32_32,
                GX2_SEL_MASK(GX2_SQ_SEL_X, GX2_SQ_SEL_Y, GX2_SQ_SEL_0, GX2_SQ_SEL_1),
                GX2_ENDIAN_SWAP_8_IN_32,
            },
            {
                "aColour", 0, VTX_OFFSET_COLOR,
                GX2_ATTRIB_FORMAT_UNORM_8_8_8_8,
                GX2_SEL_MASK(GX2_SQ_SEL_1, GX2_SQ_SEL_1, GX2_SQ_SEL_1, GX2_SQ_SEL_1),
                GX2_ENDIAN_SWAP_NONE,
            },
            {
                "aBoneIndex", 0, VTX_OFFSET_BONE_INDEX,
                GX2_ATTRIB_FORMAT_UNORM_8_8_8_8,
                GX2_SEL_MASK(GX2_SQ_SEL_X, GX2_SQ_SEL_Y, GX2_SQ_SEL_Z, GX2_SQ_SEL_W),
                GX2_ENDIAN_SWAP_NONE,
            },
            {
                "aBoneWeight", 0, VTX_OFFSET_BONE_WEIGHT,
                GX2_ATTRIB_FORMAT_FLOAT_32_32,
                GX2_SEL_MASK(GX2_SQ_SEL_X, GX2_SQ_SEL_Y, GX2_SQ_SEL_0, GX2_SQ_SEL_1),
                GX2_ENDIAN_SWAP_8_IN_32,
            },
        };

        // Position, both texture coordinate sets, and colour.
        //
        // Texcoord 1 sits one float2 along from texcoord 0: the superset vertex
        // reserves eight of them back to back, and Source numbers them in that
        // order.
        const ProgramAttrib_t kAttribsPosUv2Col[] =
        {
            {
                "aPosition", 0, VTX_OFFSET_POSITION,
                GX2_ATTRIB_FORMAT_FLOAT_32_32_32,
                GX2_SEL_MASK(GX2_SQ_SEL_X, GX2_SQ_SEL_Y, GX2_SQ_SEL_Z, GX2_SQ_SEL_1),
                GX2_ENDIAN_SWAP_8_IN_32,
            },
            {
                "aTexCoord", 0, VTX_OFFSET_TEXCOORD,
                GX2_ATTRIB_FORMAT_FLOAT_32_32,
                GX2_SEL_MASK(GX2_SQ_SEL_X, GX2_SQ_SEL_Y, GX2_SQ_SEL_0, GX2_SQ_SEL_1),
                GX2_ENDIAN_SWAP_8_IN_32,
            },
            {
                "aLightmapCoord", 0, VTX_OFFSET_TEXCOORD1,
                GX2_ATTRIB_FORMAT_FLOAT_32_32,
                GX2_SEL_MASK(GX2_SQ_SEL_X, GX2_SQ_SEL_Y, GX2_SQ_SEL_0, GX2_SQ_SEL_1),
                GX2_ENDIAN_SWAP_8_IN_32,
            },
            {
                "aColour", 0, VTX_OFFSET_COLOR,
                GX2_ATTRIB_FORMAT_UNORM_8_8_8_8,
                GX2_SEL_MASK(GX2_SQ_SEL_Y, GX2_SQ_SEL_Z, GX2_SQ_SEL_W, GX2_SQ_SEL_X),
                GX2_ENDIAN_SWAP_NONE,
            },
        };

        // ShatteredGlass: position, normal, 3 texcoord sets (base, lightmap,
        // detail), and either packed vertex colour or constant white when
        // $vertexcolor is off.
        const ProgramAttrib_t kAttribsShatteredGlassCol[] =
        {
            {
                "aPosition", 0, VTX_OFFSET_POSITION,
                GX2_ATTRIB_FORMAT_FLOAT_32_32_32,
                GX2_SEL_MASK(GX2_SQ_SEL_X, GX2_SQ_SEL_Y, GX2_SQ_SEL_Z, GX2_SQ_SEL_1),
                GX2_ENDIAN_SWAP_8_IN_32,
            },
            {
                "aNormal", 0, VTX_OFFSET_NORMAL,
                GX2_ATTRIB_FORMAT_FLOAT_32_32_32,
                GX2_SEL_MASK(GX2_SQ_SEL_X, GX2_SQ_SEL_Y, GX2_SQ_SEL_Z, GX2_SQ_SEL_0),
                GX2_ENDIAN_SWAP_8_IN_32,
            },
            {
                "aTexCoord0", 0, VTX_OFFSET_TEXCOORD0,
                GX2_ATTRIB_FORMAT_FLOAT_32_32,
                GX2_SEL_MASK(GX2_SQ_SEL_X, GX2_SQ_SEL_Y, GX2_SQ_SEL_0, GX2_SQ_SEL_1),
                GX2_ENDIAN_SWAP_8_IN_32,
            },
            {
                "aLightmapCoord", 0, VTX_OFFSET_TEXCOORD1,
                GX2_ATTRIB_FORMAT_FLOAT_32_32,
                GX2_SEL_MASK(GX2_SQ_SEL_X, GX2_SQ_SEL_Y, GX2_SQ_SEL_0, GX2_SQ_SEL_1),
                GX2_ENDIAN_SWAP_8_IN_32,
            },
            {
                "aDetailCoord", 0, VTX_OFFSET_TEXCOORD2,
                GX2_ATTRIB_FORMAT_FLOAT_32_32,
                GX2_SEL_MASK(GX2_SQ_SEL_X, GX2_SQ_SEL_Y, GX2_SQ_SEL_0, GX2_SQ_SEL_1),
                GX2_ENDIAN_SWAP_8_IN_32,
            },
            {
                "aColour", 0, VTX_OFFSET_COLOR,
                GX2_ATTRIB_FORMAT_UNORM_8_8_8_8,
                GX2_SEL_MASK(GX2_SQ_SEL_Y, GX2_SQ_SEL_Z, GX2_SQ_SEL_W, GX2_SQ_SEL_X),
                GX2_ENDIAN_SWAP_NONE,
            },
        };

        const ProgramAttrib_t kAttribsShatteredGlassWhite[] =
        {
            {
                "aPosition", 0, VTX_OFFSET_POSITION,
                GX2_ATTRIB_FORMAT_FLOAT_32_32_32,
                GX2_SEL_MASK(GX2_SQ_SEL_X, GX2_SQ_SEL_Y, GX2_SQ_SEL_Z, GX2_SQ_SEL_1),
                GX2_ENDIAN_SWAP_8_IN_32,
            },
            {
                "aNormal", 0, VTX_OFFSET_NORMAL,
                GX2_ATTRIB_FORMAT_FLOAT_32_32_32,
                GX2_SEL_MASK(GX2_SQ_SEL_X, GX2_SQ_SEL_Y, GX2_SQ_SEL_Z, GX2_SQ_SEL_0),
                GX2_ENDIAN_SWAP_8_IN_32,
            },
            {
                "aTexCoord0", 0, VTX_OFFSET_TEXCOORD0,
                GX2_ATTRIB_FORMAT_FLOAT_32_32,
                GX2_SEL_MASK(GX2_SQ_SEL_X, GX2_SQ_SEL_Y, GX2_SQ_SEL_0, GX2_SQ_SEL_1),
                GX2_ENDIAN_SWAP_8_IN_32,
            },
            {
                "aLightmapCoord", 0, VTX_OFFSET_TEXCOORD1,
                GX2_ATTRIB_FORMAT_FLOAT_32_32,
                GX2_SEL_MASK(GX2_SQ_SEL_X, GX2_SQ_SEL_Y, GX2_SQ_SEL_0, GX2_SQ_SEL_1),
                GX2_ENDIAN_SWAP_8_IN_32,
            },
            {
                "aDetailCoord", 0, VTX_OFFSET_TEXCOORD2,
                GX2_ATTRIB_FORMAT_FLOAT_32_32,
                GX2_SEL_MASK(GX2_SQ_SEL_X, GX2_SQ_SEL_Y, GX2_SQ_SEL_0, GX2_SQ_SEL_1),
                GX2_ENDIAN_SWAP_8_IN_32,
            },
            {
                "aColour", 0, VTX_OFFSET_COLOR,
                GX2_ATTRIB_FORMAT_UNORM_8_8_8_8,
                GX2_SEL_MASK(GX2_SQ_SEL_1, GX2_SQ_SEL_1, GX2_SQ_SEL_1, GX2_SQ_SEL_1),
                GX2_ENDIAN_SWAP_NONE,
            },
        };

        // Position, normal, one texture coordinate set, and colour.
        //
        // The normal is what model lighting is a function of, and this is the
        // first layout to carry one. The superset vertex has always reserved
        // the slot; nothing had read it until now.
        const ProgramAttrib_t kAttribsPosNrmUvCol[] =
        {
            {
                "aPosition", 0, VTX_OFFSET_POSITION,
                GX2_ATTRIB_FORMAT_FLOAT_32_32_32,
                GX2_SEL_MASK(GX2_SQ_SEL_X, GX2_SQ_SEL_Y, GX2_SQ_SEL_Z, GX2_SQ_SEL_1),
                GX2_ENDIAN_SWAP_8_IN_32,
            },
            {
                "aNormal", 0, VTX_OFFSET_NORMAL,
                GX2_ATTRIB_FORMAT_FLOAT_32_32_32,
                GX2_SEL_MASK(GX2_SQ_SEL_X, GX2_SQ_SEL_Y, GX2_SQ_SEL_Z, GX2_SQ_SEL_0),
                GX2_ENDIAN_SWAP_8_IN_32,
            },
            {
                "aTexCoord", 0, VTX_OFFSET_TEXCOORD,
                GX2_ATTRIB_FORMAT_FLOAT_32_32,
                GX2_SEL_MASK(GX2_SQ_SEL_X, GX2_SQ_SEL_Y, GX2_SQ_SEL_0, GX2_SQ_SEL_1),
                GX2_ENDIAN_SWAP_8_IN_32,
            },
            {
                "aColour", 0, VTX_OFFSET_COLOR,
                GX2_ATTRIB_FORMAT_UNORM_8_8_8_8,
                GX2_SEL_MASK(GX2_SQ_SEL_Y, GX2_SQ_SEL_Z, GX2_SQ_SEL_W, GX2_SQ_SEL_X),
                GX2_ENDIAN_SWAP_NONE,
            },
        };

        // As above plus the bone index, which relative constant addressing
        // turns into a matrix number. UNORM rather than an integer format: the
        // shader wants to scale it by three anyway, and a float multiply is one
        // instruction where the integer path would need several.
        const ProgramAttrib_t kAttribsPosNrmUvColBone[] =
        {
            {
                "aPosition", 0, VTX_OFFSET_POSITION,
                GX2_ATTRIB_FORMAT_FLOAT_32_32_32,
                GX2_SEL_MASK(GX2_SQ_SEL_X, GX2_SQ_SEL_Y, GX2_SQ_SEL_Z, GX2_SQ_SEL_1),
                GX2_ENDIAN_SWAP_8_IN_32,
            },
            {
                "aNormal", 0, VTX_OFFSET_NORMAL,
                GX2_ATTRIB_FORMAT_FLOAT_32_32_32,
                GX2_SEL_MASK(GX2_SQ_SEL_X, GX2_SQ_SEL_Y, GX2_SQ_SEL_Z, GX2_SQ_SEL_0),
                GX2_ENDIAN_SWAP_8_IN_32,
            },
            {
                "aTexCoord", 0, VTX_OFFSET_TEXCOORD,
                GX2_ATTRIB_FORMAT_FLOAT_32_32,
                GX2_SEL_MASK(GX2_SQ_SEL_X, GX2_SQ_SEL_Y, GX2_SQ_SEL_0, GX2_SQ_SEL_1),
                GX2_ENDIAN_SWAP_8_IN_32,
            },
            {
                "aColour", 0, VTX_OFFSET_COLOR,
                GX2_ATTRIB_FORMAT_UNORM_8_8_8_8,
                GX2_SEL_MASK(GX2_SQ_SEL_Y, GX2_SQ_SEL_Z, GX2_SQ_SEL_W, GX2_SQ_SEL_X),
                GX2_ENDIAN_SWAP_NONE,
            },
            {
                // Bytes, so no endian swap and a straight component order.
                "aBoneIndex", 0, VTX_OFFSET_BONE_INDEX,
                GX2_ATTRIB_FORMAT_UNORM_8_8_8_8,
                GX2_SEL_MASK(GX2_SQ_SEL_X, GX2_SQ_SEL_Y, GX2_SQ_SEL_Z, GX2_SQ_SEL_W),
                GX2_ENDIAN_SWAP_NONE,
            },
        };

        // The same again with the bone weights. Two floats, not three: the
        // third weight is 1 - w0 - w1 and the shader derives it rather than
        // reading a byte that carries no information.
        const ProgramAttrib_t kAttribsPosNrmUvColBoneWeight[] =
        {
            {
                "aPosition", 0, VTX_OFFSET_POSITION,
                GX2_ATTRIB_FORMAT_FLOAT_32_32_32,
                GX2_SEL_MASK(GX2_SQ_SEL_X, GX2_SQ_SEL_Y, GX2_SQ_SEL_Z, GX2_SQ_SEL_1),
                GX2_ENDIAN_SWAP_8_IN_32,
            },
            {
                "aNormal", 0, VTX_OFFSET_NORMAL,
                GX2_ATTRIB_FORMAT_FLOAT_32_32_32,
                GX2_SEL_MASK(GX2_SQ_SEL_X, GX2_SQ_SEL_Y, GX2_SQ_SEL_Z, GX2_SQ_SEL_0),
                GX2_ENDIAN_SWAP_8_IN_32,
            },
            {
                "aTexCoord", 0, VTX_OFFSET_TEXCOORD,
                GX2_ATTRIB_FORMAT_FLOAT_32_32,
                GX2_SEL_MASK(GX2_SQ_SEL_X, GX2_SQ_SEL_Y, GX2_SQ_SEL_0, GX2_SQ_SEL_1),
                GX2_ENDIAN_SWAP_8_IN_32,
            },
            {
                "aColour", 0, VTX_OFFSET_COLOR,
                GX2_ATTRIB_FORMAT_UNORM_8_8_8_8,
                GX2_SEL_MASK(GX2_SQ_SEL_Y, GX2_SQ_SEL_Z, GX2_SQ_SEL_W, GX2_SQ_SEL_X),
                GX2_ENDIAN_SWAP_NONE,
            },
            {
                // Bytes, so no endian swap and a straight component order.
                "aBoneIndex", 0, VTX_OFFSET_BONE_INDEX,
                GX2_ATTRIB_FORMAT_UNORM_8_8_8_8,
                GX2_SEL_MASK(GX2_SQ_SEL_X, GX2_SQ_SEL_Y, GX2_SQ_SEL_Z, GX2_SQ_SEL_W),
                GX2_ENDIAN_SWAP_NONE,
            },
            {
                // Floats, so the swap applies. The unused components read 0
                // and 1 rather than whatever the vertex happens to hold.
                "aBoneWeight", 0, VTX_OFFSET_BONE_WEIGHT,
                GX2_ATTRIB_FORMAT_FLOAT_32_32,
                GX2_SEL_MASK(GX2_SQ_SEL_X, GX2_SQ_SEL_Y, GX2_SQ_SEL_0, GX2_SQ_SEL_1),
                GX2_ENDIAN_SWAP_8_IN_32,
            },
        };

        // Constant opaque white variants of the three tables above (for shaders
        // that read position, normal, uv and optionally modulate by vertex color).
        const ProgramAttrib_t kAttribsPosNrmUvWhite[] =
        {
            {
                "aPosition", 0, VTX_OFFSET_POSITION,
                GX2_ATTRIB_FORMAT_FLOAT_32_32_32,
                GX2_SEL_MASK(GX2_SQ_SEL_X, GX2_SQ_SEL_Y, GX2_SQ_SEL_Z, GX2_SQ_SEL_1),
                GX2_ENDIAN_SWAP_8_IN_32,
            },
            {
                "aNormal", 0, VTX_OFFSET_NORMAL,
                GX2_ATTRIB_FORMAT_FLOAT_32_32_32,
                GX2_SEL_MASK(GX2_SQ_SEL_X, GX2_SQ_SEL_Y, GX2_SQ_SEL_Z, GX2_SQ_SEL_0),
                GX2_ENDIAN_SWAP_8_IN_32,
            },
            {
                "aTexCoord", 0, VTX_OFFSET_TEXCOORD,
                GX2_ATTRIB_FORMAT_FLOAT_32_32,
                GX2_SEL_MASK(GX2_SQ_SEL_X, GX2_SQ_SEL_Y, GX2_SQ_SEL_0, GX2_SQ_SEL_1),
                GX2_ENDIAN_SWAP_8_IN_32,
            },
            {
                "aColour", 0, VTX_OFFSET_COLOR,
                GX2_ATTRIB_FORMAT_UNORM_8_8_8_8,
                GX2_SEL_MASK(GX2_SQ_SEL_1, GX2_SQ_SEL_1, GX2_SQ_SEL_1, GX2_SQ_SEL_1),
                GX2_ENDIAN_SWAP_NONE,
            },
        };

        const ProgramAttrib_t kAttribsPosNrmUvWhiteBone[] =
        {
            {
                "aPosition", 0, VTX_OFFSET_POSITION,
                GX2_ATTRIB_FORMAT_FLOAT_32_32_32,
                GX2_SEL_MASK(GX2_SQ_SEL_X, GX2_SQ_SEL_Y, GX2_SQ_SEL_Z, GX2_SQ_SEL_1),
                GX2_ENDIAN_SWAP_8_IN_32,
            },
            {
                "aNormal", 0, VTX_OFFSET_NORMAL,
                GX2_ATTRIB_FORMAT_FLOAT_32_32_32,
                GX2_SEL_MASK(GX2_SQ_SEL_X, GX2_SQ_SEL_Y, GX2_SQ_SEL_Z, GX2_SQ_SEL_0),
                GX2_ENDIAN_SWAP_8_IN_32,
            },
            {
                "aTexCoord", 0, VTX_OFFSET_TEXCOORD,
                GX2_ATTRIB_FORMAT_FLOAT_32_32,
                GX2_SEL_MASK(GX2_SQ_SEL_X, GX2_SQ_SEL_Y, GX2_SQ_SEL_0, GX2_SQ_SEL_1),
                GX2_ENDIAN_SWAP_8_IN_32,
            },
            {
                "aColour", 0, VTX_OFFSET_COLOR,
                GX2_ATTRIB_FORMAT_UNORM_8_8_8_8,
                GX2_SEL_MASK(GX2_SQ_SEL_1, GX2_SQ_SEL_1, GX2_SQ_SEL_1, GX2_SQ_SEL_1),
                GX2_ENDIAN_SWAP_NONE,
            },
            {
                "aBoneIndex", 0, VTX_OFFSET_BONE_INDEX,
                GX2_ATTRIB_FORMAT_UNORM_8_8_8_8,
                GX2_SEL_MASK(GX2_SQ_SEL_X, GX2_SQ_SEL_Y, GX2_SQ_SEL_Z, GX2_SQ_SEL_W),
                GX2_ENDIAN_SWAP_NONE,
            },
        };

        const ProgramAttrib_t kAttribsPosNrmUvWhiteBoneWeight[] =
        {
            {
                "aPosition", 0, VTX_OFFSET_POSITION,
                GX2_ATTRIB_FORMAT_FLOAT_32_32_32,
                GX2_SEL_MASK(GX2_SQ_SEL_X, GX2_SQ_SEL_Y, GX2_SQ_SEL_Z, GX2_SQ_SEL_1),
                GX2_ENDIAN_SWAP_8_IN_32,
            },
            {
                "aNormal", 0, VTX_OFFSET_NORMAL,
                GX2_ATTRIB_FORMAT_FLOAT_32_32_32,
                GX2_SEL_MASK(GX2_SQ_SEL_X, GX2_SQ_SEL_Y, GX2_SQ_SEL_Z, GX2_SQ_SEL_0),
                GX2_ENDIAN_SWAP_8_IN_32,
            },
            {
                "aTexCoord", 0, VTX_OFFSET_TEXCOORD,
                GX2_ATTRIB_FORMAT_FLOAT_32_32,
                GX2_SEL_MASK(GX2_SQ_SEL_X, GX2_SQ_SEL_Y, GX2_SQ_SEL_0, GX2_SQ_SEL_1),
                GX2_ENDIAN_SWAP_8_IN_32,
            },
            {
                "aColour", 0, VTX_OFFSET_COLOR,
                GX2_ATTRIB_FORMAT_UNORM_8_8_8_8,
                GX2_SEL_MASK(GX2_SQ_SEL_1, GX2_SQ_SEL_1, GX2_SQ_SEL_1, GX2_SQ_SEL_1),
                GX2_ENDIAN_SWAP_NONE,
            },
            {
                "aBoneIndex", 0, VTX_OFFSET_BONE_INDEX,
                GX2_ATTRIB_FORMAT_UNORM_8_8_8_8,
                GX2_SEL_MASK(GX2_SQ_SEL_X, GX2_SQ_SEL_Y, GX2_SQ_SEL_Z, GX2_SQ_SEL_W),
                GX2_ENDIAN_SWAP_NONE,
            },
            {
                "aBoneWeight", 0, VTX_OFFSET_BONE_WEIGHT,
                GX2_ATTRIB_FORMAT_FLOAT_32_32,
                GX2_SEL_MASK(GX2_SQ_SEL_X, GX2_SQ_SEL_Y, GX2_SQ_SEL_0, GX2_SQ_SEL_1),
                GX2_ENDIAN_SWAP_8_IN_32,
            },
        };

        // HL2U: the three model tables above plus the tangent, for the
        // bump-mapped VertexLitGeneric programs (vertexlitbump*.vsh), whose
        // tangent location follows the bone attributes.
        const ProgramAttrib_t kAttribsPosNrmUvColTan[] =
        {
            {
                "aPosition", 0, VTX_OFFSET_POSITION,
                GX2_ATTRIB_FORMAT_FLOAT_32_32_32,
                GX2_SEL_MASK(GX2_SQ_SEL_X, GX2_SQ_SEL_Y, GX2_SQ_SEL_Z, GX2_SQ_SEL_1),
                GX2_ENDIAN_SWAP_8_IN_32,
            },
            {
                "aNormal", 0, VTX_OFFSET_NORMAL,
                GX2_ATTRIB_FORMAT_FLOAT_32_32_32,
                GX2_SEL_MASK(GX2_SQ_SEL_X, GX2_SQ_SEL_Y, GX2_SQ_SEL_Z, GX2_SQ_SEL_0),
                GX2_ENDIAN_SWAP_8_IN_32,
            },
            {
                "aTexCoord", 0, VTX_OFFSET_TEXCOORD,
                GX2_ATTRIB_FORMAT_FLOAT_32_32,
                GX2_SEL_MASK(GX2_SQ_SEL_X, GX2_SQ_SEL_Y, GX2_SQ_SEL_0, GX2_SQ_SEL_1),
                GX2_ENDIAN_SWAP_8_IN_32,
            },
            {
                "aColour", 0, VTX_OFFSET_COLOR,
                GX2_ATTRIB_FORMAT_UNORM_8_8_8_8,
                GX2_SEL_MASK(GX2_SQ_SEL_Y, GX2_SQ_SEL_Z, GX2_SQ_SEL_W, GX2_SQ_SEL_X),
                GX2_ENDIAN_SWAP_NONE,
            },
            {
                // HL2U: tangent S and the binormal sign, the 4D user data
                // studiorender writes for a bumped material
                // (VERTEX_USERDATA_SIZE( 4 )). Floats, so the swap applies.
                "aTangent", 0, VTX_OFFSET_USER_DATA,
                GX2_ATTRIB_FORMAT_FLOAT_32_32_32_32,
                GX2_SEL_MASK(GX2_SQ_SEL_X, GX2_SQ_SEL_Y, GX2_SQ_SEL_Z, GX2_SQ_SEL_W),
                GX2_ENDIAN_SWAP_8_IN_32,
            },
        };

        const ProgramAttrib_t kAttribsPosNrmUvColBoneTan[] =
        {
            {
                "aPosition", 0, VTX_OFFSET_POSITION,
                GX2_ATTRIB_FORMAT_FLOAT_32_32_32,
                GX2_SEL_MASK(GX2_SQ_SEL_X, GX2_SQ_SEL_Y, GX2_SQ_SEL_Z, GX2_SQ_SEL_1),
                GX2_ENDIAN_SWAP_8_IN_32,
            },
            {
                "aNormal", 0, VTX_OFFSET_NORMAL,
                GX2_ATTRIB_FORMAT_FLOAT_32_32_32,
                GX2_SEL_MASK(GX2_SQ_SEL_X, GX2_SQ_SEL_Y, GX2_SQ_SEL_Z, GX2_SQ_SEL_0),
                GX2_ENDIAN_SWAP_8_IN_32,
            },
            {
                "aTexCoord", 0, VTX_OFFSET_TEXCOORD,
                GX2_ATTRIB_FORMAT_FLOAT_32_32,
                GX2_SEL_MASK(GX2_SQ_SEL_X, GX2_SQ_SEL_Y, GX2_SQ_SEL_0, GX2_SQ_SEL_1),
                GX2_ENDIAN_SWAP_8_IN_32,
            },
            {
                "aColour", 0, VTX_OFFSET_COLOR,
                GX2_ATTRIB_FORMAT_UNORM_8_8_8_8,
                GX2_SEL_MASK(GX2_SQ_SEL_Y, GX2_SQ_SEL_Z, GX2_SQ_SEL_W, GX2_SQ_SEL_X),
                GX2_ENDIAN_SWAP_NONE,
            },
            {
                // Bytes, so no endian swap and a straight component order.
                "aBoneIndex", 0, VTX_OFFSET_BONE_INDEX,
                GX2_ATTRIB_FORMAT_UNORM_8_8_8_8,
                GX2_SEL_MASK(GX2_SQ_SEL_X, GX2_SQ_SEL_Y, GX2_SQ_SEL_Z, GX2_SQ_SEL_W),
                GX2_ENDIAN_SWAP_NONE,
            },
            {
                // HL2U: tangent S and the binormal sign, the 4D user data
                // studiorender writes for a bumped material
                // (VERTEX_USERDATA_SIZE( 4 )). Floats, so the swap applies.
                "aTangent", 0, VTX_OFFSET_USER_DATA,
                GX2_ATTRIB_FORMAT_FLOAT_32_32_32_32,
                GX2_SEL_MASK(GX2_SQ_SEL_X, GX2_SQ_SEL_Y, GX2_SQ_SEL_Z, GX2_SQ_SEL_W),
                GX2_ENDIAN_SWAP_8_IN_32,
            },
        };

        const ProgramAttrib_t kAttribsPosNrmUvColBoneWeightTan[] =
        {
            {
                "aPosition", 0, VTX_OFFSET_POSITION,
                GX2_ATTRIB_FORMAT_FLOAT_32_32_32,
                GX2_SEL_MASK(GX2_SQ_SEL_X, GX2_SQ_SEL_Y, GX2_SQ_SEL_Z, GX2_SQ_SEL_1),
                GX2_ENDIAN_SWAP_8_IN_32,
            },
            {
                "aNormal", 0, VTX_OFFSET_NORMAL,
                GX2_ATTRIB_FORMAT_FLOAT_32_32_32,
                GX2_SEL_MASK(GX2_SQ_SEL_X, GX2_SQ_SEL_Y, GX2_SQ_SEL_Z, GX2_SQ_SEL_0),
                GX2_ENDIAN_SWAP_8_IN_32,
            },
            {
                "aTexCoord", 0, VTX_OFFSET_TEXCOORD,
                GX2_ATTRIB_FORMAT_FLOAT_32_32,
                GX2_SEL_MASK(GX2_SQ_SEL_X, GX2_SQ_SEL_Y, GX2_SQ_SEL_0, GX2_SQ_SEL_1),
                GX2_ENDIAN_SWAP_8_IN_32,
            },
            {
                "aColour", 0, VTX_OFFSET_COLOR,
                GX2_ATTRIB_FORMAT_UNORM_8_8_8_8,
                GX2_SEL_MASK(GX2_SQ_SEL_Y, GX2_SQ_SEL_Z, GX2_SQ_SEL_W, GX2_SQ_SEL_X),
                GX2_ENDIAN_SWAP_NONE,
            },
            {
                // Bytes, so no endian swap and a straight component order.
                "aBoneIndex", 0, VTX_OFFSET_BONE_INDEX,
                GX2_ATTRIB_FORMAT_UNORM_8_8_8_8,
                GX2_SEL_MASK(GX2_SQ_SEL_X, GX2_SQ_SEL_Y, GX2_SQ_SEL_Z, GX2_SQ_SEL_W),
                GX2_ENDIAN_SWAP_NONE,
            },
            {
                // Floats, so the swap applies. The unused components read 0
                // and 1 rather than whatever the vertex happens to hold.
                "aBoneWeight", 0, VTX_OFFSET_BONE_WEIGHT,
                GX2_ATTRIB_FORMAT_FLOAT_32_32,
                GX2_SEL_MASK(GX2_SQ_SEL_X, GX2_SQ_SEL_Y, GX2_SQ_SEL_0, GX2_SQ_SEL_1),
                GX2_ENDIAN_SWAP_8_IN_32,
            },
            {
                // HL2U: tangent S and the binormal sign, the 4D user data
                // studiorender writes for a bumped material
                // (VERTEX_USERDATA_SIZE( 4 )). Floats, so the swap applies.
                "aTangent", 0, VTX_OFFSET_USER_DATA,
                GX2_ATTRIB_FORMAT_FLOAT_32_32_32_32,
                GX2_SEL_MASK(GX2_SQ_SEL_X, GX2_SQ_SEL_Y, GX2_SQ_SEL_Z, GX2_SQ_SEL_W),
                GX2_ENDIAN_SWAP_8_IN_32,
            },
        };

        // HL2U: cheap Water (watercheap.vsh): position, normal, the normal
        // map's texcoord and the brush tangents S and T, which the engine
        // writes for a material with MATERIAL_VAR2_NEEDS_TANGENT_SPACES
        // (matsys_interface.cpp). Floats, so the swap applies; w reads 0 so
        // the vertex half can dot them against the model rows as vectors.
        const ProgramAttrib_t kAttribsPosNrmUvTanST[] =
        {
            {
                "aPosition", 0, VTX_OFFSET_POSITION,
                GX2_ATTRIB_FORMAT_FLOAT_32_32_32,
                GX2_SEL_MASK(GX2_SQ_SEL_X, GX2_SQ_SEL_Y, GX2_SQ_SEL_Z, GX2_SQ_SEL_1),
                GX2_ENDIAN_SWAP_8_IN_32,
            },
            {
                "aNormal", 0, VTX_OFFSET_NORMAL,
                GX2_ATTRIB_FORMAT_FLOAT_32_32_32,
                GX2_SEL_MASK(GX2_SQ_SEL_X, GX2_SQ_SEL_Y, GX2_SQ_SEL_Z, GX2_SQ_SEL_0),
                GX2_ENDIAN_SWAP_8_IN_32,
            },
            {
                "aTexCoord", 0, VTX_OFFSET_TEXCOORD,
                GX2_ATTRIB_FORMAT_FLOAT_32_32,
                GX2_SEL_MASK(GX2_SQ_SEL_X, GX2_SQ_SEL_Y, GX2_SQ_SEL_0, GX2_SQ_SEL_1),
                GX2_ENDIAN_SWAP_8_IN_32,
            },
            {
                "aTangentS", 0, VTX_OFFSET_TANGENT_S,
                GX2_ATTRIB_FORMAT_FLOAT_32_32_32,
                GX2_SEL_MASK(GX2_SQ_SEL_X, GX2_SQ_SEL_Y, GX2_SQ_SEL_Z, GX2_SQ_SEL_0),
                GX2_ENDIAN_SWAP_8_IN_32,
            },
            {
                "aTangentT", 0, VTX_OFFSET_TANGENT_T,
                GX2_ATTRIB_FORMAT_FLOAT_32_32_32,
                GX2_SEL_MASK(GX2_SQ_SEL_X, GX2_SQ_SEL_Y, GX2_SQ_SEL_Z, GX2_SQ_SEL_0),
                GX2_ENDIAN_SWAP_8_IN_32,
            },
        };

        // EyeGlint: clip-space position and three texture coordinate sets,
        // the last a float3 (the glint colour). Slot 2 is 12 bytes wide, which
        // is why the superset vertex pads its texcoord block (gx2_mesh.h).
        const ProgramAttrib_t kAttribsEyeGlint[] =
        {
            {
                "aPosition", 0, VTX_OFFSET_POSITION,
                GX2_ATTRIB_FORMAT_FLOAT_32_32_32,
                GX2_SEL_MASK(GX2_SQ_SEL_X, GX2_SQ_SEL_Y, GX2_SQ_SEL_Z, GX2_SQ_SEL_1),
                GX2_ENDIAN_SWAP_8_IN_32,
            },
            {
                "aTexCoord0", 0, VTX_OFFSET_TEXCOORD,
                GX2_ATTRIB_FORMAT_FLOAT_32_32,
                GX2_SEL_MASK(GX2_SQ_SEL_X, GX2_SQ_SEL_Y, GX2_SQ_SEL_0, GX2_SQ_SEL_1),
                GX2_ENDIAN_SWAP_8_IN_32,
            },
            {
                "aTexCoord1", 0, VTX_OFFSET_TEXCOORD1,
                GX2_ATTRIB_FORMAT_FLOAT_32_32,
                GX2_SEL_MASK(GX2_SQ_SEL_X, GX2_SQ_SEL_Y, GX2_SQ_SEL_0, GX2_SQ_SEL_1),
                GX2_ENDIAN_SWAP_8_IN_32,
            },
            {
                "aTexCoord2", 0, VTX_OFFSET_TEXCOORD2,
                GX2_ATTRIB_FORMAT_FLOAT_32_32_32,
                GX2_SEL_MASK(GX2_SQ_SEL_X, GX2_SQ_SEL_Y, GX2_SQ_SEL_Z, GX2_SQ_SEL_1),
                GX2_ENDIAN_SWAP_8_IN_32,
            },
        };

        // SpriteCard's particle vertex: position, colour, and texcoord slots
        // 0..3 (plus 4 for $addbasetexture2). Slot 3 is the corner id, two
        // floats; the rest are four. The slots overlay other fields of the
        // superset vertex (gx2_mesh.h).
        const ProgramAttrib_t kAttribsSpriteCard[] =
        {
            {
                "aPosition", 0, VTX_OFFSET_POSITION,
                GX2_ATTRIB_FORMAT_FLOAT_32_32_32,
                GX2_SEL_MASK(GX2_SQ_SEL_X, GX2_SQ_SEL_Y, GX2_SQ_SEL_Z, GX2_SQ_SEL_1),
                GX2_ENDIAN_SWAP_8_IN_32,
            },
            {
                "aColour", 0, VTX_OFFSET_COLOR,
                GX2_ATTRIB_FORMAT_UNORM_8_8_8_8,
                GX2_SEL_MASK(GX2_SQ_SEL_Y, GX2_SQ_SEL_Z, GX2_SQ_SEL_W, GX2_SQ_SEL_X),
                GX2_ENDIAN_SWAP_NONE,
            },
            {
                "aTC0", 0, VTX_OFFSET_TEXCOORD0,
                GX2_ATTRIB_FORMAT_FLOAT_32_32_32_32,
                GX2_SEL_MASK(GX2_SQ_SEL_X, GX2_SQ_SEL_Y, GX2_SQ_SEL_Z, GX2_SQ_SEL_W),
                GX2_ENDIAN_SWAP_8_IN_32,
            },
            {
                "aTC1", 0, VTX_OFFSET_TEXCOORD1,
                GX2_ATTRIB_FORMAT_FLOAT_32_32_32_32,
                GX2_SEL_MASK(GX2_SQ_SEL_X, GX2_SQ_SEL_Y, GX2_SQ_SEL_Z, GX2_SQ_SEL_W),
                GX2_ENDIAN_SWAP_8_IN_32,
            },
            {
                "aTC2", 0, VTX_OFFSET_TEXCOORD2,
                GX2_ATTRIB_FORMAT_FLOAT_32_32_32_32,
                GX2_SEL_MASK(GX2_SQ_SEL_X, GX2_SQ_SEL_Y, GX2_SQ_SEL_Z, GX2_SQ_SEL_W),
                GX2_ENDIAN_SWAP_8_IN_32,
            },
            {
                "aTC3", 0, VTX_OFFSET_TEXCOORD3,
                GX2_ATTRIB_FORMAT_FLOAT_32_32,
                GX2_SEL_MASK(GX2_SQ_SEL_X, GX2_SQ_SEL_Y, GX2_SQ_SEL_0, GX2_SQ_SEL_1),
                GX2_ENDIAN_SWAP_8_IN_32,
            },
            {
                "aTC4", 0, VTX_OFFSET_TEXCOORD4,
                GX2_ATTRIB_FORMAT_FLOAT_32_32_32_32,
                GX2_SEL_MASK(GX2_SQ_SEL_X, GX2_SQ_SEL_Y, GX2_SQ_SEL_Z, GX2_SQ_SEL_W),
                GX2_ENDIAN_SWAP_8_IN_32,
            },
        };

        // HL2U: $splinetype's vertex: position ( t, v, side ), colour and four
        // float4 control points. The fourth is slot 3 at float4 size, which
        // the mesh puts at slot 4's bytes (gx2_mesh.h).
        const ProgramAttrib_t kAttribsSplineCard[] =
        {
            {
                "aPosition", 0, VTX_OFFSET_POSITION,
                GX2_ATTRIB_FORMAT_FLOAT_32_32_32,
                GX2_SEL_MASK(GX2_SQ_SEL_X, GX2_SQ_SEL_Y, GX2_SQ_SEL_Z, GX2_SQ_SEL_1),
                GX2_ENDIAN_SWAP_8_IN_32,
            },
            {
                "aColour", 0, VTX_OFFSET_COLOR,
                GX2_ATTRIB_FORMAT_UNORM_8_8_8_8,
                GX2_SEL_MASK(GX2_SQ_SEL_Y, GX2_SQ_SEL_Z, GX2_SQ_SEL_W, GX2_SQ_SEL_X),
                GX2_ENDIAN_SWAP_NONE,
            },
            {
                "aTC0", 0, VTX_OFFSET_TEXCOORD0,
                GX2_ATTRIB_FORMAT_FLOAT_32_32_32_32,
                GX2_SEL_MASK(GX2_SQ_SEL_X, GX2_SQ_SEL_Y, GX2_SQ_SEL_Z, GX2_SQ_SEL_W),
                GX2_ENDIAN_SWAP_8_IN_32,
            },
            {
                "aTC1", 0, VTX_OFFSET_TEXCOORD1,
                GX2_ATTRIB_FORMAT_FLOAT_32_32_32_32,
                GX2_SEL_MASK(GX2_SQ_SEL_X, GX2_SQ_SEL_Y, GX2_SQ_SEL_Z, GX2_SQ_SEL_W),
                GX2_ENDIAN_SWAP_8_IN_32,
            },
            {
                "aTC2", 0, VTX_OFFSET_TEXCOORD2,
                GX2_ATTRIB_FORMAT_FLOAT_32_32_32_32,
                GX2_SEL_MASK(GX2_SQ_SEL_X, GX2_SQ_SEL_Y, GX2_SQ_SEL_Z, GX2_SQ_SEL_W),
                GX2_ENDIAN_SWAP_8_IN_32,
            },
            {
                "aTC3", 0, VTX_OFFSET_TEXCOORD3_FLOAT4,
                GX2_ATTRIB_FORMAT_FLOAT_32_32_32_32,
                GX2_SEL_MASK(GX2_SQ_SEL_X, GX2_SQ_SEL_Y, GX2_SQ_SEL_Z, GX2_SQ_SEL_W),
                GX2_ENDIAN_SWAP_8_IN_32,
            },
        };

        // The dual-sequence card: slots 5, 6 and 7 instead of 4.
        const ProgramAttrib_t kAttribsSpriteCardDual[] =
        {
            {
                "aPosition", 0, VTX_OFFSET_POSITION,
                GX2_ATTRIB_FORMAT_FLOAT_32_32_32,
                GX2_SEL_MASK(GX2_SQ_SEL_X, GX2_SQ_SEL_Y, GX2_SQ_SEL_Z, GX2_SQ_SEL_1),
                GX2_ENDIAN_SWAP_8_IN_32,
            },
            {
                "aColour", 0, VTX_OFFSET_COLOR,
                GX2_ATTRIB_FORMAT_UNORM_8_8_8_8,
                GX2_SEL_MASK(GX2_SQ_SEL_Y, GX2_SQ_SEL_Z, GX2_SQ_SEL_W, GX2_SQ_SEL_X),
                GX2_ENDIAN_SWAP_NONE,
            },
            {
                "aTC0", 0, VTX_OFFSET_TEXCOORD0,
                GX2_ATTRIB_FORMAT_FLOAT_32_32_32_32,
                GX2_SEL_MASK(GX2_SQ_SEL_X, GX2_SQ_SEL_Y, GX2_SQ_SEL_Z, GX2_SQ_SEL_W),
                GX2_ENDIAN_SWAP_8_IN_32,
            },
            {
                "aTC1", 0, VTX_OFFSET_TEXCOORD1,
                GX2_ATTRIB_FORMAT_FLOAT_32_32_32_32,
                GX2_SEL_MASK(GX2_SQ_SEL_X, GX2_SQ_SEL_Y, GX2_SQ_SEL_Z, GX2_SQ_SEL_W),
                GX2_ENDIAN_SWAP_8_IN_32,
            },
            {
                "aTC2", 0, VTX_OFFSET_TEXCOORD2,
                GX2_ATTRIB_FORMAT_FLOAT_32_32_32_32,
                GX2_SEL_MASK(GX2_SQ_SEL_X, GX2_SQ_SEL_Y, GX2_SQ_SEL_Z, GX2_SQ_SEL_W),
                GX2_ENDIAN_SWAP_8_IN_32,
            },
            {
                "aTC3", 0, VTX_OFFSET_TEXCOORD3,
                GX2_ATTRIB_FORMAT_FLOAT_32_32,
                GX2_SEL_MASK(GX2_SQ_SEL_X, GX2_SQ_SEL_Y, GX2_SQ_SEL_0, GX2_SQ_SEL_1),
                GX2_ENDIAN_SWAP_8_IN_32,
            },
            {
                "aTC5", 0, VTX_OFFSET_TEXCOORD5,
                GX2_ATTRIB_FORMAT_FLOAT_32_32_32_32,
                GX2_SEL_MASK(GX2_SQ_SEL_X, GX2_SQ_SEL_Y, GX2_SQ_SEL_Z, GX2_SQ_SEL_W),
                GX2_ENDIAN_SWAP_8_IN_32,
            },
            {
                "aTC6", 0, VTX_OFFSET_TEXCOORD6,
                GX2_ATTRIB_FORMAT_FLOAT_32_32_32_32,
                GX2_SEL_MASK(GX2_SQ_SEL_X, GX2_SQ_SEL_Y, GX2_SQ_SEL_Z, GX2_SQ_SEL_W),
                GX2_ENDIAN_SWAP_8_IN_32,
            },
            {
                "aTC7", 0, VTX_OFFSET_TEXCOORD7,
                GX2_ATTRIB_FORMAT_FLOAT_32_32_32_32,
                GX2_SEL_MASK(GX2_SQ_SEL_X, GX2_SQ_SEL_Y, GX2_SQ_SEL_Z, GX2_SQ_SEL_W),
                GX2_ENDIAN_SWAP_8_IN_32,
            },
        };

        //--------------------------------------------------------------------
        // The registry.
        //
        // One row per (shader name, static index) the port can satisfy. A row
        // with m_nStaticIndex == kAnyStaticIndex answers for every index of
        // that name, which is how a shader whose combo bits do not change the
        // microcode is expressed - and during bring-up that is most of them.
        // Splitting a name into real per-combo rows later is additive.
        //--------------------------------------------------------------------
        const int kAnyStaticIndex = -1;
        const int kAnyDynamicIndex = -1;

        struct Registration_t
        {
            const char*            m_pszName;
            int                    m_nStaticIndex;
            int                    m_nDynamicIndex;
            BuiltinShader_t        m_Builtin;
            const ProgramAttrib_t* m_pAttribs;
            int                    m_nAttribs;
        };

        const Registration_t kRegistry[] =
        {
            { "wiiu_vertexcolor_vs", kAnyStaticIndex, kAnyDynamicIndex, BUILTIN_SHADER_TRANSFORM,
              kAttribsPosCol, 2 },
            // Static 0 reads the vertex colour, static 1 substitutes white.
            // TexturedWiiU picks between them on $vertexcolor, the same
            // condition Valve's unlitgeneric_dx6.cpp uses to decide whether
            // SHADER_DRAW_COLOR is part of the format at all.
            { "wiiu_textured_vs", 0, kAnyDynamicIndex, BUILTIN_SHADER_TEX_VERTEXCOLOR,
              kAttribsPosUvCol, 3 },
            { "wiiu_textured_vs", 1, kAnyDynamicIndex, BUILTIN_SHADER_TEX_VERTEXCOLOR,
              kAttribsPosUvWhite, 3 },
            { "wiiu_world3d_vs", kAnyStaticIndex, kAnyDynamicIndex, BUILTIN_SHADER_TEX_VERTEXCOLOR,
              kAttribsPosUvCol, 3 },
            // Static index 0 is the plain surface, 1 adds a detail texture.
            // The static index is the right axis for this: whether a material
            // has a $detail is fixed when it is compiled, not per draw.
            { "wiiu_lightmapped_vs", 0, kAnyDynamicIndex, BUILTIN_SHADER_LIGHTMAPPED,
              kAttribsPosUv2Col, 4 },
            { "wiiu_lightmapped_vs", 1, kAnyDynamicIndex,
              BUILTIN_SHADER_LIGHTMAPPED_DETAIL, kAttribsPosUv2Col, 4 },
            // HL2U: static + 2 is $selfillum.
            { "wiiu_lightmapped_vs", 2, kAnyDynamicIndex, BUILTIN_SHADER_LIGHTMAPPED_SI,
              kAttribsPosUv2Col, 4 },
            { "wiiu_lightmapped_vs", 3, kAnyDynamicIndex, BUILTIN_SHADER_LIGHTMAPPED_DETAIL_SI,
              kAttribsPosUv2Col, 4 },
            { "wiiu_worldvertextransition_vs", kAnyStaticIndex, kAnyDynamicIndex,
              BUILTIN_SHADER_WORLDVERTEXTRANSITION, kAttribsPosUv2Col, 4 },
            // Two combos of one shader, selected per draw. Dynamic index 1
            // is what VertexLitGenericWiiU asks for when the draw has bones.
            { "wiiu_vertexlit_vs", 0, 0, BUILTIN_SHADER_VERTEXLIT,
              kAttribsPosNrmUvCol, 4 },
            // Static 1 adds a cubemap reflection. Same attributes as the plain
            // model shader - the reflection is computed from the normal and
            // the eye, both of which it already had.
            { "wiiu_vertexlit_vs", 1, 0, BUILTIN_SHADER_VERTEXLIT_ENVMAP,
              kAttribsPosNrmUvCol, 4 },
            // HL2U: static 2 is $bumpmap, static 3 $bumpmap with $envmap
            // (Valve's bump path, CUBEMAP 0 / 1), in each skinning combo.
            // Above the kAnyStaticIndex rows, which would otherwise answer.
            { "wiiu_vertexlit_vs", 2, 0, BUILTIN_SHADER_VERTEXLIT_BUMP,
              kAttribsPosNrmUvColTan, 5 },
            { "wiiu_vertexlit_vs", 2, 1, BUILTIN_SHADER_VERTEXLIT_BUMP_SKINNED,
              kAttribsPosNrmUvColBoneTan, 6 },
            { "wiiu_vertexlit_vs", 2, 2, BUILTIN_SHADER_VERTEXLIT_BUMP_WEIGHTED,
              kAttribsPosNrmUvColBoneWeightTan, 7 },
            { "wiiu_vertexlit_vs", 2, 3, BUILTIN_SHADER_VERTEXLIT_BUMP_WEIGHTED,
              kAttribsPosNrmUvColBoneWeightTan, 7 },
            { "wiiu_vertexlit_vs", 3, 0, BUILTIN_SHADER_VERTEXLIT_BUMP_ENVMAP,
              kAttribsPosNrmUvColTan, 5 },
            { "wiiu_vertexlit_vs", 3, 1, BUILTIN_SHADER_VERTEXLIT_BUMP_ENVMAP_SKINNED,
              kAttribsPosNrmUvColBoneTan, 6 },
            { "wiiu_vertexlit_vs", 3, 2, BUILTIN_SHADER_VERTEXLIT_BUMP_ENVMAP_WEIGHTED,
              kAttribsPosNrmUvColBoneWeightTan, 7 },
            { "wiiu_vertexlit_vs", 3, 3, BUILTIN_SHADER_VERTEXLIT_BUMP_ENVMAP_WEIGHTED,
              kAttribsPosNrmUvColBoneWeightTan, 7 },
            // HL2U: static + 8 is $selfillum on 0 .. 3 (as without it, a skinned
            // unbumped model draws no envmap).
            { "wiiu_vertexlit_vs", 8, 0, BUILTIN_SHADER_VERTEXLIT_SI,
              kAttribsPosNrmUvCol, 4 },
            { "wiiu_vertexlit_vs", 8, 1, BUILTIN_SHADER_VERTEXLIT_SI_SKINNED,
              kAttribsPosNrmUvColBone, 5 },
            { "wiiu_vertexlit_vs", 8, 2, BUILTIN_SHADER_VERTEXLIT_SI_WEIGHTED,
              kAttribsPosNrmUvColBoneWeight, 6 },
            { "wiiu_vertexlit_vs", 8, 3, BUILTIN_SHADER_VERTEXLIT_SI_WEIGHTED,
              kAttribsPosNrmUvColBoneWeight, 6 },
            { "wiiu_vertexlit_vs", 9, 0, BUILTIN_SHADER_VERTEXLIT_ENVMAP_SI,
              kAttribsPosNrmUvCol, 4 },
            { "wiiu_vertexlit_vs", 9, 1, BUILTIN_SHADER_VERTEXLIT_SI_SKINNED,
              kAttribsPosNrmUvColBone, 5 },
            { "wiiu_vertexlit_vs", 9, 2, BUILTIN_SHADER_VERTEXLIT_SI_WEIGHTED,
              kAttribsPosNrmUvColBoneWeight, 6 },
            { "wiiu_vertexlit_vs", 9, 3, BUILTIN_SHADER_VERTEXLIT_SI_WEIGHTED,
              kAttribsPosNrmUvColBoneWeight, 6 },
            { "wiiu_vertexlit_vs", 10, 0, BUILTIN_SHADER_VERTEXLIT_BUMP_SI,
              kAttribsPosNrmUvColTan, 5 },
            { "wiiu_vertexlit_vs", 10, 1, BUILTIN_SHADER_VERTEXLIT_BUMP_SI_SKINNED,
              kAttribsPosNrmUvColBoneTan, 6 },
            { "wiiu_vertexlit_vs", 10, 2, BUILTIN_SHADER_VERTEXLIT_BUMP_SI_WEIGHTED,
              kAttribsPosNrmUvColBoneWeightTan, 7 },
            { "wiiu_vertexlit_vs", 10, 3, BUILTIN_SHADER_VERTEXLIT_BUMP_SI_WEIGHTED,
              kAttribsPosNrmUvColBoneWeightTan, 7 },
            { "wiiu_vertexlit_vs", 11, 0, BUILTIN_SHADER_VERTEXLIT_BUMP_ENVMAP_SI,
              kAttribsPosNrmUvColTan, 5 },
            { "wiiu_vertexlit_vs", 11, 1, BUILTIN_SHADER_VERTEXLIT_BUMP_ENVMAP_SI_SKINNED,
              kAttribsPosNrmUvColBoneTan, 6 },
            { "wiiu_vertexlit_vs", 11, 2, BUILTIN_SHADER_VERTEXLIT_BUMP_ENVMAP_SI_WEIGHTED,
              kAttribsPosNrmUvColBoneWeightTan, 7 },
            { "wiiu_vertexlit_vs", 11, 3, BUILTIN_SHADER_VERTEXLIT_BUMP_ENVMAP_SI_WEIGHTED,
              kAttribsPosNrmUvColBoneWeightTan, 7 },
            // HL2U: static 4 is the flashlight pass (Valve's FLASHLIGHT combo),
            // in each skinning combo.
            { "wiiu_vertexlit_vs", 4, 0, BUILTIN_SHADER_VL_FLASHLIGHT,
              kAttribsPosNrmUvCol, 4 },
            { "wiiu_vertexlit_vs", 4, 1, BUILTIN_SHADER_VL_FLASHLIGHT_SKINNED,
              kAttribsPosNrmUvColBone, 5 },
            { "wiiu_vertexlit_vs", 4, 2, BUILTIN_SHADER_VL_FLASHLIGHT_WEIGHTED,
              kAttribsPosNrmUvColBoneWeight, 6 },
            { "wiiu_vertexlit_vs", 4, 3, BUILTIN_SHADER_VL_FLASHLIGHT_WEIGHTED,
              kAttribsPosNrmUvColBoneWeight, 6 },
            // HL2U: the world flashlight pass (lightmappedgeneric_flashlight_vs20);
            // static 1 is WORLDVERTEXTRANSITION. Position, normal, base UV
            // and the colour (whose alpha is the WVT blend).
            { "wiiu_lmflashlight_vs", 0, kAnyDynamicIndex, BUILTIN_SHADER_LM_FLASHLIGHT,
              kAttribsPosNrmUvCol, 4 },
            { "wiiu_lmflashlight_vs", 1, kAnyDynamicIndex, BUILTIN_SHADER_LM_FLASHLIGHT_WVT,
              kAttribsPosNrmUvCol, 4 },
            // HL2U: cheap Water; static index FRESNEL + 2 * MULTITEXTURE.
            { "wiiu_watercheap_vs", 0, kAnyDynamicIndex, BUILTIN_SHADER_WATERCHEAP,
              kAttribsPosNrmUvTanST, 5 },
            { "wiiu_watercheap_vs", 1, kAnyDynamicIndex, BUILTIN_SHADER_WATERCHEAP_FRESNEL,
              kAttribsPosNrmUvTanST, 5 },
            { "wiiu_watercheap_vs", 2, kAnyDynamicIndex, BUILTIN_SHADER_WATERCHEAP_MULTITEXTURE,
              kAttribsPosNrmUvTanST, 5 },
            { "wiiu_watercheap_vs", 3, kAnyDynamicIndex,
              BUILTIN_SHADER_WATERCHEAP_FRESNEL_MULTITEXTURE, kAttribsPosNrmUvTanST, 5 },

            // HL2U: UnlitTwoTexture (wiiu_unlittwotexture_vs): static 0 with vertex colour, static 1 with white;
            // dynamic 0 unskinned, 1 rigid, 2 and 3 weighted.
            { "wiiu_unlittwotexture_vs", 0, 0,
              BUILTIN_SHADER_UNLITTWOTEXTURE, kAttribsPosUvCol, 3 },
            { "wiiu_unlittwotexture_vs", 0, 1,
              BUILTIN_SHADER_UNLITTWOTEXTURE_SKINNED, kAttribsPosUvColBone, 4 },
            { "wiiu_unlittwotexture_vs", 0, 2,
              BUILTIN_SHADER_UNLITTWOTEXTURE_WEIGHTED, kAttribsPosUvColBoneWeight, 5 },
            { "wiiu_unlittwotexture_vs", 0, 3,
              BUILTIN_SHADER_UNLITTWOTEXTURE_WEIGHTED, kAttribsPosUvColBoneWeight, 5 },
            { "wiiu_unlittwotexture_vs", 1, 0,
              BUILTIN_SHADER_UNLITTWOTEXTURE, kAttribsPosUvWhite, 3 },
            { "wiiu_unlittwotexture_vs", 1, 1,
              BUILTIN_SHADER_UNLITTWOTEXTURE_SKINNED, kAttribsPosUvWhiteBone, 4 },
            { "wiiu_unlittwotexture_vs", 1, 2,
              BUILTIN_SHADER_UNLITTWOTEXTURE_WEIGHTED, kAttribsPosUvWhiteBoneWeight, 5 },
            { "wiiu_unlittwotexture_vs", 1, 3,
              BUILTIN_SHADER_UNLITTWOTEXTURE_WEIGHTED, kAttribsPosUvWhiteBoneWeight, 5 },

            // HL2U: full Water (wiiu_water_vs): 16 static combos.
            { "wiiu_water_vs", 0, kAnyDynamicIndex, BUILTIN_SHADER_WATER_R0_M0_T0_A0, kAttribsPosNrmUvTanST, 5 },
            { "wiiu_water_vs", 1, kAnyDynamicIndex, BUILTIN_SHADER_WATER_R1_M0_T0_A0, kAttribsPosNrmUvTanST, 5 },
            { "wiiu_water_vs", 2, kAnyDynamicIndex, BUILTIN_SHADER_WATER_R0_M1_T0_A0, kAttribsPosNrmUvTanST, 5 },
            { "wiiu_water_vs", 3, kAnyDynamicIndex, BUILTIN_SHADER_WATER_R1_M1_T0_A0, kAttribsPosNrmUvTanST, 5 },
            { "wiiu_water_vs", 4, kAnyDynamicIndex, BUILTIN_SHADER_WATER_R0_M0_T1_A0, kAttribsPosNrmUvTanST, 5 },
            { "wiiu_water_vs", 5, kAnyDynamicIndex, BUILTIN_SHADER_WATER_R1_M0_T1_A0, kAttribsPosNrmUvTanST, 5 },
            { "wiiu_water_vs", 6, kAnyDynamicIndex, BUILTIN_SHADER_WATER_R0_M1_T1_A0, kAttribsPosNrmUvTanST, 5 },
            { "wiiu_water_vs", 7, kAnyDynamicIndex, BUILTIN_SHADER_WATER_R1_M1_T1_A0, kAttribsPosNrmUvTanST, 5 },
            { "wiiu_water_vs", 8, kAnyDynamicIndex, BUILTIN_SHADER_WATER_R0_M0_T0_A1, kAttribsPosNrmUvTanST, 5 },
            { "wiiu_water_vs", 9, kAnyDynamicIndex, BUILTIN_SHADER_WATER_R1_M0_T0_A1, kAttribsPosNrmUvTanST, 5 },
            { "wiiu_water_vs", 10, kAnyDynamicIndex, BUILTIN_SHADER_WATER_R0_M1_T0_A1, kAttribsPosNrmUvTanST, 5 },
            { "wiiu_water_vs", 11, kAnyDynamicIndex, BUILTIN_SHADER_WATER_R1_M1_T0_A1, kAttribsPosNrmUvTanST, 5 },
            { "wiiu_water_vs", 12, kAnyDynamicIndex, BUILTIN_SHADER_WATER_R0_M0_T1_A1, kAttribsPosNrmUvTanST, 5 },
            { "wiiu_water_vs", 13, kAnyDynamicIndex, BUILTIN_SHADER_WATER_R1_M0_T1_A1, kAttribsPosNrmUvTanST, 5 },
            { "wiiu_water_vs", 14, kAnyDynamicIndex, BUILTIN_SHADER_WATER_R0_M1_T1_A1, kAttribsPosNrmUvTanST, 5 },
            { "wiiu_water_vs", 15, kAnyDynamicIndex, BUILTIN_SHADER_WATER_R1_M1_T1_A1, kAttribsPosNrmUvTanST, 5 },
            { "wiiu_vertexlit_vs", kAnyStaticIndex, 1,
              BUILTIN_SHADER_VERTEXLIT_SKINNED, kAttribsPosNrmUvColBone, 5 },
            // Two and three bones share one program: the weighted shader
            // derives w2 = 1 - w0 - w1, which is exactly zero in the two-bone
            // case, so the third bone contributes nothing on its own.
            { "wiiu_vertexlit_vs", kAnyStaticIndex, 2,
              BUILTIN_SHADER_VERTEXLIT_WEIGHTED, kAttribsPosNrmUvColBoneWeight, 6 },
            { "wiiu_vertexlit_vs", kAnyStaticIndex, 3,
              BUILTIN_SHADER_VERTEXLIT_WEIGHTED, kAttribsPosNrmUvColBoneWeight, 6 },

            // ---- HL2U: Eyes and Teeth, by skinning combo (dynamic
            // 0 unskinned, 1 rigid, 2 and 3 weighted), as the model shader.
            // Static 1 is $intro (Valve's INTRO combo); above the
            // kAnyStaticIndex rows, which would otherwise answer.
            { "wiiu_eyes_vs", 1, 0, BUILTIN_SHADER_EYES_WARP, kAttribsPosNrmUvCol, 4 },
            { "wiiu_eyes_vs", 1, 1, BUILTIN_SHADER_EYES_WARP_SKINNED, kAttribsPosNrmUvColBone, 5 },
            { "wiiu_eyes_vs", 1, 2, BUILTIN_SHADER_EYES_WARP_WEIGHTED, kAttribsPosNrmUvColBoneWeight, 6 },
            { "wiiu_eyes_vs", 1, 3, BUILTIN_SHADER_EYES_WARP_WEIGHTED, kAttribsPosNrmUvColBoneWeight, 6 },
            { "wiiu_teeth_vs", 1, 0, BUILTIN_SHADER_TEETH_WARP, kAttribsPosNrmUvCol, 4 },
            { "wiiu_teeth_vs", 1, 1, BUILTIN_SHADER_TEETH_WARP_SKINNED, kAttribsPosNrmUvColBone, 5 },
            { "wiiu_teeth_vs", 1, 2, BUILTIN_SHADER_TEETH_WARP_WEIGHTED, kAttribsPosNrmUvColBoneWeight, 6 },
            { "wiiu_teeth_vs", 1, 3, BUILTIN_SHADER_TEETH_WARP_WEIGHTED, kAttribsPosNrmUvColBoneWeight, 6 },
            { "wiiu_eyes_vs", kAnyStaticIndex, 0,
              BUILTIN_SHADER_EYES, kAttribsPosNrmUvCol, 4 },
            { "wiiu_eyes_vs", kAnyStaticIndex, 1,
              BUILTIN_SHADER_EYES_SKINNED, kAttribsPosNrmUvColBone, 5 },
            { "wiiu_eyes_vs", kAnyStaticIndex, 2,
              BUILTIN_SHADER_EYES_WEIGHTED, kAttribsPosNrmUvColBoneWeight, 6 },
            { "wiiu_eyes_vs", kAnyStaticIndex, 3,
              BUILTIN_SHADER_EYES_WEIGHTED, kAttribsPosNrmUvColBoneWeight, 6 },
            { "wiiu_teeth_vs", kAnyStaticIndex, 0,
              BUILTIN_SHADER_TEETH, kAttribsPosNrmUvCol, 4 },
            { "wiiu_teeth_vs", kAnyStaticIndex, 1,
              BUILTIN_SHADER_TEETH_SKINNED, kAttribsPosNrmUvColBone, 5 },
            { "wiiu_teeth_vs", kAnyStaticIndex, 2,
              BUILTIN_SHADER_TEETH_WEIGHTED, kAttribsPosNrmUvColBoneWeight, 6 },
            { "wiiu_teeth_vs", kAnyStaticIndex, 3,
              BUILTIN_SHADER_TEETH_WEIGHTED, kAttribsPosNrmUvColBoneWeight, 6 },
            { "wiiu_eyerefract_vs", kAnyStaticIndex, 0,
              BUILTIN_SHADER_EYEREFRACT, kAttribsPosNrmUvCol, 4 },
            { "wiiu_eyerefract_vs", kAnyStaticIndex, 1,
              BUILTIN_SHADER_EYEREFRACT_SKINNED, kAttribsPosNrmUvColBone, 5 },
            { "wiiu_eyerefract_vs", kAnyStaticIndex, 2,
              BUILTIN_SHADER_EYEREFRACT_WEIGHTED, kAttribsPosNrmUvColBoneWeight, 6 },
            { "wiiu_eyerefract_vs", kAnyStaticIndex, 3,
              BUILTIN_SHADER_EYEREFRACT_WEIGHTED, kAttribsPosNrmUvColBoneWeight, 6 },

            // ---- HL2U: the engine's own materials' shaders ----------

            // Clip-space position + colour, no transform: what
            // BufferClearObeyStencil's full-screen quad is drawn with.
            { "wiiu_clipspace_vs", kAnyStaticIndex, kAnyDynamicIndex,
              BUILTIN_SHADER_POS_COL, kAttribsPosCol, 2 },

            // The blob shadow, and the procedural eye glint.
            { "wiiu_shadow_vs", kAnyStaticIndex, kAnyDynamicIndex,
              BUILTIN_SHADER_SHADOW, kAttribsPosUvCol, 3 },
            { "wiiu_eyeglint_vs", kAnyStaticIndex, kAnyDynamicIndex,
              BUILTIN_SHADER_EYEGLINT, kAttribsEyeGlint, 4 },

            // ShadowBuild, by skinning combo like the model shader: dynamic 0
            // unskinned, 1 rigid, 2 and 3 weighted (three bones is the
            // two-bone case with a derived third weight of zero).
            { "wiiu_shadowbuild_vs", kAnyStaticIndex, 0,
              BUILTIN_SHADER_SHADOWBUILD, kAttribsPosNrmUvCol, 4 },
            { "wiiu_shadowbuild_vs", kAnyStaticIndex, 1,
              BUILTIN_SHADER_SHADOWBUILD_SKINNED, kAttribsPosNrmUvColBone, 5 },
            { "wiiu_shadowbuild_vs", kAnyStaticIndex, 2,
              BUILTIN_SHADER_SHADOWBUILD_WEIGHTED, kAttribsPosNrmUvColBoneWeight, 6 },
            { "wiiu_shadowbuild_vs", kAnyStaticIndex, 3,
              BUILTIN_SHADER_SHADOWBUILD_WEIGHTED, kAttribsPosNrmUvColBoneWeight, 6 },

            // HL2U: ShadowModel, the same skinning combos and attribute tables.
            { "wiiu_shadowmodel_vs", kAnyStaticIndex, 0,
              BUILTIN_SHADER_SHADOWMODEL, kAttribsPosNrmUvCol, 4 },
            { "wiiu_shadowmodel_vs", kAnyStaticIndex, 1,
              BUILTIN_SHADER_SHADOWMODEL_SKINNED, kAttribsPosNrmUvColBone, 5 },
            { "wiiu_shadowmodel_vs", kAnyStaticIndex, 2,
              BUILTIN_SHADER_SHADOWMODEL_WEIGHTED, kAttribsPosNrmUvColBoneWeight, 6 },
            { "wiiu_shadowmodel_vs", kAnyStaticIndex, 3,
              BUILTIN_SHADER_SHADOWMODEL_WEIGHTED, kAttribsPosNrmUvColBoneWeight, 6 },

            // DepthWrite. Static 0 is the plain depth pass, static 1 is
            // $color_depth (depth written as colour); each in the same four
            // skinning combos.
            { "wiiu_depthwrite_vs", 0, 0,
              BUILTIN_SHADER_DEPTHWRITE, kAttribsPosNrmUvCol, 4 },
            { "wiiu_depthwrite_vs", 0, 1,
              BUILTIN_SHADER_DEPTHWRITE_SKINNED, kAttribsPosNrmUvColBone, 5 },
            { "wiiu_depthwrite_vs", 0, 2,
              BUILTIN_SHADER_DEPTHWRITE_WEIGHTED, kAttribsPosNrmUvColBoneWeight, 6 },
            { "wiiu_depthwrite_vs", 0, 3,
              BUILTIN_SHADER_DEPTHWRITE_WEIGHTED, kAttribsPosNrmUvColBoneWeight, 6 },
            { "wiiu_depthwrite_vs", 1, 0,
              BUILTIN_SHADER_DEPTHWRITE_COLOR, kAttribsPosNrmUvCol, 4 },
            { "wiiu_depthwrite_vs", 1, 1,
              BUILTIN_SHADER_DEPTHWRITE_COLOR_SKINNED, kAttribsPosNrmUvColBone, 5 },
            { "wiiu_depthwrite_vs", 1, 2,
              BUILTIN_SHADER_DEPTHWRITE_COLOR_WEIGHTED, kAttribsPosNrmUvColBoneWeight, 6 },
            { "wiiu_depthwrite_vs", 1, 3,
              BUILTIN_SHADER_DEPTHWRITE_COLOR_WEIGHTED, kAttribsPosNrmUvColBoneWeight, 6 },

            // The diagnostic overlays (DebugLuxels, Fillrate, DebugDepth).
            { "wiiu_debugluxel_vs", kAnyStaticIndex, kAnyDynamicIndex,
              BUILTIN_SHADER_DEBUGLUXEL, kAttribsPosUv2Col, 4 },
            { "wiiu_fillrate_vs", kAnyStaticIndex, kAnyDynamicIndex,
              BUILTIN_SHADER_FILLRATE, kAttribsPosCol, 2 },
            { "wiiu_debugdepth_vs", kAnyStaticIndex, kAnyDynamicIndex,
              BUILTIN_SHADER_DEBUGDEPTH, kAttribsPosCol, 2 },

            // Sprite: static 0 reads the vertex colour, static 1 substitutes
            // white; dynamic 0 unskinned, 1 rigid, 2 and 3 weighted.
            { "wiiu_sprite_vs", 0, 0,
              BUILTIN_SHADER_SPRITE, kAttribsPosUvCol, 3 },
            { "wiiu_sprite_vs", 0, 1,
              BUILTIN_SHADER_SPRITE_SKINNED, kAttribsPosUvColBone, 4 },
            { "wiiu_sprite_vs", 0, 2,
              BUILTIN_SHADER_SPRITE_WEIGHTED, kAttribsPosUvColBoneWeight, 5 },
            { "wiiu_sprite_vs", 0, 3,
              BUILTIN_SHADER_SPRITE_WEIGHTED, kAttribsPosUvColBoneWeight, 5 },
            { "wiiu_sprite_vs", 1, 0,
              BUILTIN_SHADER_SPRITE, kAttribsPosUvWhite, 3 },
            { "wiiu_sprite_vs", 1, 1,
              BUILTIN_SHADER_SPRITE_SKINNED, kAttribsPosUvWhiteBone, 4 },
            { "wiiu_sprite_vs", 1, 2,
              BUILTIN_SHADER_SPRITE_WEIGHTED, kAttribsPosUvWhiteBoneWeight, 5 },
            { "wiiu_sprite_vs", 1, 3,
              BUILTIN_SHADER_SPRITE_WEIGHTED, kAttribsPosUvWhiteBoneWeight, 5 },

            // Cable: position, two texcoord sets, colour - the lightmapped
            // surface's table.
            { "wiiu_cable_vs", kAnyStaticIndex, kAnyDynamicIndex,
              BUILTIN_SHADER_CABLE, kAttribsPosUv2Col, 4 },

            // WindowImposter: position only.
            { "wiiu_windowimposter_vs", kAnyStaticIndex, kAnyDynamicIndex,
              BUILTIN_SHADER_WINDOWIMPOSTER, kAttribsPos, 1 },

            // ParticleSphere: position, bump texcoord, ambient colour.
            { "wiiu_particlesphere_vs", kAnyStaticIndex, kAnyDynamicIndex,
              BUILTIN_SHADER_PARTICLESPHERE, kAttribsPosUvCol, 3 },

            // The screen-space effects. The static index of wiiu_ssfx_vs picks
            // the pixel program (the order is SSFXProgram_t in
            // wiiu_screenspace.cpp); the intro effect's mode is the dynamic
            // index of its own name.
            { "wiiu_ssfx_vs", 0, kAnyDynamicIndex,
              BUILTIN_SHADER_SS_BLOOMADD, kAttribsPosUvCol, 3 },
            { "wiiu_ssfx_vs", 1, kAnyDynamicIndex,
              BUILTIN_SHADER_SS_COPY, kAttribsPosUvCol, 3 },
            { "wiiu_ssfx_vs", 2, kAnyDynamicIndex,
              BUILTIN_SHADER_SS_CONSTANT, kAttribsPosUvCol, 3 },
            { "wiiu_ssfx_vs", 3, kAnyDynamicIndex,
              BUILTIN_SHADER_SS_LUMCOMPARE, kAttribsPosUvCol, 3 },
            { "wiiu_ssfx_vs", 4, kAnyDynamicIndex,
              BUILTIN_SHADER_SS_DOWNSAMPLE_NOHDR, kAttribsPosUvCol, 3 },
            { "wiiu_ssfx_vs", 5, kAnyDynamicIndex,
              BUILTIN_SHADER_SS_DOWNSAMPLE_AVG, kAttribsPosUvCol, 3 },
            { "wiiu_ssfx_vs", 6, kAnyDynamicIndex,
              BUILTIN_SHADER_SS_BLUR, kAttribsPosUvCol, 3 },
            // HL2U: Engine_Post; dynamic index = colour-correction lookups.
            { "wiiu_ssfx_vs", 7, 0,
              BUILTIN_SHADER_SS_ENGINE_POST, kAttribsPosUvCol, 3 },
            { "wiiu_ssfx_vs", 7, 1,
              BUILTIN_SHADER_SS_ENGINE_POST_CC1, kAttribsPosUvCol, 3 },
            { "wiiu_ssfx_vs", 7, 2,
              BUILTIN_SHADER_SS_ENGINE_POST_CC2, kAttribsPosUvCol, 3 },
            { "wiiu_ssfx_vs", 7, 3,
              BUILTIN_SHADER_SS_ENGINE_POST_CC3, kAttribsPosUvCol, 3 },
            { "wiiu_ssfx_vs", 7, 4,
              BUILTIN_SHADER_SS_ENGINE_POST_CC4, kAttribsPosUvCol, 3 },
            { "wiiu_ssfx_vs", 8, kAnyDynamicIndex,
              BUILTIN_SHADER_SS_FLOATCOMBINE, kAttribsPosUvCol, 3 },
            { "wiiu_ssfx_vs", 9, kAnyDynamicIndex,
              BUILTIN_SHADER_SS_MOTION1, kAttribsPosUvCol, 3 },
            { "wiiu_ssfx_vs", 10, kAnyDynamicIndex,
              BUILTIN_SHADER_SS_MOTION2, kAttribsPosUvCol, 3 },
            { "wiiu_ssfx_vs", 11, kAnyDynamicIndex,
              BUILTIN_SHADER_SS_MOTION3, kAttribsPosUvCol, 3 },
            { "wiiu_ssfx_intro_vs", kAnyStaticIndex, 0,
              BUILTIN_SHADER_SS_INTRO0, kAttribsPosUvCol, 3 },
            { "wiiu_ssfx_intro_vs", kAnyStaticIndex, 1,
              BUILTIN_SHADER_SS_INTRO1, kAttribsPosUvCol, 3 },
            { "wiiu_ssfx_intro_vs", kAnyStaticIndex, 2,
              BUILTIN_SHADER_SS_INTRO2, kAttribsPosUvCol, 3 },
            { "wiiu_ssfx_intro_vs", kAnyStaticIndex, 3,
              BUILTIN_SHADER_SS_INTRO3, kAttribsPosUvCol, 3 },
            { "wiiu_ssfx_intro_vs", kAnyStaticIndex, 4,
              BUILTIN_SHADER_SS_INTRO4, kAttribsPosUvCol, 3 },
            { "wiiu_ssfx_intro_vs", kAnyStaticIndex, 5,
              BUILTIN_SHADER_SS_INTRO5, kAttribsPosUvCol, 3 },
            { "wiiu_ssfx_intro_vs", kAnyStaticIndex, 6,
              BUILTIN_SHADER_SS_INTRO6, kAttribsPosUvCol, 3 },
            { "wiiu_ssfx_intro_vs", kAnyStaticIndex, 7,
              BUILTIN_SHADER_SS_INTRO7, kAttribsPosUvCol, 3 },
            { "wiiu_ssfx_intro_vs", kAnyStaticIndex, 8,
              BUILTIN_SHADER_SS_INTRO8, kAttribsPosUvCol, 3 },
            { "wiiu_ssfx_intro_vs", kAnyStaticIndex, 9,
              BUILTIN_SHADER_SS_INTRO6, kAttribsPosUvCol, 3 },

            // SpriteCard. Static index = the pixel variant (0 anim, 1 plain,
            // 2 anim+self, 3 self, 4 anim+add2, 5 dual+anim, 6 dual+anim+self),
            // dynamic index = the orientation (0 camera-facing, 1 about z,
            // 2 flat); the dual-sequence variants have the one orientation.
            { "wiiu_spritecard_vs", 0, 0,
              BUILTIN_SHADER_SC_ANIM_0, kAttribsSpriteCard, 7 },
            { "wiiu_spritecard_vs", 0, 1,
              BUILTIN_SHADER_SC_ANIM_1, kAttribsSpriteCard, 7 },
            { "wiiu_spritecard_vs", 0, 2,
              BUILTIN_SHADER_SC_ANIM_2, kAttribsSpriteCard, 7 },
            { "wiiu_spritecard_vs", 1, 0,
              BUILTIN_SHADER_SC_PLAIN_0, kAttribsSpriteCard, 7 },
            { "wiiu_spritecard_vs", 1, 1,
              BUILTIN_SHADER_SC_PLAIN_1, kAttribsSpriteCard, 7 },
            { "wiiu_spritecard_vs", 1, 2,
              BUILTIN_SHADER_SC_PLAIN_2, kAttribsSpriteCard, 7 },
            { "wiiu_spritecard_vs", 2, 0,
              BUILTIN_SHADER_SC_ANIMSELF_0, kAttribsSpriteCard, 7 },
            { "wiiu_spritecard_vs", 2, 1,
              BUILTIN_SHADER_SC_ANIMSELF_1, kAttribsSpriteCard, 7 },
            { "wiiu_spritecard_vs", 2, 2,
              BUILTIN_SHADER_SC_ANIMSELF_2, kAttribsSpriteCard, 7 },
            { "wiiu_spritecard_vs", 3, 0,
              BUILTIN_SHADER_SC_SELF_0, kAttribsSpriteCard, 7 },
            { "wiiu_spritecard_vs", 3, 1,
              BUILTIN_SHADER_SC_SELF_1, kAttribsSpriteCard, 7 },
            { "wiiu_spritecard_vs", 3, 2,
              BUILTIN_SHADER_SC_SELF_2, kAttribsSpriteCard, 7 },
            { "wiiu_spritecard_vs", 4, 0,
              BUILTIN_SHADER_SC_ANIMADD2_0, kAttribsSpriteCard, 7 },
            { "wiiu_spritecard_vs", 4, 1,
              BUILTIN_SHADER_SC_ANIMADD2_1, kAttribsSpriteCard, 7 },
            { "wiiu_spritecard_vs", 4, 2,
              BUILTIN_SHADER_SC_ANIMADD2_2, kAttribsSpriteCard, 7 },
            { "wiiu_spritecard_vs", 5, kAnyDynamicIndex,
              BUILTIN_SHADER_SC_DUALANIM, kAttribsSpriteCardDual, 9 },
            { "wiiu_spritecard_vs", 6, kAnyDynamicIndex,
              BUILTIN_SHADER_SC_DUALANIMSELF, kAttribsSpriteCardDual, 9 },
            // HL2U: 7 = $splinetype (splinecard).
            { "wiiu_spritecard_vs", 7, kAnyDynamicIndex,
              BUILTIN_SHADER_SC_SPLINE, kAttribsSplineCard, 6 },
            // HL2U: ShatteredGlass (wiiu_shatteredglass_vs): static index =
            // CUBEMAP + 2 * VERTEXCOLOR.
            { "wiiu_shatteredglass_vs", 0, kAnyDynamicIndex,
              BUILTIN_SHADER_SHATTEREDGLASS, kAttribsShatteredGlassWhite, 6 },
            { "wiiu_shatteredglass_vs", 1, kAnyDynamicIndex,
              BUILTIN_SHADER_SHATTEREDGLASS_ENVMAP, kAttribsShatteredGlassWhite, 6 },
            { "wiiu_shatteredglass_vs", 2, kAnyDynamicIndex,
              BUILTIN_SHADER_SHATTEREDGLASS, kAttribsShatteredGlassCol, 6 },
            { "wiiu_shatteredglass_vs", 3, kAnyDynamicIndex,
              BUILTIN_SHADER_SHATTEREDGLASS_ENVMAP, kAttribsShatteredGlassCol, 6 },

            // HL2U: Core (wiiu_core_vs): refract's vertex layout; dynamic
            // index = skinning combos 0..3.
            { "wiiu_core_vs", 0, 0, BUILTIN_SHADER_CORE, kAttribsPosNrmUvWhite, 4 },
            { "wiiu_core_vs", 0, 1, BUILTIN_SHADER_CORE_SKINNED, kAttribsPosNrmUvWhiteBone, 5 },
            { "wiiu_core_vs", 0, 2, BUILTIN_SHADER_CORE_WEIGHTED, kAttribsPosNrmUvWhiteBoneWeight, 6 },
            { "wiiu_core_vs", 0, 3, BUILTIN_SHADER_CORE_WEIGHTED, kAttribsPosNrmUvWhiteBoneWeight, 6 },
            // HL2U: VortWarp, with the bump path's vertex layout.
            { "wiiu_vortwarp_vs", 0, 0, BUILTIN_SHADER_VORTWARP, kAttribsPosNrmUvColTan, 5 },
            { "wiiu_vortwarp_vs", 0, 1, BUILTIN_SHADER_VORTWARP_SKINNED, kAttribsPosNrmUvColBoneTan, 6 },
            { "wiiu_vortwarp_vs", 0, 2, BUILTIN_SHADER_VORTWARP_WEIGHTED, kAttribsPosNrmUvColBoneWeightTan, 7 },
            { "wiiu_vortwarp_vs", 0, 3, BUILTIN_SHADER_VORTWARP_WEIGHTED, kAttribsPosNrmUvColBoneWeightTan, 7 },

            // HL2U: Refract (wiiu_refract_vs / wiiu_refract_ps):
            // static index = blur | (envmap << 1) | (colorModulate << 2) (0..7)
            // dynamic index = skinning combos 0..3.
            // colorModulate == 0 (static 0..3): hardware fetch supplies white aColour.
            { "wiiu_refract_vs", 0, 0, BUILTIN_SHADER_REFRACT_B0_E0, kAttribsPosNrmUvWhite, 4 },
            { "wiiu_refract_vs", 0, 1, BUILTIN_SHADER_REFRACT_B0_E0_SKINNED, kAttribsPosNrmUvWhiteBone, 5 },
            { "wiiu_refract_vs", 0, 2, BUILTIN_SHADER_REFRACT_B0_E0_WEIGHTED, kAttribsPosNrmUvWhiteBoneWeight, 6 },
            { "wiiu_refract_vs", 0, 3, BUILTIN_SHADER_REFRACT_B0_E0_WEIGHTED, kAttribsPosNrmUvWhiteBoneWeight, 6 },
            { "wiiu_refract_vs", 1, 0, BUILTIN_SHADER_REFRACT_B1_E0, kAttribsPosNrmUvWhite, 4 },
            { "wiiu_refract_vs", 1, 1, BUILTIN_SHADER_REFRACT_B1_E0_SKINNED, kAttribsPosNrmUvWhiteBone, 5 },
            { "wiiu_refract_vs", 1, 2, BUILTIN_SHADER_REFRACT_B1_E0_WEIGHTED, kAttribsPosNrmUvWhiteBoneWeight, 6 },
            { "wiiu_refract_vs", 1, 3, BUILTIN_SHADER_REFRACT_B1_E0_WEIGHTED, kAttribsPosNrmUvWhiteBoneWeight, 6 },
            { "wiiu_refract_vs", 2, 0, BUILTIN_SHADER_REFRACT_B0_E1, kAttribsPosNrmUvWhite, 4 },
            { "wiiu_refract_vs", 2, 1, BUILTIN_SHADER_REFRACT_B0_E1_SKINNED, kAttribsPosNrmUvWhiteBone, 5 },
            { "wiiu_refract_vs", 2, 2, BUILTIN_SHADER_REFRACT_B0_E1_WEIGHTED, kAttribsPosNrmUvWhiteBoneWeight, 6 },
            { "wiiu_refract_vs", 2, 3, BUILTIN_SHADER_REFRACT_B0_E1_WEIGHTED, kAttribsPosNrmUvWhiteBoneWeight, 6 },
            { "wiiu_refract_vs", 3, 0, BUILTIN_SHADER_REFRACT_B1_E1, kAttribsPosNrmUvWhite, 4 },
            { "wiiu_refract_vs", 3, 1, BUILTIN_SHADER_REFRACT_B1_E1_SKINNED, kAttribsPosNrmUvWhiteBone, 5 },
            { "wiiu_refract_vs", 3, 2, BUILTIN_SHADER_REFRACT_B1_E1_WEIGHTED, kAttribsPosNrmUvWhiteBoneWeight, 6 },
            { "wiiu_refract_vs", 3, 3, BUILTIN_SHADER_REFRACT_B1_E1_WEIGHTED, kAttribsPosNrmUvWhiteBoneWeight, 6 },
            // colorModulate == 1 (static 4..7): reads per-vertex aColour.
            { "wiiu_refract_vs", 4, 0, BUILTIN_SHADER_REFRACT_B0_E0, kAttribsPosNrmUvCol, 4 },
            { "wiiu_refract_vs", 4, 1, BUILTIN_SHADER_REFRACT_B0_E0_SKINNED, kAttribsPosNrmUvColBone, 5 },
            { "wiiu_refract_vs", 4, 2, BUILTIN_SHADER_REFRACT_B0_E0_WEIGHTED, kAttribsPosNrmUvColBoneWeight, 6 },
            { "wiiu_refract_vs", 4, 3, BUILTIN_SHADER_REFRACT_B0_E0_WEIGHTED, kAttribsPosNrmUvColBoneWeight, 6 },
            { "wiiu_refract_vs", 5, 0, BUILTIN_SHADER_REFRACT_B1_E0, kAttribsPosNrmUvCol, 4 },
            { "wiiu_refract_vs", 5, 1, BUILTIN_SHADER_REFRACT_B1_E0_SKINNED, kAttribsPosNrmUvColBone, 5 },
            { "wiiu_refract_vs", 5, 2, BUILTIN_SHADER_REFRACT_B1_E0_WEIGHTED, kAttribsPosNrmUvColBoneWeight, 6 },
            { "wiiu_refract_vs", 5, 3, BUILTIN_SHADER_REFRACT_B1_E0_WEIGHTED, kAttribsPosNrmUvColBoneWeight, 6 },
            { "wiiu_refract_vs", 6, 0, BUILTIN_SHADER_REFRACT_B0_E1, kAttribsPosNrmUvCol, 4 },
            { "wiiu_refract_vs", 6, 1, BUILTIN_SHADER_REFRACT_B0_E1_SKINNED, kAttribsPosNrmUvColBone, 5 },
            { "wiiu_refract_vs", 6, 2, BUILTIN_SHADER_REFRACT_B0_E1_WEIGHTED, kAttribsPosNrmUvColBoneWeight, 6 },
            { "wiiu_refract_vs", 6, 3, BUILTIN_SHADER_REFRACT_B0_E1_WEIGHTED, kAttribsPosNrmUvColBoneWeight, 6 },
            { "wiiu_refract_vs", 7, 0, BUILTIN_SHADER_REFRACT_B1_E1, kAttribsPosNrmUvCol, 4 },
            { "wiiu_refract_vs", 7, 1, BUILTIN_SHADER_REFRACT_B1_E1_SKINNED, kAttribsPosNrmUvColBone, 5 },
            { "wiiu_refract_vs", 7, 2, BUILTIN_SHADER_REFRACT_B1_E1_WEIGHTED, kAttribsPosNrmUvColBoneWeight, 6 },
            { "wiiu_refract_vs", 7, 3, BUILTIN_SHADER_REFRACT_B1_E1_WEIGHTED, kAttribsPosNrmUvColBoneWeight, 6 },

            // HL2U: PortalRefract; static index = $stage. Portal; static index 1
            // = $usealternateviewmatrix.
            { "wiiu_portalrefract_vs", 0, kAnyDynamicIndex, BUILTIN_SHADER_PORTALREFRACT_S0, kAttribsPosNrmUvColTan, 5 },
            { "wiiu_portalrefract_vs", 1, kAnyDynamicIndex, BUILTIN_SHADER_PORTALREFRACT_S1, kAttribsPosNrmUvColTan, 5 },
            { "wiiu_portalrefract_vs", 2, kAnyDynamicIndex, BUILTIN_SHADER_PORTALREFRACT_S2, kAttribsPosNrmUvColTan, 5 },
            { "wiiu_portal_vs", 0, kAnyDynamicIndex, BUILTIN_SHADER_PORTAL, kAttribsPosUvWhite, 3 },
            { "wiiu_portal_vs", 1, kAnyDynamicIndex, BUILTIN_SHADER_PORTAL_ALTVIEW, kAttribsPosUvWhite, 3 },

            // HL2U: VolumeClouds; dynamic index = skinning combos 0..3.
            { "wiiu_volumeclouds_vs", 0, 0, BUILTIN_SHADER_VOLUMECLOUDS, kAttribsPosNrmUvColTan, 5 },
            { "wiiu_volumeclouds_vs", 0, 1, BUILTIN_SHADER_VOLUMECLOUDS_SKINNED, kAttribsPosNrmUvColBoneTan, 6 },
            { "wiiu_volumeclouds_vs", 0, 2, BUILTIN_SHADER_VOLUMECLOUDS_WEIGHTED, kAttribsPosNrmUvColBoneWeightTan, 7 },
            { "wiiu_volumeclouds_vs", 0, 3, BUILTIN_SHADER_VOLUMECLOUDS_WEIGHTED, kAttribsPosNrmUvColBoneWeightTan, 7 },

            // HL2U: Aftershock; dynamic index = skinning combos 0..3.
            { "wiiu_aftershock_vs", 0, 0, BUILTIN_SHADER_AFTERSHOCK, kAttribsPosNrmUvColTan, 5 },
            { "wiiu_aftershock_vs", 0, 1, BUILTIN_SHADER_AFTERSHOCK_SKINNED, kAttribsPosNrmUvColBoneTan, 6 },
            { "wiiu_aftershock_vs", 0, 2, BUILTIN_SHADER_AFTERSHOCK_WEIGHTED, kAttribsPosNrmUvColBoneWeightTan, 7 },
            { "wiiu_aftershock_vs", 0, 3, BUILTIN_SHADER_AFTERSHOCK_WEIGHTED, kAttribsPosNrmUvColBoneWeightTan, 7 },
        };

        const int kRegistryCount = (int)(sizeof(kRegistry) / sizeof(kRegistry[0]));

        // Hashes are computed once rather than per lookup; the table is const
        // and its names never change.
        uint32_t s_RegistryHashes[kRegistryCount];
        bool     s_bHashesBuilt = false;

        void EnsureHashes()
        {
            if (s_bHashesBuilt)
            {
                return;
            }
            for (int i = 0; i < kRegistryCount; ++i)
            {
                s_RegistryHashes[i] = HashShaderName(kRegistry[i].m_pszName);
            }
            s_bHashesBuilt = true;
        }

        const Registration_t* FindRegistration(uint32_t nNameHash, int nStaticIndex,
                                               int nDynamicIndex)
        {
            EnsureHashes();

            // An exact index match wins over a catch-all row, so adding a real
            // per-combo program later does not require touching the fallback.
            const Registration_t* pAny = NULL;
            for (int i = 0; i < kRegistryCount; ++i)
            {
                if (s_RegistryHashes[i] != nNameHash)
                {
                    continue;
                }
                const bool bStaticOk = kRegistry[i].m_nStaticIndex == nStaticIndex ||
                                       kRegistry[i].m_nStaticIndex == kAnyStaticIndex;
                const bool bDynamicOk = kRegistry[i].m_nDynamicIndex == nDynamicIndex ||
                                        kRegistry[i].m_nDynamicIndex == kAnyDynamicIndex;
                if (!bStaticOk || !bDynamicOk)
                {
                    continue;
                }

                // An exactly-specified row beats a catch-all, so adding a real
                // combo later does not disturb the general case.
                if (kRegistry[i].m_nStaticIndex == nStaticIndex &&
                    kRegistry[i].m_nDynamicIndex == nDynamicIndex)
                {
                    return &kRegistry[i];
                }
                if (!pAny)
                {
                    pAny = &kRegistry[i];
                }
            }
            return pAny;
        }
    }  // namespace

    CGX2ProgramCache::CGX2ProgramCache()
        : m_nCount(0), m_pLastEntry(NULL), m_bMarkerTried(false), m_nLoggedMisses(0)
    {
        memset(m_Entries, 0, sizeof(m_Entries));
        memset(m_HashTable, 0xFF, sizeof(m_HashTable));
        memset(m_HashChain, 0xFF, sizeof(m_HashChain));
    }

    CGX2ProgramCache::~CGX2ProgramCache()
    {
        Shutdown();
    }

    bool CGX2ProgramCache::HasHeightFog(uint32_t nNameHash, int nStaticIndex, int nDynamicIndex)
    {
        if (Find(nNameHash, nStaticIndex, nDynamicIndex | DYNAMIC_HEIGHTFOG))
        {
            return true;    // resolved before, which only happens with a variant
        }
        const Registration_t* pReg = FindRegistration(nNameHash, nStaticIndex, nDynamicIndex);
        return pReg && HeightFogVariant(pReg->m_Builtin) != BUILTIN_SHADER_COUNT;
    }

    void CGX2ProgramCache::Shutdown()
    {
        for (int i = 0; i < m_nCount; ++i)
        {
            m_Entries[i].m_Program.Destroy();
            m_Entries[i].m_bLoaded = false;
        }
        m_nCount = 0;
        m_pLastEntry = NULL;
        memset(m_HashTable, 0xFF, sizeof(m_HashTable));
        memset(m_HashChain, 0xFF, sizeof(m_HashChain));

        m_Marker.Destroy();
        m_bMarkerTried = false;
        m_nLoggedMisses = 0;
    }

    CGX2ProgramCache::Entry_t* CGX2ProgramCache::Find(uint32_t nNameHash,
                                                      int nStaticIndex,
                                                      int nDynamicIndex)
    {
        // 1-entry MRU check: identical shader combos drawn consecutively hit in 1 compare.
        if (m_pLastEntry &&
            m_pLastEntry->m_nNameHash == nNameHash &&
            m_pLastEntry->m_nStaticIndex == nStaticIndex &&
            m_pLastEntry->m_nDynamicIndex == nDynamicIndex)
        {
            return m_pLastEntry;
        }

        const uint32_t nBucket = ((nNameHash ^ ((uint32_t)nStaticIndex * 31u) ^ (uint32_t)nDynamicIndex) * 2654435761u) & (HASH_BUCKET_COUNT - 1);
        for (int idx = m_HashTable[nBucket]; idx != -1; idx = m_HashChain[idx])
        {
            if (m_Entries[idx].m_nNameHash == nNameHash &&
                m_Entries[idx].m_nStaticIndex == nStaticIndex &&
                m_Entries[idx].m_nDynamicIndex == nDynamicIndex)
            {
                m_pLastEntry = &m_Entries[idx];
                return m_pLastEntry;
            }
        }
        return NULL;
    }

    void CGX2ProgramCache::NoteMiss(uint32_t nNameHash, int nStaticIndex)
    {
        for (int i = 0; i < m_nLoggedMisses; ++i)
        {
            if (m_LoggedMisses[i] == nNameHash)
            {
                return;
            }
        }

        if (m_nLoggedMisses >= MAX_LOGGED_MISSES)
        {
            return;
        }
        m_LoggedMisses[m_nLoggedMisses++] = nNameHash;

        const char* pszName = ShaderNameFromHash(nNameHash);
        WHBLogPrintf("HL2U: no program for shader '%s' (static index %d) - "
                     "drawing magenta",
                     pszName ? pszName : "(unknown)", nStaticIndex);
    }

    const CGX2Program* CGX2ProgramCache::MarkerProgram()
    {
        if (m_bMarkerTried)
        {
            return m_Marker.IsValid() ? &m_Marker : NULL;
        }
        m_bMarkerTried = true;

        // Position and colour, because it shares debug_transform.vsh - the
        // pixel shader ignores the colour but the vertex shader still exports
        // it, and an attribute a program declares has to be fed.
        if (!LoadBuiltinProgram(m_Marker, BUILTIN_SHADER_MISSING,
                                kAttribsPosCol, 2))
        {
            WHBLogPrintf("HL2U: the missing-program marker itself failed to "
                         "load - unresolved shaders will draw nothing");
            return NULL;
        }
        return &m_Marker;
    }

    const CGX2Program* CGX2ProgramCache::Resolve(uint32_t nNameHash, int nStaticIndex,
                                                 int nDynamicIndex)
    {
        if (Entry_t* pEntry = Find(nNameHash, nStaticIndex, nDynamicIndex))
        {
            // A failed load is cached as well as a successful one: retrying it
            // per draw would re-run the whole GFD path every frame.
            return pEntry->m_bLoaded ? pEntry->m_pProgram : MarkerProgram();
        }

        const Registration_t* pReg = FindRegistration(nNameHash, nStaticIndex,
                                                     nDynamicIndex & ~DYNAMIC_HEIGHTFOG);
        if (!pReg)
        {
            NoteMiss(nNameHash, nStaticIndex);
            return MarkerProgram();
        }

        if (m_nCount >= MAX_PROGRAMS)
        {
            WHBLogPrintf("HL2U: program cache full (%d) - '%s' will draw magenta",
                         MAX_PROGRAMS, pReg->m_pszName);
            return MarkerProgram();
        }

        const int nNewIdx = m_nCount++;
        Entry_t& entry = m_Entries[nNewIdx];
        entry.m_nNameHash = nNameHash;
        entry.m_nStaticIndex = nStaticIndex;
        entry.m_nDynamicIndex = nDynamicIndex;
        // HL2U: a program with no height-fog variant answers with itself.
        BuiltinShader_t builtin = pReg->m_Builtin;
        if (nDynamicIndex & DYNAMIC_HEIGHTFOG)
        {
            const BuiltinShader_t variant = HeightFogVariant(builtin);
            if (variant != BUILTIN_SHADER_COUNT)
            {
                builtin = variant;
            }
        }
        entry.m_nBuiltin = (int32_t)builtin;
        entry.m_pAttribs = pReg->m_pAttribs;
        entry.m_nAttribs = pReg->m_nAttribs;
        entry.m_pProgram = NULL;
        bool bShared = false;
        for (int i = 0; i < nNewIdx; ++i)
        {
            const Entry_t& other = m_Entries[i];
            if (other.m_bLoaded && other.m_nBuiltin == entry.m_nBuiltin &&
                other.m_pAttribs == entry.m_pAttribs && other.m_nAttribs == entry.m_nAttribs)
            {
                entry.m_pProgram = other.m_pProgram;
                bShared = true;
                break;
            }
        }
        if (bShared)
        {
            entry.m_bLoaded = true;
        }
        else
        {
            entry.m_bLoaded = LoadBuiltinProgram(entry.m_Program, builtin,
                                                 pReg->m_pAttribs, pReg->m_nAttribs);
            entry.m_pProgram = &entry.m_Program;
        }

        const uint32_t nBucket = ((nNameHash ^ ((uint32_t)nStaticIndex * 31u) ^ (uint32_t)nDynamicIndex) * 2654435761u) & (HASH_BUCKET_COUNT - 1);
        m_HashChain[nNewIdx] = m_HashTable[nBucket];
        m_HashTable[nBucket] = (int16_t)nNewIdx;
        m_pLastEntry = &entry;

        if (!entry.m_bLoaded)
        {
            WHBLogPrintf("HL2U: '%s' is registered but its program failed to "
                         "load - drawing magenta", pReg->m_pszName);
            return MarkerProgram();
        }

        WHBLogPrintf("HL2U: program '%s' (static %d, dynamic %d) resolved, %d resident%s",
                     pReg->m_pszName, nStaticIndex, nDynamicIndex, m_nCount,
                     bShared ? " (shares an identical loaded program)" : "");
        return entry.m_pProgram;
    }

}  // namespace gx2
