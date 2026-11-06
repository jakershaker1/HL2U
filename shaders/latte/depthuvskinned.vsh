; depthuvskinned.vsh - depthuv.vsh with rigid one-bone skinning.
;
; The bone is named by aBoneIndex, an unsigned-normalised byte: times 255 gives
; the index, MOVA_FLOOR puts it in the address register, and the matrix is three
; reads at that address from the row-major table (C64.., C117.., C170..). The
; bone matrix takes the vertex to world space, so the clip position is the
; view-projection alone (C8..C11). See vertexlitskinned.vsh for why it is
; MOVA_FLOOR, why the table is by row, and why AR is written in a group of its
; own - all of it applies here unchanged.
;
; Everything after the position is depthuv.vsh.
;
;   location 0  aPosition  -> R1     R6   world position
;   location 1  aNormal    -> R2     R7   clip position
;   location 2  aTexCoord  -> R3     R8   transformed texcoord
;   location 3  aColour    -> R4     R9   modulation colour
;   location 4  aBoneIndex -> R5     R10  scaled bone index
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

; $SPI_VS_OUT_CONFIG.VS_EXPORT_COUNT = 2
; $NUM_SPI_VS_OUT_ID = 1
; $SPI_VS_OUT_ID[0].SEMANTIC_0 = 0
; $SPI_VS_OUT_ID[0].SEMANTIC_1 = 1
; $SPI_VS_OUT_ID[0].SEMANTIC_2 = 2

00 CALL_FS NO_BARRIER
01 ALU: USES_WATERFALL
    0  x: MUL R10.x, R5.x, (0x437F0000, 255.0f)
    1  x: MOVA_FLOOR R10.x, R10.x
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
    6  x: DOT4 R7.x, R6.x, C8.x
       y: DOT4 ____, R6.y, C8.y
       z: DOT4 ____, R6.z, C8.z
       w: DOT4 ____, R6.w, C8.w
    7  x: DOT4 ____, R6.x, C9.x
       y: DOT4 R7.y, R6.y, C9.y
       z: DOT4 ____, R6.z, C9.z
       w: DOT4 ____, R6.w, C9.w
    8  x: DOT4 ____, R6.x, C10.x
       y: DOT4 ____, R6.y, C10.y
       z: DOT4 R7.z, R6.z, C10.z
       w: DOT4 ____, R6.w, C10.w
    9  x: DOT4 ____, R6.x, C11.x
       y: DOT4 ____, R6.y, C11.y
       z: DOT4 ____, R6.z, C11.z
       w: DOT4 R7.w, R6.w, C11.w
    10 x: DOT4 R8.x, R3.x, C48.x
       y: DOT4 ____, R3.y, C48.y
       z: DOT4 ____, R3.z, C48.z
       w: DOT4 ____, R3.w, C48.w
    11 x: DOT4 ____, R3.x, C49.x
       y: DOT4 R8.y, R3.y, C49.y
       z: DOT4 ____, R3.z, C49.z
       w: DOT4 ____, R3.w, C49.w
    12 z: MOV R8.z, 0.0f
       w: MOV R8.w, 1.0f
    13 x: MOV R9.x, C47.x
       y: MOV R9.y, C47.y
       z: MOV R9.z, C47.z
       w: MOV R9.w, C47.w
02 EXP_DONE: POS0, R7.xyzw
03 EXP: PARAM0, R8.xyzw
04 EXP: PARAM1, R9.xyzw
05 EXP_DONE: PARAM2, R7.xyzw NO_BARRIER
END_OF_PROGRAM
