; windowimposter.vsh - WindowImposter's vertex half: clip position, and the
; world-space direction from the eye to the vertex.
;
; Valve's windowimposter_vs20 (stdshaders/windowimposter_dx90.cpp) takes only
; a position, transforms it, and hands the pixel shader the vector from the
; eye to the point so a cubemap can be looked up with it. A window imposter is
; a flat quad standing in for an interior: what shows through it is the
; cubemap in the direction the eye is looking at that point, as if the room
; were infinitely far away. There is no parallax correction and no normal.
;
;   dir = worldPos - cameraPos
;
; worldPos is the object position through the model matrix (C58..C60, three
; rows - the same constants vertexlitenvmap.vsh reads); cameraPos is C2
; (VERTEX_SHADER_CAMERA_POS). Both are committed by the backend on every draw.
; A brush face is already in world space, where the model matrix is identity.
;
; One interpolant: PARAM0 = dir. Valve also computes fog in the vertex shader;
; this port has none for this shader.
;
;   location 0  aPosition -> R1
;   R5  clip position    R6  world position    R7  direction + fog
;   R8  fog scratch

; $MODE = "UniformRegister"

; $ATTRIB_VARS[0].name = "aPosition"
; $ATTRIB_VARS[0].type = "vec4"
; $ATTRIB_VARS[0].location = 0

; $NUM_SPI_VS_OUT_ID = 1
; $SPI_VS_OUT_ID[0].SEMANTIC_0 = 0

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
    4  x: DOT4 R6.x, R1.x, C58.x
       y: DOT4 ____, R1.y, C58.y
       z: DOT4 ____, R1.z, C58.z
       w: DOT4 ____, R1.w, C58.w
    5  x: DOT4 ____, R1.x, C59.x
       y: DOT4 R6.y, R1.y, C59.y
       z: DOT4 ____, R1.z, C59.z
       w: DOT4 ____, R1.w, C59.w
    6  x: DOT4 ____, R1.x, C60.x
       y: DOT4 ____, R1.y, C60.y
       z: DOT4 R6.z, R1.z, C60.z
       w: DOT4 ____, R1.w, C60.w
    7  x: ADD R7.x, R6.x, -C2.x
       y: ADD R7.y, R6.y, -C2.y
       z: ADD R7.z, R6.z, -C2.z
    8  w: ADD R8.w, C16.x, -R5.w
    9  w: MUL R8.w, R8.w, C16.y
    10 w: MAX R8.w, R8.w, C16.z
    11 w: MIN R7.w, R8.w, 1.0f
02 EXP_DONE: POS0, R5.xyzw
03 EXP_DONE: PARAM0, R7.xyzw NO_BARRIER
END_OF_PROGRAM
