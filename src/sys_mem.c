/*
 * Copyright (C) 2026 pdnguyen of HCMC University of Technology VNU-HCM
 */

/* Caitoa release
 * Source Code License Grant: The authors hereby grant to Licensee
 * personal permission to use and modify the Licensed Source Code
 * for the sole purpose of studying while attending the course CO2018.
 */

#include "syscall.h"
#include "libmem.h"
#include <errno.h>
#include <limits.h>
#include <pthread.h>
#include <stdlib.h>

#ifdef MM64
#include "mm64.h"
#define SYS_PAGE_SIZE PAGING64_PAGESZ
#else
#include "mm.h"
#define SYS_PAGE_SIZE PAGING_PAGESZ
#endif

/* Kernel-owned registry, independent of mutable scheduler queues.
 * The same mutex protects lookup, removal and the entire memmap operation.
 * A process is registered before scheduling and removed before free().
 */
struct syscall_proc_entry {
    struct pcb_t *proc;
    struct syscall_proc_entry *next;
};

static struct syscall_proc_entry *processes;
static pthread_mutex_t syscall_mem_lock = PTHREAD_MUTEX_INITIALIZER;

/* Caller must hold syscall_mem_lock. */
static struct pcb_t *find_process_locked(struct krnl_t *krnl, uint32_t pid)
{
    for (struct syscall_proc_entry *e = processes; e != NULL; e = e->next) {
        if (e->proc->krnl == krnl && e->proc->pid == pid)
            return e->proc;
    }
    return NULL;
}

int syscall_register_process(struct pcb_t *proc)
{
    if (proc == NULL || proc->krnl == NULL)
        return -EINVAL;

    struct syscall_proc_entry *entry = malloc(sizeof(*entry));
    if (entry == NULL)
        return -ENOMEM;

    pthread_mutex_lock(&syscall_mem_lock);
    if (find_process_locked(proc->krnl, proc->pid) != NULL) {
        pthread_mutex_unlock(&syscall_mem_lock);
        free(entry);
        return -EEXIST;
    }
    entry->proc = proc;
    entry->next = processes;
    processes = entry;
    pthread_mutex_unlock(&syscall_mem_lock);
    return 0;
}

int syscall_unregister_process(struct pcb_t *proc)
{
    if (proc == NULL)
        return -EINVAL;

    pthread_mutex_lock(&syscall_mem_lock);
    struct syscall_proc_entry **link = &processes;
    while (*link != NULL && (*link)->proc != proc)
        link = &(*link)->next;
    if (*link == NULL) {
        pthread_mutex_unlock(&syscall_mem_lock);
        return -ESRCH;
    }
    struct syscall_proc_entry *entry = *link;
    *link = entry->next;
    free(entry);
    pthread_mutex_unlock(&syscall_mem_lock);
    return 0;
}

static int valid_address(const struct memphy_struct *mp, addr_t addr)
{
    return mp != NULL && mp->storage != NULL && mp->maxsz > 0 &&
           addr < (addr_t)mp->maxsz;
}

static int valid_frame(const struct memphy_struct *mp, addr_t fpn)
{
    /* Division avoids overflow when checking a frame number. */
    return mp != NULL && mp->storage != NULL && mp->maxsz > 0 &&
           fpn < (addr_t)mp->maxsz / SYS_PAGE_SIZE;
}

int __sys_memmap(struct krnl_t *krnl, uint32_t pid, struct sc_regs *regs)
{
    if (krnl == NULL || regs == NULL)
        return -EINVAL;
    if (regs->a1 < SYSMEM_MAP_OP || regs->a1 > SYSMEM_IO_WRITE)
        return -EINVAL;

    int ret = -EINVAL;
    BYTE value = 0;
    pthread_mutex_lock(&syscall_mem_lock);
    struct pcb_t *caller = find_process_locked(krnl, pid);
    if (caller == NULL) {
        ret = -ESRCH;
        goto out;
    }
    if (caller->mm == NULL)
        goto out;

    switch (regs->a1) {
    case SYSMEM_MAP_OP:
        if (regs->a3 > INT_MAX || regs->a2 % SYS_PAGE_SIZE != 0)
            break;
        ret = vmap_pgd_memset(caller, regs->a2, (int)regs->a3);
        break;
    case SYSMEM_INC_OP:
        if (regs->a2 > INT_MAX || regs->a3 == 0)
            break;
        /* inc_sz is the original byte count, not page-aligned here. */
        ret = inc_vma_limit(caller, (int)regs->a2, regs->a3);
        break;
    case SYSMEM_SWP_OP:
        if (!valid_frame(krnl->mram, regs->a2) ||
            !valid_frame(krnl->active_mswp, regs->a3))
            break;
        ret = __mm_swap_page(caller, regs->a2, regs->a3);
        break;
    case SYSMEM_IO_READ:
        if (!valid_address(krnl->mram, regs->a2))
            break;
        ret = MEMPHY_read(krnl->mram, regs->a2, &value);
        if (ret == 0)
            regs->a3 = (unsigned char)value;
        break;
    case SYSMEM_IO_WRITE:
        if (!valid_address(krnl->mram, regs->a2))
            break;
        /* The device operates on a byte, including values such as 0xff. */
        ret = MEMPHY_write(krnl->mram, regs->a2, (BYTE)regs->a3);
        break;
    }
out:
    pthread_mutex_unlock(&syscall_mem_lock);
    return ret;
}
