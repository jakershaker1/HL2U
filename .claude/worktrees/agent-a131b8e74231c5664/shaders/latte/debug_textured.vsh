; debug_textured.vsh - transform + pass a texture coordinate through.
;
; Same transform as debug_transform.vsh (position x cModelViewProj from
; C4..C7), but the interpolant handed to the pixel shader is a UV rather than
; a colour. See debug_transform.vsh for the DOT4 layout and the rules about
; which '$' directives to state.
;
;   location 0  aPosition -> R1
;   location 1  aTexCoord -> R2
; R3 holds the transformed position.

; $MODE = "UniformRegister"

; $ATTRIB_VARS[0].name = "aPosition"
; $ATTRIB_VARS[0].type = "vec4"
; $ATTRIB_VARS[0].location = 0
; $ATTRIB_VARS[1].name = "aTexCoord"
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
