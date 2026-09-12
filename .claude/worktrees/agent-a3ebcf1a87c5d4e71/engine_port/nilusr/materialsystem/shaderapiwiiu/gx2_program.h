//=============================================================================
// A loaded GX2 program: vertex shader + pixel shader + the fetch shader that
// feeds them.
//
// Purpose:
//   GX2 has no vertex declaration object. Attributes are read by a *fetch
//   shader*, a small generated program built from a GX2AttribStream table, and
//   a fetch shader is only valid for one pairing of a vertex layout with one
//   program's attribute semantics. So the three objects travel together, and
//   this is the thing the rest of the backend binds.
//
//   Loading goes through WHBGfxLoadGFDVertexShader/PixelShader rather than
//   reading the GFD container by hand: those allocate 256-byte-aligned memory
//   (GX2_SHADER_PROGRAM_ALIGNMENT), copy the microcode in and invalidate the
//   CPU cache over it. Getting any of that wrong produces a GPU hang, not an
//   error return.
//
// See docs/RENDERER.md sections 5.4 and 6.2.
//=============================================================================

#pragma once

#include <stdint.h>
#include <gx2/enum.h>
#include <gx2/shaders.h>

namespace gx2
{
    //------------------------------------------------------------------------
    // One vertex attribute, as the caller wants it fetched.
    //
    // m_pszName is matched against the shader's own attribute table
    // (GX2VertexShader::attribVars, populated from the $ATTRIB_VARS comments
    // in the .vsh) to recover the location. Naming the attribute rather than
    // hardcoding a location means a shader can be edited without silently
    // repointing every stream that feeds it.
    //
    // m_nMask and m_EndianSwap are not conveniences - on this target they are
    // load-bearing. See docs/RENDERER.md section 6.3: the CPU writes
    // big-endian, and Source packs vertex colours such that they land in
    // memory as ARGB here, so both the component select and the swap mode have
    // to be stated per attribute.
    //------------------------------------------------------------------------
    struct ProgramAttrib_t
    {
        const char*       m_pszName;
        uint32_t          m_nBuffer;      // GX2SetAttribBuffer slot
        uint32_t          m_nOffset;      // byte offset within one vertex
        GX2AttribFormat   m_Format;
        uint32_t          m_nMask;        // GX2_SEL_MASK( x, y, z, w )
        GX2EndianSwapMode m_EndianSwap;
    };

    // GX2 fetch shaders top out at 16 attribute streams.
    static const int MAX_PROGRAM_ATTRIBS = 16;

    //------------------------------------------------------------------------
    // Converts a Source constant register number (c0..c255, always a vec4)
    // into the offset GX2SetVertexUniformReg / GX2SetPixelUniformReg want.
    //
    // Those take BOTH offset and count in dwords - single floats - not in vec4
    // registers. The mapping is GX2SetVertexUniformReg(offset) ->
    // SQ_ALU_CONSTANT0_256 + 4 * offset, and those register identifiers are
    // byte addresses whose four components sit 4 bytes apart
    // (SQ_ALU_CONSTANT0_0 = 0x30000, SQ_ALU_CONSTANT1_0 = 0x30004), so one
    // unit of offset advances exactly one float.
    //
    // Getting this wrong does not fail loudly. Passing a register number
    // straight through writes the data a quarter of the way up the constant
    // file, so the shader reads whatever was there instead - which for a
    // transform means vertices land somewhere off screen and the geometry
    // simply is not there. docs/RENDERER.md section 5.5 flagged this as the
    // one thing to confirm on device; it cost a frame of missing triangle.
    //------------------------------------------------------------------------
    inline uint32_t UniformRegOffset(int nConstantRegister)
    {
        return (uint32_t)nConstantRegister * 4;
    }

    inline uint32_t UniformRegCount(int nConstantRegisterCount)
    {
        return (uint32_t)nConstantRegisterCount * 4;
    }

    class CGX2Program
    {
    public:
        CGX2Program();
        ~CGX2Program();

        // Takes a GFD (.gsh) blob and an attribute table. The blob is not
        // retained - WHBGfx copies the microcode out - so the caller may free
        // it as soon as this returns.
        bool Load(const void* pGFDData, uint32_t nDataSize,
                  const ProgramAttrib_t* pAttribs, int nAttribCount);

        void Destroy();

        bool IsValid() const
        {
            return m_pVertexShader && m_pPixelShader && m_pFetchShaderProgram;
        }

        // Binds all three stages. Does not touch attribute buffers - the
        // caller owns those, because one program is drawn from many buffers.
        void Apply() const;

        const GX2VertexShader* VertexShader() const { return m_pVertexShader; }
        const GX2PixelShader*  PixelShader() const { return m_pPixelShader; }

    private:
        // Looks up an attribute location by name in the vertex shader's table.
        bool ResolveAttribLocation(const char* pszName, uint32_t* pnLocationOut) const;

        CGX2Program(const CGX2Program&);
        CGX2Program& operator=(const CGX2Program&);

        GX2VertexShader* m_pVertexShader;
        GX2PixelShader*  m_pPixelShader;
        GX2FetchShader   m_FetchShader;
        void*            m_pFetchShaderProgram;
    };

}  // namespace gx2
