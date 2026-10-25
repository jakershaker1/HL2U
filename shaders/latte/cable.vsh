; cable.vsh - Cable's vertex half: transform, two texture coordinates, colour.
;
; Valve's cable_vs20.fxc transforms the position, passes both texture
; coordinates and the vertex colour (the rope's "directional light colour",
; the engine's lighting at the node) through, and computes fog. Its tangent
; inputs feed locals that are never read, so they are not fetched here.
;
; Two parameters, packed so the pixel shader gets what it needs in two
; interpolants:
;   PARAM0  (uv0.x, uv0.y, uv1.x, uv1.y)    normal map uv, base texture uv
;   PARAM1  vertex colour
;
; Position goes through cModelViewProj (C4..C7).
;
; The attributes are the lightmapped surface's table (gx2_programcache.cpp
; kAttribsPosUv2Col): the second texcoord set is read from the slot the world
; shader calls the lightmap coordinate.
;
;   location 0  aPosition      -> R1     R5  clip position
;   location 1  aTexCoord      -> R2     R6  packed texcoords
;   location 2  aLightmapCoord -> R3
;   location 3  aColour        -> R4

; $MODE = "UniformRegister"

; $ATTRIB_VARS[0].name = "aPosition"
; $ATTRIB_VARS[0].type = "vec4"
; $ATTRIB_VARS[0].location = 0
; $ATTRIB_VARS[1].name = "aTexCoord"
; $ATTRIB_VARS[1].type = "vec4"
; $ATTRIB_VARS[1].location = 1
; $ATTRIB_VARS[2].name = "aLightmapCoord"
; $ATTRIB_VARS[2].type = "vec4"
; $ATTRIB_VARS[2].location = 2
; $ATTRIB_VARS[3].name = "aColour"
; $ATTRIB_VARS[3].type = "vec4"
; $ATTRIB_VARS[3].location = 3

; $SPI_VS_OUT_CONFIG.VS_EXPORT_COUNT = 1
; $NUM_SPI_VS_OUT_ID = 1
; $SPI_VS_OUT_ID[0].SEMANTIC_0 = 0
; $SPI_VS_OUT_ID[0].SEMANTIC_1 = 1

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
    4  x: MOV R6.x, R2.x
       y: MOV R6.y, R2.y
       z: MOV R6.z, R3.x VEC_120
       w: MOV R6.w, R3.y VEC_120
02 EXP_DONE: POS0, R5.xyzw
03 EXP: PARAM0, R6.xyzw
04 EXP_DONE: PARAM1, R4.xyzw NO_BARRIER
END_OF_PROGRAM
