; spritecard1.vsh - SpriteCard's vertex half, cards turning about z (ORIENTATION 1).
;
; Valve's spritecard_vs20.fxc (spritecard_vsxx.fxc), term for term. A particle
; is a quad whose four vertices carry the same centre, colour and sprite-sheet
; frame bounds; the corner id (texcoord 3) says which corner each is, and this
; shader expands the card around the centre in view space, fades and culls it by
; size and distance, and picks the frame's texture coordinates by corner.
;
; Per vertex it reads (the layout is gx2_mesh.h's overlaid texcoord slots):
;   aColour  tint
;   aTC0     frame 0 bounds (u1, v1, u0, v0)     aTC1  frame 1 bounds
;   aTC2     (frame blend, rotation, radius, yaw)
;   aTC3     corner id, (0,0) (1,0) (1,1) (0,1)
;   aTC4     texture 2 bounds ($addbasetexture2)
;
; Sine and cosine take radians reduced to [-pi, pi] on this hardware, so each
; angle goes through x/2pi + 0.5, fract, *2pi - pi first. Valve's branches are
; selects: the near fade is 1 - clamp( max(rad - start*l, 0) / ((end-start)*l) )
; with the card culled once that passes 1, the far fade likewise, and
; ORIENTATION 1's "l > rad/2" is SETGT.
;
; ORIENTATION 1 offsets it in world space about the up axis, fading as the camera nears.
;
; Constants: C2 eye position, C58..C60 model matrix, C48..C50 model-view,
; C51..C54 projection, C4..C7 model-view-projection, C8..C11 view-projection,
; C55 (zoom start, zoom end) for the second sequence, C56 (min size, max size,
; start fade size, end fade size), C57 (far fade start, far fade factor).
;
; Differences from Valve: no fog and no screen position for depth feathering
; (that needs the full-frame depth texture, which Valve also gates on pixel
; shader 2b; this backend reports 2.0 and so does not feather), and the vertex
; colour is not converted to linear - the pixel shader folds the framebuffer's
; encoding into its scales instead (see the spritecard_*.psh header).
;
; Outputs (the pixel shaders read what they need):
;   PARAM0  (frame 0 uv, frame 1 uv)
;   PARAM1  tint, faded
;   PARAM2  (frame blend, second sequence blend, texture 2 uv)

; $MODE = "UniformRegister"

; $ATTRIB_VARS[0].name = "aPosition"
; $ATTRIB_VARS[0].type = "vec4"
; $ATTRIB_VARS[0].location = 0
; $ATTRIB_VARS[1].name = "aColour"
; $ATTRIB_VARS[1].type = "vec4"
; $ATTRIB_VARS[1].location = 1
; $ATTRIB_VARS[2].name = "aTC0"
; $ATTRIB_VARS[2].type = "vec4"
; $ATTRIB_VARS[2].location = 2
; $ATTRIB_VARS[3].name = "aTC1"
; $ATTRIB_VARS[3].type = "vec4"
; $ATTRIB_VARS[3].location = 3
; $ATTRIB_VARS[4].name = "aTC2"
; $ATTRIB_VARS[4].type = "vec4"
; $ATTRIB_VARS[4].location = 4
; $ATTRIB_VARS[5].name = "aTC3"
; $ATTRIB_VARS[5].type = "vec4"
; $ATTRIB_VARS[5].location = 5
; $ATTRIB_VARS[6].name = "aTC4"
; $ATTRIB_VARS[6].type = "vec4"
; $ATTRIB_VARS[6].location = 6

; $SPI_VS_OUT_CONFIG.VS_EXPORT_COUNT = 2
; $NUM_SPI_VS_OUT_ID = 1
; $SPI_VS_OUT_ID[0].SEMANTIC_0 = 0
; $SPI_VS_OUT_ID[0].SEMANTIC_1 = 1
; $SPI_VS_OUT_ID[0].SEMANTIC_2 = 2

00 CALL_FS NO_BARRIER
01 ALU:
    0  x: DOT4 R10.x, R1.x, C58.x
       y: DOT4 ____, R1.y, C58.y
       z: DOT4 ____, R1.z, C58.z
       w: DOT4 ____, R1.w, C58.w
    1  x: DOT4 ____, R1.x, C59.x
       y: DOT4 R10.y, R1.y, C59.y
       z: DOT4 ____, R1.z, C59.z
       w: DOT4 ____, R1.w, C59.w
    2  x: DOT4 ____, R1.x, C60.x
       y: DOT4 ____, R1.y, C60.y
       z: DOT4 R10.z, R1.z, C60.z
       w: DOT4 ____, R1.w, C60.w
    3  x: MOV R10.w, 1.0f
    4  x: ADD R11.x, R10.x, -C2.x
       y: ADD R11.y, R10.y, -C2.y
       z: ADD R11.z, R10.z, -C2.z
       w: MOV R11.w, 0.0f
    5  x: DOT4 R12.x, R11.x, R11.x
       y: DOT4 ____, R11.y, R11.y
       z: DOT4 ____, R11.z, R11.z
       w: DOT4 ____, R11.w, R11.w
    6  t: SQRT_IEEE R12.y, R12.x
    7  x: MULADD R13.x, R5.y, (0x3E22F983, 0.1591549430919f), 0.5f
       y: MULADD R13.y, R5.w, (0x3E22F983, 0.1591549430919f), 0.5f
    8  x: FRACT R13.x, R13.x
       y: FRACT R13.y, R13.y
    9  x: MULADD R13.x, R13.x, (0x40C90FDB, 6.28318530717959f), (0xC0490FDB, -3.14159265358979f)
       y: MULADD R13.y, R13.y, (0x40C90FDB, 6.28318530717959f), (0xC0490FDB, -3.14159265358979f)
    10 t: SIN R14.x, R13.x
    11 t: COS R14.y, R13.x
    12 t: SIN R14.z, R13.y
    13 t: COS R14.w, R13.y
    14 x: MULADD R16.x, R6.x, (0x40000000, 2.0f), (0xBF800000, -1.0f)
       y: MULADD R16.y, R6.y, (0x40000000, 2.0f), (0xBF800000, -1.0f)
    15 x: MUL R17.x, R16.x, R14.y
       y: MUL R17.y, R14.y, R16.y VEC_021
    16 x: MULADD R17.x, R16.y, R14.x, R17.x
       y: MULADD R17.y, -R14.x, R16.x, R17.y VEC_102
    17 x: MUL R18.x, C56.x, R12.y
       y: MUL R18.y, C56.z, R12.y
       z: MUL R18.z, C56.w, R12.y
    18 x: MAX R18.x, R5.z, R18.x
       w: ADD R18.w, R18.z, -R18.y VEC_120
    19 x: ADD R19.x, R18.x, -R18.y
       y: MAX R19.y, R18.w, (0x358637BD, 0.000001f)
    20 x: MAX R19.x, R19.x, 0.0f
       t: RECIP_IEEE R19.w, R19.y
    21 x: MUL R20.x, R19.x, R19.w
    22 y: MIN R20.y, R20.x, 1.0f
       z: ADD R20.z, 1.0f, -R20.x
    23 y: ADD R20.y, 1.0f, -R20.y
       x: CNDGE R18.x, R20.z, R18.x, 0.0f
    24 x: MUL R2.x, R2.x, R20.y
       y: MUL R2.y, R2.y, R20.y
       z: MUL R2.z, R2.z, R20.y
       w: MUL R2.w, R2.w, R20.y
    25 x: ADD R21.x, R12.y, -C57.x
    26 x: MUL R21.x, R21.x, C57.y
    27 x: MAX R21.x, R21.x, 0.0f
    28 x: MIN R21.x, R21.x, 1.0f
    29 y: ADD R21.y, 1.0f, -R21.x
    30 z: ADD R21.z, R21.y, (0xB58637BD, -0.000001f)
    31 x: CNDGE R18.x, R21.z, R18.x, 0.0f
    32 x: MUL R2.x, R2.x, R21.y
       y: MUL R2.y, R2.y, R21.y
       z: MUL R2.z, R2.z, R21.y
       w: MUL R2.w, R2.w, R21.y
    33 w: MUL R21.w, C56.y, R12.y
    34 x: MIN R18.x, R18.x, R21.w
    35 x: MUL R22.x, R18.x, 0.5f
    36 y: SETGT R22.y, R12.y, R22.x
    37 x: DOT4 R23.x, R11.x, R11.x
       y: DOT4 ____, R11.y, R11.y
       z: DOT4 ____, 0.0f, 0.0f
       w: DOT4 ____, 0.0f, 0.0f
    38 x: MAX R23.x, R23.x, (0x2B8CBCCC, 0.000000000001f)
    39 t: RECIPSQRT_IEEE R23.y, R23.x
    40 z: MUL R23.z, -R11.y, R23.y
       w: MUL R23.w, R11.x, R23.y
    41 x: MUL R25.x, R23.z, R14.w
       y: MUL R25.y, R23.w, R14.w
    42 x: MULADD R25.x, R23.w, R14.z, R25.x
       y: MULADD R25.y, -R23.z, R14.z, R25.y
    43 z: MUL R25.z, R22.y, R18.x
    44 x: MUL R26.x, R17.x, R25.z
       y: MUL R26.y, R17.y, R25.z
02 ALU:
    45 x: MULADD R10.x, R26.x, R25.x, R10.x
       y: MULADD R10.y, R26.x, R25.y, R10.y
       z: ADD R10.z, R10.z, R26.y VEC_102
    46 x: MAX R27.x, R22.x, (0x358637BD, 0.000001f)
    47 t: RECIP_IEEE R27.y, R27.x
    48 z: ADD R27.z, R12.y, -R22.x
    49 x: MUL R27.x, R27.z, R27.y
    50 x: MAX R27.x, R27.x, 0.0f
    51 x: MIN R27.x, R27.x, 1.0f
    52 y: MULADD R27.y, R27.x, (0xC0000000, -2.0f), (0x40400000, 3.0f)
       z: MUL R27.z, R27.x, R27.x
    53 x: MUL R27.x, R27.z, R27.y
    54 z: ADD R27.z, R27.x, (0xBF800000, -1.0f)
    55 w: MULADD R27.w, R22.y, R27.z, 1.0f
    56 x: MUL R2.x, R2.x, R27.w
       y: MUL R2.y, R2.y, R27.w
       z: MUL R2.z, R2.z, R27.w
       w: MUL R2.w, R2.w, R27.w
    57 x: DOT4 R24.x, R10.x, C8.x
       y: DOT4 ____, R10.y, C8.y
       z: DOT4 ____, R10.z, C8.z
       w: DOT4 ____, R10.w, C8.w
    58 x: DOT4 ____, R10.x, C9.x
       y: DOT4 R24.y, R10.y, C9.y
       z: DOT4 ____, R10.z, C9.z
       w: DOT4 ____, R10.w, C9.w
    59 x: DOT4 ____, R10.x, C10.x
       y: DOT4 ____, R10.y, C10.y
       z: DOT4 R24.z, R10.z, C10.z
       w: DOT4 ____, R10.w, C10.w
    60 x: DOT4 ____, R10.x, C11.x
       y: DOT4 ____, R10.y, C11.y
       z: DOT4 ____, R10.z, C11.z
       w: DOT4 R24.w, R10.w, C11.w
    61 x: ADD R25.x, R3.x, -R3.z
       y: ADD R25.y, R3.y, -R3.w
       z: ADD R25.z, R4.x, -R4.z VEC_120
       w: ADD R25.w, R4.y, -R4.w VEC_120
    62 x: MULADD R26.x, R25.x, R6.x, R3.z
       y: MULADD R26.y, R25.y, R6.y, R3.w
       z: MULADD R26.z, R25.z, R6.x, R4.z VEC_021
       w: MULADD R26.w, R25.w, R6.y, R4.w VEC_021
    63 x: ADD R25.x, R7.x, -R7.z
       y: ADD R25.y, R7.y, -R7.w
    64 z: MULADD R27.z, R25.x, R6.x, R7.z
       w: MULADD R27.w, R25.y, R6.y, R7.w
       x: MOV R27.x, R5.x VEC_201
       y: MOV R27.y, 0.0f
03 EXP_DONE: POS0, R24.xyzw
04 EXP: PARAM0, R26.xyzw
05 EXP: PARAM1, R2.xyzw
06 EXP_DONE: PARAM2, R27.xyzw NO_BARRIER
END_OF_PROGRAM
