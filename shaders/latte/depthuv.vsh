; depthuv.vsh - position and base texture coordinate, unskinned.
;
; The vertex half of ShadowBuild, DepthWrite and the colour-depth variant of
; DepthWrite for an unskinned draw. Valve's vertex shaders for them differ only
; in what they hand the pixel shader (unlitgeneric_vs20 for ShadowBuild,
; depthwrite_vs20 for DepthWrite); the work is one transform and one texture
; coordinate transform, so one program serves all three.
;
; Position goes through cModelViewProj (C4..C7). Valve's depthwrite_vs20 takes
; the long way round - cModel[0] then cViewProj - which is the same matrix
; product associated differently; this port's unskinned shaders all use the
; combined one.
;
; The texcoord is transformed as Valve's unlitgeneric_vs20 does:
;   u' = dot( (u, v, 0, 1), C48 )   v' = dot( (u, v, 0, 1), C49 )
; aTexCoord arrives with z = 0 and w = 1 (its attribute mask sets them), so the
; fourth component of each row is the translation. DepthWrite loads the
; identity rows, as Valve passes the coordinate through untransformed.
;
; Fog is not computed. Neither ShadowBuild's nor DepthWrite's pixel shader
; reads it.
;
;   location 0  aPosition -> R1     R5  clip position
;   location 1  aNormal   -> R2     R6  transformed texcoord
;   location 2  aTexCoord -> R3     R7  modulation colour
;   location 3  aColour   -> R4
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

; $SPI_VS_OUT_CONFIG.VS_EXPORT_COUNT = 2
; $NUM_SPI_VS_OUT_ID = 1
; $SPI_VS_OUT_ID[0].SEMANTIC_0 = 0
; $SPI_VS_OUT_ID[0].SEMANTIC_1 = 1
; $SPI_VS_OUT_ID[0].SEMANTIC_2 = 2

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
    4  x: DOT4 R6.x, R3.x, C48.x
       y: DOT4 ____, R3.y, C48.y
       z: DOT4 ____, R3.z, C48.z
       w: DOT4 ____, R3.w, C48.w
    5  x: DOT4 ____, R3.x, C49.x
       y: DOT4 R6.y, R3.y, C49.y
       z: DOT4 ____, R3.z, C49.z
       w: DOT4 ____, R3.w, C49.w
    6  z: MOV R6.z, 0.0f
       w: MOV R6.w, 1.0f
    7  x: MOV R7.x, C47.x
       y: MOV R7.y, C47.y
       z: MOV R7.z, C47.z
       w: MOV R7.w, C47.w
02 EXP_DONE: POS0, R5.xyzw
03 EXP: PARAM0, R6.xyzw
04 EXP: PARAM1, R7.xyzw
05 EXP_DONE: PARAM2, R5.xyzw NO_BARRIER
END_OF_PROGRAM
