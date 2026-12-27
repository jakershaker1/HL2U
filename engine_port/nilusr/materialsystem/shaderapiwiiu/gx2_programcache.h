//=============================================================================
// Name + static index -> program.
//
// Purpose:
//   Source names its shaders. A pass says SetVertexShader( "unlitgeneric_vs20",
//   staticIndex ) and expects the backend to produce the matching microcode;
//   the name and index are the whole contract (docs/RENDERER.md section 5.1).
//
//   The backend used to pick a program by asking whether the pass had enabled
//   a sampler - textured or not. That is fine for three shaders and a hard
//   ceiling at four: LightmappedGeneric and VertexLitGeneric both enable
//   samplers and need completely different microcode, so both would collapse
//   onto the same program and neither would be testable.
//
//   So resolution happens here, against the ShaderKey_t the snapshot already
//   records. Registration is a static table, because on this target every
//   program is compiled into the executable - there is no runtime compiler and
//   nothing to discover at load time.
//
// Miss policy (docs/RENDERER.md section 5.4):
//   A key with no program resolves to a magenta marker rather than to nothing.
//   Drawing nothing is indistinguishable from a culling, transform or depth
//   fault, and those are what you would investigate first; magenta geometry in
//   the right place says "the pipeline is fine, this program is missing".
//   Logged once per unique key - a per-frame line would turn one missing combo
//   into a ten-second frame and bury whatever came next.
//=============================================================================

#pragma once

#include <stdint.h>

#include "gx2_program.h"

namespace gx2
{
    class CGX2ProgramCache
    {
    public:
        CGX2ProgramCache();
        ~CGX2ProgramCache();

        // Returns the program for this key, loading it on first use. Returns
        // NULL only if even the magenta marker could not be built - which
        // means the shaders were not compiled into this executable at all.
        const CGX2Program* Resolve(uint32_t nNameHash, int nStaticIndex,
                                   int nDynamicIndex);

        // HL2U: or'd into the dynamic index: the program's height-fog variant
        // (tools/gen_heightfog_programs.py). Only for one that has it.
        static const int DYNAMIC_HEIGHTFOG = 0x100;
        bool HasHeightFog(uint32_t nNameHash, int nStaticIndex, int nDynamicIndex);

        void Shutdown();

        // Programs currently resident, for diagnostics.
        int Count() const { return m_nCount; }

    private:
        // Source games use tens of distinct programs, not hundreds, because
        // combos that do not change the microcode are folded. The cap exists
        // so a resolution bug cannot grow this without bound.
        // HL2U: 64, was 32. Each (name, static, dynamic) key a
        // draw resolves is its own entry even when two keys share a blob, and
        // the model-side depth/shadow shaders add three skinning combos times
        // three pixel variants on top of VertexLitGeneric's eight.
        static const int MAX_PROGRAMS = 256;  // HL2U: bumped for full Water and UnlitTwoTexture combos

        // Distinct missing keys worth naming. Past this the log would be
        // reporting a systemic failure one line at a time.
        static const int MAX_LOGGED_MISSES = 16;

        struct Entry_t
        {
            uint32_t    m_nNameHash;
            int32_t     m_nStaticIndex;
            int32_t     m_nDynamicIndex;
            bool        m_bLoaded;
            CGX2Program m_Program;
            // HL2U (perf): what Resolve returns - m_Program, or the program
            // of an earlier entry loaded from the same built-in shader with
            // the same attribute table (identical code and fetch shader), so
            // the backend's "same program as last draw" pointer compare and
            // the per-stage filter hit. Such an entry's own m_Program stays
            // empty; the owner frees the shared one (Shutdown, through
            // CGX2Program::Destroy and PipeFree).
            const CGX2Program* m_pProgram;
            int32_t     m_nBuiltin;
            const void* m_pAttribs;
            int32_t     m_nAttribs;
        };

        static const int HASH_BUCKET_COUNT = 256;

        Entry_t* Find(uint32_t nNameHash, int nStaticIndex, int nDynamicIndex);
        const CGX2Program* MarkerProgram();
        void NoteMiss(uint32_t nNameHash, int nStaticIndex);

        Entry_t     m_Entries[MAX_PROGRAMS];
        int         m_nCount;
        int16_t     m_HashTable[HASH_BUCKET_COUNT];
        int16_t     m_HashChain[MAX_PROGRAMS];
        Entry_t*    m_pLastEntry;

        CGX2Program m_Marker;
        bool        m_bMarkerTried;

        uint32_t m_LoggedMisses[MAX_LOGGED_MISSES];
        int      m_nLoggedMisses;

        CGX2ProgramCache(const CGX2ProgramCache&);
        CGX2ProgramCache& operator=(const CGX2ProgramCache&);
    };

}  // namespace gx2
