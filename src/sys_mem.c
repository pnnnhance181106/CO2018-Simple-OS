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

#ifdef MM64
#include "mm64.h"
#else
#include "mm.h"
#endif

//typedef char BYTE;

static struct pcb_t *find_process(struct krnl_t *krnl, uint32_t pid)
{
   struct queue_t *queues[] = {
      krnl->running_list,
      krnl->ready_queue,
   };

   for (size_t q = 0; q < sizeof(queues) / sizeof(queues[0]); q++)
   {
      struct queue_t *queue = queues[q];
      if (queue == NULL)
         continue;

      int count = queue->size;
      if (count > MAX_QUEUE_SIZE)
         count = MAX_QUEUE_SIZE;
      for (int i = 0; i < count; i++)
      {
         struct pcb_t *proc = queue->proc[i];
         if (proc != NULL && proc->pid == pid)
            return proc;
      }
   }

#ifdef MLQ_SCHED
   if (krnl->mlq_ready_queue != NULL)
   {
      for (int prio = 0; prio < MAX_PRIO; prio++)
      {
         struct queue_t *queue = &krnl->mlq_ready_queue[prio];
         int count = queue->size;
         if (count > MAX_QUEUE_SIZE)
            count = MAX_QUEUE_SIZE;
         for (int i = 0; i < count; i++)
         {
            struct pcb_t *proc = queue->proc[i];
            if (proc != NULL && proc->pid == pid)
               return proc;
         }
      }
   }
#endif

   return NULL;
}

int __sys_memmap(struct krnl_t *krnl, uint32_t pid, struct sc_regs* regs)
{
   if (krnl == NULL || regs == NULL)
      return -1;

   int memop = regs->a1;
   BYTE value;
   struct pcb_t *caller = find_process(krnl, pid);
   if (caller == NULL || caller->mm == NULL)
      return -1;

   switch (memop) {
   case SYSMEM_MAP_OP:
            if (regs->a3 > INT_MAX)
               return -1;
            return vmap_pgd_memset(caller, regs->a2, (int)regs->a3);
   case SYSMEM_INC_OP:
            if (regs->a2 > INT_MAX)
               return -1;
            return inc_vma_limit(caller, (int)regs->a2, regs->a3);
   case SYSMEM_SWP_OP:
            return __mm_swap_page(caller, regs->a2, regs->a3);
   case SYSMEM_IO_READ:
            if (MEMPHY_read(krnl->mram, regs->a2, &value) != 0)
               return -1;
            regs->a3 = value;
            return 0;
   case SYSMEM_IO_WRITE:
            return MEMPHY_write(krnl->mram, regs->a2, (BYTE)regs->a3);
   default:
            printf("Memop code: %d\n", memop);
            return -1;
   }
}