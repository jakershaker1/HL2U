; vertexlitweighted_hf.vsh - GENERATED from vertexlitweighted.vsh by tools/gen_heightfog_programs.py; do not edit.
;
; vertexlitweighted.vsh - VertexLitGeneric with weighted multi-bone skinning.
;
; The rigid case (vertexlitskinned.vsh) gives each vertex one bone. That is
; enough for a prop bolted to a skeleton, but not for anything that deforms: at
; every joint on a character the surface has to belong partly to both bones, or
; the mesh creases and pulls apart. So each vertex carries up to three bones and
; the weights to mix them.
;
; Two weights are stored and the third is derived. w0 + w1 + w2 = 1 by
; definition - the vertex sits somewhere in the convex hull of its bones - so
; the third is redundant and Source does not spend vertex bandwidth on it. The
; two-bone case falls out for free: w0 + w1 = 1 leaves w2 = 0, and the third
; bone contributes nothing no matter which matrix it names.
;
; Blend the matrices, then transform once - not transform three times and blend
; the results. Both are correct for affine matrices, since the transform is
; linear in the matrix and the sum commutes with it, but blending costs nine
; 4-wide ops and one transform where transforming three times costs three
; transforms of both position and normal: eighteen DOT4 groups against six.
;
; The blended normal is not renormalised. That is Source's behaviour and it is
; deliberate - a blended rotation shortens the normal slightly between two
; bones, which darkens the crease a little, and matching the reference matters
; more here than being locally more correct.
;
; The bone index is clamped before it reaches the address register. The GPU will
; happily read a constant register outside the bone matrices, and a bad index
; would either quietly transform vertices by whatever is in the fog or light
; registers or read past the file entirely. The vertex format allows any byte,
; so anything the engine or a mesh builder gets wrong arrives here first.
;
; The bound is 52, the largest bone index, because the table is now stored by
; row: row 0 of every bone at C64..C116, row 1 at C117..C169, row 2 at
; C170..C222, so AR is the bone index rather than three times it and one matrix
; is three reads at the same AR from three bases. Keep this in step with
; MAX_BONE_MATRICES in shaderapiwiiu.cpp.
;
; It was 156 - 52 * 3, for three consecutive registers per matrix - and before
; that 45, a MAX_BONE_MATRICES of 16, which silently folded every bone past the
; sixteenth onto the sixteenth. The 156 was right about the arithmetic and
; still wrong, because a relative read stops resolving once AR exceeds about 92
; under Cemu: AR 90 reads the right register, AR 93 reads zero, measured
; against the operand's own base rather than any absolute register. At three
; registers per matrix that is bone 31, so the back half of a citizen's
; skeleton read zero and threw its vertices at the world origin. Row-major
; addressing keeps AR at 0..52 and never approaches it. docs/WORLD.md 9.17.
;
; MOVA_FLOOR, not MOVA_INT - see vertexlitskinned.vsh, which is where that cost
; an afternoon. AR is written in its own group before anything reads it: the
; address register is not forwarded within a group.
;
; Register allocation: the assembler maps attributes onto GPRs sequentially from
; R1 in location order, so six attributes occupy R1..R6 and scratch starts above
; them. Dump the .gsh and read the attribute table rather than assuming this.
;
;   location 0  aPosition   -> R1      R7..R9   blended matrix rows
;   location 1  aNormal     -> R2      R10  world position, R11 world normal
;   location 2  aTexCoord   -> R3      R12  weights, R13 scaled bone indices
;   location 3  aColour     -> R4      R14  clip position, R15 normal squared
;   location 4  aBoneIndex  -> R5      R16..R18 ambient cube selects
;   location 5  aBoneWeight -> R6      R19  lighting, R20 N dot L
;                                      R21  fog, R22 MOVA scratch
;
; Lighting is identical to vertexlit.vsh - see it for the ambient cube, the
; four lights and the gamma step.
;
; Two ALU clauses, not one. The assembler caps a single ALU clause at 128
; instruction slots, and enforces it as a bitfield assertion rather than a
; clean diagnostic - that assertion is what caught the original single-clause
; draft of this shader. The two clauses here measure 54 and 88 slots, 142
; together, so a single clause still could not hold it. The split falls after
; the matrix blend, which is where the address register stops being needed,
; so nothing depends on AR across the boundary. Group numbering is
; shader-wide and continues through the split; only the CF indices in the
; first column count the clauses.
;
; The ALU clauses carry no comments because the assembler will not take them
; there - a comment line between "01 ALU:" and its first instruction is a
; syntax error pointing at the instruction after it. So the walkthrough lives
; here, by group number:
;
;   0-1    w2 = 1 - w0 - w1. The two stored weights leave the third implied.
;   2      UNORM byte -> bone index. The 255 just undoes the normalisation;
;          the row-major table makes the stride 1, so there is nothing else to
;          fold in.
;   3      Clamp, so a bad index cannot address outside the bone matrices.
;   4-7    M  = w0 * M0.
;   8-11   M += w1 * M1.
;   12-15  M += w2 * M2.
;   16-19  World position, one transform with the blended matrix. aPosition
;          arrives with w = 1, so the translation column applies.
;   20-22  World normal. aNormal arrives with w = 0, so it does not.
;   23-26  Clip position: the view-projection alone, since the bone matrices
;          already did the model half.
;   27-33  Ambient cube - a face per axis chosen by the sign of the normal,
;          weighted by the normal squared.
;   then   Lights 0-3 (C27..C46) and the gamma step, each in an ALU clause of
;          its own - see vertexlit.vsh.
;   40     Modulate by vertex colour.
;   41-44  Fog factor from clip w, saturated by hand: there is no modifier.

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
; $ATTRIB_VARS[5].name = "aBoneWeight"
; $ATTRIB_VARS[5].type = "vec4"
; $ATTRIB_VARS[5].location = 5

; $SPI_VS_OUT_CONFIG.VS_EXPORT_COUNT = 1
; $NUM_SPI_VS_OUT_ID = 1
; $SPI_VS_OUT_ID[0].SEMANTIC_0 = 0
; $SPI_VS_OUT_ID[0].SEMANTIC_1 = 1

00 CALL_FS NO_BARRIER
01 ALU: USES_WATERFALL
    0  x: MOV R12.x, R6.x
       y: MOV R12.y, R6.y
       z: ADD R12.z, 1.0f, -R6.x
    1  z: ADD R12.z, R12.z, -R6.y

    2  x: MUL R13.x, R5.x, (0x437F0000, 255.0f)
       y: MUL R13.y, R5.y, (0x437F0000, 255.0f)
       z: MUL R13.z, R5.z, (0x437F0000, 255.0f)
    3  x: MIN R13.x, R13.x, (0x42500000, 52.0f)
       y: MIN R13.y, R13.y, (0x42500000, 52.0f)
       z: MIN R13.z, R13.z, (0x42500000, 52.0f)

    4  x: MOVA_FLOOR R22.x, R13.x
    5  x: MUL R7.x, C64[AR.x].x, R12.x
       y: MUL R7.y, C64[AR.x].y, R12.x
       z: MUL R7.z, C64[AR.x].z, R12.x
       w: MUL R7.w, C64[AR.x].w, R12.x
    6  x: MUL R8.x, C117[AR.x].x, R12.x
       y: MUL R8.y, C117[AR.x].y, R12.x
       z: MUL R8.z, C117[AR.x].z, R12.x
       w: MUL R8.w, C117[AR.x].w, R12.x
    7  x: MUL R9.x, C170[AR.x].x, R12.x
       y: MUL R9.y, C170[AR.x].y, R12.x
       z: MUL R9.z, C170[AR.x].z, R12.x
       w: MUL R9.w, C170[AR.x].w, R12.x

    8  x: MOVA_FLOOR R22.x, R13.y
    9  x: MULADD R7.x, C64[AR.x].x, R12.y, R7.x
       y: MULADD R7.y, C64[AR.x].y, R12.y, R7.y
       z: MULADD R7.z, C64[AR.x].z, R12.y, R7.z
       w: MULADD R7.w, C64[AR.x].w, R12.y, R7.w
    10 x: MULADD R8.x, C117[AR.x].x, R12.y, R8.x
       y: MULADD R8.y, C117[AR.x].y, R12.y, R8.y
       z: MULADD R8.z, C117[AR.x].z, R12.y, R8.z
       w: MULADD R8.w, C117[AR.x].w, R12.y, R8.w
    11 x: MULADD R9.x, C170[AR.x].x, R12.y, R9.x
       y: MULADD R9.y, C170[AR.x].y, R12.y, R9.y
       z: MULADD R9.z, C170[AR.x].z, R12.y, R9.z
       w: MULADD R9.w, C170[AR.x].w, R12.y, R9.w

    12 x: MOVA_FLOOR R22.x, R13.z
    13 x: MULADD R7.x, C64[AR.x].x, R12.z, R7.x
       y: MULADD R7.y, C64[AR.x].y, R12.z, R7.y
       z: MULADD R7.z, C64[AR.x].z, R12.z, R7.z
       w: MULADD R7.w, C64[AR.x].w, R12.z, R7.w
    14 x: MULADD R8.x, C117[AR.x].x, R12.z, R8.x
       y: MULADD R8.y, C117[AR.x].y, R12.z, R8.y
       z: MULADD R8.z, C117[AR.x].z, R12.z, R8.z
       w: MULADD R8.w, C117[AR.x].w, R12.z, R8.w
    15 x: MULADD R9.x, C170[AR.x].x, R12.z, R9.x
       y: MULADD R9.y, C170[AR.x].y, R12.z, R9.y
       z: MULADD R9.z, C170[AR.x].z, R12.z, R9.z
       w: MULADD R9.w, C170[AR.x].w, R12.z, R9.w

02 ALU:
    16 x: DOT4 R10.x, R1.x, R7.x
       y: DOT4 ____, R1.y, R7.y
       z: DOT4 ____, R1.z, R7.z
       w: DOT4 ____, R1.w, R7.w
    17 x: DOT4 ____, R1.y, R8.y
       y: DOT4 R10.y, R1.x, R8.x
       z: DOT4 ____, R1.z, R8.z
       w: DOT4 ____, R1.w, R8.w
    18 x: DOT4 ____, R1.z, R9.z
       y: DOT4 ____, R1.y, R9.y
       z: DOT4 R10.z, R1.x, R9.x
       w: DOT4 ____, R1.w, R9.w
    19 w: MOV R10.w, 1.0f

    20 x: DOT4 R11.x, R2.x, R7.x
       y: DOT4 ____, R2.y, R7.y
       z: DOT4 ____, R2.z, R7.z
       w: DOT4 ____, R2.w, R7.w
    21 x: DOT4 ____, R2.y, R8.y
       y: DOT4 R11.y, R2.x, R8.x
       z: DOT4 ____, R2.z, R8.z
       w: DOT4 ____, R2.w, R8.w
    22 x: DOT4 ____, R2.z, R9.z
       y: DOT4 ____, R2.y, R9.y
       z: DOT4 R11.z, R2.x, R9.x
       w: DOT4 ____, R2.w, R9.w

    23 x: DOT4 R14.x, R10.x, C8.x
       y: DOT4 ____, R10.y, C8.y
       z: DOT4 ____, R10.z, C8.z
       w: DOT4 ____, R10.w, C8.w
    24 x: DOT4 ____, R10.x, C9.x
       y: DOT4 R14.y, R10.y, C9.y
       z: DOT4 ____, R10.z, C9.z
       w: DOT4 ____, R10.w, C9.w
    25 x: DOT4 ____, R10.x, C10.x
       y: DOT4 ____, R10.y, C10.y
       z: DOT4 R14.z, R10.z, C10.z
       w: DOT4 ____, R10.w, C10.w
    26 x: DOT4 ____, R10.x, C11.x
       y: DOT4 ____, R10.y, C11.y
       z: DOT4 ____, R10.z, C11.z
       w: DOT4 R14.w, R10.w, C11.w

    27 x: MUL R15.x, R11.x, R11.x
       y: MUL R15.y, R11.y, R11.y
       z: MUL R15.z, R11.z, R11.z
    28 x: CNDGE R16.x, R11.x, C21.x, C22.x
       y: CNDGE R16.y, R11.x, C21.y, C22.y
    29 z: CNDGE R16.z, R11.x, C21.z, C22.z
    30 x: CNDGE R17.x, R11.y, C23.x, C24.x
       y: CNDGE R17.y, R11.y, C23.y, C24.y
    31 z: CNDGE R17.z, R11.y, C23.z, C24.z
    32 x: CNDGE R18.x, R11.z, C25.x, C26.x
       y: CNDGE R18.y, R11.z, C25.y, C26.y
    33 z: CNDGE R18.z, R11.z, C25.z, C26.z
    34 x: MUL R19.x, R16.x, R15.x
       y: MUL R19.y, R16.y, R15.x
       z: MUL R19.z, R16.z, R15.x
    35 x: MULADD R19.x, R17.x, R15.y, R19.x
       y: MULADD R19.y, R17.y, R15.y, R19.y
       z: MULADD R19.z, R17.z, R15.y, R19.z
    36 x: MULADD R19.x, R18.x, R15.z, R19.x
       y: MULADD R19.y, R18.y, R15.z, R19.y
       z: MULADD R19.z, R18.z, R15.z, R19.z

03 ALU:
    37 x: MOV R24.x, R11.x
       y: MOV R24.y, R11.y
       z: MOV R24.z, R11.z
       w: MOV R24.w, 0.0f
04 ALU:
    38 x: ADD R25.x, C29.x, -R10.x
       y: ADD R25.y, C29.y, -R10.y
       z: ADD R25.z, C29.z, -R10.z
       w: MOV R25.w, 0.0f
    39 x: DOT4 R26.x, R25.x, R25.x
       y: DOT4 ____, R25.y, R25.y
       z: DOT4 ____, R25.z, R25.z
       w: DOT4 ____, R25.w, R25.w
    40 t: RECIPSQRT_IEEE R26.y, R26.x
    41 z: MUL R26.z, R26.x, R26.y
    42 x: MUL R25.x, R25.x, R26.y
       y: MUL R25.y, R25.y, R26.y
       z: MUL R25.z, R25.z, R26.y
    43 x: MULADD R27.x, C31.y, R26.z, C31.x
    44 x: MULADD R27.x, C31.z, R26.x, R27.x
    45 t: RECIP_IEEE R27.y, R27.x
    46 x: DOT4 ____, -R25.x, C28.x
       y: DOT4 ____, -R25.y, C28.y
       z: DOT4 R27.z, -R25.z, C28.z
       w: DOT4 ____, -R25.w, C28.w
    47 z: ADD R27.z, R27.z, -C30.z
    48 z: MUL R27.z, R27.z, C30.w
    49 z: MAX R27.z, R27.z, (0x38D1B717, 0.0001f)
    50 t: LOG_CLAMPED R27.w, R27.z
    51 w: MUL R27.w, R27.w, C30.x
    52 t: EXP_IEEE R27.z, R27.w
    53 z: MIN R27.z, R27.z, 1.0f
    54 w: ADD R27.w, 1.0f, -C28.w
    55 z: MULADD R27.z, R27.z, C28.w, R27.w
    56 z: MUL R27.z, R27.z, R27.y
    57 w: ADD R27.w, 1.0f, -R27.z
    58 z: MULADD R27.z, R27.w, C27.w, R27.z
    59 x: ADD R28.x, -C28.x, -R25.x
       y: ADD R28.y, -C28.y, -R25.y
       z: ADD R28.z, -C28.z, -R25.z
       w: MOV R28.w, 0.0f
    60 x: MULADD R28.x, R28.x, C27.w, R25.x
       y: MULADD R28.y, R28.y, C27.w, R25.y
       z: MULADD R28.z, R28.z, C27.w, R25.z
    61 x: DOT4 ____, R24.x, R28.x
       y: DOT4 ____, R24.y, R28.y
       z: DOT4 ____, R24.z, R28.z
       w: DOT4 R27.w, R24.w, R28.w
    62 x: MAX R27.x, R27.w, 0.0f
       y: MULADD R27.y, R27.w, (0x3F000000, 0.5f), (0x3F000000, 0.5f)
    63 y: MAX R27.y, R27.y, 0.0f
    64 y: MIN R27.y, R27.y, 1.0f
    65 y: MUL R27.y, R27.y, R27.y
    66 y: ADD R27.y, R27.y, -R27.x
    67 w: MULADD R27.w, R27.y, C48.x, R27.x
    68 w: MUL R27.w, R27.w, R27.z
    69 x: MULADD R19.x, C27.x, R27.w, R19.x
       y: MULADD R19.y, C27.y, R27.w, R19.y
       z: MULADD R19.z, C27.z, R27.w, R19.z
05 ALU:
    70 x: ADD R25.x, C34.x, -R10.x
       y: ADD R25.y, C34.y, -R10.y
       z: ADD R25.z, C34.z, -R10.z
       w: MOV R25.w, 0.0f
    71 x: DOT4 R26.x, R25.x, R25.x
       y: DOT4 ____, R25.y, R25.y
       z: DOT4 ____, R25.z, R25.z
       w: DOT4 ____, R25.w, R25.w
    72 t: RECIPSQRT_IEEE R26.y, R26.x
    73 z: MUL R26.z, R26.x, R26.y
    74 x: MUL R25.x, R25.x, R26.y
       y: MUL R25.y, R25.y, R26.y
       z: MUL R25.z, R25.z, R26.y
    75 x: MULADD R27.x, C36.y, R26.z, C36.x
    76 x: MULADD R27.x, C36.z, R26.x, R27.x
    77 t: RECIP_IEEE R27.y, R27.x
    78 x: DOT4 ____, -R25.x, C33.x
       y: DOT4 ____, -R25.y, C33.y
       z: DOT4 R27.z, -R25.z, C33.z
       w: DOT4 ____, -R25.w, C33.w
    79 z: ADD R27.z, R27.z, -C35.z
    80 z: MUL R27.z, R27.z, C35.w
    81 z: MAX R27.z, R27.z, (0x38D1B717, 0.0001f)
    82 t: LOG_CLAMPED R27.w, R27.z
    83 w: MUL R27.w, R27.w, C35.x
    84 t: EXP_IEEE R27.z, R27.w
    85 z: MIN R27.z, R27.z, 1.0f
    86 w: ADD R27.w, 1.0f, -C33.w
    87 z: MULADD R27.z, R27.z, C33.w, R27.w
    88 z: MUL R27.z, R27.z, R27.y
    89 w: ADD R27.w, 1.0f, -R27.z
    90 z: MULADD R27.z, R27.w, C32.w, R27.z
    91 x: ADD R28.x, -C33.x, -R25.x
       y: ADD R28.y, -C33.y, -R25.y
       z: ADD R28.z, -C33.z, -R25.z
       w: MOV R28.w, 0.0f
    92 x: MULADD R28.x, R28.x, C32.w, R25.x
       y: MULADD R28.y, R28.y, C32.w, R25.y
       z: MULADD R28.z, R28.z, C32.w, R25.z
    93 x: DOT4 ____, R24.x, R28.x
       y: DOT4 ____, R24.y, R28.y
       z: DOT4 ____, R24.z, R28.z
       w: DOT4 R27.w, R24.w, R28.w
    94 x: MAX R27.x, R27.w, 0.0f
       y: MULADD R27.y, R27.w, (0x3F000000, 0.5f), (0x3F000000, 0.5f)
    95 y: MAX R27.y, R27.y, 0.0f
    96 y: MIN R27.y, R27.y, 1.0f
    97 y: MUL R27.y, R27.y, R27.y
    98 y: ADD R27.y, R27.y, -R27.x
    99 w: MULADD R27.w, R27.y, C48.x, R27.x
    100 w: MUL R27.w, R27.w, R27.z
    101 x: MULADD R19.x, C32.x, R27.w, R19.x
       y: MULADD R19.y, C32.y, R27.w, R19.y
       z: MULADD R19.z, C32.z, R27.w, R19.z
06 ALU:
    102 x: ADD R25.x, C39.x, -R10.x
       y: ADD R25.y, C39.y, -R10.y
       z: ADD R25.z, C39.z, -R10.z
       w: MOV R25.w, 0.0f
    103 x: DOT4 R26.x, R25.x, R25.x
       y: DOT4 ____, R25.y, R25.y
       z: DOT4 ____, R25.z, R25.z
       w: DOT4 ____, R25.w, R25.w
    104 t: RECIPSQRT_IEEE R26.y, R26.x
    105 z: MUL R26.z, R26.x, R26.y
    106 x: MUL R25.x, R25.x, R26.y
       y: MUL R25.y, R25.y, R26.y
       z: MUL R25.z, R25.z, R26.y
    107 x: MULADD R27.x, C41.y, R26.z, C41.x
    108 x: MULADD R27.x, C41.z, R26.x, R27.x
    109 t: RECIP_IEEE R27.y, R27.x
    110 x: DOT4 ____, -R25.x, C38.x
       y: DOT4 ____, -R25.y, C38.y
       z: DOT4 R27.z, -R25.z, C38.z
       w: DOT4 ____, -R25.w, C38.w
    111 z: ADD R27.z, R27.z, -C40.z
    112 z: MUL R27.z, R27.z, C40.w
    113 z: MAX R27.z, R27.z, (0x38D1B717, 0.0001f)
    114 t: LOG_CLAMPED R27.w, R27.z
    115 w: MUL R27.w, R27.w, C40.x
    116 t: EXP_IEEE R27.z, R27.w
    117 z: MIN R27.z, R27.z, 1.0f
    118 w: ADD R27.w, 1.0f, -C38.w
    119 z: MULADD R27.z, R27.z, C38.w, R27.w
    120 z: MUL R27.z, R27.z, R27.y
    121 w: ADD R27.w, 1.0f, -R27.z
    122 z: MULADD R27.z, R27.w, C37.w, R27.z
    123 x: ADD R28.x, -C38.x, -R25.x
       y: ADD R28.y, -C38.y, -R25.y
       z: ADD R28.z, -C38.z, -R25.z
       w: MOV R28.w, 0.0f
    124 x: MULADD R28.x, R28.x, C37.w, R25.x
       y: MULADD R28.y, R28.y, C37.w, R25.y
       z: MULADD R28.z, R28.z, C37.w, R25.z
    125 x: DOT4 ____, R24.x, R28.x
       y: DOT4 ____, R24.y, R28.y
       z: DOT4 ____, R24.z, R28.z
       w: DOT4 R27.w, R24.w, R28.w
    126 x: MAX R27.x, R27.w, 0.0f
       y: MULADD R27.y, R27.w, (0x3F000000, 0.5f), (0x3F000000, 0.5f)
    127 y: MAX R27.y, R27.y, 0.0f
    128 y: MIN R27.y, R27.y, 1.0f
    129 y: MUL R27.y, R27.y, R27.y
    130 y: ADD R27.y, R27.y, -R27.x
    131 w: MULADD R27.w, R27.y, C48.x, R27.x
    132 w: MUL R27.w, R27.w, R27.z
    133 x: MULADD R19.x, C37.x, R27.w, R19.x
       y: MULADD R19.y, C37.y, R27.w, R19.y
       z: MULADD R19.z, C37.z, R27.w, R19.z
07 ALU:
    134 x: ADD R25.x, C44.x, -R10.x
       y: ADD R25.y, C44.y, -R10.y
       z: ADD R25.z, C44.z, -R10.z
       w: MOV R25.w, 0.0f
    135 x: DOT4 R26.x, R25.x, R25.x
       y: DOT4 ____, R25.y, R25.y
       z: DOT4 ____, R25.z, R25.z
       w: DOT4 ____, R25.w, R25.w
    136 t: RECIPSQRT_IEEE R26.y, R26.x
    137 z: MUL R26.z, R26.x, R26.y
    138 x: MUL R25.x, R25.x, R26.y
       y: MUL R25.y, R25.y, R26.y
       z: MUL R25.z, R25.z, R26.y
    139 x: MULADD R27.x, C46.y, R26.z, C46.x
    140 x: MULADD R27.x, C46.z, R26.x, R27.x
    141 t: RECIP_IEEE R27.y, R27.x
    142 x: DOT4 ____, -R25.x, C43.x
       y: DOT4 ____, -R25.y, C43.y
       z: DOT4 R27.z, -R25.z, C43.z
       w: DOT4 ____, -R25.w, C43.w
    143 z: ADD R27.z, R27.z, -C45.z
    144 z: MUL R27.z, R27.z, C45.w
    145 z: MAX R27.z, R27.z, (0x38D1B717, 0.0001f)
    146 t: LOG_CLAMPED R27.w, R27.z
    147 w: MUL R27.w, R27.w, C45.x
    148 t: EXP_IEEE R27.z, R27.w
    149 z: MIN R27.z, R27.z, 1.0f
    150 w: ADD R27.w, 1.0f, -C43.w
    151 z: MULADD R27.z, R27.z, C43.w, R27.w
    152 z: MUL R27.z, R27.z, R27.y
    153 w: ADD R27.w, 1.0f, -R27.z
    154 z: MULADD R27.z, R27.w, C42.w, R27.z
    155 x: ADD R28.x, -C43.x, -R25.x
       y: ADD R28.y, -C43.y, -R25.y
       z: ADD R28.z, -C43.z, -R25.z
       w: MOV R28.w, 0.0f
    156 x: MULADD R28.x, R28.x, C42.w, R25.x
       y: MULADD R28.y, R28.y, C42.w, R25.y
       z: MULADD R28.z, R28.z, C42.w, R25.z
    157 x: DOT4 ____, R24.x, R28.x
       y: DOT4 ____, R24.y, R28.y
       z: DOT4 ____, R24.z, R28.z
       w: DOT4 R27.w, R24.w, R28.w
    158 x: MAX R27.x, R27.w, 0.0f
       y: MULADD R27.y, R27.w, (0x3F000000, 0.5f), (0x3F000000, 0.5f)
    159 y: MAX R27.y, R27.y, 0.0f
    160 y: MIN R27.y, R27.y, 1.0f
    161 y: MUL R27.y, R27.y, R27.y
    162 y: ADD R27.y, R27.y, -R27.x
    163 w: MULADD R27.w, R27.y, C48.x, R27.x
    164 w: MUL R27.w, R27.w, R27.z
    165 x: MULADD R19.x, C42.x, R27.w, R19.x
       y: MULADD R19.y, C42.y, R27.w, R19.y
       z: MULADD R19.z, C42.z, R27.w, R19.z
08 ALU:
    166 t: LOG_CLAMPED R25.x, R19.x
    167 x: MUL R25.x, R25.x, (0x3EE8BA2F, 0.45454545454545453f)
    168 t: EXP_IEEE R19.x, R25.x
    169 t: LOG_CLAMPED R25.y, R19.y
    170 y: MUL R25.y, R25.y, (0x3EE8BA2F, 0.45454545454545453f)
    171 t: EXP_IEEE R19.y, R25.y
    172 t: LOG_CLAMPED R25.z, R19.z
    173 z: MUL R25.z, R25.z, (0x3EE8BA2F, 0.45454545454545453f)
    174 t: EXP_IEEE R19.z, R25.z
09 ALU:
    175 x: MUL R19.x, R19.x, R4.x
       y: MUL R19.y, R19.y, R4.y
       z: MUL R19.z, R19.z, R4.z
       w: MOV R19.w, R4.w

    176 z: ADD R3.z, C2.w, -R10.z
       w: MOV R3.w, R14.w
10 EXP_DONE: POS0, R14.xyzw
11 EXP: PARAM0, R3.xyzw
12 EXP_DONE: PARAM1, R19.xyzw NO_BARRIER
END_OF_PROGRAM
