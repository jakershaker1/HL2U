; tex_vertexcolor.vsh - transform, and pass through both a UV and a colour.
;
; This is the shader the UI actually needs. VGUI encodes every fill's colour in
; the *vertex* colour and leaves the texture as a white placeholder, so a shader
; that samples the texture and ignores the vertex colour draws every panel,
; every button and every glyph in the same wrong shade.
;
;   location 0  aPosition -> R1
;   location 1  aTexCoord -> R2
;   location 2  aColour   -> R3
; R4 holds the transformed position; the inputs are all still needed when it is
; computed, so it cannot be written in place.
;
; Two exported parameters, so unlike the single-parameter shaders here
; SPI_VS_OUT_CONFIG.VS_EXPORT_COUNT has to be stated: it is the export count
; minus one, and the assembler does not derive it.
;
; See debug_transform.vsh for the DOT4 layout and the rules about which '$'
; directives are worth stating.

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
    4  x: ADD R5.x, C16.x, -R4.w
    5  x: MUL R5.x, R5.x, C16.y
    6  x: MAX R5.x, R5.x, C16.z
    7  z: MIN R2.z, R5.x, 1.0f
02 EXP_DONE: POS0, R4.xyzw
03 EXP: PARAM0, R2.xyzw
04 EXP_DONE: PARAM1, R3.xyzw NO_BARRIER
END_OF_PROGRAM
