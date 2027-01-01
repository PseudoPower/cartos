/* Entry of a .cart, assembled once per application with CART_APP_ENTRY set to
 * the name of its cart_app_entry_t. The runner has set sp to the top of the
 * stack and a0 to the event, or to 0 when resuming. Nothing needs saving: after
 * the call below, the next event starts here again. */
    .section .text.start, "ax", @progbits
    .globl _start
    .type _start, @function
_start:
    mv      a1, a0
    lui     t1, %hi(CART_APP_ENTRY)             /* state_bytes, checked in libc.c */
    lw      t1, %lo(CART_APP_ENTRY)(t1)
    lui     a0, %hi(__cart_state)
    addi    a0, a0, %lo(__cart_state)
    bnez    t1, 1f
    mv      a0, zero                            /* native passes NULL when there is no state */
1:
    lui     t0, %hi(CART_APP_ENTRY + 4)         /* on_event */
    lw      t0, %lo(CART_APP_ENTRY + 4)(t0)
    jalr    t0
    li      a7, 0                               /* a0 is the result */
    ecall
    ebreak
    .size _start, . - _start
