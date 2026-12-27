; shadowmodel.vsh - ShadowModel's vertex half, unskinned.
;
; Position: clip through cModelViewProj (C4..C7), world through the model
; matrix (C58..C60, the rows vertexlit.vsh reads); the normal through the same
; rows (aNormal arrives with w = 0, so the translation drops out).
;
;   location 0  aPosition -> R1    location 2  aTexCoord -> R3 (unread)
;   location 1  aNormal   -> R2    location 3  aColour   -> R4 (unread)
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

; $SPI_VS_OUT_CONFIG.VS_EXPORT_COUNT = 4
; $NUM_SPI_VS_OUT_ID = 2
; $SPI_VS_OUT_ID[0].SEMANTIC_0 = 0
; $SPI_VS_OUT_ID[0].SEMANTIC_1 = 1
; $SPI_VS_OUT_ID[0].SEMANTIC_2 = 2
; $SPI_VS_OUT_ID[0].SEMANTIC_3 = 3
; $SPI_VS_OUT_ID[1].SEMANTIC_0 = 4

00 CALL_FS NO_BARRIER
01 ALU:
    0  x: DOT4 R30.x, R1.x, C4.x
       y: DOT4 ____, R1.y, C4.y
       z: DOT4 ____, R1.z, C4.z
       w: DOT4 ____, R1.w, C4.w
    1  x: DOT4 ____, R1.x, C5.x
       y: DOT4 R30.y, R1.y, C5.y
       z: DOT4 ____, R1.z, C5.z
       w: DOT4 ____, R1.w, C5.w
    2  x: DOT4 ____, R1.x, C6.x
       y: DOT4 ____, R1.y, C6.y
       z: DOT4 R30.z, R1.z, C6.z
       w: DOT4 ____, R1.w, C6.w
    3  x: DOT4 ____, R1.x, C7.x
       y: DOT4 ____, R1.y, C7.y
       z: DOT4 ____, R1.z, C7.z
       w: DOT4 R30.w, R1.w, C7.w
    4  x: DOT4 R31.x, R1.x, C58.x
       y: DOT4 ____, R1.y, C58.y
       z: DOT4 ____, R1.z, C58.z
       w: DOT4 ____, R1.w, C58.w
    5  x: DOT4 ____, R1.x, C59.x
       y: DOT4 R31.y, R1.y, C59.y
       z: DOT4 ____, R1.z, C59.z
       w: DOT4 ____, R1.w, C59.w
    6  x: DOT4 ____, R1.x, C60.x
       y: DOT4 ____, R1.y, C60.y
       z: DOT4 R31.z, R1.z, C60.z
       w: DOT4 ____, R1.w, C60.w
    7  x: DOT4 R32.x, R2.x, C58.x
       y: DOT4 ____, R2.y, C58.y
       z: DOT4 ____, R2.z, C58.z
       w: DOT4 ____, R2.w, C58.w
    8  x: DOT4 ____, R2.x, C59.x
       y: DOT4 R32.y, R2.y, C59.y
       z: DOT4 ____, R2.z, C59.z
       w: DOT4 ____, R2.w, C59.w
    9  x: DOT4 ____, R2.x, C60.x
       y: DOT4 ____, R2.y, C60.y
       z: DOT4 R32.z, R2.z, C60.z
       w: DOT4 ____, R2.w, C60.w
    10 w: MOV R32.w, 0.0f
       t: MOV R31.w, 0.0f
    11 x: DOT4 R33.x, R31.x, C48.x
       y: DOT4 ____, R31.y, C48.y
       z: DOT4 ____, R31.z, C48.z
       w: DOT4 ____, R31.w, C48.w
    12 x: DOT4 ____, R31.x, C49.x
       y: DOT4 R33.y, R31.y, C49.y
       z: DOT4 ____, R31.z, C49.z
       w: DOT4 ____, R31.w, C49.w
    13 x: DOT4 ____, R31.x, C50.x
       y: DOT4 ____, R31.y, C50.y
       z: DOT4 R33.z, R31.z, C50.z
       w: DOT4 ____, R31.w, C50.w
    14 x: DOT4 R34.x, R32.x, C50.x
       y: DOT4 ____, R32.y, C50.y
       z: DOT4 ____, R32.z, C50.z
       w: DOT4 ____, R32.w, C50.w
    15 x: MUL R37.x, R33.x, C52.x
       y: MUL R37.y, R33.y, C52.y
       z: MUL R37.z, R33.z, C52.z
    16 w: ADD R35.w, R33.z, -C53.x
    17 x: ADD R37.x, R37.x, C51.x
       y: ADD R37.y, R37.y, C51.y
       z: ADD R37.z, R37.z, C51.z
    18 w: MUL R35.w, R35.w, C53.y
    19 x: ADD R38.x, 1.0f, -R33.x
       y: ADD R38.y, 1.0f, -R33.y
       z: ADD R38.z, 1.0f, -R35.w
       w: MOV R38.w, 0.0f
    20 x: MOV R39.x, -R34.x
       y: ADD R39.y, C16.x, -R30.w
       w: MOV R33.w, 0.0f
       t: MOV R37.w, 1.0f
    21 y: MUL R39.y, R39.y, C16.y
    22 y: MAX R39.y, R39.y, C16.z
    23 y: MIN R39.y, R39.y, 1.0f
       z: MOV R39.z, 0.0f
       w: MOV R39.w, 0.0f
    24 x: MOV R40.x, C47.x
       y: MOV R40.y, C47.y
       z: MOV R40.z, C47.z
    25 w: MUL R40.w, R35.w, C53.z
02 EXP_DONE: POS0, R30.xyzw
03 EXP: PARAM0, R37.xyzw
04 EXP: PARAM1, R33.xyzw
05 EXP: PARAM2, R38.xyzw
06 EXP: PARAM3, R39.xyzw
07 EXP_DONE: PARAM4, R40.xyzw NO_BARRIER
END_OF_PROGRAM
