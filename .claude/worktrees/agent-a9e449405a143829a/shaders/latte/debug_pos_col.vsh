; debug_pos_col.vsh - HL2U bring-up vertex shader (milestone M1).
;
; Pass-through: positions arrive already in clip space and colours are handed
; straight to the pixel shader. Deliberately does no matrix multiply - M1 is
; proving GFD load, fetch shader, attribute streams, cache invalidation and
; GX2DrawEx. Adding a transform here would put the constant-register and
; matrix-convention questions (docs/RENDERER.md section 5.5) into the same
; test, and a black screen would not say which half was wrong.
;
; The fetch shader delivers attribute location N into R(N+1) - the location is
; a *semantic id*, matched against the SQ_VTX_SEMANTIC table, and R0 holds the
; vertex index:
;   location 0  aPosition -> R1
;   location 1  aColour   -> R2
;
; aPosition is declared vec4 but is fed from a float3 stream whose attribute
; mask supplies a constant 1 for w (see gx2_debugdraw.cpp), so no ALU work is
; needed to build the clip-space w.
;
; ---------------------------------------------------------------------------
; On the '$' directives below
;
; They are parsed by latte-assembler and become GFD metadata and register
; values. Two things to know, both learned the hard way:
;
;  - decaf's own example_shader.vsh is NOT a reliable template. It spells
;    types "Float4" (the parser only accepts GLSL names like "vec4") and
;    writes "$SQ_VTX_SEMANTIC_CLEAR.CLEAR = ..." (the parser wants a bare
;    value). Both are hard errors. Nobody noticed because a grammar bug meant
;    these directives were silently ignored - see
;    tools/latte-assembler/gen_grammar.cmake.
;
;  - State only what the tool cannot work out for itself. NUM_GPRS, STACK_SIZE,
;    the SQ_VTX_SEMANTIC table, SQ_VTX_SEMANTIC_CLEAR and the VGT reuse
;    registers are all derived - from the program and from ATTRIB_VARS - and
;    stating them just adds a second copy to keep in sync, which the tool then
;    rejects when the two disagree.
; ---------------------------------------------------------------------------

; $MODE = "UniformRegister"

; $ATTRIB_VARS[0].name = "aPosition"
; $ATTRIB_VARS[0].type = "vec4"
; $ATTRIB_VARS[0].location = 0
; $ATTRIB_VARS[1].name = "aColour"
; $ATTRIB_VARS[1].type = "vec4"
; $ATTRIB_VARS[1].location = 1

; One exported parameter - the colour - as semantic 0. Not derived: this is
; what the pixel shader's SPI_PS_INPUT_CNTL matches against.
; $NUM_SPI_VS_OUT_ID = 1
; $SPI_VS_OUT_ID[0].SEMANTIC_0 = 0

00 CALL_FS NO_BARRIER
01 EXP_DONE: POS0, R1.xyzw
02 EXP_DONE: PARAM0, R2.xyzw NO_BARRIER
END_OF_PROGRAM
