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
; Lighting is identical to vertexlit.vsh - see it for the ambient cube, the
; four lights and the gamma step. The only difference is where the world-space position and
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
02 ALU:
    20 x: MOV R18.x, R7.x
       y: MOV R18.y, R7.y
       z: MOV R18.z, R7.z
       w: MOV R18.w, 0.0f
03 ALU:
    21 x: ADD R19.x, C29.x, -R6.x
       y: ADD R19.y, C29.y, -R6.y
       z: ADD R19.z, C29.z, -R6.z
       w: MOV R19.w, 0.0f
    22 x: DOT4 R20.x, R19.x, R19.x
       y: DOT4 ____, R19.y, R19.y
       z: DOT4 ____, R19.z, R19.z
       w: DOT4 ____, R19.w, R19.w
    23 t: RECIPSQRT_IEEE R20.y, R20.x
    24 z: MUL R20.z, R20.x, R20.y
    25 x: MUL R19.x, R19.x, R20.y
       y: MUL R19.y, R19.y, R20.y
       z: MUL R19.z, R19.z, R20.y
    26 x: MULADD R21.x, C31.y, R20.z, C31.x
    27 x: MULADD R21.x, C31.z, R20.x, R21.x
    28 t: RECIP_IEEE R21.y, R21.x
    29 x: DOT4 ____, -R19.x, C28.x
       y: DOT4 ____, -R19.y, C28.y
       z: DOT4 R21.z, -R19.z, C28.z
       w: DOT4 ____, -R19.w, C28.w
    30 z: ADD R21.z, R21.z, -C30.z
    31 z: MUL R21.z, R21.z, C30.w
    32 z: MAX R21.z, R21.z, (0x38D1B717, 0.0001f)
    33 t: LOG_CLAMPED R21.w, R21.z
    34 w: MUL R21.w, R21.w, C30.x
    35 t: EXP_IEEE R21.z, R21.w
    36 z: MIN R21.z, R21.z, 1.0f
    37 w: ADD R21.w, 1.0f, -C28.w
    38 z: MULADD R21.z, R21.z, C28.w, R21.w
    39 z: MUL R21.z, R21.z, R21.y
    40 w: ADD R21.w, 1.0f, -R21.z
    41 z: MULADD R21.z, R21.w, C27.w, R21.z
    42 x: ADD R22.x, -C28.x, -R19.x
       y: ADD R22.y, -C28.y, -R19.y
       z: ADD R22.z, -C28.z, -R19.z
       w: MOV R22.w, 0.0f
    43 x: MULADD R22.x, R22.x, C27.w, R19.x
       y: MULADD R22.y, R22.y, C27.w, R19.y
       z: MULADD R22.z, R22.z, C27.w, R19.z
    44 x: DOT4 ____, R18.x, R22.x
       y: DOT4 ____, R18.y, R22.y
       z: DOT4 ____, R18.z, R22.z
       w: DOT4 R21.w, R18.w, R22.w
    45 w: MAX R21.w, R21.w, 0.0f
    46 w: MUL R21.w, R21.w, R21.z
    47 x: MULADD R13.x, C27.x, R21.w, R13.x
       y: MULADD R13.y, C27.y, R21.w, R13.y
       z: MULADD R13.z, C27.z, R21.w, R13.z
04 ALU:
    48 x: ADD R19.x, C34.x, -R6.x
       y: ADD R19.y, C34.y, -R6.y
       z: ADD R19.z, C34.z, -R6.z
       w: MOV R19.w, 0.0f
    49 x: DOT4 R20.x, R19.x, R19.x
       y: DOT4 ____, R19.y, R19.y
       z: DOT4 ____, R19.z, R19.z
       w: DOT4 ____, R19.w, R19.w
    50 t: RECIPSQRT_IEEE R20.y, R20.x
    51 z: MUL R20.z, R20.x, R20.y
    52 x: MUL R19.x, R19.x, R20.y
       y: MUL R19.y, R19.y, R20.y
       z: MUL R19.z, R19.z, R20.y
    53 x: MULADD R21.x, C36.y, R20.z, C36.x
    54 x: MULADD R21.x, C36.z, R20.x, R21.x
    55 t: RECIP_IEEE R21.y, R21.x
    56 x: DOT4 ____, -R19.x, C33.x
       y: DOT4 ____, -R19.y, C33.y
       z: DOT4 R21.z, -R19.z, C33.z
       w: DOT4 ____, -R19.w, C33.w
    57 z: ADD R21.z, R21.z, -C35.z
    58 z: MUL R21.z, R21.z, C35.w
    59 z: MAX R21.z, R21.z, (0x38D1B717, 0.0001f)
    60 t: LOG_CLAMPED R21.w, R21.z
    61 w: MUL R21.w, R21.w, C35.x
    62 t: EXP_IEEE R21.z, R21.w
    63 z: MIN R21.z, R21.z, 1.0f
    64 w: ADD R21.w, 1.0f, -C33.w
    65 z: MULADD R21.z, R21.z, C33.w, R21.w
    66 z: MUL R21.z, R21.z, R21.y
    67 w: ADD R21.w, 1.0f, -R21.z
    68 z: MULADD R21.z, R21.w, C32.w, R21.z
    69 x: ADD R22.x, -C33.x, -R19.x
       y: ADD R22.y, -C33.y, -R19.y
       z: ADD R22.z, -C33.z, -R19.z
       w: MOV R22.w, 0.0f
    70 x: MULADD R22.x, R22.x, C32.w, R19.x
       y: MULADD R22.y, R22.y, C32.w, R19.y
       z: MULADD R22.z, R22.z, C32.w, R19.z
    71 x: DOT4 ____, R18.x, R22.x
       y: DOT4 ____, R18.y, R22.y
       z: DOT4 ____, R18.z, R22.z
       w: DOT4 R21.w, R18.w, R22.w
    72 w: MAX R21.w, R21.w, 0.0f
    73 w: MUL R21.w, R21.w, R21.z
    74 x: MULADD R13.x, C32.x, R21.w, R13.x
       y: MULADD R13.y, C32.y, R21.w, R13.y
       z: MULADD R13.z, C32.z, R21.w, R13.z
05 ALU:
    75 x: ADD R19.x, C39.x, -R6.x
       y: ADD R19.y, C39.y, -R6.y
       z: ADD R19.z, C39.z, -R6.z
       w: MOV R19.w, 0.0f
    76 x: DOT4 R20.x, R19.x, R19.x
       y: DOT4 ____, R19.y, R19.y
       z: DOT4 ____, R19.z, R19.z
       w: DOT4 ____, R19.w, R19.w
    77 t: RECIPSQRT_IEEE R20.y, R20.x
    78 z: MUL R20.z, R20.x, R20.y
    79 x: MUL R19.x, R19.x, R20.y
       y: MUL R19.y, R19.y, R20.y
       z: MUL R19.z, R19.z, R20.y
    80 x: MULADD R21.x, C41.y, R20.z, C41.x
    81 x: MULADD R21.x, C41.z, R20.x, R21.x
    82 t: RECIP_IEEE R21.y, R21.x
    83 x: DOT4 ____, -R19.x, C38.x
       y: DOT4 ____, -R19.y, C38.y
       z: DOT4 R21.z, -R19.z, C38.z
       w: DOT4 ____, -R19.w, C38.w
    84 z: ADD R21.z, R21.z, -C40.z
    85 z: MUL R21.z, R21.z, C40.w
    86 z: MAX R21.z, R21.z, (0x38D1B717, 0.0001f)
    87 t: LOG_CLAMPED R21.w, R21.z
    88 w: MUL R21.w, R21.w, C40.x
    89 t: EXP_IEEE R21.z, R21.w
    90 z: MIN R21.z, R21.z, 1.0f
    91 w: ADD R21.w, 1.0f, -C38.w
    92 z: MULADD R21.z, R21.z, C38.w, R21.w
    93 z: MUL R21.z, R21.z, R21.y
    94 w: ADD R21.w, 1.0f, -R21.z
    95 z: MULADD R21.z, R21.w, C37.w, R21.z
    96 x: ADD R22.x, -C38.x, -R19.x
       y: ADD R22.y, -C38.y, -R19.y
       z: ADD R22.z, -C38.z, -R19.z
       w: MOV R22.w, 0.0f
    97 x: MULADD R22.x, R22.x, C37.w, R19.x
       y: MULADD R22.y, R22.y, C37.w, R19.y
       z: MULADD R22.z, R22.z, C37.w, R19.z
    98 x: DOT4 ____, R18.x, R22.x
       y: DOT4 ____, R18.y, R22.y
       z: DOT4 ____, R18.z, R22.z
       w: DOT4 R21.w, R18.w, R22.w
    99 w: MAX R21.w, R21.w, 0.0f
    100 w: MUL R21.w, R21.w, R21.z
    101 x: MULADD R13.x, C37.x, R21.w, R13.x
       y: MULADD R13.y, C37.y, R21.w, R13.y
       z: MULADD R13.z, C37.z, R21.w, R13.z
06 ALU:
    102 x: ADD R19.x, C44.x, -R6.x
       y: ADD R19.y, C44.y, -R6.y
       z: ADD R19.z, C44.z, -R6.z
       w: MOV R19.w, 0.0f
    103 x: DOT4 R20.x, R19.x, R19.x
       y: DOT4 ____, R19.y, R19.y
       z: DOT4 ____, R19.z, R19.z
       w: DOT4 ____, R19.w, R19.w
    104 t: RECIPSQRT_IEEE R20.y, R20.x
    105 z: MUL R20.z, R20.x, R20.y
    106 x: MUL R19.x, R19.x, R20.y
       y: MUL R19.y, R19.y, R20.y
       z: MUL R19.z, R19.z, R20.y
    107 x: MULADD R21.x, C46.y, R20.z, C46.x
    108 x: MULADD R21.x, C46.z, R20.x, R21.x
    109 t: RECIP_IEEE R21.y, R21.x
    110 x: DOT4 ____, -R19.x, C43.x
       y: DOT4 ____, -R19.y, C43.y
       z: DOT4 R21.z, -R19.z, C43.z
       w: DOT4 ____, -R19.w, C43.w
    111 z: ADD R21.z, R21.z, -C45.z
    112 z: MUL R21.z, R21.z, C45.w
    113 z: MAX R21.z, R21.z, (0x38D1B717, 0.0001f)
    114 t: LOG_CLAMPED R21.w, R21.z
    115 w: MUL R21.w, R21.w, C45.x
    116 t: EXP_IEEE R21.z, R21.w
    117 z: MIN R21.z, R21.z, 1.0f
    118 w: ADD R21.w, 1.0f, -C43.w
    119 z: MULADD R21.z, R21.z, C43.w, R21.w
    120 z: MUL R21.z, R21.z, R21.y
    121 w: ADD R21.w, 1.0f, -R21.z
    122 z: MULADD R21.z, R21.w, C42.w, R21.z
    123 x: ADD R22.x, -C43.x, -R19.x
       y: ADD R22.y, -C43.y, -R19.y
       z: ADD R22.z, -C43.z, -R19.z
       w: MOV R22.w, 0.0f
    124 x: MULADD R22.x, R22.x, C42.w, R19.x
       y: MULADD R22.y, R22.y, C42.w, R19.y
       z: MULADD R22.z, R22.z, C42.w, R19.z
    125 x: DOT4 ____, R18.x, R22.x
       y: DOT4 ____, R18.y, R22.y
       z: DOT4 ____, R18.z, R22.z
       w: DOT4 R21.w, R18.w, R22.w
    126 w: MAX R21.w, R21.w, 0.0f
    127 w: MUL R21.w, R21.w, R21.z
    128 x: MULADD R13.x, C42.x, R21.w, R13.x
       y: MULADD R13.y, C42.y, R21.w, R13.y
       z: MULADD R13.z, C42.z, R21.w, R13.z
07 ALU:
    129 t: LOG_CLAMPED R19.x, R13.x
    130 x: MUL R19.x, R19.x, (0x3EE8BA2F, 0.45454545454545453f)
    131 t: EXP_IEEE R13.x, R19.x
    132 t: LOG_CLAMPED R19.y, R13.y
    133 y: MUL R19.y, R19.y, (0x3EE8BA2F, 0.45454545454545453f)
    134 t: EXP_IEEE R13.y, R19.y
    135 t: LOG_CLAMPED R19.z, R13.z
    136 z: MUL R19.z, R19.z, (0x3EE8BA2F, 0.45454545454545453f)
    137 t: EXP_IEEE R13.z, R19.z
08 ALU:
    138 x: MUL R13.x, R13.x, R4.x
       y: MUL R13.y, R13.y, R4.y
       z: MUL R13.z, R13.z, R4.z
       w: MOV R13.w, R4.w
    139 x: ADD R15.x, C16.x, -R8.w
    140 x: MUL R15.x, R15.x, C16.y
    141 x: MAX R15.x, R15.x, 0.0f
    142 x: MIN R3.z, R15.x, 1.0f
09 EXP_DONE: POS0, R8.xyzw
10 EXP: PARAM0, R3.xyzw
11 EXP_DONE: PARAM1, R13.xyzw NO_BARRIER
END_OF_PROGRAM
