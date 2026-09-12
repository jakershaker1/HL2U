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
; Two directional lights are then added on top, at C27/C28 and C32/C33 - colour
; and direction, five registers apart, which is the stride Source's cLightInfo
; uses. The three registers skipped in each are position, spot parameters and
; attenuation, which only point and spot lights need.
;
; Each light is a dot, a clamp and a multiply-add:
;
;   lighting += colour * max( dot( N, dirToLight ), 0 )
;
; DOT4 rather than a three-component dot because Latte's reduction instruction
; is DOT4 and both operands already have w == 0 - the normal's attribute mask
; zeroes it, and the CPU writes zero into the direction's w for exactly this.
;
; A disabled light arrives as a black colour rather than being skipped, so there
; is no branch here and no way for a stale light to survive into a later draw.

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
; $NUM_SPI_VS_OUT_ID = 2
; $SPI_VS_OUT_ID[0].SEMANTIC_0 = 0
; $SPI_VS_OUT_ID[0].SEMANTIC_1 = 1
; $SPI_VS_OUT_ID[1].SEMANTIC_0 = 2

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
    5  x: DOT4 R13.y, R2.x, C59.x
       y: DOT4 ____, R2.y, C59.y
       z: DOT4 ____, R2.z, C59.z
       w: DOT4 ____, R2.w, C59.w
    6  x: DOT4 R13.z, R2.x, C60.x
       y: DOT4 ____, R2.y, C60.y
       z: DOT4 ____, R2.z, C60.z
       w: DOT4 ____, R2.w, C60.w
    7  x: MUL R6.x, R13.x, R13.x
       y: MUL R6.y, R13.y, R13.y
       z: MUL R6.z, R13.z, R13.z
    8  x: CNDGE R7.x, R13.x, C21.x, C22.x
       y: CNDGE R7.y, R13.x, C21.y, C22.y
       z: CNDGE R7.z, R13.x, C21.z, C22.z
    9  x: CNDGE R8.x, R13.y, C23.x, C24.x
       y: CNDGE R8.y, R13.y, C23.y, C24.y
       z: CNDGE R8.z, R13.y, C23.z, C24.z
    10 x: CNDGE R9.x, R13.z, C25.x, C26.x
       y: CNDGE R9.y, R13.z, C25.y, C26.y
       z: CNDGE R9.z, R13.z, C25.z, C26.z
    11 x: MUL R10.x, R7.x, R6.x
       y: MUL R10.y, R7.y, R6.x
       z: MUL R10.z, R7.z, R6.x
    12 x: MULADD R10.x, R8.x, R6.y, R10.x
       y: MULADD R10.y, R8.y, R6.y, R10.y
       z: MULADD R10.z, R8.z, R6.y, R10.z
    13 x: MULADD R10.x, R9.x, R6.z, R10.x
       y: MULADD R10.y, R9.y, R6.z, R10.y
       z: MULADD R10.z, R9.z, R6.z, R10.z
    14 x: DOT4 R12.x, R13.x, C28.x
       y: DOT4 ____, R13.y, C28.y
       z: DOT4 ____, R13.z, C28.z
       w: DOT4 ____, R13.w, C28.w
    15 x: MAX R12.x, R12.x, 0.0f
    16 x: MULADD R10.x, C27.x, R12.x, R10.x
       y: MULADD R10.y, C27.y, R12.x, R10.y
       z: MULADD R10.z, C27.z, R12.x, R10.z
    17 x: DOT4 R12.x, R13.x, C33.x
       y: DOT4 ____, R13.y, C33.y
       z: DOT4 ____, R13.z, C33.z
       w: DOT4 ____, R13.w, C33.w
    18 x: MAX R12.x, R12.x, 0.0f
    19 x: MULADD R10.x, C32.x, R12.x, R10.x
       y: MULADD R10.y, C32.y, R12.x, R10.y
       z: MULADD R10.z, C32.z, R12.x, R10.z
    20 x: MUL R10.x, R10.x, R4.x
       y: MUL R10.y, R10.y, R4.y
       z: MUL R10.z, R10.z, R4.z
       w: MOV R10.w, R4.w
    21 x: ADD R11.x, C16.x, -R5.w
    22 x: MUL R11.x, R11.x, C16.y
    23 x: MAX R11.x, R11.x, 0.0f
    24 x: MIN R3.z, R11.x, 1.0f
    25 x: DOT4 R14.x, R1.x, C58.x
       y: DOT4 ____, R1.y, C58.y
       z: DOT4 ____, R1.z, C58.z
       w: DOT4 ____, R1.w, C58.w
    26 x: DOT4 R14.y, R1.x, C59.x
       y: DOT4 ____, R1.y, C59.y
       z: DOT4 ____, R1.z, C59.z
       w: DOT4 ____, R1.w, C59.w
    27 x: DOT4 R14.z, R1.x, C60.x
       y: DOT4 ____, R1.y, C60.y
       z: DOT4 ____, R1.z, C60.z
       w: DOT4 ____, R1.w, C60.w
    28 x: ADD R15.x, C2.x, -R14.x
       y: ADD R15.y, C2.y, -R14.y
       z: ADD R15.z, C2.z, -R14.z
       w: MOV R15.w, 0.0f
    29 x: DOT4 R17.x, R15.x, R15.x
       y: DOT4 ____, R15.y, R15.y
       z: DOT4 ____, R15.z, R15.z
       w: DOT4 ____, R15.w, R15.w
    30 t: RECIPSQRT_IEEE R17.y, R17.x
    31 x: MUL R15.x, R15.x, R17.y
       y: MUL R15.y, R15.y, R17.y
       z: MUL R15.z, R15.z, R17.y
       w: MOV R13.w, 0.0f
    32 x: DOT4 R17.z, R13.x, R15.x
       y: DOT4 ____, R13.y, R15.y
       z: DOT4 ____, R13.z, R15.z
       w: DOT4 ____, R13.w, R15.w
    33 x: ADD R17.w, R17.z, R17.z
    34 x: MULADD R16.x, R13.x, R17.w, -R15.x
       y: MULADD R16.y, R13.y, R17.w, -R15.y
       z: MULADD R16.z, R13.z, R17.w, -R15.z
       w: MOV R16.w, 1.0f
02 EXP_DONE: POS0, R5.xyzw
03 EXP: PARAM0, R3.xyzw
04 EXP: PARAM1, R10.xyzw
05 EXP_DONE: PARAM2, R16.xyzw NO_BARRIER
END_OF_PROGRAM
