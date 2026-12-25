@ ARM9 start code. Facts: docs/facts-bare-arm9.md section 3 (CP15 operations, MPU values, vectors). Own code.
@ Nothing left by the loader is relied upon. TCMs stay off: we do not need them, and ITCM holds console keys that are none of our business.
.syntax unified
.cpu arm946e-s
.arm
.section .start, "ax", %progbits
.global _start
_start:
  msr cpsr_c, #0xDF                 @ SYS mode, IRQ and FIQ masked for good
  ldr sp, =__stack_top
  bl save_args                      @ r0 argc, r1 argv, r2 magic: copied out of the loader's memory while its TCMs are still on
  mov r0, #0                        @ clean + invalidate the data cache by index: 4 segments, 32 lines
1: mov r1, r0
2: mcr p15, 0, r1, c7, c14, 2
  add r1, r1, #0x20
  tst r1, #0x400
  beq 2b
  adds r0, r0, #0x40000000
  bne 1b
  mov r4, #0
  mcr p15, 0, r4, c7, c10, 4        @ drain the write buffer
  ldr r0, =0x00002078               @ MPU, caches and TCMs off, vectors at 0xFFFF0000
  mcr p15, 0, r0, c1, c0, 0
  mcr p15, 0, r4, c7, c5, 0         @ invalidate I-cache
  mcr p15, 0, r4, c7, c6, 0         @ invalidate D-cache
  bl early                          @ interrupts, DMA, timers off; our vectors (caches are off, so no cleaning needed)

  adr r12, mpu_table
  ldmia r12!, {r0-r7}
  mcr p15, 0, r0, c6, c0, 0
  mcr p15, 0, r1, c6, c1, 0
  mcr p15, 0, r2, c6, c2, 0
  mcr p15, 0, r3, c6, c3, 0
  mcr p15, 0, r4, c6, c4, 0
  mcr p15, 0, r5, c6, c5, 0
  mcr p15, 0, r6, c6, c6, 0
  mcr p15, 0, r7, c6, c7, 0
  ldmia r12, {r0-r3}
  mcr p15, 0, r0, c5, c0, 2         @ data permissions
  mcr p15, 0, r1, c5, c0, 3         @ code permissions
  mcr p15, 0, r2, c2, c0, 0         @ D-cacheable
  mcr p15, 0, r2, c3, c0, 0         @ write-back
  mcr p15, 0, r3, c2, c0, 1         @ I-cacheable
  mov r4, #0
  mcr p15, 0, r4, c7, c5, 0
  mcr p15, 0, r4, c7, c6, 0
  mcr p15, 0, r4, c7, c10, 4
  ldr r0, =0x0000307D               @ + MPU (bit 0), D-cache (2), I-cache (12)
  mcr p15, 0, r0, c1, c0, 0
  nop
  nop
  ldr r0, =__bss
  ldr r1, =__bss_end
3: cmp r0, r1
  strlo r4, [r0], #4
  blo 3b
  bl main9
  b halt

@ The higher number wins where regions overlap; everything outside faults.
@ 6 and 3 lie on top of the I/O region 2 WITHOUT any access: controller 1 (it carries the internal eMMC) and the OTP cannot be touched, not even by a bug.
mpu_table:
  .word 0                           @ 0 off
  .word 0x08000027                  @ 1 ARM9 RAM 1 MiB        data RW, code, cached
  .word 0x1000001F                  @ 2 I/O, first 64 KiB     data RW: SDMMCCTL, IRQ, DMA, timers, SD controller 3, PXI. All later devices (SPI flash, I2C, console data) stay locked
  .word 0x10012017                  @ 3 OTP, 4 KiB            no access
  .word 0                           @ 4 off
  .word 0x27E00029                  @ 5 last 2 MiB of FCRAM   data RW, uncached: ours and the shared window; the ARM11's memory is out of reach
  .word 0x10006017                  @ 6 SD/MMC controller 1   no access
  .word 0xFFFF001D                  @ 7 boot ROM vectors      read only, code
  .word 0x50100110                  @ data: 7 = 5 (read only), 5 = 1, 2 = 1, 1 = 1, the others 0
  .word 0x50000050                  @ code: 7 and 1
  .word 0x02                        @ D-cache and write-back: 1
  .word 0x82                        @ I-cache: 7 and 1

.global halt
halt:                               @ interrupts are off: for ever
  mov r0, #0
  mcr p15, 0, r0, c7, c10, 4
4: mcr p15, 0, r0, c7, c0, 4
  b 4b

.macro EXC name, num
.global \name
\name:
  mov r0, #\num
  mov r1, lr
  mrs r2, spsr
  ldr sp, =__exc_stack_top
  b crash
.endm
  EXC exc_und, 0
  EXC exc_svc, 1
  EXC exc_pab, 2
  EXC exc_dab, 3
.pool
