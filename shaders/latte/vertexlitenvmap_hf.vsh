; vertexlitenvmap_hf.vsh - GENERATED from vertexlitenvmap.vsh by tools/gen_heightfog_programs.py; do not edit.
;
; vertexlitenvmap.vsh - VertexLitGeneric with a cubemap reflection.
;
; The same shader as vertexlit.vsh with one thing added: a world-space
; reflection vector, handed to the pixel shader as a third interpolator so it
; can look up an environment cubemap.
;
; The reflection needs the eye, which the lit-only shader never had to care
; about - ambient cube and directional lighting both depend on the normal
; alone, not on where the surface is being viewed from. So this also computes
; the world-space position, which vertexlit.vsh does not: it only ever needs
; the clip position.
;
;   V = normalize( cameraPos - worldPos )        C2 is VERTEX_SHADER_CAMERA_POS
;   R = 2 * (N . V) * N - V
;
; The reflection is computed per vertex and interpolated, which is what the
; fixed-function-era shaders did. Per pixel would be better on a curved
; surface, and would need the normal and position interpolated instead - a
; trade of one interpolator for two plus the arithmetic.
;
; N is not renormalised. The model matrix in this port is a rotation and a
; translation, so a unit normal stays unit; a scaled model matrix would need
; one more normalise here.
;
; The new work is appended after the lit shader's groups rather than woven into
; them. Nothing it needs is produced late - the world normal is R13 and the
; object position is R1 - and appending avoids renumbering twenty-five groups
; to insert three, which is the kind of edit that silently misplaces one.
;
; Added registers, above the ones vertexlit.vsh documents:
;   R14  world position      R15  view direction
;   R16  reflection vector   R17  scratch
;
;----------------------------------------------------------------------------
; From vertexlit.vsh:
;
; Props and characters in Half-Life 2 are not lit by lightmaps. They sample an
; "ambient cube" - six colours, one per axis direction - which the engine bakes
; per light cache sample. A surface facing +X takes the +X colour, one facing
; -Z takes the -Z colour, and anything in between is a weighted mix. It is a
; cheap directional ambient that costs six constants and no per-light work.
;
; The weights are the squared normal components, which sum to 1 for a unit
; normal, so the three axis contributions blend without normalising:
;
;   ambient = cube[x sign] * n.x^2 + cube[y sign] * n.y^2 + cube[z sign] * n.z^2
;
; The sign selection is CNDGE - "src0 >= 0 ? src1 : src2" - so there is no
; branch and no six-way lookup, just three selects per colour channel.
;
;   location 0  aPosition -> R1
;   location 1  aNormal   -> R2
;   location 2  aTexCoord -> R3
;   location 3  aColour   -> R4
;
; The normal is transformed into world space first, by the model matrix at
; C58..C60. Without that the lighting rides along with the object: a rotating
; model would keep the same face bright no matter which way it turned, because
; the ambient cube and the light directions live in world space and the normal
; did not.
;
; DOT4 against a three-row matrix works for a direction because the normal's w
; is zero - its attribute mask sets it - so the translation column multiplies
; out. The same instruction that transforms a point transforms a direction, the
; w just decides which.
;
; No renormalisation afterwards. A rotation keeps the normal unit length, and
; the model matrices this shader sees are rotations and translations. A model
; matrix carrying non-uniform scale would need the inverse transpose and a
; normalise, and would be wrong here.
;
; C21..C26 are the six cube colours; that is where Source puts them
; (VERTEX_SHADER_AMBIENT_LIGHT), so the register numbering already matches.
;
; Four lights are then added on top - Valve's per-vertex light loop
; (common_vs_fxc.h VertexAttenInternal * CosineTermInternal * colour, i.e.
; DoLightInternal) for cLightInfo[0..3] at C27..C46, five registers each:
; colour (w = 1 directional), direction (w = 1 spot), position, spot
; parameters (exponent, stopdot, stopdot2, 1/(stopdot - stopdot2)) and
; attenuation (constant, linear, quadratic). The backend packs them exactly as
; CShaderAPIDx8::CommitVertexShaderLighting does (shaderapiwiiu.cpp
; CommitLights). Valve's HLSL is already branchless on the type - it lerps on
; the two w codes - so one evaluation serves directional, point and spot:
;
;   atten  = 1 / dot( atten.xyz, (1, d, d*d) )
;   spot   = saturate( pow( max( 0.0001, (dot(dir, -L) - stopdot2) * oodot ), exponent ) )
;   atten  = lerp( lerp( atten, atten * spot, dir.w ), 1, colour.w )
;   L'     = lerp( L, -dir, colour.w )
;   light += colour * max( dot( N, L' ), 0 ) * atten
;
; pow is exp2( log2(x) * e ) through the transcendental slot (LOG_CLAMPED,
; EXP_IEEE). A disabled light arrives as a black directional light with safe
; parameters (see CommitLights), so nothing here branches and nothing can be
; NaN. The groups follow the HLSL above one step at a time (docs/WORLD.md
; 9.14.7), each light in an ALU clause of its own to stay under the clause
; size limit.
;
; Then the linear -> gamma step Valve gets from its sRGB framebuffer write:
; Valve's pixel shader outputs albedo_linear * lighting_linear and the
; hardware encodes it, which is albedo_gamma * lighting^(1/2.2). This port's
; textures and framebuffer are not sRGB (SupportsSRGB() is false), so the
; vertex shader raises the summed lighting to 1/2.2 itself, per channel.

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

; HL2U: the third interpolator is SEMANTIC_2 of the FIRST id register
; (each register names the semantics of params 0-3). It was declared as
; ID[1].SEMANTIC_0, which names param 4 - never exported - so the pixel shader
; read an undefined reflection vector: a tint that was constant within a run
; and differed between runs (pink / orange / purple seats and rails).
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
    4  x: DOT4 R13.x, R2.x, C58.x
       y: DOT4 ____, R2.y, C58.y
       z: DOT4 ____, R2.z, C58.z
       w: DOT4 ____, R2.w, C58.w
    5  x: DOT4 ____, R2.y, C59.y
       y: DOT4 R13.y, R2.x, C59.x
       z: DOT4 ____, R2.z, C59.z
       w: DOT4 ____, R2.w, C59.w
    6  x: DOT4 ____, R2.z, C60.z
       y: DOT4 ____, R2.y, C60.y
       z: DOT4 R13.z, R2.x, C60.x
       w: DOT4 ____, R2.w, C60.w
    7  x: MUL R6.x, R13.x, R13.x
       y: MUL R6.y, R13.y, R13.y
       z: MUL R6.z, R13.z, R13.z
    8  x: CNDGE R7.x, R13.x, C21.x, C22.x
       y: CNDGE R7.y, R13.x, C21.y, C22.y
    9  z: CNDGE R7.z, R13.x, C21.z, C22.z
    10 x: CNDGE R8.x, R13.y, C23.x, C24.x
       y: CNDGE R8.y, R13.y, C23.y, C24.y
    11 z: CNDGE R8.z, R13.y, C23.z, C24.z
    12 x: CNDGE R9.x, R13.z, C25.x, C26.x
       y: CNDGE R9.y, R13.z, C25.y, C26.y
    13 z: CNDGE R9.z, R13.z, C25.z, C26.z
    14 x: MUL R10.x, R7.x, R6.x
       y: MUL R10.y, R7.y, R6.x
       z: MUL R10.z, R7.z, R6.x
    15 x: MULADD R10.x, R8.x, R6.y, R10.x
       y: MULADD R10.y, R8.y, R6.y, R10.y
       z: MULADD R10.z, R8.z, R6.y, R10.z
    16 x: MULADD R10.x, R9.x, R6.z, R10.x
       y: MULADD R10.y, R9.y, R6.z, R10.y
       z: MULADD R10.z, R9.z, R6.z, R10.z
02 ALU:
    17 x: MOV R19.x, R13.x
       y: MOV R19.y, R13.y
       z: MOV R19.z, R13.z
       w: MOV R19.w, 0.0f
    18 x: DOT4 R18.x, R1.x, C58.x
       y: DOT4 ____, R1.y, C58.y
       z: DOT4 ____, R1.z, C58.z
       w: DOT4 ____, R1.w, C58.w
    19 x: DOT4 ____, R1.x, C59.x
       y: DOT4 R18.y, R1.y, C59.y
       z: DOT4 ____, R1.z, C59.z
       w: DOT4 ____, R1.w, C59.w
    20 x: DOT4 ____, R1.x, C60.x
       y: DOT4 ____, R1.y, C60.y
       z: DOT4 R18.z, R1.z, C60.z
       w: DOT4 ____, R1.w, C60.w
    21 w: MOV R18.w, 1.0f
03 ALU:
    22 x: ADD R20.x, C29.x, -R18.x
       y: ADD R20.y, C29.y, -R18.y
       z: ADD R20.z, C29.z, -R18.z
       w: MOV R20.w, 0.0f
    23 x: DOT4 R21.x, R20.x, R20.x
       y: DOT4 ____, R20.y, R20.y
       z: DOT4 ____, R20.z, R20.z
       w: DOT4 ____, R20.w, R20.w
    24 t: RECIPSQRT_IEEE R21.y, R21.x
    25 z: MUL R21.z, R21.x, R21.y
    26 x: MUL R20.x, R20.x, R21.y
       y: MUL R20.y, R20.y, R21.y
       z: MUL R20.z, R20.z, R21.y
    27 x: MULADD R22.x, C31.y, R21.z, C31.x
    28 x: MULADD R22.x, C31.z, R21.x, R22.x
    29 t: RECIP_IEEE R22.y, R22.x
    30 x: DOT4 ____, -R20.x, C28.x
       y: DOT4 ____, -R20.y, C28.y
       z: DOT4 R22.z, -R20.z, C28.z
       w: DOT4 ____, -R20.w, C28.w
    31 z: ADD R22.z, R22.z, -C30.z
    32 z: MUL R22.z, R22.z, C30.w
    33 z: MAX R22.z, R22.z, (0x38D1B717, 0.0001f)
    34 t: LOG_CLAMPED R22.w, R22.z
    35 w: MUL R22.w, R22.w, C30.x
    36 t: EXP_IEEE R22.z, R22.w
    37 z: MIN R22.z, R22.z, 1.0f
    38 w: ADD R22.w, 1.0f, -C28.w
    39 z: MULADD R22.z, R22.z, C28.w, R22.w
    40 z: MUL R22.z, R22.z, R22.y
    41 w: ADD R22.w, 1.0f, -R22.z
    42 z: MULADD R22.z, R22.w, C27.w, R22.z
    43 x: ADD R23.x, -C28.x, -R20.x
       y: ADD R23.y, -C28.y, -R20.y
       z: ADD R23.z, -C28.z, -R20.z
       w: MOV R23.w, 0.0f
    44 x: MULADD R23.x, R23.x, C27.w, R20.x
       y: MULADD R23.y, R23.y, C27.w, R20.y
       z: MULADD R23.z, R23.z, C27.w, R20.z
    45 x: DOT4 ____, R19.x, R23.x
       y: DOT4 ____, R19.y, R23.y
       z: DOT4 ____, R19.z, R23.z
       w: DOT4 R22.w, R19.w, R23.w
    46 x: MAX R22.x, R22.w, 0.0f
       y: MULADD R22.y, R22.w, (0x3F000000, 0.5f), (0x3F000000, 0.5f)
    47 y: MAX R22.y, R22.y, 0.0f
    48 y: MIN R22.y, R22.y, 1.0f
    49 y: MUL R22.y, R22.y, R22.y
    50 y: ADD R22.y, R22.y, -R22.x
    51 w: MULADD R22.w, R22.y, C48.x, R22.x
    52 w: MUL R22.w, R22.w, R22.z
    53 x: MULADD R10.x, C27.x, R22.w, R10.x
       y: MULADD R10.y, C27.y, R22.w, R10.y
       z: MULADD R10.z, C27.z, R22.w, R10.z
04 ALU:
    54 x: ADD R20.x, C34.x, -R18.x
       y: ADD R20.y, C34.y, -R18.y
       z: ADD R20.z, C34.z, -R18.z
       w: MOV R20.w, 0.0f
    55 x: DOT4 R21.x, R20.x, R20.x
       y: DOT4 ____, R20.y, R20.y
       z: DOT4 ____, R20.z, R20.z
       w: DOT4 ____, R20.w, R20.w
    56 t: RECIPSQRT_IEEE R21.y, R21.x
    57 z: MUL R21.z, R21.x, R21.y
    58 x: MUL R20.x, R20.x, R21.y
       y: MUL R20.y, R20.y, R21.y
       z: MUL R20.z, R20.z, R21.y
    59 x: MULADD R22.x, C36.y, R21.z, C36.x
    60 x: MULADD R22.x, C36.z, R21.x, R22.x
    61 t: RECIP_IEEE R22.y, R22.x
    62 x: DOT4 ____, -R20.x, C33.x
       y: DOT4 ____, -R20.y, C33.y
       z: DOT4 R22.z, -R20.z, C33.z
       w: DOT4 ____, -R20.w, C33.w
    63 z: ADD R22.z, R22.z, -C35.z
    64 z: MUL R22.z, R22.z, C35.w
    65 z: MAX R22.z, R22.z, (0x38D1B717, 0.0001f)
    66 t: LOG_CLAMPED R22.w, R22.z
    67 w: MUL R22.w, R22.w, C35.x
    68 t: EXP_IEEE R22.z, R22.w
    69 z: MIN R22.z, R22.z, 1.0f
    70 w: ADD R22.w, 1.0f, -C33.w
    71 z: MULADD R22.z, R22.z, C33.w, R22.w
    72 z: MUL R22.z, R22.z, R22.y
    73 w: ADD R22.w, 1.0f, -R22.z
    74 z: MULADD R22.z, R22.w, C32.w, R22.z
    75 x: ADD R23.x, -C33.x, -R20.x
       y: ADD R23.y, -C33.y, -R20.y
       z: ADD R23.z, -C33.z, -R20.z
       w: MOV R23.w, 0.0f
    76 x: MULADD R23.x, R23.x, C32.w, R20.x
       y: MULADD R23.y, R23.y, C32.w, R20.y
       z: MULADD R23.z, R23.z, C32.w, R20.z
    77 x: DOT4 ____, R19.x, R23.x
       y: DOT4 ____, R19.y, R23.y
       z: DOT4 ____, R19.z, R23.z
       w: DOT4 R22.w, R19.w, R23.w
    78 x: MAX R22.x, R22.w, 0.0f
       y: MULADD R22.y, R22.w, (0x3F000000, 0.5f), (0x3F000000, 0.5f)
    79 y: MAX R22.y, R22.y, 0.0f
    80 y: MIN R22.y, R22.y, 1.0f
    81 y: MUL R22.y, R22.y, R22.y
    82 y: ADD R22.y, R22.y, -R22.x
    83 w: MULADD R22.w, R22.y, C48.x, R22.x
    84 w: MUL R22.w, R22.w, R22.z
    85 x: MULADD R10.x, C32.x, R22.w, R10.x
       y: MULADD R10.y, C32.y, R22.w, R10.y
       z: MULADD R10.z, C32.z, R22.w, R10.z
05 ALU:
    86 x: ADD R20.x, C39.x, -R18.x
       y: ADD R20.y, C39.y, -R18.y
       z: ADD R20.z, C39.z, -R18.z
       w: MOV R20.w, 0.0f
    87 x: DOT4 R21.x, R20.x, R20.x
       y: DOT4 ____, R20.y, R20.y
       z: DOT4 ____, R20.z, R20.z
       w: DOT4 ____, R20.w, R20.w
    88 t: RECIPSQRT_IEEE R21.y, R21.x
    89 z: MUL R21.z, R21.x, R21.y
    90 x: MUL R20.x, R20.x, R21.y
       y: MUL R20.y, R20.y, R21.y
       z: MUL R20.z, R20.z, R21.y
    91 x: MULADD R22.x, C41.y, R21.z, C41.x
    92 x: MULADD R22.x, C41.z, R21.x, R22.x
    93 t: RECIP_IEEE R22.y, R22.x
    94 x: DOT4 ____, -R20.x, C38.x
       y: DOT4 ____, -R20.y, C38.y
       z: DOT4 R22.z, -R20.z, C38.z
       w: DOT4 ____, -R20.w, C38.w
    95 z: ADD R22.z, R22.z, -C40.z
    96 z: MUL R22.z, R22.z, C40.w
    97 z: MAX R22.z, R22.z, (0x38D1B717, 0.0001f)
    98 t: LOG_CLAMPED R22.w, R22.z
    99 w: MUL R22.w, R22.w, C40.x
    100 t: EXP_IEEE R22.z, R22.w
    101 z: MIN R22.z, R22.z, 1.0f
    102 w: ADD R22.w, 1.0f, -C38.w
    103 z: MULADD R22.z, R22.z, C38.w, R22.w
    104 z: MUL R22.z, R22.z, R22.y
    105 w: ADD R22.w, 1.0f, -R22.z
    106 z: MULADD R22.z, R22.w, C37.w, R22.z
    107 x: ADD R23.x, -C38.x, -R20.x
       y: ADD R23.y, -C38.y, -R20.y
       z: ADD R23.z, -C38.z, -R20.z
       w: MOV R23.w, 0.0f
    108 x: MULADD R23.x, R23.x, C37.w, R20.x
       y: MULADD R23.y, R23.y, C37.w, R20.y
       z: MULADD R23.z, R23.z, C37.w, R20.z
    109 x: DOT4 ____, R19.x, R23.x
       y: DOT4 ____, R19.y, R23.y
       z: DOT4 ____, R19.z, R23.z
       w: DOT4 R22.w, R19.w, R23.w
    110 x: MAX R22.x, R22.w, 0.0f
       y: MULADD R22.y, R22.w, (0x3F000000, 0.5f), (0x3F000000, 0.5f)
    111 y: MAX R22.y, R22.y, 0.0f
    112 y: MIN R22.y, R22.y, 1.0f
    113 y: MUL R22.y, R22.y, R22.y
    114 y: ADD R22.y, R22.y, -R22.x
    115 w: MULADD R22.w, R22.y, C48.x, R22.x
    116 w: MUL R22.w, R22.w, R22.z
    117 x: MULADD R10.x, C37.x, R22.w, R10.x
       y: MULADD R10.y, C37.y, R22.w, R10.y
       z: MULADD R10.z, C37.z, R22.w, R10.z
06 ALU:
    118 x: ADD R20.x, C44.x, -R18.x
       y: ADD R20.y, C44.y, -R18.y
       z: ADD R20.z, C44.z, -R18.z
       w: MOV R20.w, 0.0f
    119 x: DOT4 R21.x, R20.x, R20.x
       y: DOT4 ____, R20.y, R20.y
       z: DOT4 ____, R20.z, R20.z
       w: DOT4 ____, R20.w, R20.w
    120 t: RECIPSQRT_IEEE R21.y, R21.x
    121 z: MUL R21.z, R21.x, R21.y
    122 x: MUL R20.x, R20.x, R21.y
       y: MUL R20.y, R20.y, R21.y
       z: MUL R20.z, R20.z, R21.y
    123 x: MULADD R22.x, C46.y, R21.z, C46.x
    124 x: MULADD R22.x, C46.z, R21.x, R22.x
    125 t: RECIP_IEEE R22.y, R22.x
    126 x: DOT4 ____, -R20.x, C43.x
       y: DOT4 ____, -R20.y, C43.y
       z: DOT4 R22.z, -R20.z, C43.z
       w: DOT4 ____, -R20.w, C43.w
    127 z: ADD R22.z, R22.z, -C45.z
    128 z: MUL R22.z, R22.z, C45.w
    129 z: MAX R22.z, R22.z, (0x38D1B717, 0.0001f)
    130 t: LOG_CLAMPED R22.w, R22.z
    131 w: MUL R22.w, R22.w, C45.x
    132 t: EXP_IEEE R22.z, R22.w
    133 z: MIN R22.z, R22.z, 1.0f
    134 w: ADD R22.w, 1.0f, -C43.w
    135 z: MULADD R22.z, R22.z, C43.w, R22.w
    136 z: MUL R22.z, R22.z, R22.y
    137 w: ADD R22.w, 1.0f, -R22.z
    138 z: MULADD R22.z, R22.w, C42.w, R22.z
    139 x: ADD R23.x, -C43.x, -R20.x
       y: ADD R23.y, -C43.y, -R20.y
       z: ADD R23.z, -C43.z, -R20.z
       w: MOV R23.w, 0.0f
    140 x: MULADD R23.x, R23.x, C42.w, R20.x
       y: MULADD R23.y, R23.y, C42.w, R20.y
       z: MULADD R23.z, R23.z, C42.w, R20.z
    141 x: DOT4 ____, R19.x, R23.x
       y: DOT4 ____, R19.y, R23.y
       z: DOT4 ____, R19.z, R23.z
       w: DOT4 R22.w, R19.w, R23.w
    142 x: MAX R22.x, R22.w, 0.0f
       y: MULADD R22.y, R22.w, (0x3F000000, 0.5f), (0x3F000000, 0.5f)
    143 y: MAX R22.y, R22.y, 0.0f
    144 y: MIN R22.y, R22.y, 1.0f
    145 y: MUL R22.y, R22.y, R22.y
    146 y: ADD R22.y, R22.y, -R22.x
    147 w: MULADD R22.w, R22.y, C48.x, R22.x
    148 w: MUL R22.w, R22.w, R22.z
    149 x: MULADD R10.x, C42.x, R22.w, R10.x
       y: MULADD R10.y, C42.y, R22.w, R10.y
       z: MULADD R10.z, C42.z, R22.w, R10.z
07 ALU:
    150 t: LOG_CLAMPED R20.x, R10.x
    151 x: MUL R20.x, R20.x, (0x3EE8BA2F, 0.45454545454545453f)
    152 t: EXP_IEEE R10.x, R20.x
    153 t: LOG_CLAMPED R20.y, R10.y
    154 y: MUL R20.y, R20.y, (0x3EE8BA2F, 0.45454545454545453f)
    155 t: EXP_IEEE R10.y, R20.y
    156 t: LOG_CLAMPED R20.z, R10.z
    157 z: MUL R20.z, R20.z, (0x3EE8BA2F, 0.45454545454545453f)
    158 t: EXP_IEEE R10.z, R20.z
08 ALU:
    159 x: MUL R10.x, R10.x, R4.x
       y: MUL R10.y, R10.y, R4.y
       z: MUL R10.z, R10.z, R4.z
       w: MOV R10.w, R4.w
    160 x: DOT4 R24.x, R1.x, C60.x
       y: DOT4 ____, R1.y, C60.y
       z: DOT4 ____, R1.z, C60.z
       w: DOT4 ____, R1.w, C60.w
    161 z: ADD R3.z, C2.w, -R24.x
       w: MOV R3.w, R5.w
    162 x: DOT4 R14.x, R1.x, C58.x
       y: DOT4 ____, R1.y, C58.y
       z: DOT4 ____, R1.z, C58.z
       w: DOT4 ____, R1.w, C58.w
    163 x: DOT4 ____, R1.y, C59.y
       y: DOT4 R14.y, R1.x, C59.x
       z: DOT4 ____, R1.z, C59.z
       w: DOT4 ____, R1.w, C59.w
    164 x: DOT4 ____, R1.z, C60.z
       y: DOT4 ____, R1.y, C60.y
       z: DOT4 R14.z, R1.x, C60.x
       w: DOT4 ____, R1.w, C60.w
    165 x: ADD R15.x, C2.x, -R14.x
       y: ADD R15.y, C2.y, -R14.y
       z: ADD R15.z, C2.z, -R14.z
       w: MOV R15.w, 0.0f
    166 x: DOT4 R17.x, R15.x, R15.x
       y: DOT4 ____, R15.y, R15.y
       z: DOT4 ____, R15.z, R15.z
       w: DOT4 ____, R15.w, R15.w
    167 t: RECIPSQRT_IEEE R17.y, R17.x
    168 x: MUL R15.x, R15.x, R17.y
       y: MUL R15.y, R15.y, R17.y
       z: MUL R15.z, R15.z, R17.y
       w: MOV R13.w, 0.0f
    169 x: DOT4 ____, R13.z, R15.z
       y: DOT4 ____, R13.y, R15.y
       z: DOT4 R17.z, R13.x, R15.x
       w: DOT4 ____, R13.w, R15.w
    170 w: ADD R17.w, R17.z, R17.z
    171 x: MULADD R16.x, R13.x, R17.w, -R15.x
       y: MULADD R16.y, R13.y, R17.w, -R15.y
       z: MULADD R16.z, R13.z, R17.w, -R15.z
       w: MOV R16.w, 1.0f
09 EXP_DONE: POS0, R5.xyzw
10 EXP: PARAM0, R3.xyzw
11 EXP: PARAM1, R10.xyzw
12 EXP_DONE: PARAM2, R16.xyzw NO_BARRIER
END_OF_PROGRAM
