@ memcpy, memset, memmove, memcmp, strlen: core/dj.h declares them, the compiler calls them. 32 bytes at a time where the addresses allow it.
    .syntax unified
    .arch armv6k
    .arm
    .text
    .balign 4
    .global memcpy, memmove, memset, memcmp, strlen
    .type memcpy, %function
    .type memmove, %function
    .type memset, %function
    .type memcmp, %function
    .type strlen, %function
memmove:                          @ forward unless the target starts inside the source
    sub  r3, r0, r1
    cmp  r3, r2
    bhs  memcpy
    mov  r12, r0
    add  r0, r0, r2
    add  r1, r1, r2
1:  subs r2, r2, #1
    ldrbhs r3, [r1, #-1]!
    strbhs r3, [r0, #-1]!
    bhs  1b
    mov  r0, r12
    bx   lr
    .balign 32
memcpy:
    mov  r12, r0                  @ r12 runs, r0 stays as the return value
    cmp  r2, #16
    blo  6f
    orr  r3, r0, r1
    tst  r3, #3
    bne  4f
    push {r4-r10, lr}
    subs r2, r2, #32
    blo  2f
1:  pld  [r1, #96]
    ldmia r1!, {r3-r10}
    subs r2, r2, #32
    stmia r12!, {r3-r10}
    bhs  1b
2:  add  r2, r2, #32
    pop  {r4-r10, lr}
3:  subs r2, r2, #4               @ words
    ldrhs r3, [r1], #4
    strhs r3, [r12], #4
    bhs  3b
    add  r2, r2, #4
    b    6f
4:                                @ not aligned: bytes up to an aligned target, then words from wherever the source is
5:  tst  r12, #3
    ldrbne r3, [r1], #1
    subne r2, r2, #1
    strbne r3, [r12], #1
    bne  5b
    b    3b                       @ single word loads may be unaligned on this processor
6:  subs r2, r2, #1
    ldrbhs r3, [r1], #1
    strbhs r3, [r12], #1
    bhs  6b
    bx   lr
    .balign 32
memset:
    mov  r12, r0
    and  r1, r1, #255
    orr  r1, r1, r1, lsl #8
    orr  r1, r1, r1, lsl #16
    cmp  r2, #16
    blo  3f
1:  tst  r12, #3
    strbne r1, [r12], #1
    subne r2, r2, #1
    bne  1b
    push {r4-r8, lr}
    mov  r3, r1
    mov  r4, r1
    mov  r5, r1
    mov  r6, r1
    mov  r7, r1
    mov  r8, r1
    mov  lr, r1
    subs r2, r2, #32
2:  stmiahs r12!, {r1, r3-r8, lr}
    subshs r2, r2, #32
    bhs  2b
    add  r2, r2, #32
    pop  {r4-r8, lr}
4:  subs r2, r2, #4
    strhs r1, [r12], #4
    bhs  4b
    add  r2, r2, #4
3:  subs r2, r2, #1
    strbhs r1, [r12], #1
    bhs  3b
    bx   lr
memcmp:
1:  subs r2, r2, #1
    movlo r0, #0
    bxlo lr
    ldrb r3, [r0], #1
    ldrb r12, [r1], #1
    cmp  r3, r12
    beq  1b
    sub  r0, r3, r12
    bx   lr
strlen:
    mov  r1, r0
1:  ldrb r2, [r1], #1
    cmp  r2, #0
    bne  1b
    sub  r0, r1, r0
    sub  r0, r0, #1
    bx   lr
