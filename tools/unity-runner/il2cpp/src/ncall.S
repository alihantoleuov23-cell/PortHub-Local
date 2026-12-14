// uint64 bx_ncall(void* fn, const uint64_t* x /* x0..x7, x8 */, const uint64_t* v /* d0..d7 raw */,
//                 const uint64_t* stk, size_t nstk, uint64_t* ret /* x0, x1, d0..d3 */)
// Calls an AAPCS64 function with an arbitrary register/stack image (for icall marshalling).
    .text
    .globl bx_ncall
    .type bx_ncall, %function
bx_ncall:
    stp x29, x30, [sp, #-48]!
    mov x29, sp
    stp x19, x20, [sp, #16]
    stp x21, x22, [sp, #32]
    mov x19, x0
    mov x20, x5
    mov x21, x1
    lsl x9, x4, #3
    add x9, x9, #15
    and x9, x9, #~15
    sub sp, sp, x9
    mov x10, #0
1:  cmp x10, x4
    b.ge 2f
    ldr x11, [x3, x10, lsl #3]
    str x11, [sp, x10, lsl #3]
    add x10, x10, #1
    b 1b
2:  ldp d0, d1, [x2]
    ldp d2, d3, [x2, #16]
    ldp d4, d5, [x2, #32]
    ldp d6, d7, [x2, #48]
    ldr x8, [x21, #64]
    ldp x0, x1, [x21]
    ldp x2, x3, [x21, #16]
    ldp x4, x5, [x21, #32]
    ldp x6, x7, [x21, #48]
    blr x19
    stp x0, x1, [x20]
    stp d0, d1, [x20, #16]
    stp d2, d3, [x20, #32]
    mov sp, x29
    ldp x19, x20, [sp, #16]
    ldp x21, x22, [sp, #32]
    ldp x29, x30, [sp], #48
    ret
    .size bx_ncall, . - bx_ncall

// uint64 bx_ncall_on(void* stack_top, fn, x, v, stk, nstk, ret): bx_ncall on another stack (16-aligned top)
    .globl bx_ncall_on
    .type bx_ncall_on, %function
bx_ncall_on:
    stp x29, x30, [sp, #-32]!
    mov x29, sp
    str x19, [sp, #16]
    mov x19, sp
    mov sp, x0
    mov x0, x1
    mov x1, x2
    mov x2, x3
    mov x3, x4
    mov x4, x5
    mov x5, x6
    bl bx_ncall
    mov sp, x19
    ldr x19, [sp, #16]
    ldp x29, x30, [sp], #32
    ret
    .size bx_ncall_on, . - bx_ncall_on
