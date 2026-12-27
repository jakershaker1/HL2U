; tex_vertexcolorskinned.vsh - tex_vertexcolor.vsh with rigid one-bone skinning.
;
; For UnlitGeneric (TexturedWiiU) on skinned models ($model 1). Pairs with
; sprite.psh. Skins aPosition by bone index aBoneIndex into world space R6 and
; transforms by cViewProj (C8..C11).
;
;   location 0  aPosition  -> R1
;   location 1  aTexCoord  -> R2
;   location 2  aColour    -> R3
;   location 3  aBoneIndex -> R4
;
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
; $ATTRIB_VARS[3].name = "aBoneIndex"
; $ATTRIB_VARS[3].type = "vec4"
; $ATTRIB_VARS[3].location = 3

; $SPI_VS_OUT_CONFIG.VS_EXPORT_COUNT = 1
; $NUM_SPI_VS_OUT_ID = 1
; $SPI_VS_OUT_ID[0].SEMANTIC_0 = 0
; $SPI_VS_OUT_ID[0].SEMANTIC_1 = 1

00 CALL_FS NO_BARRIER
01 ALU: USES_WATERFALL
    0  x: MUL R8.x, R4.x, (0x437F0000, 255.0f)
    1  x: MOVA_FLOOR R8.x, R8.x
    2  x: DOT4 R6.x, R1.x, C64[AR.x].x
       y: DOT4 ____, R1.y, C64[AR.x].y
       z: DOT4 ____, R1.z, C64[AR.x].z
       w: DOT4 ____, R1.w, C64[AR.x].w
    3  x: DOT4 ____, R1.x, C117[AR.x].x
       y: DOT4 R6.y, R1.y, C117[AR.x].y
       z: DOT4 ____, R1.z, C117[AR.x].z
       w: DOT4 ____, R1.w, C117[AR.x].w
    4  x: DOT4 ____, R1.x, C170[AR.x].x
       y: DOT4 ____, R1.y, C170[AR.x].y
       z: DOT4 R6.z, R1.z, C170[AR.x].z
       w: DOT4 ____, R1.w, C170[AR.x].w
    5  w: MOV R6.w, 1.0f
    6  x: DOT4 R5.x, R6.x, C8.x
       y: DOT4 ____, R6.y, C8.y
       z: DOT4 ____, R6.z, C8.z
       w: DOT4 ____, R6.w, C8.w
    7  x: DOT4 ____, R6.x, C9.x
       y: DOT4 R5.y, R6.y, C9.y
       z: DOT4 ____, R6.z, C9.z
       w: DOT4 ____, R6.w, C9.w
    8  x: DOT4 ____, R6.x, C10.x
       y: DOT4 ____, R6.y, C10.y
       z: DOT4 R5.z, R6.z, C10.z
       w: DOT4 ____, R6.w, C10.w
    9  x: DOT4 ____, R6.x, C11.x
       y: DOT4 ____, R6.y, C11.y
       z: DOT4 ____, R6.z, C11.z
       w: DOT4 R5.w, R6.w, C11.w
    10 x: ADD R7.x, C16.x, -R5.w
    11 x: MUL R7.x, R7.x, C16.y
    12 x: MAX R7.x, R7.x, C16.z
    13 z: MIN R2.z, R7.x, 1.0f
02 EXP_DONE: POS0, R5.xyzw
03 EXP: PARAM0, R2.xyzw
04 EXP_DONE: PARAM1, R3.xyzw NO_BARRIER
END_OF_PROGRAM
