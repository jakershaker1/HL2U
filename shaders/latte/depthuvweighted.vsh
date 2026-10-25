; depthuvweighted.vsh - depthuv.vsh with up to three blended bones.
;
; The matrix blend and the bone-index clamp are vertexlitweighted.vsh's, group
; for group; read it for why the third weight is derived, why the matrices are
; blended before the transform, and why the index is clamped to 52. Then the
; blended matrix takes the position to world space and the view-projection
; (C8..C11) to clip space, and the texture coordinate and modulation colour are
; depthuv.vsh's. The normal is not transformed - nothing downstream reads one.
;
; The 128-slot ALU clause limit that forced vertexlitweighted.vsh into two
; clauses is not reached here: this is a third of that program.
;
;   location 0  aPosition   -> R1     R7..R9  blended matrix rows
;   location 1  aNormal     -> R2     R10 world position, R12 weights
;   location 2  aTexCoord   -> R3     R13 scaled bone indices, R14 clip
;   location 3  aColour     -> R4     R15 transformed texcoord
;   location 4  aBoneIndex  -> R5     R16 modulation colour, R22 MOVA scratch
;   location 5  aBoneWeight -> R6
;
; Exports, for the three pixel halves that pair with it (shadowbuild.psh,
; depthwrite.psh, depthwrite_color.psh):
;   PARAM0  base texture coordinate through the C48/C49 transform
;   PARAM1  cModulationColor (C47)
;   PARAM2  the clip-space position, for the colour-depth variant's w
; A pixel shader names only the semantics it reads, so none of them pays for
; the others. The attributes are declared in full even though only position,
; texcoord and (for skinning) bone data are read: a program's attribute table
; has to name every stream the fetch shader is built from, and sharing the
; model shader's table (gx2_programcache.cpp) is what lets these reuse it.

; $MODE = "UniformRegister"

; $ATTRIB_VARS[0].name = "aPosition"
; $ATTRIB_VARS[0].type = "vec4"
; $ATTRIB_VARS[0].location = 0
; $ATTRIB_VARS[1].name = "aNormal"
; $ATTRIB_VARS[1].type = "vec4"
; $ATTRIB_VARS[1].location = 1
; $ATTRIB_VARS[2].name = "aTexCoord"
; $ATTRIB_VARS[2].type = "vec4"
; $ATTRIB_VARS[2].location = 2
; $ATTRIB_VARS[3].name = "aColour"
; $ATTRIB_VARS[3].type = "vec4"
; $ATTRIB_VARS[3].location = 3
; $ATTRIB_VARS[4].name = "aBoneIndex"
; $ATTRIB_VARS[4].type = "vec4"
; $ATTRIB_VARS[4].location = 4
; $ATTRIB_VARS[5].name = "aBoneWeight"
; $ATTRIB_VARS[5].type = "vec4"
; $ATTRIB_VARS[5].location = 5

; $SPI_VS_OUT_CONFIG.VS_EXPORT_COUNT = 2
; $NUM_SPI_VS_OUT_ID = 1
; $SPI_VS_OUT_ID[0].SEMANTIC_0 = 0
; $SPI_VS_OUT_ID[0].SEMANTIC_1 = 1
; $SPI_VS_OUT_ID[0].SEMANTIC_2 = 2

00 CALL_FS NO_BARRIER
01 ALU: USES_WATERFALL
    0  x: MOV R12.x, R6.x
       y: MOV R12.y, R6.y
       z: ADD R12.z, 1.0f, -R6.x
    1  z: ADD R12.z, R12.z, -R6.y
    2  x: MUL R13.x, R5.x, (0x437F0000, 255.0f)
       y: MUL R13.y, R5.y, (0x437F0000, 255.0f)
       z: MUL R13.z, R5.z, (0x437F0000, 255.0f)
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
    24 x: DOT4 R15.x, R3.x, C48.x
       y: DOT4 ____, R3.y, C48.y
       z: DOT4 ____, R3.z, C48.z
       w: DOT4 ____, R3.w, C48.w
    25 x: DOT4 ____, R3.x, C49.x
       y: DOT4 R15.y, R3.y, C49.y
       z: DOT4 ____, R3.z, C49.z
       w: DOT4 ____, R3.w, C49.w
    26 z: MOV R15.z, 0.0f
       w: MOV R15.w, 1.0f
    27 x: MOV R16.x, C47.x
       y: MOV R16.y, C47.y
       z: MOV R16.z, C47.z
       w: MOV R16.w, C47.w
02 EXP_DONE: POS0, R14.xyzw
03 EXP: PARAM0, R15.xyzw
04 EXP: PARAM1, R16.xyzw
05 EXP_DONE: PARAM2, R14.xyzw NO_BARRIER
END_OF_PROGRAM
