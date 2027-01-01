#ifndef CARTOS_RV32VM_RUNNER_H
#define CARTOS_RV32VM_RUNNER_H

/* Runs .cart images on cartvm. The application sees only its own two memory
 * segments; every pointer it passes is checked before the host uses it. */
#include "cart_host.h"
#include "cartvm.h"

/* Why the last application was stopped, for logs. Kept after unload. */
typedef struct {
    const char *what; /* static text, NULL if nothing went wrong */
    uint32_t    pc;   /* look it up in the ELF file with the image's build ID */
    uint32_t    addr; /* offending address, or unknown call number */
} cart_rv32vm_fault_t;

typedef struct {
    cart_sys_hal_t      sys;
    cvm_t               vm; /* vm.rw is NULL when nothing is loaded */
    uint32_t            entry;
    uint32_t            stack_bytes;
    uint8_t             phase;
    cart_rv32vm_fault_t fault;
} cart_rv32vm_runner_t;

/* sys supplies the writable segment and the clock. */
void          cart_rv32vm_runner_init(cart_rv32vm_runner_t *r, const cart_sys_hal_t *sys);
cart_runner_t cart_rv32vm_runner_interface(cart_rv32vm_runner_t *r);

/* What this build can run, for cart_loader_cfg_t.isa_flags. */
uint32_t      cart_rv32vm_isa_flags(void);

#endif /* CARTOS_RV32VM_RUNNER_H */
