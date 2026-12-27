; unlittwotextureskinned.vsh - unlittwotexture.vsh with rigid one-bone skinning.
;
; The bone is named by aBoneIndex, an unsigned-normalised byte: times 255 gives
; the index, MOVA_FLOOR puts it in the address register, and the matrix is three
; reads at that address from the row-major table (C64.., C117.., C170..). The
; bone matrix takes the vertex to world space, so the clip position is the
; view-projection alone (C8..C11).
;
; Attributes:
;   location 0  aPosition  -> R1
;   location 1  aTexCoord  -> R2 (u, v, 0, 1)
;   location 2  aColour    -> R3 (vertex colour, or constant white from attribute fetch)
;   location 3  aBoneIndex -> R4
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
;
; $SPI_VS_OUT_CONFIG.VS_EXPORT_COUNT = 2
; $NUM_SPI_VS_OUT_ID = 1
; $SPI_VS_OUT_ID[0].SEMANTIC_0 = 0
; $SPI_VS_OUT_ID[0].SEMANTIC_1 = 1
; $SPI_VS_OUT_ID[0].SEMANTIC_2 = 2
;
00 CALL_FS NO_BARRIER
01 ALU: USES_WATERFALL
    0  x: MUL R9.x, R4.x, (0x437F0000, 255.0f)
    1  x: MOVA_FLOOR R9.x, R9.x
    2  x: DOT4 R10.x, R1.x, C64[AR.x].x
       y: DOT4 ____, R1.y, C64[AR.x].y
       z: DOT4 ____, R1.z, C64[AR.x].z
       w: DOT4 ____, R1.w, C64[AR.x].w
    3  x: DOT4 ____, R1.x, C117[AR.x].x
       y: DOT4 R10.y, R1.y, C117[AR.x].y
       z: DOT4 ____, R1.z, C117[AR.x].z
       w: DOT4 ____, R1.w, C117[AR.x].w
    4  x: DOT4 ____, R1.x, C170[AR.x].x
       y: DOT4 ____, R1.y, C170[AR.x].y
       z: DOT4 R10.z, R1.z, C170[AR.x].z
       w: DOT4 ____, R1.w, C170[AR.x].w
    5  w: MOV R10.w, 1.0f
    6  x: DOT4 R5.x, R10.x, C8.x
       y: DOT4 ____, R10.y, C8.y
       z: DOT4 ____, R10.z, C8.z
       w: DOT4 ____, R10.w, C8.w
    7  x: DOT4 ____, R10.x, C9.x
       y: DOT4 R5.y, R10.y, C9.y
       z: DOT4 ____, R10.z, C9.z
       w: DOT4 ____, R10.w, C9.w
    8  x: DOT4 ____, R10.x, C10.x
       y: DOT4 ____, R10.y, C10.y
       z: DOT4 R5.z, R10.z, C10.z
       w: DOT4 ____, R10.w, C10.w
    9  x: DOT4 ____, R10.x, C11.x
       y: DOT4 ____, R10.y, C11.y
       z: DOT4 ____, R10.z, C11.z
       w: DOT4 R5.w, R10.w, C11.w
    10 x: DOT4 R6.x, R2.x, C48.x
       y: DOT4 ____, R2.y, C48.y
       z: DOT4 ____, R2.z, C48.z
       w: DOT4 ____, R2.w, C48.w
    11 x: DOT4 ____, R2.x, C49.x
       y: DOT4 R6.y, R2.y, C49.y
       z: DOT4 ____, R2.z, C49.z
       w: DOT4 ____, R2.w, C49.w
    12 x: DOT4 R7.x, R2.x, C50.x
       y: DOT4 ____, R2.y, C50.y
       z: DOT4 ____, R2.z, C50.z
       w: DOT4 ____, R2.w, C50.w
    13 x: DOT4 ____, R2.x, C51.x
       y: DOT4 R7.y, R2.y, C51.y
       z: DOT4 ____, R2.z, C51.z
       w: DOT4 ____, R2.w, C51.w
    14 x: ADD R8.x, C16.x, -R5.w
    15 x: MUL R8.x, R8.x, C16.y
    16 x: MAX R8.x, R8.x, C16.z
    17 z: MIN R6.z, R8.x, 1.0f
       w: MOV R6.w, 1.0f
    18 z: MOV R7.z, 0.0f
       w: MOV R7.w, 1.0f
02 EXP_DONE: POS0, R5.xyzw
03 EXP: PARAM0, R6.xyzw
04 EXP: PARAM1, R7.xyzw
05 EXP_DONE: PARAM2, R3.xyzw NO_BARRIER
END_OF_PROGRAM
