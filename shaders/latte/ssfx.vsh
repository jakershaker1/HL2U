; ssfx.vsh - the screen-space effects' vertex half: a clip-space quad and its uv.
;
; Valve's screenspaceeffect_vs20.fxc and the vertex halves of the downsample,
; blur and motion blur shaders are all "position straight to clip space with
; w = 1, texture coordinate straight through" - the quad
; IMatRenderContext::DrawScreenSpaceRectangle builds is already in clip space.
; The per-tap offsets those vertex shaders computed (uv + constant) are added in
; the pixel shaders instead: interpolating uv + c is interpolating uv, plus c.
;
;   location 0 aPosition   location 1 aTexCoord   location 2 aColour (unused,
;   fetched because the particle/model attribute table the quad shares carries it)
;   PARAM0  uv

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

; $NUM_SPI_VS_OUT_ID = 1
; $SPI_VS_OUT_ID[0].SEMANTIC_0 = 0

00 CALL_FS NO_BARRIER
01 ALU:
    0  x: MOV R4.x, R2.x
       y: MOV R4.y, R2.y
       z: MOV R4.z, 0.0f
       w: MOV R4.w, 1.0f
02 EXP_DONE: POS0, R1.xyzw
03 EXP_DONE: PARAM0, R4.xyzw NO_BARRIER
END_OF_PROGRAM
