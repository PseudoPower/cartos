#ifndef CARTOS_UIL_MEM_H
#define CARTOS_UIL_MEM_H

/* LVGL's heap: every block comes from the HAL and is tagged with who caused it. */
#include "cart_host.h"

void   uil_mem_begin(const cart_sys_hal_t *sys);
void   uil_mem_end(void);
bool   uil_mem_for_app(bool on); /* returns the previous setting */
size_t uil_mem_used(bool app);

#endif /* CARTOS_UIL_MEM_H */
