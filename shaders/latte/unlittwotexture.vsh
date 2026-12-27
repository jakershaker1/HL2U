; unlittwotexture.vsh - transform position, two texture coordinate sets, fog and colour.
;
; HL2U: Valve's unlittwotexture_vs20.fxc.
; Two texture coordinate transforms from the same base UV:
;   cBaseTexCoordTransform (C48..C49)
;   cTexture2Transform     (C50..C51)
;
; Attributes:
;   location 0  aPosition -> R1
;   location 1  aTexCoord -> R2 (u, v, 0, 1)
;   location 2  aColour   -> R3 (vertex colour, or constant white from attribute fetch)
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
;
; $SPI_VS_OUT_CONFIG.VS_EXPORT_COUNT = 2
; $NUM_SPI_VS_OUT_ID = 1
; $SPI_VS_OUT_ID[0].SEMANTIC_0 = 0
; $SPI_VS_OUT_ID[0].SEMANTIC_1 = 1
; $SPI_VS_OUT_ID[0].SEMANTIC_2 = 2
;
00 CALL_FS NO_BARRIER
01 ALU:
    0  x: DOT4 R5.x, R1.x, C4.x
       y: DOT4 ____, R1.y, C4.y
       z: DOT4 ____, R1.z, C4.z
       w: DOT4 ____, R1.w, C4.w
    1  x: DOT4 ____, R1.x, C5.x
       y: DOT4 R5.y, R1.y, C5.y
       z: DOT4 ____, R1.z, C5.z
       w: DOT4 ____, R1.w, C5.w
    2  x: DOT4 ____, R1.x, C6.x
       y: DOT4 ____, R1.y, C6.y
       z: DOT4 R5.z, R1.z, C6.z
       w: DOT4 ____, R1.w, C6.w
    3  x: DOT4 ____, R1.x, C7.x
       y: DOT4 ____, R1.y, C7.y
       z: DOT4 ____, R1.z, C7.z
       w: DOT4 R5.w, R1.w, C7.w
    4  x: DOT4 R6.x, R2.x, C48.x
       y: DOT4 ____, R2.y, C48.y
       z: DOT4 ____, R2.z, C48.z
       w: DOT4 ____, R2.w, C48.w
    5  x: DOT4 ____, R2.x, C49.x
       y: DOT4 R6.y, R2.y, C49.y
       z: DOT4 ____, R2.z, C49.z
       w: DOT4 ____, R2.w, C49.w
    6  x: DOT4 R7.x, R2.x, C50.x
       y: DOT4 ____, R2.y, C50.y
       z: DOT4 ____, R2.z, C50.z
       w: DOT4 ____, R2.w, C50.w
    7  x: DOT4 ____, R2.x, C51.x
       y: DOT4 R7.y, R2.y, C51.y
       z: DOT4 ____, R2.z, C51.z
       w: DOT4 ____, R2.w, C51.w
    8  x: ADD R8.x, C16.x, -R5.w
    9  x: MUL R8.x, R8.x, C16.y
    10 x: MAX R8.x, R8.x, C16.z
    11 z: MIN R6.z, R8.x, 1.0f
       w: MOV R6.w, 1.0f
    12 z: MOV R7.z, 0.0f
       w: MOV R7.w, 1.0f
02 EXP_DONE: POS0, R5.xyzw
03 EXP: PARAM0, R6.xyzw
04 EXP: PARAM1, R7.xyzw
05 EXP_DONE: PARAM2, R3.xyzw NO_BARRIER
END_OF_PROGRAM
