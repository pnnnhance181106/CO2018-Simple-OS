/*
 * Copyright (C) 2026 pdnguyen of HCMC University of Technology VNU-HCM
 *
 * demacOprx release
 * Source Code License Grant: The authors hereby grant to Licensee
 * personal permission to use and modify the Licensed Source Code
 * for the sole purpose of studying while attending the course CO2018.
 *
 * System Library
 * Memory Module Library libmem.c
 */

// #ifdef MM_PAGING

#include "string.h"
#include "mm64.h"
#include "syscall.h"
#include "libmem.h"
#include "dma.h"
#include <limits.h>
#include <stdlib.h>
#include <stdio.h>
#include <unistd.h>
#include <pthread.h>

static pthread_mutex_t mmvm_lock = PTHREAD_MUTEX_INITIALIZER;
#ifdef MM64
static pthread_mutex_t kmm_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_mutex_t pager_lock = PTHREAD_MUTEX_INITIALIZER;
#endif

/*enlist_vm_freerg_list - add new rg to freerg_list
 *@mm: memory region
 *@rg_elmt: new region
 *
 */
int enlist_vm_freerg_list(struct mm_struct *mm, struct vm_rg_struct *rg_elmt)
{
  if (mm == NULL || rg_elmt == NULL || rg_elmt->rg_start >= rg_elmt->rg_end)
    return -1;

  /* Return the region to the free list of its owning VMA. */
  struct vm_area_struct *vma = get_vma_by_num(mm, rg_elmt->vmaid);
  if (vma == NULL)
    return -1;

  rg_elmt->rg_next = vma->vm_freerg_list;
  vma->vm_freerg_list = rg_elmt;

  return 0;
}

/*get_symrg_byid - get mem region by region ID
 *@mm: memory region
 *@rgid: region ID act as symbol index of variable
 *
 */
struct vm_rg_struct *get_symrg_byid(struct mm_struct *mm, int rgid)
{
  if (mm == NULL || rgid < 0 || rgid >= PAGING_MAX_SYMTBL_SZ)
    return NULL;

  return &mm->symrgtbl[rgid];
}

/*__alloc - allocate a region memory
 *@caller: caller
 *@vmaid: ID vm area to alloc memory region
 *@rgid: memory region ID (used to identify variable in symbole table)
 *@size: allocated size
 *@alloc_addr: address of allocated memory region
 *
 */
int __alloc(struct pcb_t *caller, int vmaid, int rgid, addr_t size, addr_t *alloc_addr)
{
  if (caller == NULL || caller->mm == NULL || alloc_addr == NULL || size == 0)
    return -1;

  pthread_mutex_lock(&mmvm_lock);
  struct vm_rg_struct rgnode;
  struct vm_area_struct *cur_vma = get_vma_by_num(caller->mm, vmaid);
  struct vm_rg_struct *symrg = get_symrg_byid(caller->mm, rgid);

  if (cur_vma == NULL || symrg == NULL)
  {
    pthread_mutex_unlock(&mmvm_lock);
    return -1;
  }

  if (symrg->rg_start < symrg->rg_end)
  {
    pthread_mutex_unlock(&mmvm_lock);
    return -1;
  }

  /* Preserve the owning VMA for later access and free validation. */
  if (get_free_vmrg_area(caller, vmaid, size, &rgnode) == 0)
  {
    symrg->vmaid = vmaid;
    symrg->rg_start = rgnode.rg_start;
    symrg->rg_end = rgnode.rg_end;
    symrg->rg_next = NULL;
 
    *alloc_addr = rgnode.rg_start;

    pthread_mutex_unlock(&mmvm_lock);
    return 0;
  }

  /* TODO get_free_vmrg_area FAILED handle the region management (Fig.6)*/

  addr_t old_sbrk = cur_vma->sbrk;

  /* TODO INCREASE THE LIMIT
   * SYSCALL 1 sys_memmap
   */
  struct sc_regs regs = {0};
  regs.a1 = SYSMEM_INC_OP;
  regs.a2 = vmaid;
  regs.a3 = size;
  if (_syscall(caller->krnl, caller->pid, 17, &regs) != 0)
  {
    pthread_mutex_unlock(&mmvm_lock);
    return -1;
  }

  symrg->vmaid = vmaid;
  symrg->rg_start = old_sbrk;
  symrg->rg_end = old_sbrk + size;
  symrg->rg_next = NULL;

  *alloc_addr = old_sbrk;

  pthread_mutex_unlock(&mmvm_lock);
  return 0;

}

/*__free - remove a region memory
 *@caller: caller
 *@vmaid: ID vm area to alloc memory region
 *@rgid: memory region ID (used to identify variable in symbole table)
 *@size: allocated size
 *
 */
int __free(struct pcb_t *caller, int vmaid, int rgid)
{
  if (caller == NULL || caller->mm == NULL)
    return -1;

  pthread_mutex_lock(&mmvm_lock);

  struct vm_rg_struct *rgnode = get_symrg_byid(caller->mm, rgid);
  struct vm_area_struct *vma = get_vma_by_num(caller->mm, vmaid);
  if (rgnode == NULL || vma == NULL || rgnode->vmaid != vmaid)
  {
    pthread_mutex_unlock(&mmvm_lock);
    return -1;
  }

  if (rgnode->rg_start >= rgnode->rg_end)
  {
    pthread_mutex_unlock(&mmvm_lock);
    return -1;
  }

  struct vm_rg_struct *freerg_node = malloc(sizeof(struct vm_rg_struct));
  if (freerg_node == NULL)
  {
    pthread_mutex_unlock(&mmvm_lock);
    return -1;
  }

  freerg_node->vmaid = rgnode->vmaid;
  freerg_node->rg_start = rgnode->rg_start;
  freerg_node->rg_end = rgnode->rg_end;
  freerg_node->rg_next = NULL;

  if (enlist_vm_freerg_list(caller->mm, freerg_node) != 0)
  {
    free(freerg_node);
    pthread_mutex_unlock(&mmvm_lock);
    return -1;
  }

  rgnode->rg_start = rgnode->rg_end = 0;
  rgnode->rg_next = NULL;
  pthread_mutex_unlock(&mmvm_lock);
  return 0;
}

/*liballoc - PAGING-based allocate a region memory
 *@proc:  Process executing the instruction
 *@size: allocated size
 *@reg_index: memory region ID (used to identify variable in symbole table)
 */
int liballoc(struct pcb_t *proc, addr_t size, uint32_t reg_index)
{
  addr_t  addr;
  int val = __alloc(proc, 0, reg_index, size, &addr);
  if (val == -1)
  {
    return -1;
  }
#ifdef IODUMP
  /* TODO dump IO content (if needed) */
#ifdef PAGETBL_DUMP
  print_pgtbl(proc, 0, -1); // print max TBL
#endif
#endif

  /* By default using vmaid = 0 */
  return val;
}

/*libfree - PAGING-based free a region memory
 *@proc: Process executing the instruction
 *@size: allocated size
 *@reg_index: memory region ID (used to identify variable in symbole table)
 */

int libfree(struct pcb_t *proc, uint32_t reg_index)
{
  int val = __free(proc, 0, reg_index);
  if (val == -1)
  {
    return -1;
  }
#ifdef IODUMP
  /* TODO dump IO content (if needed) */
#ifdef PAGETBL_DUMP
  print_pgtbl(proc, 0, -1); // print max TBL
#endif
#endif
  return 0;//val;
}

/*pg_getpage - get the page in ram
 *@mm: memory region
 *@pagenum: PGN
 *@framenum: return FPN
 *@caller: caller
 *
 */
static int enqueue_resident_page(struct mm_struct *mm, addr_t pgn)
{
  struct pgn_t *node;
  struct pgn_t *current;

  if (mm == NULL)
    return -1;

  for (current = mm->fifo_pgn; current != NULL; current = current->pg_next)
    if (current->pgn == pgn)
      return 0;

  node = malloc(sizeof(*node));
  if (node == NULL)
    return -1;
  node->pgn = pgn;
  node->pg_next = mm->fifo_pgn;
  mm->fifo_pgn = node;
  return 0;
}

#ifdef MM64
static struct memphy_struct *get_swap_device(struct krnl_t *krnl, uint32_t swpid)
{
  if (krnl == NULL || swpid >= PAGING_MAX_MMSWP)
    return NULL;
  if (krnl->mswp != NULL)
    return krnl->mswp[swpid];
  if (swpid == krnl->active_mswp_id)
    return krnl->active_mswp;
  return NULL;
}

static int get_active_swap_type(struct krnl_t *krnl, uint32_t *swpid)
{
  uint32_t i;

  if (krnl == NULL || krnl->active_mswp == NULL || swpid == NULL)
    return -1;
  if (krnl->mswp == NULL)
  {
    if (krnl->active_mswp_id >= PAGING_MAX_MMSWP)
      return -1;
    *swpid = krnl->active_mswp_id;
    return 0;
  }
  for (i = 0; i < PAGING_MAX_MMSWP; i++)
  {
    if (krnl->mswp[i] == krnl->active_mswp)
    {
      *swpid = i;
      return 0;
    }
  }
  return -1;
}

static void requeue_skipped_pages(struct mm_struct *mm, struct pgn_t *skipped)
{
  struct pgn_t **tail;

  if (skipped == NULL)
    return;

  /* skipped list was built by prepending: the most-recently-popped page
   * is at the head, the oldest-popped page is at the tail.
   * Append directly (without reversing) to the tail of mm->fifo_pgn so
   * that the oldest-skipped page ends up last — preserving relative age
   * order among the skipped pages without disturbing the survivors. */
  tail = &mm->fifo_pgn;
  while (*tail != NULL)
    tail = &(*tail)->pg_next;
  *tail = skipped;
}

/* Restore a popped victim page right ahead of skipped_head at the tail of FIFO
 * so error paths preserve exact FIFO age ordering. */
static int requeue_victim_and_skipped(struct mm_struct *mm, addr_t pgn,
                                      struct pgn_t *skipped_head)
{
  struct pgn_t *node = (struct pgn_t *)malloc(sizeof(*node));

  if (node != NULL)
  {
    node->pgn = pgn;
    node->pg_next = skipped_head;
    requeue_skipped_pages(mm, node);
    return 0;
  }

  requeue_skipped_pages(mm, skipped_head);
  return enqueue_resident_page(mm, pgn);
}

static int swap_out_one_locked(struct pcb_t *caller)
{
  struct mm_struct *mm;
  struct memphy_struct *mram, *mswp;
  struct pgn_t *skipped_head = NULL;
  uint32_t swpid;
  addr_t pgn;

  if (caller == NULL || caller->mm == NULL || caller->krnl == NULL ||
      caller->krnl->mram == NULL || get_active_swap_type(caller->krnl, &swpid) != 0)
    return -1;
  mm = caller->mm;
  mram = caller->krnl->mram;
  mswp = caller->krnl->active_mswp;

  while (find_victim_page(mm, &pgn) == 0)
  {
    uint64_t pte = pte_get_entry(mm, pgn, caller);
    addr_t fpn, swpfpn;

    if (!PTE64_IS_PRESENT(pte))
      continue;

    fpn = PTE64_GETVAL(pte, PAGING64_PTE_FPN_MASK,
                       PAGING_PTE_FPN_LOBIT);
    if (!MEMPHY_frame_owned(mram, fpn, mm))
      continue;
    if (MEMPHY_is_pinned(mram, fpn))
    {
      struct pgn_t *node = (struct pgn_t *)malloc(sizeof(*node));
      if (node == NULL)
      {
        requeue_victim_and_skipped(mm, pgn, skipped_head);
        return -1;
      }
      node->pgn = pgn;
      node->pg_next = skipped_head;
      skipped_head = node;
      continue;
    }
    if (MEMPHY_get_freefp_owned(mswp, &swpfpn, mm) != 0)
    {
      if (requeue_victim_and_skipped(mm, pgn, skipped_head) != 0)
        fprintf(stderr, "[ERROR] swap-out: unable to requeue victim page\n");
      return -1;
    }

    if (swpfpn > (PAGING64_PTE_SWPOFF_MASK >>
                  PAGING_PTE_SWPOFF_LOBIT) ||
        __swap_cp_page(mram, fpn, mswp, swpfpn) != 0 ||
        pte_set_swap(caller, pgn, (int)swpid, swpfpn) != 0)
    {
      if (MEMPHY_put_freefp(mswp, swpfpn) != 0)
        fprintf(stderr, "[ERROR] swap-out: failed to return swap frame\n");
      if (requeue_victim_and_skipped(mm, pgn, skipped_head) != 0)
        fprintf(stderr, "[ERROR] swap-out: unable to requeue victim page\n");
      return -1;
    }

    if (MEMPHY_put_freefp(mram, fpn) != 0)
    {
      if (pte_set_fpn(mm, pgn, fpn, caller) != 0)
        fprintf(stderr, "[ERROR] swap-out: failed to restore victim PTE\n");
      if (MEMPHY_put_freefp(mswp, swpfpn) != 0)
        fprintf(stderr, "[ERROR] swap-out: failed to return swap frame\n");
      if (requeue_victim_and_skipped(mm, pgn, skipped_head) != 0)
        fprintf(stderr, "[ERROR] swap-out: unable to requeue victim page\n");
      return -1;
    }
    requeue_skipped_pages(mm, skipped_head);
    return 0;
  }
  requeue_skipped_pages(mm, skipped_head);
  return -1;
}

int paging64_swap_out_one(struct pcb_t *caller)
{
  int ret;

  pthread_mutex_lock(&pager_lock);
  ret = swap_out_one_locked(caller);
  pthread_mutex_unlock(&pager_lock);
  return ret;
}

static int swap_in_page_locked(struct mm_struct *mm, addr_t pgn,
                               uint64_t pte, addr_t *fpn,
                               struct pcb_t *caller)
{
  struct memphy_struct *mram, *mswp;
  struct pgn_t *node;
  uint32_t swpid;
  addr_t swpoff, new_fpn;

  swpid = (uint32_t)PTE64_GETVAL(pte, PAGING64_PTE_SWPTYP_MASK,
                                 PAGING_PTE_SWPTYP_LOBIT);
  swpoff = PTE64_GETVAL(pte, PAGING64_PTE_SWPOFF_MASK,
                        PAGING_PTE_SWPOFF_LOBIT);
  mswp = get_swap_device(caller->krnl, swpid);
  mram = caller->krnl->mram;
  if (mswp == NULL || mram == NULL ||
      !MEMPHY_frame_owned(mswp, swpoff, mm))
    return -1;

  node = malloc(sizeof(*node));
  if (node == NULL)
    return -1;
  node->pgn = pgn;

  if (MEMPHY_get_freefp_range_owned(mram, 1, PAGING64_PTE_FPN_MAX,
                                    &new_fpn, mm) != 0)
  {
    if (swap_out_one_locked(caller) != 0 ||
        MEMPHY_get_freefp_range_owned(mram, 1, PAGING64_PTE_FPN_MAX,
                                      &new_fpn, mm) != 0)
    {
      free(node);
      return -1;
    }
  }

  if (__swap_cp_page(mswp, swpoff, mram, new_fpn) != 0 ||
      pte_set_fpn(mm, pgn, new_fpn, caller) != 0)
  {
    if (MEMPHY_put_freefp(mram, new_fpn) != 0)
      fprintf(stderr, "[ERROR] swap-in: failed to return RAM frame\n");
    free(node);
    return -1;
  }

  if (MEMPHY_put_freefp(mswp, swpoff) != 0)
  {
    if (pte_set_swap(caller, pgn, (int)swpid, swpoff) != 0)
      fprintf(stderr, "[ERROR] swap-in: failed to restore swapped PTE\n");
    if (MEMPHY_put_freefp(mram, new_fpn) != 0)
      fprintf(stderr, "[ERROR] swap-in: failed to return RAM frame\n");
    free(node);
    return -1;
  }

  node->pg_next = mm->fifo_pgn;
  mm->fifo_pgn = node;
  *fpn = new_fpn;
  return 0;
}
#endif

static int pg_getpage_locked(struct mm_struct *mm, addr_t pgn, addr_t *fpn,
                             struct pcb_t *caller)
{
  if (mm == NULL || caller == NULL || caller->mm == NULL || fpn == NULL)
    return -1;

#ifdef MM64
  if (caller->krnl == NULL)
    return -1;
  uint64_t pte = pte_get_entry(mm, pgn, caller);
  if (PTE64_IS_PRESENT(pte))
  {
    *fpn = PTE64_GETVAL(pte, PAGING64_PTE_FPN_MASK,
                        PAGING_PTE_FPN_LOBIT);
    return 0;
  }
  if (PTE64_IS_SWAPPED(pte) &&
      swap_in_page_locked(mm, pgn, pte, fpn, caller) == 0)
    return 0;
  /* Never treat an absent page as frame 0; that would corrupt unrelated data. */
  else
    return -1;
#else
  uint32_t pte = pte_get_entry(mm, pgn, caller);
  if (!PAGING_PAGE_PRESENT(pte))
    return -1;
  *fpn = PAGING_FPN(pte);
#endif

  return 0;
}

int pg_getpage(struct mm_struct *mm, addr_t pgn, addr_t *fpn,
               struct pcb_t *caller)
{
  int ret;

#ifdef MM64
  pthread_mutex_lock(&pager_lock);
  ret = pg_getpage_locked(mm, pgn, fpn, caller);
  pthread_mutex_unlock(&pager_lock);
#else
  ret = pg_getpage_locked(mm, pgn, fpn, caller);
#endif
  return ret;
}

/*pg_getval - read value at given offset
 *@mm: memory region
 *@addr: virtual address to acess
 *@value: value
 *
 */
int pg_getval(struct mm_struct *mm, addr_t addr, BYTE *data, struct pcb_t *caller)
{
  addr_t pgn;
  addr_t off;
  addr_t fpn;
  addr_t phyaddr;

  if (mm == NULL || caller == NULL || caller->krnl == NULL ||
      caller->krnl->mram == NULL || data == NULL)
    return -1;

#ifdef MM64
  pgn = PAGING64_PGN(addr);
  off = PAGING64_ADDR_OFFST(addr);
  pthread_mutex_lock(&pager_lock);
  if (pg_getpage_locked(mm, pgn, &fpn, caller) != 0 ||
      fpn > ((addr_t)-1 - off) / PAGING64_PAGESZ)
  {
    pthread_mutex_unlock(&pager_lock);
    return -1;
  }
  phyaddr = fpn * PAGING64_PAGESZ + off;
  if (MEMPHY_read(caller->krnl->mram, phyaddr, data) != 0)
  {
    pthread_mutex_unlock(&pager_lock);
    return -1;
  }
  pthread_mutex_unlock(&pager_lock);
  return 0;
#else
  pgn = PAGING_PGN(addr);
  off = PAGING_OFFST(addr);
  if (pg_getpage(mm, pgn, &fpn, caller) != 0)
    return -1; /* invalid page access */
  phyaddr = fpn * PAGING_PAGESZ + off;
#endif
  if (MEMPHY_read(caller->krnl->mram, phyaddr, data) != 0)
    return -1;

  return 0;
}

/*pg_setval - write value to given offset
 *@mm: memory region
 *@addr: virtual address to acess
 *@value: value
 *
 */
int pg_setval(struct mm_struct *mm, addr_t addr, BYTE value, struct pcb_t *caller)
{
  addr_t pgn;
  addr_t off;
  addr_t fpn;
  addr_t phyaddr;

  if (mm == NULL || caller == NULL || caller->krnl == NULL ||
      caller->krnl->mram == NULL)
    return -1;

#ifdef MM64
  pgn = PAGING64_PGN(addr);
  off = PAGING64_ADDR_OFFST(addr);
  pthread_mutex_lock(&pager_lock);
  if (pg_getpage_locked(mm, pgn, &fpn, caller) != 0 ||
      fpn > ((addr_t)-1 - off) / PAGING64_PAGESZ)
  {
    pthread_mutex_unlock(&pager_lock);
    return -1;
  }
  phyaddr = fpn * PAGING64_PAGESZ + off;
  if (MEMPHY_write(caller->krnl->mram, phyaddr, value) != 0)
  {
    pthread_mutex_unlock(&pager_lock);
    return -1;
  }
  pthread_mutex_unlock(&pager_lock);
  return 0;
#else
  pgn = PAGING_PGN(addr);
  off = PAGING_OFFST(addr);
  if (pg_getpage(mm, pgn, &fpn, caller) != 0)
    return -1; /* invalid page access */
  phyaddr = fpn * PAGING_PAGESZ + off;
#endif

  if (MEMPHY_write(caller->krnl->mram, phyaddr, value) != 0)
    return -1;

  return 0;
}

static int get_user_region_address(struct pcb_t *caller, int vmaid, int rgid,
                                   addr_t offset, addr_t *addr)
{
  struct vm_rg_struct *region;
  struct vm_area_struct *vma;

  if (caller == NULL || caller->mm == NULL || addr == NULL)
    return -1;

  region = get_symrg_byid(caller->mm, rgid);
  vma = get_vma_by_num(caller->mm, vmaid);
  if (region == NULL || vma == NULL || region->vmaid != vmaid ||
      region->rg_start >= region->rg_end ||
      region->rg_start < vma->vm_start || region->rg_end > vma->vm_end ||
      offset >= region->rg_end - region->rg_start)
    return -1;

#ifdef MM64
  /* User reads/writes may not reach kernel or non-canonical addresses. */
  if (!paging64_is_user_addr(region->rg_start) ||
      !paging64_is_user_addr(region->rg_end - 1))
    return -1;
#endif

  *addr = region->rg_start + offset;
  return 0;
}


/*__read - read value in region memory
 *@caller: caller
 *@vmaid: ID vm area to alloc memory region
 *@offset: offset to acess in memory region
 *@rgid: memory region ID (used to identify variable in symbole table)
 *@size: allocated size
 *
 */
int __read(struct pcb_t *caller, int vmaid, int rgid, addr_t offset, BYTE *data)
{
  addr_t addr;
  if (caller == NULL || caller->mm == NULL || data == NULL)
    return -1;

  pthread_mutex_lock(&mmvm_lock);
  if (get_user_region_address(caller, vmaid, rgid, offset, &addr) != 0)
  {
    pthread_mutex_unlock(&mmvm_lock);
    return -1;
  }

  int ret = pg_getval(caller->mm, addr, data, caller);
  pthread_mutex_unlock(&mmvm_lock);
  return ret;
}

/*libread - PAGING-based read a region memory */
int libread(
    struct pcb_t *proc, // Process executing the instruction
    uint32_t source,    // Index of source register
    addr_t offset,    // Source address = [source] + [offset]
    uint32_t* destination)
{
  BYTE data;
  if (destination == NULL)
    return -1;

  int val = __read(proc, 0, source, offset, &data);
  if (val != 0)
    return val;
  /* Leave the destination untouched when the region read fails. */
  *destination = data;
#ifdef IODUMP
  /* TODO dump IO content (if needed) */
#ifdef PAGETBL_DUMP
  print_pgtbl(proc, 0, -1); // print max TBL
#endif
#endif

  return val;
}

/*__write - write a region memory
 *@caller: caller
 *@vmaid: ID vm area to alloc memory region
 *@offset: offset to acess in memory region
 *@rgid: memory region ID (used to identify variable in symbole table)
 *@size: allocated size
 *
 */
int __write(struct pcb_t *caller, int vmaid, int rgid, addr_t offset, BYTE value)
{
  addr_t addr;
  if (caller == NULL || caller->mm == NULL)
    return -1;

  pthread_mutex_lock(&mmvm_lock);
  if (get_user_region_address(caller, vmaid, rgid, offset, &addr) != 0)
  {
    pthread_mutex_unlock(&mmvm_lock);
    return -1;
  }

  int ret = pg_setval(caller->mm, addr, value, caller);

  pthread_mutex_unlock(&mmvm_lock);
  return ret;
}

/*libwrite - PAGING-based write a region memory */
int libwrite(
    struct pcb_t *proc,   // Process executing the instruction
    BYTE data,            // Data to be wrttien into memory
    uint32_t destination, // Index of destination register
    addr_t offset)
{
  int val = __write(proc, 0, destination, offset, data);
  if (val != 0)
    return val;
#ifdef IODUMP
  /* TODO dump IO content (if needed) */
#ifdef PAGETBL_DUMP
  print_pgtbl(proc, 0, -1); // print max TBL
#endif
#endif

  return val;
}


/*libkmem_malloc- alloc region memory in kmem
 *@caller: caller
 *@rgid: memory region ID (used to identify variable in symbole table)
 *@size: memory size
 */

int libkmem_malloc(struct pcb_t * caller, uint32_t size, uint32_t reg_index)
{
  addr_t alloc_addr;

  if (reg_index >= PAGING_MAX_SYMTBL_SZ)
    return -1;

  return __kmalloc(caller, 0, (int)reg_index, size, &alloc_addr) == 0 ? 0 : -1;
}


/*kmalloc - alloc region memory in kmem
 *@caller: caller
 *@vmaid: ID vm area to alloc memory region
 *@rgid: memory region ID (used to identify variable in symbole table)
 *@size: memory size
 *@alloc_addr: allocated address
 */
addr_t __kmalloc(struct pcb_t *caller, int vmaid, int rgid, addr_t size, addr_t *alloc_addr)
{
#ifndef MM64
  (void)vmaid;
  if (alloc_addr != NULL)
    *alloc_addr = 0;
  (void)caller;
  (void)rgid;
  (void)size;
  return (addr_t)-1;
#else
  struct mm_struct *kmem;
  struct vm_area_struct *vma;
  struct vm_rg_struct *symrg;
  addr_t page_size = PAGING64_PAGESZ;
  addr_t aligned_size, start, end, frame_start;
  addr_t page_count, pgit;

  if (alloc_addr != NULL)
    *alloc_addr = 0;
  if (caller == NULL || caller->krnl == NULL || caller->krnl->mm == NULL ||
      caller->krnl->mram == NULL || alloc_addr == NULL || size == 0 ||
      rgid < 0 || rgid >= PAGING_MAX_SYMTBL_SZ || vmaid < 0)
    return (addr_t)-1;

  if (size > (addr_t)-1 - (page_size - 1))
    return (addr_t)-1;
  aligned_size = ((size + page_size - 1) / page_size) * page_size;
  page_count = aligned_size / page_size;
  if (page_count == 0 || page_count > (addr_t)INT_MAX)
    return (addr_t)-1;

  pthread_mutex_lock(&kmm_lock);
  kmem = caller->krnl->mm;
  vma = get_vma_by_num(kmem, vmaid);
  symrg = get_symrg_byid(kmem, rgid);
  if (vma == NULL || symrg == NULL || symrg->rg_start < symrg->rg_end)
    goto fail;

  start = vma->sbrk;
  if (start == 0)
    start = (addr_t)KERNEL_BASE_ADDR;
  if (!paging64_is_kernel_addr(start) || start % page_size != 0 ||
      aligned_size > (addr_t)-1 - start)
    goto fail;
  end = start + aligned_size;
  if (!paging64_is_kernel_addr(end - 1) || size > (addr_t)-1 - start)
    goto fail;

  for (pgit = 0; pgit < page_count; pgit++)
  {
    uint64_t *pte = mm64_get_pte(kmem, PAGING64_PGN(start) + pgit, 1);
    if (pte == NULL || *pte != 0)
      goto fail;
  }

  if (MEMPHY_get_freefp_range_owned(caller->krnl->mram, (int)page_count,
                                 PAGING64_PTE_FPN_MAX, &frame_start,
                                 kmem) != 0)
    goto fail;

  for (pgit = 0; pgit < page_count; pgit++)
  {
    if (pte_set_fpn(kmem, PAGING64_PGN(start) + pgit,
                    frame_start + pgit, caller) != 0)
    {
      addr_t rollback;
      int rollback_ok = 1;
      for (rollback = 0; rollback < pgit; rollback++)
      {
        if (pte_set_entry(kmem, PAGING64_PGN(start) + rollback, 0, caller) != 0)
        {
          rollback_ok = 0;
          fprintf(stderr, "[ERROR] __kmalloc: failed to clear a partial mapping\n");
        }
      }
      if (rollback_ok &&
          MEMPHY_put_freefp_range(caller->krnl->mram, frame_start,
                                  (int)page_count) != 0)
        fprintf(stderr, "[ERROR] __kmalloc: failed to return frames after mapping failure\n");
      goto fail;
    }
  }

  symrg->vmaid = vmaid;
  symrg->rg_start = start;
  symrg->rg_end = start + size;
  symrg->rg_next = NULL;
  if (vma->vm_start == 0)
    vma->vm_start = start;
  vma->sbrk = end;
  vma->vm_end = end;
  *alloc_addr = start;
  pthread_mutex_unlock(&kmm_lock);
  return 0;

fail:
  pthread_mutex_unlock(&kmm_lock);
  return (addr_t)-1;
#endif
}



/*libmem_dma_memcpy - DMA memcpy
 *@caller: caller
 *@src: source region
 *@dst: destination region
 *@offset: memory offset
 *@size: copied data size
 */
int libmem_dma_unpin_segments(
    struct memphy_struct *mram,
    const struct dma_segment_t *segments,
    size_t count)
{
    if (mram == NULL || segments == NULL)
        return -1;

    int result = 0;

    for (size_t i = 0; i < count; i++)
    {
        addr_t src_fpn =
            (addr_t)(segments[i].source / PAGING64_PAGESZ);
        addr_t dst_fpn =
            (addr_t)(segments[i].destination / PAGING64_PAGESZ);

        if (MEMPHY_unpin_frame(mram, src_fpn) != 0)
            result = -1;

        if (MEMPHY_unpin_frame(mram, dst_fpn) != 0)
            result = -1;
    }

    return result;
}

int libmem_dma_memcpy(struct pcb_t *caller, uint32_t src, uint32_t dst, uint32_t offset, uint32_t size)
{
#ifndef MM64
  (void)caller;
  (void)src;
  (void)dst;
  (void)offset;
  (void)size;
  return -1;
#else
  struct mm_struct *kernel_mm;
  struct vm_rg_struct *src_rg;
  struct vm_rg_struct *dst_rg;
  struct vm_area_struct *dst_vma;
  addr_t src_len, dst_len, src_addr;
  uint64_t src_va, dst_va, remaining;
  uint64_t page_size = PAGING64_PAGESZ;
  struct dma_segment_t *segments = NULL;
  size_t count = 0;
  size_t capacity = 0;

  /* Validate DMA request */
  if (caller == NULL ||
      caller->mm == NULL ||
      caller->krnl == NULL ||
      caller->krnl->mm == NULL ||
      caller->krnl->mram == NULL ||
      src >= PAGING_MAX_SYMTBL_SZ ||
      dst >= PAGING_MAX_SYMTBL_SZ ||
      size == 0)
  {
    return -1;
  }

  kernel_mm = caller->krnl->mm;
  pthread_mutex_lock(&mmvm_lock);
  pthread_mutex_lock(&kmm_lock);
  pthread_mutex_lock(&pager_lock);

  /* Get source region from user memory and destination region from kernel memory */
  src_rg = get_symrg_byid(caller->mm, (int)src);
  dst_rg = get_symrg_byid(kernel_mm, (int)dst);
  if (src_rg == NULL || dst_rg == NULL ||
      src_rg->rg_start >= src_rg->rg_end ||
      dst_rg->rg_start >= dst_rg->rg_end)
    goto dma_fail_locked;

  /* Check DMA copy bounds and VMA / user-kernel address validity */
  src_len = src_rg->rg_end - src_rg->rg_start;
  dst_len = dst_rg->rg_end - dst_rg->rg_start;
  if ((addr_t)offset > src_len || (addr_t)offset > dst_len ||
      (addr_t)size > src_len - offset ||
      (addr_t)size > dst_len - offset ||
      get_user_region_address(caller, src_rg->vmaid, (int)src,
                              offset, &src_addr) != 0)
    goto dma_fail_locked;

  dst_vma = get_vma_by_num(kernel_mm, dst_rg->vmaid);
  if (dst_vma == NULL || dst_rg->rg_start < dst_vma->vm_start ||
      dst_rg->rg_end > dst_vma->vm_end ||
      !paging64_is_kernel_addr(dst_rg->rg_start) ||
      !paging64_is_kernel_addr(dst_rg->rg_end - 1))
    goto dma_fail_locked;

  src_va = (uint64_t)src_addr;
  dst_va = (uint64_t)dst_rg->rg_start + offset;
  if (!paging64_is_kernel_addr(dst_va) ||
      !paging64_is_kernel_addr(dst_va + size - 1))
    goto dma_fail_locked;

  remaining = size;

  /* Build physical DMA segments across page boundaries while pinning frames. */
  while (remaining > 0)
  {
    uint64_t src_pa = 0;
    uint64_t dst_pa = 0;
    addr_t src_fpn = 0;
    addr_t dst_fpn = 0;

    if (pg_getpage_locked(caller->mm, PAGING64_PGN(src_va), &src_fpn, caller) != 0)
      goto dma_fail_locked;

    if (mm64_translate(caller->mm, src_va, 1, &src_pa) != 0)
      goto dma_fail_locked;

    if (mm64_translate(kernel_mm, dst_va, 0, &dst_pa) != 0)
      goto dma_fail_locked;

    uint64_t src_available =
        page_size - (src_pa % page_size);

    uint64_t dst_available =
        page_size - (dst_pa % page_size);

    uint64_t chunk = remaining;

    if (chunk > src_available)
      chunk = src_available;

    if (chunk > dst_available)
      chunk = dst_available;

    /*
     * Conservative restriction until unaligned RTL
     * transfers are verified.
     */
    if ((src_pa % 4) != 0 ||
        (dst_pa % 4) != 0 ||
        (chunk % 4) != 0)
      goto dma_fail_locked;

    if (count == capacity)
    {
      size_t new_capacity =
          capacity == 0 ? 4 : capacity * 2;

      if (new_capacity <= capacity ||
          new_capacity > SIZE_MAX / sizeof(*segments))
        goto dma_fail_locked;

      struct dma_segment_t *new_segments =
          realloc(segments,
                  new_capacity * sizeof(*segments));

      if (new_segments == NULL)
        goto dma_fail_locked;

      segments = new_segments;
      capacity = new_capacity;
    }

    src_fpn = (addr_t)(src_pa / page_size);
    dst_fpn = (addr_t)(dst_pa / page_size);
    if (!MEMPHY_frame_owned(caller->krnl->mram, src_fpn, caller->mm) ||
        !MEMPHY_frame_owned(caller->krnl->mram, dst_fpn, kernel_mm))
      goto dma_fail_locked;
    if (MEMPHY_pin_frame(caller->krnl->mram, src_fpn) != 0)
      goto dma_fail_locked;
    if (MEMPHY_pin_frame(caller->krnl->mram, dst_fpn) != 0)
    {
      MEMPHY_unpin_frame(caller->krnl->mram, src_fpn);
      goto dma_fail_locked;
    }

    segments[count].source = src_pa;
    segments[count].destination = dst_pa;
    segments[count].length = chunk;
    count++;

    src_va += chunk;
    dst_va += chunk;
    remaining -= chunk;
  }

  pthread_mutex_unlock(&pager_lock);
  pthread_mutex_unlock(&kmm_lock);
  pthread_mutex_unlock(&mmvm_lock);

  /* Submit all segments as one logical DMA request; worker releases pins on completion. */
  int result = dma_submit_segments(caller, segments, count);
  if (result != 0)
    libmem_dma_unpin_segments(caller->krnl->mram, segments, count);

  free(segments);
  return result;

dma_fail_locked:
  pthread_mutex_unlock(&pager_lock);
  pthread_mutex_unlock(&kmm_lock);
  pthread_mutex_unlock(&mmvm_lock);
  if (count > 0)
    libmem_dma_unpin_segments(caller->krnl->mram, segments, count);
  free(segments);
  return -1;
#endif
}

int libkmem_copy_from_user(struct pcb_t *caller, uint32_t source, uint32_t destination, uint32_t offset, uint32_t size)
{
#ifndef MM64
  (void)caller;
  (void)source;
  (void)destination;
  (void)offset;
  (void)size;
  return -1;
#else
  struct mm_struct *kernel_mm;
  struct vm_rg_struct *src_rg;
  struct vm_rg_struct *dst_rg;
  struct vm_area_struct *dst_vma;
  addr_t src_len;
  addr_t dst_len;
  addr_t src_addr;
  addr_t dst_addr;
  BYTE *buffer = NULL;
  int result = -1;

  if (caller == NULL || caller->mm == NULL || caller->krnl == NULL ||
      caller->krnl->mm == NULL || caller->krnl->mram == NULL ||
      source >= PAGING_MAX_SYMTBL_SZ ||
      destination >= PAGING_MAX_SYMTBL_SZ || size == 0)
    return -1;

  kernel_mm = caller->krnl->mm;
  pthread_mutex_lock(&mmvm_lock);
  pthread_mutex_lock(&kmm_lock);

  src_rg = get_symrg_byid(caller->mm, (int)source);
  dst_rg = get_symrg_byid(kernel_mm, (int)destination);
  if (src_rg == NULL || dst_rg == NULL ||
      src_rg->rg_start >= src_rg->rg_end ||
      dst_rg->rg_start >= dst_rg->rg_end)
    goto out;

  src_len = src_rg->rg_end - src_rg->rg_start;
  dst_len = dst_rg->rg_end - dst_rg->rg_start;
  if ((addr_t)offset > src_len || (addr_t)size > src_len - offset ||
      (addr_t)offset > dst_len || (addr_t)size > dst_len - offset ||
      get_user_region_address(caller, src_rg->vmaid, (int)source,
                              offset, &src_addr) != 0)
    goto out;

  dst_vma = get_vma_by_num(kernel_mm, dst_rg->vmaid);
  if (dst_vma == NULL || dst_rg->rg_start < dst_vma->vm_start ||
      dst_rg->rg_end > dst_vma->vm_end ||
      !paging64_is_kernel_addr(dst_rg->rg_start) ||
      !paging64_is_kernel_addr(dst_rg->rg_end - 1))
    goto out;

  dst_addr = dst_rg->rg_start + offset;
  if (!paging64_is_kernel_addr(dst_addr) ||
      !paging64_is_kernel_addr(dst_addr + size - 1))
    goto out;

  buffer = (BYTE *)malloc(size);
  if (buffer == NULL)
    goto out;

  /* Read the complete user range before modifying kernel memory. */
  for (uint32_t i = 0; i < size; i++)
  {
    if (pg_getval(caller->mm, src_addr + i, &buffer[i], caller) != 0)
      goto out;
  }

  /* Confirm all destination pages are resident before starting the write. */
  {
    addr_t previous_pgn = (addr_t)-1;
    for (uint32_t i = 0; i < size; i++)
    {
      addr_t pgn = PAGING64_PGN(dst_addr + i);
      if (pgn != previous_pgn)
      {
        addr_t fpn;
        if (caller->krnl->mram->maxsz <= 0 ||
            pg_getpage(kernel_mm, pgn, &fpn, caller) != 0 ||
            fpn >= (addr_t)caller->krnl->mram->maxsz / PAGING64_PAGESZ)
          goto out;
        previous_pgn = pgn;
      }
    }
  }

  for (uint32_t i = 0; i < size; i++)
  {
    if (pg_setval(kernel_mm, dst_addr + i, buffer[i], caller) != 0)
      goto out;
  }

  result = 0;

out:
  free(buffer);
  pthread_mutex_unlock(&kmm_lock);
  pthread_mutex_unlock(&mmvm_lock);
  return result;
#endif
}

int libkmem_copy_to_user(struct pcb_t *caller, uint32_t source, uint32_t destination, uint32_t offset, uint32_t size)
{
#ifndef MM64
  (void)caller;
  (void)source;
  (void)destination;
  (void)offset;
  (void)size;
  return -1;
#else
  struct mm_struct *kernel_mm;
  struct vm_rg_struct *src_rg;
  struct vm_rg_struct *dst_rg;
  struct vm_area_struct *src_vma;
  addr_t src_len;
  addr_t dst_len;
  addr_t src_addr;
  addr_t dst_addr;
  BYTE *buffer = NULL;
  int result = -1;

  if (caller == NULL || caller->mm == NULL || caller->krnl == NULL ||
      caller->krnl->mm == NULL || caller->krnl->mram == NULL ||
      source >= PAGING_MAX_SYMTBL_SZ ||
      destination >= PAGING_MAX_SYMTBL_SZ || size == 0)
    return -1;

  kernel_mm = caller->krnl->mm;
  pthread_mutex_lock(&mmvm_lock);
  pthread_mutex_lock(&kmm_lock);

  src_rg = get_symrg_byid(kernel_mm, (int)source);
  dst_rg = get_symrg_byid(caller->mm, (int)destination);
  if (src_rg == NULL || dst_rg == NULL ||
      src_rg->rg_start >= src_rg->rg_end ||
      dst_rg->rg_start >= dst_rg->rg_end)
    goto out;

  src_len = src_rg->rg_end - src_rg->rg_start;
  dst_len = dst_rg->rg_end - dst_rg->rg_start;
  if ((addr_t)offset > src_len || (addr_t)size > src_len - offset ||
      (addr_t)offset > dst_len || (addr_t)size > dst_len - offset ||
      get_user_region_address(caller, dst_rg->vmaid, (int)destination,
                              offset, &dst_addr) != 0)
    goto out;

  src_vma = get_vma_by_num(kernel_mm, src_rg->vmaid);
  if (src_vma == NULL || src_rg->rg_start < src_vma->vm_start ||
      src_rg->rg_end > src_vma->vm_end ||
      !paging64_is_kernel_addr(src_rg->rg_start) ||
      !paging64_is_kernel_addr(src_rg->rg_end - 1))
    goto out;

  src_addr = src_rg->rg_start + offset;
  if (!paging64_is_kernel_addr(src_addr) ||
      !paging64_is_kernel_addr(src_addr + size - 1))
    goto out;

  buffer = (BYTE *)malloc(size);
  if (buffer == NULL)
    goto out;

  /* Read all kernel data before modifying user memory. */
  for (uint32_t i = 0; i < size; i++)
  {
    if (pg_getval(kernel_mm, src_addr + i, &buffer[i], caller) != 0)
      goto out;
  }

  /* Ensure destination pages are mapped before starting the write. */
  {
    addr_t previous_pgn = (addr_t)-1;
    for (uint32_t i = 0; i < size; i++)
    {
      addr_t pgn = PAGING64_PGN(dst_addr + i);
      if (pgn != previous_pgn)
      {
        addr_t fpn;
        if (caller->krnl->mram->maxsz <= 0 ||
            pg_getpage(caller->mm, pgn, &fpn, caller) != 0 ||
            fpn >= (addr_t)caller->krnl->mram->maxsz / PAGING64_PAGESZ)
          goto out;
        previous_pgn = pgn;
      }
    }
  }

  for (uint32_t i = 0; i < size; i++)
  {
    if (pg_setval(caller->mm, dst_addr + i, buffer[i], caller) != 0)
      goto out;
  }

  result = 0;

out:
  free(buffer);
  pthread_mutex_unlock(&kmm_lock);
  pthread_mutex_unlock(&mmvm_lock);
  return result;
#endif
}


#ifdef MM64
static int get_kernel_region_address(struct pcb_t *caller, int vmaid,
                                     int rgid, addr_t offset, addr_t *addr)
{
  struct mm_struct *kmem;
  struct vm_rg_struct *region;
  struct vm_area_struct *vma;

  if (caller == NULL || caller->krnl == NULL ||
      caller->krnl->mm == NULL || addr == NULL)
    return -1;

  kmem = caller->krnl->mm;
  region = get_symrg_byid(kmem, rgid);
  vma = get_vma_by_num(kmem, vmaid);
  if (region == NULL || vma == NULL || region->vmaid != vmaid ||
      region->rg_start >= region->rg_end ||
      region->rg_start < vma->vm_start || region->rg_end > vma->vm_end ||
      offset >= region->rg_end - region->rg_start ||
      !paging64_is_kernel_addr(region->rg_start) ||
      !paging64_is_kernel_addr(region->rg_end - 1))
    return -1;

  *addr = region->rg_start + offset;
  return 0;
}
#endif

/*__read_kernel_mem - read value in kernel region memory
 *@caller: caller
 *@vmaid: ID vm area to alloc memory region
 *@rgid: memory region ID (used to identify variable in symbole table)
 *@offset: offset to acess in memory region
 *@value: data value
 */
int __read_kernel_mem(struct pcb_t *caller, int vmaid, int rgid, addr_t offset, BYTE *data)
{
#ifndef MM64
  (void)caller; (void)vmaid; (void)rgid; (void)offset; (void)data;
  return -1;
#else
  addr_t addr;
  int ret = -1;
  if (data == NULL || caller == NULL || caller->krnl == NULL ||
      caller->krnl->mm == NULL)
    return -1;

  pthread_mutex_lock(&kmm_lock);
  if (get_kernel_region_address(caller, vmaid, rgid, offset, &addr) == 0)
    ret = pg_getval(caller->krnl->mm, addr, data, caller);
  pthread_mutex_unlock(&kmm_lock);
  return ret;
#endif
}

/*__write_kernel_mem - write a kernel region memory
 *@caller: caller
 *@vmaid: ID vm area to alloc memory region
 *@rgid: memory region ID (used to identify variable in symbole table)
 *@offset: offset to acess in memory region
 *@value: data value
 */
int __write_kernel_mem(struct pcb_t *caller, int vmaid, int rgid, addr_t offset, BYTE value)
{
#ifndef MM64
  (void)caller; (void)vmaid; (void)rgid; (void)offset; (void)value;
  return -1;
#else
  addr_t addr;
  int ret = -1;
  if (caller == NULL || caller->krnl == NULL || caller->krnl->mm == NULL)
    return -1;

  pthread_mutex_lock(&kmm_lock);
  if (get_kernel_region_address(caller, vmaid, rgid, offset, &addr) == 0)
    ret = pg_setval(caller->krnl->mm, addr, value, caller);
  pthread_mutex_unlock(&kmm_lock);
  return ret;
#endif
}

/*__read_user_mem - read value in user region memory
 *@caller: caller
 *@vmaid: ID vm area to alloc memory region
 *@rgid: memory region ID (used to identify variable in symbole table)
 *@offset: offset to acess in memory region
 *@value: data value
 */
int __read_user_mem(struct pcb_t *caller, int vmaid, int rgid, addr_t offset, BYTE *data)
{
  addr_t addr;
  int ret = -1;
  if (caller == NULL || caller->mm == NULL || data == NULL)
    return -1;

  pthread_mutex_lock(&mmvm_lock);
  if (get_user_region_address(caller, vmaid, rgid, offset, &addr) == 0)
    ret = pg_getval(caller->mm, addr, data, caller);
  pthread_mutex_unlock(&mmvm_lock);
  return ret;
}


/*__write_user_mem - write a user region memory
 *@caller: caller
 *@vmaid: ID vm area to alloc memory region
 *@rgid: memory region ID (used to identify variable in symbole table)
 *@offset: offset to acess in memory region
 *@value: data value
 */
int __write_user_mem(struct pcb_t *caller, int vmaid, int rgid, addr_t offset, BYTE value)
{
  addr_t addr;
  int ret = -1;
  if (caller == NULL || caller->mm == NULL)
    return -1;

  pthread_mutex_lock(&mmvm_lock);
  if (get_user_region_address(caller, vmaid, rgid, offset, &addr) == 0)
    ret = pg_setval(caller->mm, addr, value, caller);
  pthread_mutex_unlock(&mmvm_lock);
  return ret;
}


/*free_pcb_memphy - collect all memphy of pcb
 *@caller: caller
 *@vmaid: ID vm area to alloc memory region
 *@incpgnum: number of page
 */

/* Release physical frames and memory structures owned by a process. */
int free_pcb_memph(struct pcb_t *caller)
{
  struct mm_struct *mm;
  struct vm_area_struct *vma;
  struct pgn_t *pgn;
  int ret = 0;

  if (caller == NULL || caller->mm == NULL)
    return -1;

  pthread_mutex_lock(&mmvm_lock);
#ifdef MM64
  pthread_mutex_lock(&pager_lock);
#endif

  mm = caller->mm;

  if (caller->krnl == NULL)
    ret = -1;
  else
  {
    /* Release RAM first; if any frame is still pinned, abort teardown before
     * touching swap frames or freeing mm structures. */
    if (caller->krnl->mram != NULL &&
        MEMPHY_release_owner(caller->krnl->mram, mm) < 0)
    {
      ret = -1;
      goto out_unlock;
    }

    if (caller->krnl->mswp != NULL)
    {
      int i;
      int active_seen = 0;

      for (i = 0; i < PAGING_MAX_MMSWP; i++)
      {
        if (caller->krnl->mswp[i] == caller->krnl->active_mswp)
          active_seen = 1;

        if (caller->krnl->mswp[i] != NULL &&
            MEMPHY_release_owner(caller->krnl->mswp[i], mm) < 0)
          ret = -1;
      }

      if (!active_seen && caller->krnl->active_mswp != NULL &&
          MEMPHY_release_owner(caller->krnl->active_mswp, mm) < 0)
        ret = -1;
    }
    else if (caller->krnl->active_mswp != NULL &&
             MEMPHY_release_owner(caller->krnl->active_mswp, mm) < 0)
      ret = -1;
  }

  if (ret != 0)
    goto out_unlock;

#ifdef MM64
  mm64_free_tables(mm);
#endif

  pgn = mm->fifo_pgn;
  while (pgn != NULL)
  {
    struct pgn_t *next = pgn->pg_next;
    free(pgn);
    pgn = next;
  }
  mm->fifo_pgn = NULL;

  vma = mm->mmap;
  while (vma != NULL)
  {
    struct vm_area_struct *next_vma = vma->vm_next;
    struct vm_rg_struct *rg = vma->vm_freerg_list;

    while (rg != NULL)
    {
      struct vm_rg_struct *next_rg = rg->rg_next;
      free(rg);
      rg = next_rg;
    }

    free(vma);
    vma = next_vma;
  }
  mm->mmap = NULL;

out_unlock:
#ifdef MM64
  pthread_mutex_unlock(&pager_lock);
#endif
  pthread_mutex_unlock(&mmvm_lock);

  return ret;
}


/*find_victim_page - find victim page
 *@caller: caller
 *@pgn: return page number
 *
 */

int find_victim_page(struct mm_struct *mm, addr_t *retpgn)
{
  struct pgn_t *pg;
  struct pgn_t *prev = NULL;

  if (mm == NULL || retpgn == NULL || mm->fifo_pgn == NULL)
    return -1;

  pg = mm->fifo_pgn;
  while (pg->pg_next)
  {
    prev = pg;
    pg = pg->pg_next;
  }

  *retpgn = pg->pgn;
  if (prev == NULL)
    mm->fifo_pgn = NULL;
  else
    prev->pg_next = NULL;

  free(pg);
  return 0;
}


/*get_free_vmrg_area - get a free vm region
 *@caller: caller
 *@vmaid: ID vm area to alloc memory region
 *@size: allocated size
 *
 */
int get_free_vmrg_area(struct pcb_t *caller, int vmaid, addr_t size, struct vm_rg_struct *newrg)
{
  if (newrg == NULL)
    return -1;

  newrg->rg_start = newrg->rg_end = (addr_t)-1;
  if (caller == NULL || caller->mm == NULL || size == 0)
    return -1;

  struct vm_area_struct *cur_vma = get_vma_by_num(caller->mm, vmaid);
  if (cur_vma == NULL)
    return -1;

  struct vm_rg_struct **link = &cur_vma->vm_freerg_list;
  while (*link != NULL)
  {
    struct vm_rg_struct *rgit = *link;
    if (rgit->rg_start < rgit->rg_end &&
        size <= rgit->rg_end - rgit->rg_start)
    {
      newrg->rg_start = rgit->rg_start;
      newrg->rg_end = rgit->rg_start + size;

      if (newrg->rg_end < rgit->rg_end)
      {
        rgit->rg_start = newrg->rg_end;
      }
      else
      {
        *link = rgit->rg_next;
        free(rgit);
      }

      return 0;
    }

    link = &rgit->rg_next;
  }

  return -1;
}

// #endif
