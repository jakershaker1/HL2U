; shatteredglass.vsh - Valve's ShatteredGlass_vs20.fxc.
;
; Inputs:
;   location 0  aPosition       -> R1 (x, y, z, 1)
;   location 1  aNormal         -> R2 (nx, ny, nz, 0)
;   location 2  aTexCoord0      -> R3 (u0, v0, 0, 1) - pane/edge cutout UV
;   location 3  aLightmapCoord  -> R4 (u1, v1, 0, 1) - brush lightmap UV
;   location 4  aDetailCoord    -> R5 (u2, v2, 0, 1) - brush surface cracked-glass UV
;   location 5  aColour         -> R6 (r, g, b, a)   - vertex colour or white from fetch
;
; Constants:
;   C2       cEyePos
;   C4..C7   cModelViewProj
;   C16      cFogParams
;   C48..C49 cBaseTexCoordTransform
;   C50..C51 cDetailTexCoordTransform
;   C58..C60 cModel[0]
;
; Outputs:
;   POS0     clip-space position
;   PARAM0   (baseTexCoord.xy, detailTexCoord.xy)
;   PARAM1   (lightmapTexCoord.xy, fogFactor, 1.0)
;   PARAM2   vertexColor.xyzw
;   PARAM3   worldVertToEyeVector.xyz0
;   PARAM4   worldNormal.xyz0

; $MODE = "UniformRegister"

; $ATTRIB_VARS[0].name = "aPosition"
; $ATTRIB_VARS[0].type = "vec4"
; $ATTRIB_VARS[0].location = 0
; $ATTRIB_VARS[1].name = "aNormal"
; $ATTRIB_VARS[1].type = "vec4"
; $ATTRIB_VARS[1].location = 1
; $ATTRIB_VARS[2].name = "aTexCoord0"
; $ATTRIB_VARS[2].type = "vec4"
; $ATTRIB_VARS[2].location = 2
; $ATTRIB_VARS[3].name = "aLightmapCoord"
; $ATTRIB_VARS[3].type = "vec4"
; $ATTRIB_VARS[3].location = 3
; $ATTRIB_VARS[4].name = "aDetailCoord"
; $ATTRIB_VARS[4].type = "vec4"
; $ATTRIB_VARS[4].location = 4
; $ATTRIB_VARS[5].name = "aColour"
; $ATTRIB_VARS[5].type = "vec4"
; $ATTRIB_VARS[5].location = 5

; $SPI_VS_OUT_CONFIG.VS_EXPORT_COUNT = 4
; $NUM_SPI_VS_OUT_ID = 2
; $SPI_VS_OUT_ID[0].SEMANTIC_0 = 0
; $SPI_VS_OUT_ID[0].SEMANTIC_1 = 1
; $SPI_VS_OUT_ID[0].SEMANTIC_2 = 2
; $SPI_VS_OUT_ID[0].SEMANTIC_3 = 3
; $SPI_VS_OUT_ID[1].SEMANTIC_0 = 4

00 CALL_FS NO_BARRIER
01 ALU:
    0  x: DOT4 R7.x, R1.x, C4.x
       y: DOT4 ____, R1.y, C4.y
       z: DOT4 ____, R1.z, C4.z
       w: DOT4 ____, R1.w, C4.w
    1  x: DOT4 ____, R1.x, C5.x
       y: DOT4 R7.y, R1.y, C5.y
       z: DOT4 ____, R1.z, C5.z
       w: DOT4 ____, R1.w, C5.w
    2  x: DOT4 ____, R1.x, C6.x
       y: DOT4 ____, R1.y, C6.y
       z: DOT4 R7.z, R1.z, C6.z
       w: DOT4 ____, R1.w, C6.w
    3  x: DOT4 ____, R1.x, C7.x
       y: DOT4 ____, R1.y, C7.y
       z: DOT4 ____, R1.z, C7.z
       w: DOT4 R7.w, R1.w, C7.w
    4  x: DOT4 R8.x, R1.x, C58.x
       y: DOT4 ____, R1.y, C58.y
       z: DOT4 ____, R1.z, C58.z
       w: DOT4 ____, R1.w, C58.w
    5  x: DOT4 ____, R1.x, C59.x
       y: DOT4 R8.y, R1.y, C59.y
       z: DOT4 ____, R1.z, C59.z
       w: DOT4 ____, R1.w, C59.w
    6  x: DOT4 ____, R1.x, C60.x
       y: DOT4 ____, R1.y, C60.y
       z: DOT4 R8.z, R1.z, C60.z
       w: DOT4 ____, R1.w, C60.w
    7  x: ADD R9.x, C2.x, -R8.x
       y: ADD R9.y, C2.y, -R8.y
       z: ADD R9.z, C2.z, -R8.z
       w: MOV R9.w, 0.0f
    8  x: DOT4 R10.x, R2.x, C58.x
       y: DOT4 ____, R2.y, C58.y
       z: DOT4 ____, R2.z, C58.z
       w: DOT4 ____, R2.w, C58.w
    9  x: DOT4 ____, R2.x, C59.x
       y: DOT4 R10.y, R2.y, C59.y
       z: DOT4 ____, R2.z, C59.z
       w: DOT4 ____, R2.w, C59.w
    10 x: DOT4 ____, R2.x, C60.x
       y: DOT4 ____, R2.y, C60.y
       z: DOT4 R10.z, R2.z, C60.z
       w: DOT4 ____, R2.w, C60.w
    11 w: MOV R10.w, 0.0f
    12 x: DOT4 R11.x, R3.x, C48.x
       y: DOT4 ____, R3.y, C48.y
       z: DOT4 ____, R3.z, C48.z
       w: DOT4 ____, R3.w, C48.w
    13 x: DOT4 ____, R3.x, C49.x
       y: DOT4 R11.y, R3.y, C49.y
       z: DOT4 ____, R3.z, C49.z
       w: DOT4 ____, R3.w, C49.w
    14 x: DOT4 ____, R5.x, C50.x
       y: DOT4 ____, R5.y, C50.y
       z: DOT4 R11.z, R5.z, C50.z
       w: DOT4 ____, R5.w, C50.w
    15 x: DOT4 ____, R5.x, C51.x
       y: DOT4 ____, R5.y, C51.y
       z: DOT4 ____, R5.z, C51.z
       w: DOT4 R11.w, R5.w, C51.w
    16 x: ADD R12.x, C16.x, -R7.w
    17 x: MUL R12.x, R12.x, C16.y
    18 x: MAX R12.x, R12.x, C16.z
    19 z: MIN R4.z, R12.x, 1.0f
       w: MOV R4.w, 1.0f
02 EXP_DONE: POS0, R7.xyzw
03 EXP: PARAM0, R11.xyzw
04 EXP: PARAM1, R4.xyzw
05 EXP: PARAM2, R6.xyzw
06 EXP: PARAM3, R9.xyzw
07 EXP_DONE: PARAM4, R10.xyzw NO_BARRIER
END_OF_PROGRAM
