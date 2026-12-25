@ Start code, exception entries, interrupt entry, context switch (facts-bare-arm11.md section 3). Own code.
.syntax unified
.arm
.cpu mpcore
.fpu vfpv2

.section .vectors, "ax", %progbits
.global vectors
.balign 4096
vectors:                            @ also mapped at 0xFFFF0000
  ldr pc, 1f                        @ reset
  ldr pc, 1f+4                      @ undefined instruction
  ldr pc, 1f+8                      @ SVC (never used: counts as an error)
  ldr pc, 1f+12                     @ prefetch abort
  ldr pc, 1f+16                     @ data abort
  ldr pc, 1f+20                     @ reserved
  ldr pc, 1f+24                     @ IRQ
  ldr pc, 1f+28                     @ FIQ
1: .word exc_reset, exc_und, exc_svc, exc_pab, exc_dab, exc_reset, irq_entry, exc_fiq

.section .start, "ax", %progbits
.global _start
_start:
  cpsid aif, #0x13                  @ SVC mode, everything masked
  mov r4, #0
  mrc p15, 0, r0, c0, c0, 5         @ only core 0 goes on
  ands r0, r0, #3
0: wfine
  bne 0b
  ldr r3, =0x00055078               @ MMU and data cache off, instruction cache on, reserved bits as at reset
  mcr p15, 0, r3, c1, c0, 0
  mcr p15, 0, r4, c1, c0, 1
  mcr p15, 0, r4, c7, c7, 0         @ invalidate both caches
  mcr p15, 0, r4, c7, c10, 4
  mcr p15, 0, r4, c7, c5, 4
  clrex
  ldr r0, =0x1FFFFFA0               @ the boot ROM's exception slots: stop cleanly until our own vectors are active
  ldr r2, =0xEAFFFFFE
  mov r1, #6
2: str r2, [r0], #8
  subs r1, r1, #1
  bne 2b
  ldr r0, =exc_stack_top
  mov sp, r0
  cps #0x17
  mov sp, r0
  cps #0x1B
  mov sp, r0
  cps #0x12
  mov sp, r0
  cps #0x11
  mov sp, r0
  cps #0x1F                         @ everything runs in SYS mode
  ldr sp, =main_stack_top
  mov r0, #0x00F00000               @ VFP: access, on, flush to zero, default NaN
  mcr p15, 0, r0, c1, c0, 2
  mcr p15, 0, r4, c7, c5, 4
  mov r0, #0x40000000
  fmxr fpexc, r0
  mov r0, #0x03000000
  fmxr fpscr, r0
  ldr r0, =__axibss
  ldr r1, =__axibss_end
  bl zero
  bl mmu_setup
  ldr r0, =__bss
  ldr r1, =__bss_end
  bl zero
  bl main_bare
3: wfi
  b 3b

zero:                               @ r0 start, r1 end, both multiples of 32
  mov r2, #0
  mov r3, #0
  mov r5, #0
  mov r6, #0
4: cmp r0, r1
  stmialo r0!, {r2,r3,r5,r6}
  stmialo r0!, {r2,r3,r5,r6}
  blo 4b
  bx lr

@ ---- exceptions: frame = spsr, sp_sys, lr_sys, r1..r12, r0, lr
.macro EXC name, num
\name:
  push {r0, lr}
  mov r0, #\num
  b exc_common
.endm
  EXC exc_und, 0
  EXC exc_svc, 1
  EXC exc_pab, 2
  EXC exc_dab, 3
  EXC exc_fiq, 4
  EXC exc_reset, 5
exc_common:
  push {r1-r12}
  sub sp, sp, #8
  stmia sp, {sp, lr}^
  nop
  mrs r1, spsr
  push {r1}
  mov r1, sp
  bic sp, sp, #7
  cpsid if
  mov r2, #0                        @ the VFP may be the reason: put it into a sane state
  mov r3, #0x40000000
  fmxr fpexc, r3
  mov r3, #0x03000000
  fmxr fpscr, r3
  bl NORET_exc
5: b 5b

@ ---- interrupt: state goes to the running thread's own stack, the handler runs in SYS mode with interrupts masked
irq_entry:
  sub lr, lr, #4
  srsdb sp!, #0x1F
  cps #0x1F
  push {r0-r3, r12, lr}
  and r1, sp, #4
  sub sp, sp, r1
  push {r1, r2}
  bl irq_dispatch                   @ may switch threads inside
  pop {r1, r2}
  add sp, sp, r1
  pop {r0-r3, r12, lr}
  clrex
  rfeia sp!

.global ctx_switch
ctx_switch:                         @ r0 = where to keep the old sp, r1 = new sp. Interrupts are masked
  push {r4-r11, lr}
  fmrx r2, fpscr
  push {r2}
  vpush {d0-d15}
  str sp, [r0]
  mov sp, r1
  vpop {d0-d15}
  pop {r2}
  fmxr fpscr, r2
  pop {r4-r11, pc}
.global thr_entry
thr_entry:                          @ first run of a thread: r4 = function
  cpsie i
  blx r4
6: b 6b

.global idle_loop
idle_loop:
  mov r0, #0
  mcr p15, 0, r0, c7, c10, 4
  wfi
  b idle_loop

@ ---- copies for uncached memory: eight words at a time on the aligned side
.global copy_in
copy_in:                            @ dst any, src aligned to 4, n
  push {r4-r10, lr}
  tst r0, #3
  bne 8f
7: subs r2, r2, #32
  ldmiahs r1!, {r3-r10}
  stmiahs r0!, {r3-r10}
  bhi 7b
  b 9f
8: subs r2, r2, #32
  blo 9f
  ldmia r1!, {r3-r10}
  str r3, [r0], #4
  str r4, [r0], #4
  str r5, [r0], #4
  str r6, [r0], #4
  str r7, [r0], #4
  str r8, [r0], #4
  str r9, [r0], #4
  str r10, [r0], #4
  bne 8b
  b 12f
9: beq 12f                          @ r2 = rest - 32
  adds r2, r2, #32
  beq 12f
10: ldrb r3, [r1], #1
  strb r3, [r0], #1
  subs r2, r2, #1
  bne 10b
12: pop {r4-r10, pc}

.global copy_out
copy_out:                           @ dst aligned to 4, src any, n
  push {r4-r10, lr}
13: subs r2, r2, #32
  blo 14f
  ldr r3, [r1], #4
  ldr r4, [r1], #4
  ldr r5, [r1], #4
  ldr r6, [r1], #4
  ldr r7, [r1], #4
  ldr r8, [r1], #4
  ldr r9, [r1], #4
  ldr r10, [r1], #4
  stmia r0!, {r3-r10}
  b 13b
14: adds r2, r2, #32
  beq 16f
15: ldrb r3, [r1], #1
  strb r3, [r0], #1
  subs r2, r2, #1
  bne 15b
16: pop {r4-r10, pc}

.section .axistack, "aw", %nobits
.balign 32
.space 4096
exc_stack_top:
.global audio_stack
audio_stack: .space 49152
.global audio_stack_end
audio_stack_end:
.global idle_stack
idle_stack: .space 1024
.global idle_stack_end
idle_stack_end:
.section .stacks, "aw", %nobits
.balign 32
.global main_stack
main_stack: .space 262144
main_stack_top:
.global loader_stack
loader_stack: .space 262144
.global loader_stack_end
loader_stack_end:
