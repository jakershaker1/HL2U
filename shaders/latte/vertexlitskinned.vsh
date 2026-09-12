; vertexlitskinned.vsh - VertexLitGeneric with rigid one-bone skinning.
;
; Each vertex names a bone, and that bone's matrix carries it from object space
; into world space. The vertex then only needs the view-projection, not the
; model-view-projection every other shader here uses: the bone matrix already
; did the model half, and applying it again would place the vertex twice.
;
; This is rigid skinning - one bone per vertex, no weights. That is the half of
; skinning that needs relative constant addressing, which is the part with teeth:
;
;   MOVA_FLOOR loads the address register from the bone index, and C64[AR.x]
;   then reads register 64 + AR.x.
;
; The bone matrices are stored by row, not by matrix: row 0 of every bone at
; C64..C116, row 1 at C117..C169, row 2 at C170..C222. So AR is the bone index
; itself, 0..52, and one matrix is three reads at the same AR from three bases.
;
; That is not cosmetic. A relative read stops resolving once AR exceeds about
; 92 under Cemu - measured, AR 90 reads the right register and AR 93 reads zero,
; relative to the operand's own base rather than to any absolute register. The
; three-registers-per-matrix layout this shader used to have made AR three
; times the bone index, so every bone past the thirtieth read zero and threw
; its vertices at the world origin. See shaderapiwiiu.cpp and docs/WORLD.md
; section 9.17.
;
; MOVA_FLOOR, not MOVA_INT. The scaled index is a float here, and MOVA_INT
; reinterprets its source's bit pattern as an integer rather than converting it
; - so a bone index of 3.0f became 0x40400000, an address a billion registers
; into a file with 256. The geometry left the screen entirely, which is at
; least a loud failure; a smaller wrong index would have quietly used the wrong
; bone.
;
; The bone index arrives as a UNORM byte, so it is 0..1 rather than 0..255.
; Multiplying by 255 undoes the normalisation and is the whole conversion, the
; row-major table having made the stride 1. The multiply is exact in float32
; for every one of the 256 byte values, so MOVA_FLOOR cannot floor to the bone
; below. (It was 765 - the same undo folded together with a stride of 3 - which
; is where the address register limit above came in.)
;
; AR is written in its own ALU group before anything reads it. The address
; register is not forwarded within a group, and a relative read in the same
; group as its MOVA sees the previous value - which would silently transform
; some vertices by the wrong bone rather than fail.
;
; Register allocation is not free here. The assembler maps attributes onto GPRs
; sequentially from R1 in location order, so five attributes occupy R1..R5 and
; every scratch register has to start above them:
;
;   location 0  aPosition  -> R1        R6   world position
;   location 1  aNormal    -> R2        R7   world normal
;   location 2  aTexCoord  -> R3        R8   clip position
;   location 3  aColour    -> R4        R9   normal squared
;   location 4  aBoneIndex -> R5        R10..R12  ambient cube selects
;                                       R13  lighting accumulator
;                                       R14  N dot L, R15 fog, R16 MOVA scratch
;
; The first draft of this shader put the clip position in R5 and read the bone
; index from R14, having assumed the mapping rather than checked it. It
; assembled without complaint. Dumping the .gsh is what caught it - the
; attribute table names the GPR each location lands in.
;
; Lighting is identical to vertexlit.vsh - see it for the ambient cube and the
; directional lights. The only difference is where the world-space position and
; normal come from.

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
; $ATTRIB_VARS[4].name = "aBoneIndex"
; $ATTRIB_VARS[4].type = "vec4"
; $ATTRIB_VARS[4].location = 4

; $SPI_VS_OUT_CONFIG.VS_EXPORT_COUNT = 1
; $NUM_SPI_VS_OUT_ID = 1
; $SPI_VS_OUT_ID[0].SEMANTIC_0 = 0
; $SPI_VS_OUT_ID[0].SEMANTIC_1 = 1

00 CALL_FS NO_BARRIER
01 ALU:
    0  x: MUL R16.x, R5.x, (0x437F0000, 255.0f)
    1  x: MOVA_FLOOR R16.x, R16.x
    2  x: DOT4 R6.x, R1.x, C64[AR.x].x
       y: DOT4 ____, R1.y, C64[AR.x].y
       z: DOT4 ____, R1.z, C64[AR.x].z
       w: DOT4 ____, R1.w, C64[AR.x].w
    3  x: DOT4 R6.y, R1.x, C117[AR.x].x
       y: DOT4 ____, R1.y, C117[AR.x].y
       z: DOT4 ____, R1.z, C117[AR.x].z
       w: DOT4 ____, R1.w, C117[AR.x].w
    4  x: DOT4 R6.z, R1.x, C170[AR.x].x
       y: DOT4 ____, R1.y, C170[AR.x].y
       z: DOT4 ____, R1.z, C170[AR.x].z
       w: DOT4 ____, R1.w, C170[AR.x].w
    5  x: MOV R6.w, 1.0f
    6  x: DOT4 R7.x, R2.x, C64[AR.x].x
       y: DOT4 ____, R2.y, C64[AR.x].y
       z: DOT4 ____, R2.z, C64[AR.x].z
       w: DOT4 ____, R2.w, C64[AR.x].w
    7  x: DOT4 R7.y, R2.x, C117[AR.x].x
       y: DOT4 ____, R2.y, C117[AR.x].y
       z: DOT4 ____, R2.z, C117[AR.x].z
       w: DOT4 ____, R2.w, C117[AR.x].w
    8  x: DOT4 R7.z, R2.x, C170[AR.x].x
       y: DOT4 ____, R2.y, C170[AR.x].y
       z: DOT4 ____, R2.z, C170[AR.x].z
       w: DOT4 ____, R2.w, C170[AR.x].w
    9  x: DOT4 R8.x, R6.x, C8.x
       y: DOT4 ____, R6.y, C8.y
       z: DOT4 ____, R6.z, C8.z
       w: DOT4 ____, R6.w, C8.w
    10 x: DOT4 ____, R6.x, C9.x
       y: DOT4 R8.y, R6.y, C9.y
       z: DOT4 ____, R6.z, C9.z
       w: DOT4 ____, R6.w, C9.w
    11 x: DOT4 ____, R6.x, C10.x
       y: DOT4 ____, R6.y, C10.y
       z: DOT4 R8.z, R6.z, C10.z
       w: DOT4 ____, R6.w, C10.w
    12 x: DOT4 ____, R6.x, C11.x
       y: DOT4 ____, R6.y, C11.y
       z: DOT4 ____, R6.z, C11.z
       w: DOT4 R8.w, R6.w, C11.w
    13 x: MUL R9.x, R7.x, R7.x
       y: MUL R9.y, R7.y, R7.y
       z: MUL R9.z, R7.z, R7.z
    14 x: CNDGE R10.x, R7.x, C21.x, C22.x
       y: CNDGE R10.y, R7.x, C21.y, C22.y
       z: CNDGE R10.z, R7.x, C21.z, C22.z
    15 x: CNDGE R11.x, R7.y, C23.x, C24.x
       y: CNDGE R11.y, R7.y, C23.y, C24.y
       z: CNDGE R11.z, R7.y, C23.z, C24.z
    16 x: CNDGE R12.x, R7.z, C25.x, C26.x
       y: CNDGE R12.y, R7.z, C25.y, C26.y
       z: CNDGE R12.z, R7.z, C25.z, C26.z
    17 x: MUL R13.x, R10.x, R9.x
       y: MUL R13.y, R10.y, R9.x
       z: MUL R13.z, R10.z, R9.x
    18 x: MULADD R13.x, R11.x, R9.y, R13.x
       y: MULADD R13.y, R11.y, R9.y, R13.y
       z: MULADD R13.z, R11.z, R9.y, R13.z
    19 x: MULADD R13.x, R12.x, R9.z, R13.x
       y: MULADD R13.y, R12.y, R9.z, R13.y
       z: MULADD R13.z, R12.z, R9.z, R13.z
    20 x: DOT4 R14.x, R7.x, C28.x
       y: DOT4 ____, R7.y, C28.y
       z: DOT4 ____, R7.z, C28.z
       w: DOT4 ____, R7.w, C28.w
    21 x: MAX R14.x, R14.x, 0.0f
    22 x: MULADD R13.x, C27.x, R14.x, R13.x
       y: MULADD R13.y, C27.y, R14.x, R13.y
       z: MULADD R13.z, C27.z, R14.x, R13.z
    23 x: DOT4 R14.x, R7.x, C33.x
       y: DOT4 ____, R7.y, C33.y
       z: DOT4 ____, R7.z, C33.z
       w: DOT4 ____, R7.w, C33.w
    24 x: MAX R14.x, R14.x, 0.0f
    25 x: MULADD R13.x, C32.x, R14.x, R13.x
       y: MULADD R13.y, C32.y, R14.x, R13.y
       z: MULADD R13.z, C32.z, R14.x, R13.z
    26 x: MUL R13.x, R13.x, R4.x
       y: MUL R13.y, R13.y, R4.y
       z: MUL R13.z, R13.z, R4.z
       w: MOV R13.w, R4.w
    27 x: ADD R15.x, C16.x, -R8.w
    28 x: MUL R15.x, R15.x, C16.y
    29 x: MAX R15.x, R15.x, 0.0f
    30 x: MIN R3.z, R15.x, 1.0f
02 EXP_DONE: POS0, R8.xyzw
03 EXP: PARAM0, R3.xyzw
04 EXP_DONE: PARAM1, R13.xyzw NO_BARRIER
END_OF_PROGRAM
