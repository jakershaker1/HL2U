; debug_transform.vsh - HL2U bring-up vertex shader with a real transform.
;
; The next step up from debug_pos_col: instead of taking clip-space positions,
; this multiplies an object-space position by a 4x4 matrix read from the
; uniform register file. It is the first shader in the port to use an ALU
; clause and the first to read a constant, so it is what proves two things the
; material path depends on (docs/RENDERER.md section 5.5):
;
;   - that GX2SetVertexUniformReg's offset really is a vec4 index, so Source's
;     c0..c255 register numbering maps straight onto it, and
;   - the matrix convention: constants hold the rows that each output
;     component is dotted against, matching DX9's "dp4 oPos.x, v0, c4".
;
; The matrix sits at C4..C7 deliberately - that is where Source's
; common_vs_fxc.h puts cModelViewProj, so the same upload path serves the real
; shaders later, and a non-zero offset actually exercises the offset maths.
;
; Attributes, as in debug_pos_col: location N arrives in R(N+1).
;   location 0  aPosition -> R1
;   location 1  aColour   -> R2
; R3 holds the transformed position; it cannot be written in place because
; every one of the four dot products needs the untouched input.
;
; On the DOT4 layout below: a reduction op occupies all four ALU slots and the
; result is written by whichever slot carries a destination. A slot can only
; write its own component of the destination register, so the group that
; produces .y writes from the y slot, and so on down the diagonal.
;
; See debug_pos_col.vsh for the rules about which '$' directives to state.

; $MODE = "UniformRegister"

; $ATTRIB_VARS[0].name = "aPosition"
; $ATTRIB_VARS[0].type = "vec4"
; $ATTRIB_VARS[0].location = 0
; $ATTRIB_VARS[1].name = "aColour"
; $ATTRIB_VARS[1].type = "vec4"
; $ATTRIB_VARS[1].location = 1

; $NUM_SPI_VS_OUT_ID = 1
; $SPI_VS_OUT_ID[0].SEMANTIC_0 = 0

00 CALL_FS NO_BARRIER
01 ALU:
    0  x: DOT4 R3.x, R1.x, C4.x
       y: DOT4 ____, R1.y, C4.y
       z: DOT4 ____, R1.z, C4.z
       w: DOT4 ____, R1.w, C4.w
    1  x: DOT4 ____, R1.x, C5.x
       y: DOT4 R3.y, R1.y, C5.y
       z: DOT4 ____, R1.z, C5.z
       w: DOT4 ____, R1.w, C5.w
    2  x: DOT4 ____, R1.x, C6.x
       y: DOT4 ____, R1.y, C6.y
       z: DOT4 R3.z, R1.z, C6.z
       w: DOT4 ____, R1.w, C6.w
    3  x: DOT4 ____, R1.x, C7.x
       y: DOT4 ____, R1.y, C7.y
       z: DOT4 ____, R1.z, C7.z
       w: DOT4 R3.w, R1.w, C7.w
02 EXP_DONE: POS0, R3.xyzw
03 EXP_DONE: PARAM0, R2.xyzw NO_BARRIER
END_OF_PROGRAM
