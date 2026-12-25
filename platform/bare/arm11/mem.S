// memcpy, memmove, memset, memcmp. Unaligned word loads are allowed on the ARM11 (SCTLR.U is set in sys.c), unaligned ldm/stm are not.
    .arm
    .syntax unified
    .section .text.mem,"ax",%progbits
    .global memcpy, memmove, memset, memcmp, strlen
    .type strlen,%function
    .type memcpy,%function
    .type memmove,%function
    .type memset,%function
    .type memcmp,%function
memmove:                    // forward is safe when dst is below src or behind its end
    sub r3, r0, r1
    cmp r3, r2
    blo 20f                 // unsigned dst-src < n: overlap with dst above src
memcpy:
    mov r12, r0             // r0 stays the result
    cmp r2, #16
    blo 8f
1:  tst r12, #3             // align the destination
    ldrbne r3, [r1], #1
    strbne r3, [r12], #1
    subne r2, r2, #1
    bne 1b
    tst r1, #3
    bne 5f
    push {r4-r10}
2:  subs r2, r2, #32
    blo 3f
    pld [r1, #96]
    ldmia r1!, {r3-r10}
    stmia r12!, {r3-r10}
    b 2b
3:  add r2, r2, #32
    pop {r4-r10}
5:  subs r2, r2, #4
    ldrhs r3, [r1], #4
    strhs r3, [r12], #4
    bhs 5b
    add r2, r2, #4
8:  subs r2, r2, #1
    ldrbhs r3, [r1], #1
    strbhs r3, [r12], #1
    bhs 8b
    bx lr
20: add r12, r0, r2         // backwards
    add r1, r1, r2
    cmp r3, #4              // closer than a word: bytes only
    blo 23f
21: tst r12, #3
    beq 22f
    subs r2, r2, #1
    bxlo lr
    ldrb r3, [r1, #-1]!
    strb r3, [r12, #-1]!
    b 21b
22: subs r2, r2, #4
    ldrhs r3, [r1, #-4]!
    strhs r3, [r12, #-4]!
    bhs 22b
    add r2, r2, #4
23: subs r2, r2, #1
    ldrbhs r3, [r1, #-1]!
    strbhs r3, [r12, #-1]!
    bhs 23b
    bx lr
memset:
    mov r12, r0
    and r1, r1, #255
    orr r1, r1, r1, lsl #8
    orr r1, r1, r1, lsl #16
1:  tst r12, #3
    beq 2f
    subs r2, r2, #1
    bxlo lr
    strb r1, [r12], #1
    b 1b
2:  cmp r2, #32
    blo 5f
    push {r4-r9, lr}
    mov r3, r1
    mov r4, r1
    mov r5, r1
    mov r6, r1
    mov r7, r1
    mov r8, r1
    mov r9, r1
3:  subs r2, r2, #32
    stmiahs r12!, {r1, r3-r9}
    bhs 3b
    add r2, r2, #32
    pop {r4-r9, lr}
5:  subs r2, r2, #4
    strhs r1, [r12], #4
    bhs 5b
    add r2, r2, #4
6:  subs r2, r2, #1
    strbhs r1, [r12], #1
    bhs 6b
    bx lr
memcmp:
1:  subs r2, r2, #1
    movlo r0, #0
    bxlo lr
    ldrb r3, [r0], #1
    ldrb r12, [r1], #1
    subs r3, r3, r12
    beq 1b
    mov r0, r3
    bx lr
strlen:
    mov r1, r0
1:  ldrb r2, [r1], #1
    cmp r2, #0
    bne 1b
    sub r0, r1, r0
    sub r0, r0, #1
    bx lr
