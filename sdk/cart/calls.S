/* The seven calls of cart_guest.h. Arguments are already where the runner looks
 * for them. Numbers are part of the .cart ABI, in step with rv32vm_runner.c. */
    .macro CART_CALL name, number
    .section .text.\name, "ax", @progbits
    .globl \name
    .type \name, @function
\name:
    li      a7, \number
    ecall
    ret
    .size \name, . - \name
    .endm

    CART_CALL cart_svc_bind, 1
    CART_CALL cart_svc_call, 2
    CART_CALL cart_svc_start, 3
    CART_CALL cart_handle_drop, 4
    CART_CALL cart_blob_read, 5
    CART_CALL cart_launch_app, 6
    CART_CALL cart_log_msg, 7
