; lightmapped.vsh - transform, and pass through two UV sets plus a colour.
;
; The world shader. A brush face carries two independent texture coordinate
; sets: texcoord 0 addresses the material's own texture, and texcoord 1
; addresses the surface's rectangle inside a shared lightmap page. They are not
; related by a scale - the lightmap rectangle is wherever the packer put it -
; so the second set has to be interpolated on its own rather than derived.
;
;   location 0  aPosition      -> R1
;   location 1  aTexCoord      -> R2   base UV
;   location 2  aLightmapCoord -> R3   lightmap page UV
;   location 3  aColour        -> R4
; R5 holds the transformed position: the inputs are all still live when it is
; computed, so it cannot be written in place.
;
; Three exported parameters. VS_EXPORT_COUNT is the export count minus one and
; the assembler does not derive it, so it is 2 here. All three semantics fit in
; one SPI_VS_OUT_ID, which carries four.
;
; The last four ALU groups compute the fog factor and stow it in the unused .z
; of the lightmap coordinate, which costs no extra interpolant. R5.w is the
; clip-space w, and for this projection that is the camera-space distance, so
;
;   factor = clamp( (fogEnd - distance) * (1 / (fogEnd - fogStart)), 0, 1 )
;
; is a subtract, a multiply and a clamp - the reciprocal is precomputed on the
; CPU rather than divided per vertex. C16 is where Source puts cFogParams, so
; the same register serves if real Source shaders ever land here.
;
; 1 means unfogged and 0 fully fogged, which is the direction the pixel shader
; blends in. Latte has no saturate modifier the assembler exposes, hence the
; explicit MAX and MIN.
;
; See debug_transform.vsh for the DOT4 layout and which '$' directives are
; worth stating.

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
    4  x: DOT4 R6.x, R1.x, C60.x
       y: DOT4 ____, R1.y, C60.y
       z: DOT4 ____, R1.z, C60.z
       w: DOT4 ____, R1.w, C60.w
    5  x: ADD R7.x, C2.w, -R6.x
       y: ADD R7.y, C2.z, -R6.x
    6  x: MAX R7.x, R7.x, 0.0f
       y: MAX R7.y, R7.y, 0.001f
    7  t: RECIP_IEEE R7.z, R7.y
    8  w: MUL R7.w, R7.x, R7.z
    9  w: MIN R7.w, R7.w, 1.0f
    10 w: ADD R7.w, R7.w, -1.0f
    11 w: MULADD R7.w, R7.w, C16.z, 1.0f
    12 y: MUL R6.y, R5.w, R7.w
    13 x: ADD R6.x, C16.x, -R6.y
    14 x: MUL R6.x, R6.x, C16.y
    15 x: MAX R6.x, R6.x, 0.0f
    16 z: MIN R3.z, R6.x, 1.0f
02 EXP_DONE: POS0, R5.xyzw
03 EXP: PARAM0, R2.xyzw
04 EXP: PARAM1, R3.xyzw
05 EXP_DONE: PARAM2, R4.xyzw NO_BARRIER
END_OF_PROGRAM
