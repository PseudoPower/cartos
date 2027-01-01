/* Memory of a .cart, fixed: nothing is relocated when it is loaded.
 *
 *   0x10000000  code and constants
 *   0x20000000  stack | event copy, 96 B | .data | .bss | application state
 *
 * The build defines __cart_stack_bytes. tools/cart_pack.py checks the result and
 * adds the state, whose size only the entry descriptor knows.
 *
 * __global_pointer$ stays undefined on purpose: gp is 0 in an application, and
 * the linker must not address anything through it. */
OUTPUT_ARCH(riscv)
ENTRY(_start)

PHDRS
{
    ro PT_LOAD FLAGS(5);
    rw PT_LOAD FLAGS(6);
}

SECTIONS
{
    . = 0x10000000;
    .text : {
        KEEP(*(.text.start))
        *(.text .text.*)
    } :ro
    .rodata : {
        *(.rodata .rodata.* .srodata .srodata.*)
        . = ALIGN(4);
    } :ro
    /* Would need a startup loop that native applications do not have. Kept so
     * that the packer can name the problem. */
    .init_array : {
        KEEP(*(.preinit_array .preinit_array.* .init_array .init_array.* .ctors .ctors.*))
        KEEP(*(.fini_array .fini_array.* .dtors .dtors.*))
    } :ro

    . = 0x20000000 + __cart_stack_bytes + 96;
    .data : {
        *(.data .data.* .sdata .sdata.*)
    } :rw
    .bss : {
        *(.bss .bss.* .sbss .sbss.* COMMON)
    } :rw
    . = ALIGN(16);
    __cart_state = .;

    .riscv.attributes 0 : { KEEP(*(.riscv.attributes)) }
    /DISCARD/ : { *(.comment) *(.note .note.*) *(.eh_frame .eh_frame.*) }
}
