; eyeglint.vsh - EyeGlint's vertex half: a pass-through.
;
; Valve's eyeglint_vs20.fxc does no transform at all. StudioRender builds the
; glint quads directly in the render target's clip space (r_studioflex.cpp,
; RenderGlintTexture: matrices pushed as identity, positions in -1..1), so the
; position is the output position. The three texture coordinates carry the
; texel coordinate, the glint's centre and its colour, and are interpolated for
; the pixel shader.
;
;   TEXCOORD0  float2  this texel in the quad's local grid
;   TEXCOORD1  float2  where the glint is centred in that grid
;   TEXCOORD2  float3  the glint's colour
;
; This is the first shader here to read a third texture coordinate, which is
; why the superset vertex grew a slot (gx2_mesh.h).
;
; Packing: the pixel shader wants seven floats and a constant 1, and SPI hands
; it one interpolant per exported parameter, so the six texcoord floats go into
; two parameters rather than three:
;   PARAM0  (tc.x, tc.y, center.x, center.y)
;   PARAM1  (color.x, color.y, color.z, 1)
;
;   location 0  aPosition  -> R1      R5  PARAM0
;   location 1  aTexCoord0 -> R2      R6  PARAM1
;   location 2  aTexCoord1 -> R3
;   location 3  aTexCoord2 -> R4

; $MODE = "UniformRegister"

; $ATTRIB_VARS[0].name = "aPosition"
; $ATTRIB_VARS[0].type = "vec4"
; $ATTRIB_VARS[0].location = 0
; $ATTRIB_VARS[1].name = "aTexCoord0"
; $ATTRIB_VARS[1].type = "vec4"
; $ATTRIB_VARS[1].location = 1
; $ATTRIB_VARS[2].name = "aTexCoord1"
; $ATTRIB_VARS[2].type = "vec4"
; $ATTRIB_VARS[2].location = 2
; $ATTRIB_VARS[3].name = "aTexCoord2"
; $ATTRIB_VARS[3].type = "vec4"
; $ATTRIB_VARS[3].location = 3

; $SPI_VS_OUT_CONFIG.VS_EXPORT_COUNT = 1
; $NUM_SPI_VS_OUT_ID = 1
; $SPI_VS_OUT_ID[0].SEMANTIC_0 = 0
; $SPI_VS_OUT_ID[0].SEMANTIC_1 = 1

00 CALL_FS NO_BARRIER
01 ALU:
    0  x: MOV R5.x, R2.x
       y: MOV R5.y, R2.y
       z: MOV R5.z, R3.x VEC_120
       w: MOV R5.w, R3.y VEC_120
    1  x: MOV R6.x, R4.x
       y: MOV R6.y, R4.y
       z: MOV R6.z, R4.z
       w: MOV R6.w, 1.0f
02 EXP_DONE: POS0, R1.xyzw
03 EXP: PARAM0, R5.xyzw
04 EXP_DONE: PARAM1, R6.xyzw NO_BARRIER
END_OF_PROGRAM
