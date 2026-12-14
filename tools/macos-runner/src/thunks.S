// Assembly helpers for the Mach-O loader (arm64, Android).
// Darwin arm64 passes variadic arguments on the stack (8-byte slots); AAPCS64 (Android) passes them in
// registers and describes them with a 32-byte va_list struct. A va_list with __gr_offs = __vr_offs = 0
// makes bionic's v*printf read every variadic argument from __stack, which matches Darwin's layout.

        .text

// VTHUNK name, target, n : name(fixed args x0..x(n-1), ...) -> target(x0..x(n-1), va_list*)
.macro VTHUNK name, target, n
        .globl \name
        .type \name, %function
\name:
        sub     sp, sp, #48
        stp     x29, x30, [sp, #32]
        add     x29, sp, #32
        add     x9, sp, #48
        str     x9, [sp, #0]
        str     xzr, [sp, #8]
        str     xzr, [sp, #16]
        str     xzr, [sp, #24]
        mov     x\n, sp
        bl      \target
        ldp     x29, x30, [sp, #32]
        add     sp, sp, #48
        ret
.endm

        VTHUNK  d_printf,   vprintf,   1
        VTHUNK  d_fprintf,  vfprintf,  2
        VTHUNK  d_sprintf,  vsprintf,  2
        VTHUNK  d_snprintf, vsnprintf, 3
        VTHUNK  d_sscanf,   vsscanf,   2

// Unresolved-function stubs land here with x17 = import index, x30 = caller.
// Calls m0_trap(index, lr, x0) which logs; in strict mode it aborts, otherwise we return 0.
        .globl m0_trap_entry
        .type m0_trap_entry, %function
m0_trap_entry:
        stp     x29, x30, [sp, #-16]!
        mov     x29, sp
        mov     x2, x0
        mov     x0, x17
        mov     x1, x30
        bl      m0_trap
        mov     x0, #0
        movi    d0, #0
        ldp     x29, x30, [sp], #16
        ret

// Darwin thread-local variable getter. Called as  x0 = descriptor; blr [x0]  and must return the
// variable's address in x0 while preserving every other register (dyld's tlv_get_addr contract).
        .globl m0_tlv_get
        .type m0_tlv_get, %function
m0_tlv_get:
        stp     x29, x30, [sp, #-16]!
        mov     x29, sp
        sub     sp, sp, #(18*8 + 8*16)
        stp     x1, x2,   [sp, #0]
        stp     x3, x4,   [sp, #16]
        stp     x5, x6,   [sp, #32]
        stp     x7, x8,   [sp, #48]
        stp     x9, x10,  [sp, #64]
        stp     x11, x12, [sp, #80]
        stp     x13, x14, [sp, #96]
        stp     x15, x16, [sp, #112]
        stp     x17, x18, [sp, #128]
        stp     q0, q1,   [sp, #144]
        stp     q2, q3,   [sp, #176]
        stp     q4, q5,   [sp, #208]
        stp     q6, q7,   [sp, #240]
        bl      m0_tlv_get_c
        ldp     x1, x2,   [sp, #0]
        ldp     x3, x4,   [sp, #16]
        ldp     x5, x6,   [sp, #32]
        ldp     x7, x8,   [sp, #48]
        ldp     x9, x10,  [sp, #64]
        ldp     x11, x12, [sp, #80]
        ldp     x13, x14, [sp, #96]
        ldp     x15, x16, [sp, #112]
        ldp     x17, x18, [sp, #128]
        ldp     q0, q1,   [sp, #144]
        ldp     q2, q3,   [sp, #176]
        ldp     q4, q5,   [sp, #208]
        ldp     q6, q7,   [sp, #240]
        add     sp, sp, #(18*8 + 8*16)
        ldp     x29, x30, [sp], #16
        ret

// ___chkstk_darwin: stack probe with the size in x9. Android maps the stack up front, so do nothing.
        .globl d_chkstk_darwin
        .type d_chkstk_darwin, %function
d_chkstk_darwin:
        ret

// Darwin setjmp/longjmp. Darwin's jmp_buf is 48 ints (192 bytes); bionic's is bigger, so we keep our own
// layout: x19-x30, sp, d8-d15 = 21 slots (168 bytes).
        .globl d_setjmp
        .type d_setjmp, %function
d_setjmp:
        stp     x19, x20, [x0, #0]
        stp     x21, x22, [x0, #16]
        stp     x23, x24, [x0, #32]
        stp     x25, x26, [x0, #48]
        stp     x27, x28, [x0, #64]
        stp     x29, x30, [x0, #80]
        mov     x9, sp
        str     x9,       [x0, #96]
        stp     d8, d9,   [x0, #104]
        stp     d10, d11, [x0, #120]
        stp     d12, d13, [x0, #136]
        stp     d14, d15, [x0, #152]
        mov     w0, #0
        ret

        .globl d_longjmp
        .type d_longjmp, %function
d_longjmp:
        ldp     x19, x20, [x0, #0]
        ldp     x21, x22, [x0, #16]
        ldp     x23, x24, [x0, #32]
        ldp     x25, x26, [x0, #48]
        ldp     x27, x28, [x0, #64]
        ldp     x29, x30, [x0, #80]
        ldr     x9,       [x0, #96]
        mov     sp, x9
        ldp     d8, d9,   [x0, #104]
        ldp     d10, d11, [x0, #120]
        ldp     d12, d13, [x0, #136]
        ldp     d14, d15, [x0, #152]
        cmp     w1, #0
        csinc   w0, w1, wzr, ne
        ret

// ---------------------------------------------------------------- Objective-C dispatch (M1)
// objc_msgSend(self, _cmd, ...): nil -> return 0 (x0, x1, d0-d3 cleared). Otherwise look the method up in C
// with every argument register saved, then tail-branch to it so stack arguments stay where the callee wants them.
.macro SAVEARGS
        stp     x29, x30, [sp, #-224]!
        mov     x29, sp
        stp     x0, x1, [sp, #16]
        stp     x2, x3, [sp, #32]
        stp     x4, x5, [sp, #48]
        stp     x6, x7, [sp, #64]
        str     x8, [sp, #80]
        stp     q0, q1, [sp, #96]
        stp     q2, q3, [sp, #128]
        stp     q4, q5, [sp, #160]
        stp     q6, q7, [sp, #192]
.endm
.macro RESTOREARGS
        ldp     x0, x1, [sp, #16]
        ldp     x2, x3, [sp, #32]
        ldp     x4, x5, [sp, #48]
        ldp     x6, x7, [sp, #64]
        ldr     x8, [sp, #80]
        ldp     q0, q1, [sp, #96]
        ldp     q2, q3, [sp, #128]
        ldp     q4, q5, [sp, #160]
        ldp     q6, q7, [sp, #192]
        ldp     x29, x30, [sp], #224
.endm

        .globl d_objc_msgSend
        .type d_objc_msgSend, %function
d_objc_msgSend:
        cbz     x0, 1f
        SAVEARGS
        bl      m0_lookup
        mov     x17, x0
        RESTOREARGS
        br      x17
1:      mov     x1, #0
        movi    d0, #0
        movi    d1, #0
        movi    d2, #0
        movi    d3, #0
        ret

// objc_msgSendSuper2(struct { id receiver; Class cls; } *, _cmd, ...): look up from cls->superclass.
        .globl d_objc_msgSend_super2
        .type d_objc_msgSend_super2, %function
d_objc_msgSend_super2:
        SAVEARGS
        bl      m0_lookup_super
        mov     x17, x0
        RESTOREARGS
        ldr     x0, [x0]
        br      x17

// Unknown selectors resolve here: return nil / 0 / 0.0 / zero struct.
        .globl m0_nil_imp
        .type m0_nil_imp, %function
m0_nil_imp:
        mov     x0, #0
        mov     x1, #0
        movi    d0, #0
        movi    d1, #0
        movi    d2, #0
        movi    d3, #0
        ret

// STACKARGS name, target, reg: name(fixed args in x0..x(reg-1), variadic on the stack) ->
// target(x0..x(reg-1), uint64_t *stack_args). Darwin passes every variadic argument in an 8-byte stack slot.
.macro STACKARGS name, target, reg
        .globl \name
        .type \name, %function
\name:
        mov     x\reg, sp
        b       \target
.endm
        STACKARGS d_NSLog, m0_nslog_c, 1
        STACKARGS d_str_withFormat, m0_str_withFormat_c, 3
        STACKARGS d_str_initWithFormat, m0_str_initWithFormat_c, 3
        STACKARGS d_dict_initWithObjectsAndKeys, m0_dict_initWithObjectsAndKeys_c, 3
        STACKARGS d_arr_arrayWithObjects, m0_arr_arrayWithObjects_c, 3
