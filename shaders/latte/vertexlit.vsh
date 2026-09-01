; vertexlit.vsh - the model shader's vertex half: ambient cube lighting.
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
; The normal is used in object space, not world space. That is only correct for
; an object whose model matrix has no rotation, which is exactly what the test
; object is - a rotating one would carry its lighting around with it and prove
; nothing about direction. Transforming the normal needs the model matrix as its
; own constant, which is the next thing this shader will want.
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
    4  x: MUL R6.x, R2.x, R2.x
       y: MUL R6.y, R2.y, R2.y
       z: MUL R6.z, R2.z, R2.z
    5  x: CNDGE R7.x, R2.x, C21.x, C22.x
       y: CNDGE R7.y, R2.x, C21.y, C22.y
       z: CNDGE R7.z, R2.x, C21.z, C22.z
    6  x: CNDGE R8.x, R2.y, C23.x, C24.x
       y: CNDGE R8.y, R2.y, C23.y, C24.y
       z: CNDGE R8.z, R2.y, C23.z, C24.z
    7  x: CNDGE R9.x, R2.z, C25.x, C26.x
       y: CNDGE R9.y, R2.z, C25.y, C26.y
       z: CNDGE R9.z, R2.z, C25.z, C26.z
    8  x: MUL R10.x, R7.x, R6.x
       y: MUL R10.y, R7.y, R6.x
       z: MUL R10.z, R7.z, R6.x
    9  x: MULADD R10.x, R8.x, R6.y, R10.x
       y: MULADD R10.y, R8.y, R6.y, R10.y
       z: MULADD R10.z, R8.z, R6.y, R10.z
    10 x: MULADD R10.x, R9.x, R6.z, R10.x
       y: MULADD R10.y, R9.y, R6.z, R10.y
       z: MULADD R10.z, R9.z, R6.z, R10.z
    11 x: DOT4 R12.x, R2.x, C28.x
       y: DOT4 ____, R2.y, C28.y
       z: DOT4 ____, R2.z, C28.z
       w: DOT4 ____, R2.w, C28.w
    12 x: MAX R12.x, R12.x, 0.0f
    13 x: MULADD R10.x, C27.x, R12.x, R10.x
       y: MULADD R10.y, C27.y, R12.x, R10.y
       z: MULADD R10.z, C27.z, R12.x, R10.z
    14 x: DOT4 R12.x, R2.x, C33.x
       y: DOT4 ____, R2.y, C33.y
       z: DOT4 ____, R2.z, C33.z
       w: DOT4 ____, R2.w, C33.w
    15 x: MAX R12.x, R12.x, 0.0f
    16 x: MULADD R10.x, C32.x, R12.x, R10.x
       y: MULADD R10.y, C32.y, R12.x, R10.y
       z: MULADD R10.z, C32.z, R12.x, R10.z
    17 x: MUL R10.x, R10.x, R4.x
       y: MUL R10.y, R10.y, R4.y
       z: MUL R10.z, R10.z, R4.z
       w: MOV R10.w, R4.w
    18 x: ADD R11.x, C16.x, -R5.w
    19 x: MUL R11.x, R11.x, C16.y
    20 x: MAX R11.x, R11.x, 0.0f
    21 x: MIN R3.z, R11.x, 1.0f
02 EXP_DONE: POS0, R5.xyzw
03 EXP: PARAM0, R3.xyzw
04 EXP_DONE: PARAM1, R10.xyzw NO_BARRIER
END_OF_PROGRAM
