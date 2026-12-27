; shadowmodelweighted.vsh - shadowmodel.vsh with up to three blended bones.
;
; The matrix blend and the index clamp are depthuvweighted.vsh's, group for
; group (R7..R9 the blended rows, R12 weights, R13 indices, R22 MOVA
; scratch). Position and normal go through the blended rows, then the position
; through cViewProj (C8..C11).
;
;   location 0  aPosition -> R1    location 4  aBoneIndex  -> R5
;   location 1  aNormal   -> R2    location 5  aBoneWeight -> R6
;
; Valve's ShadowModel_DX9 (stdshaders/shadowmodel_dx9.cpp), vertex half:
; shadowmodel_vs20.fxc transcribed. It projects a render-to-texture shadow onto
; a studio model: the model's world position goes through the shadow's
; world-to-texture matrix, and the pixel shader kills everything outside the
; shadow's box or facing away from it. The client binds it through the
; "ShadowModel" proxy (clientshadowmgr.cpp CShadowModelProxy), which sets
; $basetexturetransform (WorldToShadow), $basetextureoffset/scale and the
; falloff values.
;
;   vTexturePos = ( dot( worldPos.xyz, C48.xyz ), dot( .., C49.xyz ),
;                   dot( .., C50.xyz ) )          ; cShadowTextureMatrix, a dot3
;                                                 ; as Valve writes it (no .w)
;   fade        = ( vTexturePos.z - C53.x ) * C53.y
;   T0          = vTexturePos * C52 + C51          ; cTexScale, cTexOrigin
;   T1          = vTexturePos                      ; clip: kill if < 0
;   T2          = ( 1 - tex.x, 1 - tex.y, 1 - fade ); clip: kill if < 0
;   T3          = dot( worldNormal, -C50.xyz )     ; clip: backface
;   vColor      = ( cModulationColor.rgb, fade * C53.z )
;   fog         = linear vertex fog, C16 as in windowimposter.vsh
;
; T0 is a float3 in Valve's VS and its .a is read by the PS ("uninitialized by
; the vs", Valve's comment). D3D9 fills an unwritten texcoord w with 1, so T0.w
; is exported as 1 here. DOWATERFOG is not provided (no water fog in this
; port, as for the other shaders).
;
; Exports (shadowmodel.psh):
;   PARAM0  T0 (w = 1)        PARAM1  T1 (w = 0)    PARAM2  T2 (w = 0)
;   PARAM3  x = T3, y = fog   PARAM4  vColor
;
; Common tail registers: R30 clip, R31 world position (w forced to 0 for the
; dot3), R32 world normal (w 0), R33 texture-space position, R34 n.row2,
; R35.w fade, R37 T0, R38 T2, R39 T3/fog, R40 colour. At most four constant
; channels are read per instruction group.
;
; Generated with the two siblings by a one-off script; edit all three alike.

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

; $SPI_VS_OUT_CONFIG.VS_EXPORT_COUNT = 4
; $NUM_SPI_VS_OUT_ID = 2
; $SPI_VS_OUT_ID[0].SEMANTIC_0 = 0
; $SPI_VS_OUT_ID[0].SEMANTIC_1 = 1
; $SPI_VS_OUT_ID[0].SEMANTIC_2 = 2
; $SPI_VS_OUT_ID[0].SEMANTIC_3 = 3
; $SPI_VS_OUT_ID[1].SEMANTIC_0 = 4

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
    16 x: DOT4 R31.x, R1.x, R7.x
       y: DOT4 ____, R1.y, R7.y
       z: DOT4 ____, R1.z, R7.z
       w: DOT4 ____, R1.w, R7.w
    17 x: DOT4 ____, R1.x, R8.x
       y: DOT4 R31.y, R1.y, R8.y
       z: DOT4 ____, R1.z, R8.z
       w: DOT4 ____, R1.w, R8.w
    18 x: DOT4 ____, R1.x, R9.x
       y: DOT4 ____, R1.y, R9.y
       z: DOT4 R31.z, R1.z, R9.z
       w: DOT4 ____, R1.w, R9.w
    19 x: DOT4 R32.x, R2.x, R7.x
       y: DOT4 ____, R2.y, R7.y
       z: DOT4 ____, R2.z, R7.z
       w: DOT4 ____, R2.w, R7.w
    20 x: DOT4 ____, R2.x, R8.x
       y: DOT4 R32.y, R2.y, R8.y
       z: DOT4 ____, R2.z, R8.z
       w: DOT4 ____, R2.w, R8.w
    21 x: DOT4 ____, R2.x, R9.x
       y: DOT4 ____, R2.y, R9.y
       z: DOT4 R32.z, R2.z, R9.z
       w: DOT4 ____, R2.w, R9.w
    22 w: MOV R31.w, 1.0f
    23 x: DOT4 R30.x, R31.x, C8.x
       y: DOT4 ____, R31.y, C8.y
       z: DOT4 ____, R31.z, C8.z
       w: DOT4 ____, R31.w, C8.w
    24 x: DOT4 ____, R31.x, C9.x
       y: DOT4 R30.y, R31.y, C9.y
       z: DOT4 ____, R31.z, C9.z
       w: DOT4 ____, R31.w, C9.w
    25 x: DOT4 ____, R31.x, C10.x
       y: DOT4 ____, R31.y, C10.y
       z: DOT4 R30.z, R31.z, C10.z
       w: DOT4 ____, R31.w, C10.w
    26 x: DOT4 ____, R31.x, C11.x
       y: DOT4 ____, R31.y, C11.y
       z: DOT4 ____, R31.z, C11.z
       w: DOT4 R30.w, R31.w, C11.w
    27 w: MOV R32.w, 0.0f
       t: MOV R31.w, 0.0f
    28 x: DOT4 R33.x, R31.x, C48.x
       y: DOT4 ____, R31.y, C48.y
       z: DOT4 ____, R31.z, C48.z
       w: DOT4 ____, R31.w, C48.w
    29 x: DOT4 ____, R31.x, C49.x
       y: DOT4 R33.y, R31.y, C49.y
       z: DOT4 ____, R31.z, C49.z
       w: DOT4 ____, R31.w, C49.w
    30 x: DOT4 ____, R31.x, C50.x
       y: DOT4 ____, R31.y, C50.y
       z: DOT4 R33.z, R31.z, C50.z
       w: DOT4 ____, R31.w, C50.w
    31 x: DOT4 R34.x, R32.x, C50.x
       y: DOT4 ____, R32.y, C50.y
       z: DOT4 ____, R32.z, C50.z
       w: DOT4 ____, R32.w, C50.w
    32 x: MUL R37.x, R33.x, C52.x
       y: MUL R37.y, R33.y, C52.y
       z: MUL R37.z, R33.z, C52.z
    33 w: ADD R35.w, R33.z, -C53.x
    34 x: ADD R37.x, R37.x, C51.x
       y: ADD R37.y, R37.y, C51.y
       z: ADD R37.z, R37.z, C51.z
    35 w: MUL R35.w, R35.w, C53.y
    36 x: ADD R38.x, 1.0f, -R33.x
       y: ADD R38.y, 1.0f, -R33.y
       z: ADD R38.z, 1.0f, -R35.w
       w: MOV R38.w, 0.0f
    37 x: MOV R39.x, -R34.x
       y: ADD R39.y, C16.x, -R30.w
       w: MOV R33.w, 0.0f
       t: MOV R37.w, 1.0f
    38 y: MUL R39.y, R39.y, C16.y
    39 y: MAX R39.y, R39.y, C16.z
    40 y: MIN R39.y, R39.y, 1.0f
       z: MOV R39.z, 0.0f
       w: MOV R39.w, 0.0f
    41 x: MOV R40.x, C47.x
       y: MOV R40.y, C47.y
       z: MOV R40.z, C47.z
    42 w: MUL R40.w, R35.w, C53.z
03 EXP_DONE: POS0, R30.xyzw
04 EXP: PARAM0, R37.xyzw
05 EXP: PARAM1, R33.xyzw
06 EXP: PARAM2, R38.xyzw
07 EXP: PARAM3, R39.xyzw
08 EXP_DONE: PARAM4, R40.xyzw NO_BARRIER
END_OF_PROGRAM
