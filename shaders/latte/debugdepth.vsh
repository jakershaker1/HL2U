; debugdepth.vsh - DebugDepth's vertex half: clip z and w, rescaled.
;
; Valve's debugdrawdepth_vs20.fxc:
;
;   zValue.x = ( clip.z - cDepthFactor.y ) / cDepthFactor.x
;   zValue.y = ( clip.w - cDepthFactor.y ) / cDepthFactor.x
;
; mat_debugdepthmode picks which of the two the pixel shader shows - the
; projected depth or the distance along the view - and mat_debugdepthval /
; mat_debugdepthvalmax set the window that is mapped to black..white
; (DebugDepth sets C48 = ( max - val, val )).
;
; The divide is a reciprocal (a transcendental, so in a group of its own) and
; two multiplies.
;
; Position goes through cModelViewProj (C4..C7).
;
;   location 0  aPosition -> R1     R3  clip position, R4 reciprocal
;   location 1  aColour   -> R2     R5  (z', w', 0, 0)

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
    4  t: RECIP_IEEE R4.x, C48.x
    5  x: ADD R5.x, R3.z, -C48.y
       y: ADD R5.y, R3.w, -C48.y
       z: MOV R5.z, 0.0f
       w: MOV R5.w, 0.0f
    6  x: MUL R5.x, R5.x, R4.x
       y: MUL R5.y, R5.y, R4.x
02 EXP_DONE: POS0, R3.xyzw
03 EXP_DONE: PARAM0, R5.xyzw NO_BARRIER
END_OF_PROGRAM
