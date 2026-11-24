/*
 * Copyright (C) 2026 pdnguyen of HCMC University of Technology VNU-HCM
 */

/* Caitoa release
 * Source Code License Grant: The authors hereby grant to Licensee
 * personal permission to use and modify the Licensed Source Code
 * for the sole purpose of studying while attending the course CO2018.
 */

#include "syscall.h"
#include "os-mm.h"
#include "libmem.h"
#include "queue.h"
#include "sched.h"
#include <limits.h>
#include <errno.h>

#ifdef MM64
#include "mm64.h"
#else
#include "mm.h"
#endif

//typedef char BYTE;

int __sys_memmap(struct krnl_t *krnl, uint32_t pid,
                 struct sc_regs *regs)
{
    if (krnl == NULL || regs == NULL)
        return -EINVAL;

    int ret = -EINVAL;
    BYTE value = 0;

    /* Protect PCB lifetime during the entire syscall. */
    syscall_pid_lock();

    struct pcb_t *caller =
        syscall_find_process_locked(krnl, pid);

    if (caller == NULL) {
        ret = -ESRCH;
        goto out;
    }

    if (caller->mm == NULL)
        goto out;

    switch (regs->a1) {
    case SYSMEM_MAP_OP:
        if (regs->a3 == 0 || regs->a3 > INT_MAX)
            break;
        ret = vmap_pgd_memset(caller, regs->a2,
                             (int)regs->a3);
        break;

    case SYSMEM_INC_OP:
        if (regs->a2 > INT_MAX || regs->a3 == 0)
            break;
        ret = inc_vma_limit(caller, (int)regs->a2,
                            regs->a3);
        break;

    case SYSMEM_SWP_OP:
        ret = __mm_swap_page(caller, regs->a2, regs->a3);
        break;

    case SYSMEM_IO_READ:
        ret = MEMPHY_read(krnl->mram, regs->a2, &value);
        if (ret == 0)
            regs->a3 = value;
        break;

    case SYSMEM_IO_WRITE:
        ret = MEMPHY_write(krnl->mram, regs->a2,
                           (BYTE)regs->a3);
        break;

    default:
        ret = -EINVAL;
        break;
    }

out:
    syscall_pid_unlock();
    return ret;
}
