; particlesphere.vsh - ParticleSphere's vertex half: a light vector in the particle's frame.
;
; Valve's particlesphere_vs20.fxc. env_smokestack's billboards are lit by one
; directional light as if each were a sphere seen from the camera: the sphere
; map (a normal map) is in the particle's own frame, so the light direction is
; rotated into it. The frame is built from the particle's position relative to
; the eye (the particles are already in view-aligned space, so the position is
; the direction to the camera):
;
;   forward = normalize( (x, y, -z, 1) )            a four-vector, w included
;   up      = normalize( (0, forward.z, -forward.y, forward.w) )
;   right   = cross-product-like( up, forward )
;   light   = right * toLight.x + up * toLight.y + forward * toLight.z
;
; The w terms matter only through the normalisations and the squared length
; (Valve normalises float4s), so they are carried. The light direction goes out
; scaled to 0..1; the light colour is C49 scaled by min( C50 / |light|^2, 1 )
; (a falloff with distance), and the ambient colour and alpha pass through.
;
; Constants: C48 light position, C49 light colour (0..1), C50 intensity scale.
; Position goes through cModelViewProj (C4..C7). No fog, no depth feathering.
;
;   PARAM0 bump texcoord   PARAM1 light direction (0..1)
;   PARAM2 light colour * falloff, ambient alpha   PARAM3 ambient colour
;   location 0 aPosition  location 1 aTexCoord  location 2 aColour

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

; $SPI_VS_OUT_CONFIG.VS_EXPORT_COUNT = 3
; $NUM_SPI_VS_OUT_ID = 1
; $SPI_VS_OUT_ID[0].SEMANTIC_0 = 0
; $SPI_VS_OUT_ID[0].SEMANTIC_1 = 1
; $SPI_VS_OUT_ID[0].SEMANTIC_2 = 2
; $SPI_VS_OUT_ID[0].SEMANTIC_3 = 3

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
    4  x: MOV R6.x, R1.x
       y: MOV R6.y, R1.y
       z: MOV R6.z, -R1.z
       w: MOV R6.w, 1.0f
    5  x: DOT4 R7.x, R6.x, R6.x
       y: DOT4 ____, R6.y, R6.y
       z: DOT4 ____, R6.z, R6.z
       w: DOT4 ____, R6.w, R6.w
    6  t: RECIPSQRT_IEEE R7.y, R7.x
    7  x: MUL R6.x, R6.x, R7.y
       y: MUL R6.y, R6.y, R7.y
       z: MUL R6.z, R6.z, R7.y
       w: MUL R6.w, R6.w, R7.y
    8  x: MOV R8.x, 0.0f
       y: MOV R8.y, R6.z
       z: MOV R8.z, -R6.y
       w: MOV R8.w, R6.w
    9  x: DOT4 R9.x, R8.x, R8.x
       y: DOT4 ____, R8.y, R8.y
       z: DOT4 ____, R8.z, R8.z
       w: DOT4 ____, R8.w, R8.w
    10 t: RECIPSQRT_IEEE R9.y, R9.x
    11 x: MUL R8.x, R8.x, R9.y
       y: MUL R8.y, R8.y, R9.y
       z: MUL R8.z, R8.z, R9.y
       w: MUL R8.w, R8.w, R9.y
    12 x: MUL R10.x, R8.y, R6.z
       y: MUL R10.y, R8.z, R6.x
       z: MUL R10.z, R8.x, R6.y
       w: MOV R10.w, 0.0f
    13 x: MULADD R10.x, -R8.z, R6.y, R10.x
       y: MULADD R10.y, -R8.x, R6.z, R10.y
       z: MULADD R10.z, -R8.y, R6.x, R10.z
    14 x: ADD R11.x, C48.x, -R1.x
       y: ADD R11.y, C48.y, -R1.y
       z: ADD R11.z, C48.z, -R1.z
    15 x: MUL R12.x, R10.x, R11.x
       y: MUL R12.y, R10.y, R11.x
       z: MUL R12.z, R10.z, R11.x
       w: MUL R12.w, R10.w, R11.x
    16 x: MULADD R12.x, R8.x, R11.y, R12.x
       y: MULADD R12.y, R8.y, R11.y, R12.y
       z: MULADD R12.z, R8.z, R11.y, R12.z
       w: MULADD R12.w, R8.w, R11.y, R12.w
    17 x: MULADD R12.x, R6.x, R11.z, R12.x
       y: MULADD R12.y, R6.y, R11.z, R12.y
       z: MULADD R12.z, R6.z, R11.z, R12.z
       w: MULADD R12.w, R6.w, R11.z, R12.w
    18 x: DOT4 R13.x, R12.x, R12.x
       y: DOT4 ____, R12.y, R12.y
       z: DOT4 ____, R12.z, R12.z
       w: DOT4 ____, R12.w, R12.w
    19 t: RECIPSQRT_IEEE R13.y, R13.x
    20 x: MUL R14.x, R12.x, R13.y
       y: MUL R14.y, R12.y, R13.y
       z: MUL R14.z, R12.z, R13.y
       w: MOV R14.w, 0.0f
    21 x: ADD R14.x, R14.x, 1.0f
       y: ADD R14.y, R14.y, 1.0f
       z: ADD R14.z, R14.z, 1.0f
    22 x: MUL R14.x, R14.x, 0.5f
       y: MUL R14.y, R14.y, 0.5f
       z: MUL R14.z, R14.z, 0.5f
    23 t: RECIP_IEEE R15.x, R13.x
    24 y: MUL R15.y, C50.x, R15.x
    25 z: MIN R15.z, R15.y, 1.0f
    26 x: MUL R16.x, C49.x, R15.z
       y: MUL R16.y, C49.y, R15.z
       z: MUL R16.z, C49.z, R15.z
       w: MOV R16.w, R3.w
02 EXP_DONE: POS0, R5.xyzw
03 EXP: PARAM0, R2.xyzw
04 EXP: PARAM1, R14.xyzw
05 EXP: PARAM2, R16.xyzw
06 EXP_DONE: PARAM3, R3.xyzw NO_BARRIER
END_OF_PROGRAM
