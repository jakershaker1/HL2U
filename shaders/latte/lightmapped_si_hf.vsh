; lightmapped_si_hf.vsh - GENERATED from lightmapped_si.vsh by tools/gen_heightfog_programs.py; do not edit.
;
; lightmapped_si.vsh - GENERATED from lightmapped.vsh by tools/gen_selfillum_programs.py; do not edit.
;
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
    4  x: MUL R7.x, R2.x, C48.x
       y: MUL R7.y, R2.x, C49.x
    5  x: MULADD R7.x, R2.y, C48.y, R7.x
       y: MULADD R7.y, R2.y, C49.y, R7.y
    6  x: ADD R7.x, R7.x, C48.w
       y: ADD R7.y, R7.y, C49.w
       z: MOV R7.z, 0.0f
       w: MOV R7.w, 1.0f
    7  x: DOT4 R8.x, R1.x, C60.x
       y: DOT4 ____, R1.y, C60.y
       z: DOT4 ____, R1.z, C60.z
       w: DOT4 ____, R1.w, C60.w
    8  z: ADD R3.z, C2.w, -R8.x
       w: MOV R3.w, R5.w
02 EXP_DONE: POS0, R5.xyzw
03 EXP: PARAM0, R7.xyzw
04 EXP: PARAM1, R3.xyzw
05 EXP_DONE: PARAM2, R4.xyzw NO_BARRIER
END_OF_PROGRAM
