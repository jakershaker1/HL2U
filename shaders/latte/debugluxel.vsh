; debugluxel.vsh - DebugLuxels' vertex half: the lightmap coordinate, scaled.
;
; Valve's debugluxel_vs20.fxc. mat_luxels draws every world surface with a
; checkerboard texture addressed by the surface's *lightmap* coordinates,
; scaled by the lightmap page's dimensions, so each checker square is one
; luxel. The base texture coordinate is not used for anything.
;
;   uv' = ( dot( lightmapCoord.xy, C48.xy ) + C48.w,
;           dot( lightmapCoord.xy, C49.xy ) + C49.w )
;
; DOT4 against (u, v, 0, 1) is the same expression: aLightmapCoord arrives
; with z = 0 and w = 1. DebugLuxels sets C48/C49 to (scaleX, 0, 0, 0) and
; (0, scaleY, 0, 0).
;
; The colour is exported as constant white so that this pairs with
; tex_vertexcolor.psh (texel times colour), which is then exactly Valve's
; plain texel output.
;
; Position goes through cModelViewProj (C4..C7). Valve skins (cViewProj of a
; bone-transformed position) when HW skinning is on; this is the world-surface
; case, which is what the cvar exists for.
;
; Attributes are the lightmapped surface's (gx2_programcache.cpp
; kAttribsPosUv2Col):
;   location 0  aPosition      -> R1     R5  clip position
;   location 1  aTexCoord      -> R2     R6  scaled lightmap coordinate
;   location 2  aLightmapCoord -> R3     R7  white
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
    7  x: MOV R7.x, 1.0f
       y: MOV R7.y, 1.0f
       z: MOV R7.z, 1.0f
       w: MOV R7.w, 1.0f
02 EXP_DONE: POS0, R5.xyzw
03 EXP: PARAM0, R6.xyzw
04 EXP_DONE: PARAM1, R7.xyzw NO_BARRIER
END_OF_PROGRAM
