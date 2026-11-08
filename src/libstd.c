/*
 * Copyright (C) 2026 pdnguyen of HCMC University of Technology VNU-HCM
 */

/* Caitoa release
 * Source Code License Grant: The authors hereby grant to Licensee
 * personal permission to use and modify the Licensed Source Code
 * for the sole purpose of studying while attending the course CO2018.
 */

#include "common.h"
#include "syscall.h"
#include <errno.h>
#include <stddef.h>

int libsyscall(struct pcb_t *caller,
               uint32_t syscall_idx,
               arg_t a1,
               arg_t a2,
               arg_t a3)
{
    if (caller == NULL || caller->krnl == NULL) {
        return -EINVAL;
    }

    struct sc_regs regs = {0};

    regs.a1 = a1;
    regs.a2 = a2;
    regs.a3 = a3;
    regs.orig_ax = syscall_idx;

    return _syscall(caller->krnl,
                    caller->pid,
                    syscall_idx,
                    &regs);
}
