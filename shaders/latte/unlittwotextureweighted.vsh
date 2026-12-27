; unlittwotextureweighted.vsh - unlittwotexture.vsh with up to three blended bones.
;
; Blends up to three bone matrices from the row-major palette (C64.., C117..,
; C170..) into R7..R9, transforms aPosition into world space R10, then applies
; view-projection (C8..C11) and transforms both texture coordinate sets.
;
; Attributes:
;   location 0  aPosition   -> R1
;   location 1  aTexCoord   -> R2 (u, v, 0, 1)
;   location 2  aColour     -> R3 (vertex colour, or constant white from attribute fetch)
;   location 3  aBoneIndex  -> R4
;   location 4  aBoneWeight -> R5
;
; $MODE = "UniformRegister"
;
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
; $ATTRIB_VARS[4].name = "aBoneWeight"
; $ATTRIB_VARS[4].type = "vec4"
; $ATTRIB_VARS[4].location = 4
;
; $SPI_VS_OUT_CONFIG.VS_EXPORT_COUNT = 2
; $NUM_SPI_VS_OUT_ID = 1
; $SPI_VS_OUT_ID[0].SEMANTIC_0 = 0
; $SPI_VS_OUT_ID[0].SEMANTIC_1 = 1
; $SPI_VS_OUT_ID[0].SEMANTIC_2 = 2
;
00 CALL_FS NO_BARRIER
01 ALU: USES_WATERFALL
    0  x: MOV R12.x, R5.x
       y: MOV R12.y, R5.y
       z: ADD R12.z, 1.0f, -R5.x
    1  z: ADD R12.z, R12.z, -R5.y
    2  x: MUL R13.x, R4.x, (0x437F0000, 255.0f)
       y: MUL R13.y, R4.y, (0x437F0000, 255.0f)
       z: MUL R13.z, R4.z, (0x437F0000, 255.0f)
    3  x: MIN R13.x, R13.x, (0x42500000, 52.0f)
       y: MIN R13.y, R13.y, (0x42500000, 52.0f)
       z: MIN R13.z, R13.z, (0x42500000, 52.0f)
    4  x: MOVA_FLOOR R22.x, R13.x
    5  x: MUL R7.x, C64[AR.x].x, R12.x
       y: MUL R7.y, C64[AR.x].y, R12.x
       z: MUL R7.z, C64[AR.x].z, R12.x
       w: MUL R7.w, C64[AR.x].w, R12.x
    6  x: MUL R8.x, C117[AR.x].x, R12.x
       y: MUL R8.y, C117[AR.x].y, R12.x
       z: MUL R8.z, C117[AR.x].z, R12.x
       w: MUL R8.w, C117[AR.x].w, R12.x
    7  x: MUL R9.x, C170[AR.x].x, R12.x
       y: MUL R9.y, C170[AR.x].y, R12.x
       z: MUL R9.z, C170[AR.x].z, R12.x
       w: MUL R9.w, C170[AR.x].w, R12.x
    8  x: MOVA_FLOOR R22.x, R13.y
    9  x: MULADD R7.x, C64[AR.x].x, R12.y, R7.x
       y: MULADD R7.y, C64[AR.x].y, R12.y, R7.y
       z: MULADD R7.z, C64[AR.x].z, R12.y, R7.z
       w: MULADD R7.w, C64[AR.x].w, R12.y, R7.w
    10 x: MULADD R8.x, C117[AR.x].x, R12.y, R8.x
       y: MULADD R8.y, C117[AR.x].y, R12.y, R8.y
       z: MULADD R8.z, C117[AR.x].z, R12.y, R8.z
       w: MULADD R8.w, C117[AR.x].w, R12.y, R8.w
    11 x: MULADD R9.x, C170[AR.x].x, R12.y, R9.x
       y: MULADD R9.y, C170[AR.x].y, R12.y, R9.y
       z: MULADD R9.z, C170[AR.x].z, R12.y, R9.z
       w: MULADD R9.w, C170[AR.x].w, R12.y, R9.w
    12 x: MOVA_FLOOR R22.x, R13.z
    13 x: MULADD R7.x, C64[AR.x].x, R12.z, R7.x
       y: MULADD R7.y, C64[AR.x].y, R12.z, R7.y
       z: MULADD R7.z, C64[AR.x].z, R12.z, R7.z
       w: MULADD R7.w, C64[AR.x].w, R12.z, R7.w
    14 x: MULADD R8.x, C117[AR.x].x, R12.z, R8.x
       y: MULADD R8.y, C117[AR.x].y, R12.z, R8.y
       z: MULADD R8.z, C117[AR.x].z, R12.z, R8.z
       w: MULADD R8.w, C117[AR.x].w, R12.z, R8.w
    15 x: MULADD R9.x, C170[AR.x].x, R12.z, R9.x
       y: MULADD R9.y, C170[AR.x].y, R12.z, R9.y
       z: MULADD R9.z, C170[AR.x].z, R12.z, R9.z
       w: MULADD R9.w, C170[AR.x].w, R12.z, R9.w
    16 x: DOT4 R10.x, R1.x, R7.x
       y: DOT4 ____, R1.y, R7.y
       z: DOT4 ____, R1.z, R7.z
       w: DOT4 ____, R1.w, R7.w
    17 x: DOT4 ____, R1.x, R8.x
       y: DOT4 R10.y, R1.y, R8.y
       z: DOT4 ____, R1.z, R8.z
       w: DOT4 ____, R1.w, R8.w
    18 x: DOT4 ____, R1.x, R9.x
       y: DOT4 ____, R1.y, R9.y
       z: DOT4 R10.z, R1.z, R9.z
       w: DOT4 ____, R1.w, R9.w
    19 w: MOV R10.w, 1.0f
    20 x: DOT4 R14.x, R10.x, C8.x
       y: DOT4 ____, R10.y, C8.y
       z: DOT4 ____, R10.z, C8.z
       w: DOT4 ____, R10.w, C8.w
    21 x: DOT4 ____, R10.x, C9.x
       y: DOT4 R14.y, R10.y, C9.y
       z: DOT4 ____, R10.z, C9.z
       w: DOT4 ____, R10.w, C9.w
    22 x: DOT4 ____, R10.x, C10.x
       y: DOT4 ____, R10.y, C10.y
       z: DOT4 R14.z, R10.z, C10.z
       w: DOT4 ____, R10.w, C10.w
    23 x: DOT4 ____, R10.x, C11.x
       y: DOT4 ____, R10.y, C11.y
       z: DOT4 ____, R10.z, C11.z
       w: DOT4 R14.w, R10.w, C11.w
    24 x: DOT4 R15.x, R2.x, C48.x
       y: DOT4 ____, R2.y, C48.y
       z: DOT4 ____, R2.z, C48.z
       w: DOT4 ____, R2.w, C48.w
    25 x: DOT4 ____, R2.x, C49.x
       y: DOT4 R15.y, R2.y, C49.y
       z: DOT4 ____, R2.z, C49.z
       w: DOT4 ____, R2.w, C49.w
    26 x: DOT4 R16.x, R2.x, C50.x
       y: DOT4 ____, R2.y, C50.y
       z: DOT4 ____, R2.z, C50.z
       w: DOT4 ____, R2.w, C50.w
    27 x: DOT4 ____, R2.x, C51.x
       y: DOT4 R16.y, R2.y, C51.y
       z: DOT4 ____, R2.z, C51.z
       w: DOT4 ____, R2.w, C51.w
    28 x: ADD R17.x, C16.x, -R14.w
    29 x: MUL R17.x, R17.x, C16.y
    30 x: MAX R17.x, R17.x, C16.z
    31 z: MIN R15.z, R17.x, 1.0f
       w: MOV R15.w, 1.0f
    32 z: MOV R16.z, 0.0f
       w: MOV R16.w, 1.0f
02 EXP_DONE: POS0, R14.xyzw
03 EXP: PARAM0, R15.xyzw
04 EXP: PARAM1, R16.xyzw
05 EXP_DONE: PARAM2, R3.xyzw NO_BARRIER
END_OF_PROGRAM
