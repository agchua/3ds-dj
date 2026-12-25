@ Entry point of the application (.3dsx and .cxi/.cia). First word = branch, second word "_prm": the loader fills the block behind it
@ (docs/facts-app.md section 2; layout as in devkitARM's 3dsx_crt0.s and Luma3DS hbldr.c).
    .arch armv6k
    .fpu vfp
    .arm
    .section .init, "ax", %progbits
    .global _start, prm_services, prm_heap, prm_linear, prm_args, prm_flags
_start:
    b    1f
    .ascii "_prm"
prm_services: .word 0             @ 0x08 pointer to the service list; not 0 = started as .3dsx
              .word 0x300         @ 0x0C applet id
prm_heap:     .word 24 * 1024 * 1024
prm_linear:   .word 32 * 1024 * 1024
prm_args:     .word 0             @ 0x18 pointer to {argc, strings}
prm_flags:    .word 0             @ 0x1C bit 2: chain-load the loader on exit
1:  ldr  r0, =__bss_start
    ldr  r1, =__bss_end
    mov  r2, #0
2:  cmp  r0, r1
    strlo r2, [r0], #4
    blo  2b
    ldr  sp, =__stack_top         @ the loader's own stack is only 4 KB
    mov  r0, #0x03000000          @ default NaN + flush to zero, as every thread needs
    vmsr fpscr, r0
    bl   ctr_main
    svc  0x03
3:  b    3b
    .ltorg
    .section .stack, "aw", %nobits
    .balign 8
    .space 65536
__stack_top:
