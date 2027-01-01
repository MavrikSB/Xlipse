// SPDX-License-Identifier: GPL-3.0-or-later

    .text
    .p2align 2

#define TH_MAGIC    0
#define TH_X18      8
#define TH_TPIDR    48
#define TH_TMP15        64
#define TH_TMP16        72
#define TH_PENDING_SIGS 80
#define TH_SIGMASK      84
#define TH_SUSPEND      88
#define TH_FAST_Q       96
#define TH_FAST_UC      608
#define TH_FAST_MC      (TH_FAST_UC + 176)
#define MC_REGS     8
#define MC_SP       256
#define MC_PC       264
#define MC_PSTATE   272
#define TH_FAST_FPSR 5264

    .globl idroid_enter_guest_regs
    .type idroid_enter_guest_regs, %function
idroid_enter_guest_regs:
    mov x19, x0
    bl  idroid_thread_host_for_enter
    msr tpidr_el0, x0
    mov x17, x19
    ldr x16, [x17, #72]
    ldr x9, [x17, #64]
    mov sp, x9
    ldr x18, [x17, #80]
    ldp x0, x1, [x17, #0]
    ldp x2, x3, [x17, #16]
    ldp x4, x5, [x17, #32]
    ldp x6, x7, [x17, #48]
    mov x8, #0
    mov x9, #0
    mov x10, #0
    mov x11, #0
    mov x12, #0
    mov x13, #0
    mov x14, #0
    mov x15, #0
    mov x17, #0
    mov x19, #0
    mov x20, #0
    mov x21, #0
    mov x22, #0
    mov x23, #0
    mov x24, #0
    mov x25, #0
    mov x26, #0
    mov x27, #0
    mov x28, #0
    mov x29, #0
    mov x30, #0
    br x16
    .size idroid_enter_guest_regs, .-idroid_enter_guest_regs

    .globl idroid_enter_guest_state
    .type idroid_enter_guest_state, %function
idroid_enter_guest_state:
    mov x19, x0
    bl  idroid_thread_host_for_enter
    msr tpidr_el0, x0
    mov x17, x19
    ldr w9, [x17, #264]
    and w9, w9, #0xf0000000
    msr nzcv, x9
    ldr x9, [x17, #248]
    mov sp, x9
    ldr x16, [x17, #256]
    ldp x0, x1, [x17, #0]
    ldp x2, x3, [x17, #16]
    ldp x4, x5, [x17, #32]
    ldp x6, x7, [x17, #48]
    ldp x8, x9, [x17, #64]
    ldp x10, x11, [x17, #80]
    ldp x12, x13, [x17, #96]
    ldp x14, x15, [x17, #112]
    ldp x18, x19, [x17, #144]
    ldp x20, x21, [x17, #160]
    ldp x22, x23, [x17, #176]
    ldp x24, x25, [x17, #192]
    ldp x26, x27, [x17, #208]
    ldp x28, x29, [x17, #224]
    ldr x30, [x17, #240]
    ldr x17, [x17, #136]
    br x16
    .size idroid_enter_guest_state, .-idroid_enter_guest_state

    .globl idroid_fast_svc_entry
    .type idroid_fast_svc_entry, %function
idroid_fast_svc_entry:
    ldr  w16, [x17, #TH_TMP16]
    add  w15, w16, #3
    cbz  w15, .Lfast_time
    add  w15, w16, #4
    cbz  w15, .Lfast_time
    b    .Lfast_svc_slow

.Lfast_time:
    ldr  w15, [x17, #TH_SUSPEND]
    cbnz w15, .Lfast_svc_slow
    adrp x15, g_task_hold
    ldr  x15, [x15, :lo12:g_task_hold]
    cbz  x15, .Lfast_time_no_hold
    ldr  w15, [x15]
    cbnz w15, .Lfast_svc_slow
.Lfast_time_no_hold:
    adrp x15, g_need_reap_children
    ldrb w15, [x15, :lo12:g_need_reap_children]
    cbnz w15, .Lfast_svc_slow
    adrp x15, g_sigchld_autoreap
    ldrb w15, [x15, :lo12:g_sigchld_autoreap]
    cbnz w15, .Lfast_svc_slow
    ldr  w15, [x17, #TH_PENDING_SIGS]
    adrp x16, g_pending_guest_sigs
    ldr  w16, [x16, :lo12:g_pending_guest_sigs]
    orr  w15, w15, w16
    cbz  w15, .Lfast_time_no_sig
    ldr  w16, [x17, #TH_SIGMASK]
    bic  w15, w15, w16
    cbnz w15, .Lfast_svc_slow
.Lfast_time_no_sig:
    adrp x15, g_fast_time_mode
    ldr  w15, [x15, :lo12:g_fast_time_mode]
    cbz  w15, .Lfast_svc_slow
    isb
    mrs  x0, cntvct_el0
    adrp x16, g_fast_time_boot_cnt
    ldr  x16, [x16, :lo12:g_fast_time_boot_cnt]
    sub  x0, x0, x16
    adrp x15, g_fast_time_mul_frac
    ldr  x15, [x15, :lo12:g_fast_time_mul_frac]
    umulh x16, x0, x15
    adrp x15, g_fast_time_mul_int
    ldr  x15, [x15, :lo12:g_fast_time_mul_int]
    madd x0, x0, x15, x16
    movz x15, #0x3600
    movk x15, #0x016e, lsl #16
    add  x0, x0, x15
    ldr  x15, [x17, #TH_TMP15]
    ldr  x16, [x17, #TH_TMP16]
    ldr  x17, [x17, #TH_FAST_MC + MC_PC]
    br   x17

.Lfast_svc_slow:
    add x16, x17, #TH_FAST_MC
    stp x0,  x1,  [x16, #MC_REGS + 0*8]
    stp x2,  x3,  [x16, #MC_REGS + 2*8]
    stp x4,  x5,  [x16, #MC_REGS + 4*8]
    stp x6,  x7,  [x16, #MC_REGS + 6*8]
    stp x8,  x9,  [x16, #MC_REGS + 8*8]
    stp x10, x11, [x16, #MC_REGS + 10*8]
    stp x12, x13, [x16, #MC_REGS + 12*8]
    ldr x0,  [x17, #TH_TMP15]
    stp x14, x0,  [x16, #MC_REGS + 14*8]
    ldr x0,  [x17, #TH_TMP16]
    stp x0,  xzr, [x16, #MC_REGS + 16*8]
    stp x18, x19, [x16, #MC_REGS + 18*8]
    stp x20, x21, [x16, #MC_REGS + 20*8]
    stp x22, x23, [x16, #MC_REGS + 22*8]
    stp x24, x25, [x16, #MC_REGS + 24*8]
    stp x26, x27, [x16, #MC_REGS + 26*8]
    stp x28, x29, [x16, #MC_REGS + 28*8]
    mov x0,  sp
    stp x30, x0,  [x16, #MC_REGS + 30*8]
    mrs x0,  nzcv
    str x0,  [x16, #MC_PSTATE]

    add x1,  x17, #TH_FAST_Q
    stp q0,  q1,  [x1, #0*32]
    stp q2,  q3,  [x1, #1*32]
    stp q4,  q5,  [x1, #2*32]
    stp q6,  q7,  [x1, #3*32]
    stp q8,  q9,  [x1, #4*32]
    stp q10, q11, [x1, #5*32]
    stp q12, q13, [x1, #6*32]
    stp q14, q15, [x1, #7*32]
    stp q16, q17, [x1, #8*32]
    stp q18, q19, [x1, #9*32]
    stp q20, q21, [x1, #10*32]
    stp q22, q23, [x1, #11*32]
    stp q24, q25, [x1, #12*32]
    stp q26, q27, [x1, #13*32]
    stp q28, q29, [x1, #14*32]
    stp q30, q31, [x1, #15*32]
    mrs x0,  fpsr
    str w0,  [x17, #TH_FAST_FPSR]
    mrs x0,  fpcr
    str w0,  [x17, #(TH_FAST_FPSR + 4)]

    add x0,  x17, #0x40, lsl #12
    sub sp,  x0,  #32
    mov x29, #0
    ldr x18, [x17, #TH_X18]
    ldr x0,  [x17, #TH_TPIDR]
    msr tpidr_el0, x0

    mov x0,  x17
    add x1,  x17, #TH_FAST_UC
    bl  idroid_fast_svc_dispatch

    mov x17, sp
    and x17, x17, #~(0x40000 - 1)
    msr tpidr_el0, x17

    add x1,  x17, #TH_FAST_Q
    ldp q0,  q1,  [x1, #0*32]
    ldp q2,  q3,  [x1, #1*32]
    ldp q4,  q5,  [x1, #2*32]
    ldp q6,  q7,  [x1, #3*32]
    ldp q8,  q9,  [x1, #4*32]
    ldp q10, q11, [x1, #5*32]
    ldp q12, q13, [x1, #6*32]
    ldp q14, q15, [x1, #7*32]
    ldp q16, q17, [x1, #8*32]
    ldp q18, q19, [x1, #9*32]
    ldp q20, q21, [x1, #10*32]
    ldp q22, q23, [x1, #11*32]
    ldp q24, q25, [x1, #12*32]
    ldp q26, q27, [x1, #13*32]
    ldp q28, q29, [x1, #14*32]
    ldp q30, q31, [x1, #15*32]

    add x16, x17, #TH_FAST_MC
    ldr x0,  [x16, #MC_PSTATE]
    msr nzcv, x0
    ldp x0,  x1,  [x16, #MC_REGS + 0*8]
    ldp x2,  x3,  [x16, #MC_REGS + 2*8]
    ldp x4,  x5,  [x16, #MC_REGS + 4*8]
    ldp x6,  x7,  [x16, #MC_REGS + 6*8]
    ldp x8,  x9,  [x16, #MC_REGS + 8*8]
    ldp x10, x11, [x16, #MC_REGS + 10*8]
    ldp x12, x13, [x16, #MC_REGS + 12*8]
    ldp x14, x15, [x16, #MC_REGS + 14*8]
    ldp x18, x19, [x16, #MC_REGS + 18*8]
    ldp x20, x21, [x16, #MC_REGS + 20*8]
    ldp x22, x23, [x16, #MC_REGS + 22*8]
    ldp x24, x25, [x16, #MC_REGS + 24*8]
    ldp x26, x27, [x16, #MC_REGS + 26*8]
    ldp x28, x29, [x16, #MC_REGS + 28*8]
    ldp x30, x17, [x16, #MC_REGS + 30*8]
    mov sp,  x17
    ldr x17, [x16, #MC_PC]
    ldr x16, [x16, #MC_REGS + 16*8]
    br  x17
    .size idroid_fast_svc_entry, .-idroid_fast_svc_entry

    .globl idroid_signal_entry
    .type idroid_signal_entry, %function
idroid_signal_entry:
    mrs x10, tpidr_el0
    stp x29, x30, [sp, #-32]!
    str x10, [sp, #16]
    mov x29, sp
    mov x9, sp
    and x9, x9, #~(0x40000 - 1)
    mov x3, xzr
    ldr x12, [x9, #TH_MAGIC]
    movz x11, #0x4944
    movk x11, #0x524f, lsl #16
    cmp x12, x11
    b.ne 1f
    cmp x10, x9
    cset x3, eq
    ldr x18, [x9, #TH_X18]
    ldr x10, [x9, #TH_TPIDR]
    msr tpidr_el0, x10
1:  bl idroid_signal_dispatch
    ldr x10, [sp, #16]
    msr tpidr_el0, x10
    ldp x29, x30, [sp], #32
    ret
    .size idroid_signal_entry, .-idroid_signal_entry

    .section .text.guest_word,"ax",@progbits
    .p2align 2

    .globl idroid_guest_word_fault_lo
    .globl idroid_guest_word_fault_hi
    .globl idroid_guest_word_recover
    .globl idroid_guest_store32
    .type idroid_guest_store32, %function
idroid_guest_word_fault_lo:
idroid_guest_store32:
    str w1, [x0]
    mov w0, #0
    ret
    .size idroid_guest_store32, .-idroid_guest_store32

    .globl idroid_guest_write
    .type idroid_guest_write, %function
idroid_guest_write:
    cbz x2, 3f
1:  cmp x2, #8
    b.lo 2f
    ldr x3, [x1], #8
    str x3, [x0], #8
    sub x2, x2, #8
    b.ne 1b
    b 3f
2:  tbz x2, #2, 4f
    ldr w3, [x1], #4
    str w3, [x0], #4
4:  tbz x2, #1, 5f
    ldrh w3, [x1], #2
    strh w3, [x0], #2
5:  tbz x2, #0, 3f
    ldrb w3, [x1]
    strb w3, [x0]
3:  mov w0, #0
    ret
    .size idroid_guest_write, .-idroid_guest_write

    .globl idroid_guest_cas32
    .type idroid_guest_cas32, %function
idroid_guest_cas32:
    ldr w3, [x1]
1:  ldaxr w4, [x0]
    cmp w4, w3
    b.ne 2f
    stlxr w5, w2, [x0]
    cbnz w5, 1b
    mov w0, #1
    ret
2:  clrex
    str w4, [x1]
    mov w0, #0
    ret
    .size idroid_guest_cas32, .-idroid_guest_cas32

    .globl idroid_guest_load_acq
    .type idroid_guest_load_acq, %function
idroid_guest_load_acq:
    cmp w2, #1
    b.eq .Lla_1
    cmp w2, #2
    b.eq .Lla_2
    cmp w2, #4
    b.eq .Lla_4
    cmp w2, #8
    b.eq .Lla_8
    mov w0, #-1
    ret
.Lla_1:
    ldarb w3, [x0]
    b .Lla_done
.Lla_2:
    tst x0, #1
    b.ne .Lla_2u
    ldarh w3, [x0]
    b .Lla_done
.Lla_2u:
    ldrh w3, [x0]
    dmb ishld
    b .Lla_done
.Lla_4:
    tst x0, #3
    b.ne .Lla_4u
    ldar w3, [x0]
    b .Lla_done
.Lla_4u:
    ldr w3, [x0]
    dmb ishld
    b .Lla_done
.Lla_8:
    tst x0, #7
    b.ne .Lla_8u
    ldar x3, [x0]
    b .Lla_done
.Lla_8u:
    ldr x3, [x0]
    dmb ishld
.Lla_done:
    str x3, [x1]
    mov w0, #0
    ret
    .size idroid_guest_load_acq, .-idroid_guest_load_acq

    .globl idroid_guest_store_rel
    .type idroid_guest_store_rel, %function
idroid_guest_store_rel:
    cmp w2, #1
    b.eq .Lsr_1
    cmp w2, #2
    b.eq .Lsr_2
    cmp w2, #4
    b.eq .Lsr_4
    cmp w2, #8
    b.eq .Lsr_8
    mov w0, #-1
    ret
.Lsr_1:
    stlrb w1, [x0]
    mov w0, #0
    ret
.Lsr_2:
    tst x0, #1
    b.ne .Lsr_2u
    stlrh w1, [x0]
    mov w0, #0
    ret
.Lsr_2u:
    dmb ish
    strh w1, [x0]
    mov w0, #0
    ret
.Lsr_4:
    tst x0, #3
    b.ne .Lsr_4u
    stlr w1, [x0]
    mov w0, #0
    ret
.Lsr_4u:
    dmb ish
    str w1, [x0]
    mov w0, #0
    ret
.Lsr_8:
    tst x0, #7
    b.ne .Lsr_8u
    stlr x1, [x0]
    mov w0, #0
    ret
.Lsr_8u:
    dmb ish
    str x1, [x0]
    mov w0, #0
    ret
    .size idroid_guest_store_rel, .-idroid_guest_store_rel

    .globl idroid_guest_cas
    .type idroid_guest_cas, %function
idroid_guest_cas:
    ldr x4, [x1]
    cmp w3, #2
    b.lo 1f
    b.eq 2f
    cmp w3, #4
    b.eq 3f
4:  ldaxr x5, [x0]
    cmp x5, x4
    b.ne 6f
    stlxr w6, x2, [x0]
    cbnz w6, 4b
    b 5f
3:  ldaxr w5, [x0]
    cmp w5, w4
    b.ne 6f
    stlxr w6, w2, [x0]
    cbnz w6, 3b
    b 5f
2:  ldaxrh w5, [x0]
    cmp w5, w4
    b.ne 6f
    stlxrh w6, w2, [x0]
    cbnz w6, 2b
    b 5f
1:  ldaxrb w5, [x0]
    cmp w5, w4
    b.ne 6f
    stlxrb w6, w2, [x0]
    cbnz w6, 1b
5:  dmb ish
    mov w0, #1
    ret
6:  clrex
    dmb ish
    str x5, [x1]
    mov w0, #0
    ret
    .size idroid_guest_cas, .-idroid_guest_cas

    .globl idroid_guest_cas_pair
    .type idroid_guest_cas_pair, %function
idroid_guest_cas_pair:
    ldp x4, x5, [x1]
    ldp x6, x7, [x2]
    cmp w3, #4
    b.eq 3f
1:  ldaxp x9, x10, [x0]
    cmp x9, x4
    ccmp x10, x5, #0, eq
    b.ne 2f
    stlxp w11, x6, x7, [x0]
    cbnz w11, 1b
    b 5f
2:  stlxp w11, x9, x10, [x0]
    cbnz w11, 1b
    b 6f
3:  ldaxp w9, w10, [x0]
    cmp w9, w4
    ccmp w10, w5, #0, eq
    b.ne 4f
    stlxp w11, w6, w7, [x0]
    cbnz w11, 3b
    b 5f
4:  stlxp w11, w9, w10, [x0]
    cbnz w11, 3b
    b 6f
5:  dmb ish
    mov w0, #1
    ret
6:  dmb ish
    stp x9, x10, [x1]
    mov w0, #0
    ret
    .size idroid_guest_cas_pair, .-idroid_guest_cas_pair

idroid_guest_word_fault_hi:
idroid_guest_word_recover:
    clrex
    mov w0, #-1
    ret

    .section .text.cancel_syscall,"ax",@progbits
    .p2align 2
    .globl idroid_cancel_syscall
    .globl idroid_cancel_syscall_lo
    .globl idroid_cancel_syscall_hi
    .globl idroid_cancel_syscall_eintr
    .type idroid_cancel_syscall, %function
idroid_cancel_syscall:
    mov  x9, x0
    mov  x8, x1
    mov  x0, x2
    mov  x1, x3
    mov  x2, x4
    mov  x3, x5
    mov  x4, x6
    mov  x5, x7
    cbz  x9, .Lcs_plain
idroid_cancel_syscall_lo:
    ldar w10, [x9]
    and  w10, w10, #0x3c
    cmp  w10, #0x08
    b.eq idroid_cancel_syscall_eintr
    svc  #0
idroid_cancel_syscall_hi:
    ret
.Lcs_plain:
    svc  #0
    ret
idroid_cancel_syscall_eintr:
    mov  x0, #-4
    ret
    .size idroid_cancel_syscall, .-idroid_cancel_syscall

    .section .note.GNU-stack,"",%progbits
