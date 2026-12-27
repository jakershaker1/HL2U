; shadow.vsh - the blob shadow's vertex half.
;
; Valve's shadow_vs20.fxc: transform the position, transform the texture
; coordinate by the material's $basetexturetransform, and pass the vertex
; colour through (its alpha fades the shadow out).
;
; Two things Valve does here that this version does not:
;   - It builds five texture coordinates (the centre plus four jittered
;     neighbours) in the vertex shader. The jitter is a constant offset, and
;     an interpolated (uv + constant) is the interpolation of uv plus the same
;     constant, so shadow.psh adds the offsets itself. Same coordinates, one
;     interpolant instead of five.
;   - It computes vertex fog and exports the world position for pixel fog.
;     The port's fog is not applied to shadows; see shadow.psh.
;
; Position goes through cModelViewProj (C4..C7), as the other unskinned shaders
; here do; Valve's cModel[0] then cViewProj is the same product.
;
; The texcoord transform is depthuv.vsh's: C48/C49 hold the two rows, applied
; to (u, v, 0, 1).
;
;   location 0  aPosition -> R1     R4  clip position
;   location 1  aTexCoord -> R2     R5  transformed texcoord
;   location 2  aColour   -> R3

; $MODE = "UniformRegister"

; $ATTRIB_VARS[0].name = "aPosition"
; $ATTRIB_VARS[0].type = "vec4"
; $ATTRIB_VARS[0].location = 0
; $ATTRIB_VARS[1].name = "aTexCoord"
; $ATTRIB_VARS[1].type = "vec4"
; $ATTRIB_VARS[1].location = 1
; $ATTRIB_VARS[2].name = "aColour"
; $ATTRIB_VARS[2].type = "vec4"
; $ATTRIB_VARS[2].location = 2

; $SPI_VS_OUT_CONFIG.VS_EXPORT_COUNT = 1
; $NUM_SPI_VS_OUT_ID = 1
; $SPI_VS_OUT_ID[0].SEMANTIC_0 = 0
; $SPI_VS_OUT_ID[0].SEMANTIC_1 = 1

00 CALL_FS NO_BARRIER
01 ALU:
    0  x: DOT4 R4.x, R1.x, C4.x
       y: DOT4 ____, R1.y, C4.y
       z: DOT4 ____, R1.z, C4.z
       w: DOT4 ____, R1.w, C4.w
    1  x: DOT4 ____, R1.x, C5.x
       y: DOT4 R4.y, R1.y, C5.y
       z: DOT4 ____, R1.z, C5.z
       w: DOT4 ____, R1.w, C5.w
    2  x: DOT4 ____, R1.x, C6.x
       y: DOT4 ____, R1.y, C6.y
       z: DOT4 R4.z, R1.z, C6.z
       w: DOT4 ____, R1.w, C6.w
    3  x: DOT4 ____, R1.x, C7.x
       y: DOT4 ____, R1.y, C7.y
       z: DOT4 ____, R1.z, C7.z
       w: DOT4 R4.w, R1.w, C7.w
    4  x: DOT4 R5.x, R2.x, C48.x
       y: DOT4 ____, R2.y, C48.y
       z: DOT4 ____, R2.z, C48.z
       w: DOT4 ____, R2.w, C48.w
    5  x: DOT4 ____, R2.x, C49.x
       y: DOT4 R5.y, R2.y, C49.y
       z: DOT4 ____, R2.z, C49.z
       w: DOT4 ____, R2.w, C49.w
    6  x: ADD R6.x, C16.x, -R4.w
    7  x: MUL R6.x, R6.x, C16.y
    8  x: MAX R6.x, R6.x, C16.z
    9  z: MIN R5.z, R6.x, 1.0f
       w: MOV R5.w, 1.0f
02 EXP_DONE: POS0, R4.xyzw
03 EXP: PARAM0, R5.xyzw
04 EXP_DONE: PARAM1, R3.xyzw NO_BARRIER
END_OF_PROGRAM
