@ Kernel calls. Numbers and registers: docs/facts-app.md section 3 (checked again against libctru svc.s and 3dbrew Kernel_ABI).
@ C prototypes are in rt.h. Where the first C argument is a pointer for the output, it is saved and the kernel's r1 is stored to it.
    .arch armv6k
    .fpu vfp
    .arm
    .text
.macro FN name
    .balign 4
    .global \name
    .type \name, %function
\name:
.endm
.macro PLAIN name, n              @ registers go straight through
    FN \name
    svc  \n
    bx   lr
.endm
.macro OUT1 name, n               @ r0 = pointer for r1
    FN \name
    push {r0, lr}
    svc  \n
    pop  {r2, lr}
    str  r1, [r2]
    bx   lr
.endm
    PLAIN svc_exit_process, 0x03
    PLAIN svc_exit_thread, 0x09
    PLAIN svc_sleep, 0x0A         @ r0:r1 = ns
    PLAIN svc_release_mutex, 0x14
    PLAIN svc_signal_event, 0x18
    PLAIN svc_clear_event, 0x19
    PLAIN svc_map_block, 0x1F     @ handle, address, my permission, other permission
    PLAIN svc_unmap_block, 0x20
    PLAIN svc_set_priority, 0x0C  @ thread handle, priority
    PLAIN svc_close, 0x23
    PLAIN svc_tick, 0x28          @ -> r0:r1
    PLAIN svc_send, 0x32
    PLAIN svc_limit_max, 0x39     @ s64 *out, handle, u32 *types, count
    PLAIN svc_limit_now, 0x3A
    PLAIN svc_debug, 0x3D
    PLAIN svc_wait, 0x24          @ C: (handle, 0, s64 ns): the ns land in r2:r3 by themselves
    OUT1 svc_create_mutex, 0x13   @ out, locked
    OUT1 svc_create_event, 0x17   @ out, reset type
    OUT1 svc_connect_port, 0x2D   @ out, name
    OUT1 svc_resource_limit, 0x38 @ out, process
FN svc_control_memory             @ (u32 *out, addr0, addr1, size, op, perm)
    push {r0, r4}
    ldr  r0, [sp, #8]
    ldr  r4, [sp, #12]
    svc  0x01
    ldr  r2, [sp], #4
    str  r1, [r2]
    ldr  r4, [sp], #4
    bx   lr
FN svc_create_thread              @ (u32 *out, entry, arg, stack top, prio, core)
    push {r0, r4}
    ldr  r0, [sp, #8]
    ldr  r4, [sp, #12]
    svc  0x08
    ldr  r2, [sp], #4
    str  r1, [r2]
    ldr  r4, [sp], #4
    bx   lr
FN svc_create_block               @ (u32 *out, addr, size, my perm, other perm)
    push {r0}
    ldr  r0, [sp, #4]
    svc  0x1E
    pop  {r2}
    str  r1, [r2]
    bx   lr
FN tls                            @ thread local block; the command buffer is at +0x80
    mrc  p15, 0, r0, c13, c0, 3
    bx   lr
FN thread_entry                   @ every thread starts here: r0 -> {function, argument}
    mov  r1, #0x03000000
    vmsr fpscr, r1
    ldr  r1, [r0]
    ldr  r0, [r0, #4]
    blx  r1
    svc  0x09
1:  b    1b
