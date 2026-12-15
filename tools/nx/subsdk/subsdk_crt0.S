// Atmosphere subsdk0..9 startup header for OpenBLOPS-NX engine mods.
// Places standard Switch MOD0 at 0x08 and T5NxModHeader at exact offset 0x40.
//
// Required preprocessor macros when assembling:
//   -DT5_NX_TARGET_MODE=1 (SP) or 2 (MP)
//   -DT5_NX_MOD_NAME="animated-camos"
//   -DT5_NX_TARGET_BUILD_ID_BYTES=0x01,0x02,...,0x14  (20 bytes)

.section .crt0, "ax", %progbits
.align 2
.global _start
.type _start, %function
_start:
    b       _subsdk_noop_entry
    .word   _mod0_header - _start

_mod0_header:
    .ascii  "MOD0"
    .word   _DYNAMIC - _mod0_header
    .word   __bss_start__ - _mod0_header
    .word   __bss_end__ - _mod0_header
    .word   __eh_frame_hdr_start - _mod0_header
    .word   __eh_frame_hdr_end - _mod0_header
    .word   0

    // Pad to exact offset 0x40 for T5NxModHeader
    .org    0x40
.global g_t5NxModHeader
g_t5NxModHeader:
    .ascii  "T5NXMOD1"                          // +0x00: magic[8]
    .word   1                                   // +0x08: abiVersion = 1
    .word   T5_NX_TARGET_MODE                   // +0x0C: targetMode (1=SP, 2=MP)
    .byte   T5_NX_TARGET_BUILD_ID_BYTES         // +0x10: targetBuildId[20]
_mod_name_start:
    .asciz  T5_NX_MOD_NAME                      // +0x24: modName[32]
    .org    0x40 + 0x44                         // end of modName[32]
    .word   0                                   // +0x44: 4-byte padding for 8-byte alignment
    .quad   _DYNAMIC - _start                   // +0x48: dynamicOffset
    .quad   __init_array_start - _start         // +0x50: initArrayStart
    .quad   __init_array_end - _start           // +0x58: initArrayEnd
    .quad   T5NxMod_Register - _start           // +0x60: registerFnOffset

.align 2
_subsdk_noop_entry:
    ret
.size _start, . - _start
