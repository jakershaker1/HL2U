; dbg_badslot.vsh - gpu-readback control: dbg_alu.vsh with the second DOT4
; in the OLD encoding ("x: DOT4 R10.y" beside "y: DOT4 ____"), which puts two
; Y instructions in one group: on the console the second goes to the trans
; unit and the .y result should be garbage. Cemu gets it right.
; latte_readport_check: skip

; $MODE = "UniformRegister"

; $ATTRIB_VARS[0].name = "aPosition"
; $ATTRIB_VARS[0].type = "vec4"
; $ATTRIB_VARS[0].location = 0
; $ATTRIB_VARS[1].name = "aColour"
; $ATTRIB_VARS[1].type = "vec4"
; $ATTRIB_VARS[1].location = 1

00 CALL_FS NO_BARRIER
01 ALU:
    0  x: MOV R11.x, C100.x
       y: MOV R11.y, C100.y
       z: MOV R11.z, C100.z
       w: MOV R11.w, C100.w
    1  x: MOV R12.x, C101.x
       y: MOV R12.y, C101.y
       z: MOV R12.z, C101.z
       w: MOV R12.w, C101.w
    2  x: MOV R13.x, C102.x
       y: MOV R13.y, C102.y
       z: MOV R13.z, C102.z
       w: MOV R13.w, C102.w
    3  x: MOV R14.x, C103.x
       y: MOV R14.y, C103.y
       z: MOV R14.z, C103.z
       w: MOV R14.w, C103.w
    4  x: DOT4 R10.x, R11.x, R12.x
       y: DOT4 ____, R11.y, R12.y
       z: DOT4 ____, R11.z, R12.z
       w: DOT4 ____, R11.w, R12.w
    5  x: DOT4 R10.y, R11.x, R13.x
       y: DOT4 ____, R11.y, R13.y
       z: DOT4 ____, R11.z, R13.z
       w: DOT4 ____, R11.w, R13.w
    6  t: RECIP_IEEE R10.z, R14.x
    7  t: EXP_IEEE R10.w, R14.y
02 EXP_DONE: POS0, R1.xyzw
03 EXP_DONE: PARAM0, R10.xyzw NO_BARRIER
END_OF_PROGRAM
