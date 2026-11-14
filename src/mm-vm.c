/*
 * Copyright (C) 2026 pdnguyen of HCMC University of Technology VNU-HCM
 */

/* Caitoa release
 * Source Code License Grant: The authors hereby grant to Licensee
 * personal permission to use and modify the Licensed Source Code
 * for the sole purpose of studying while attending the course CO2018.
 */

//#ifdef MM_PAGING
/*
 * PAGING based Memory Management
 * Virtual memory module mm/mm-vm.c
 */

#include "string.h"
#include "mm64.h"
#include <stdlib.h>
#include <stdio.h>
#include <pthread.h>

/*get_vma_by_num - get vm area by numID
 *@mm: memory region
 *@vmaid: ID vm area to alloc memory region
 *
 */
struct vm_area_struct *get_vma_by_num(struct mm_struct *mm, int vmaid)
{
  if (mm == NULL || vmaid < 0)
    return NULL;

  struct vm_area_struct *pvma = mm->mmap;
  while (pvma != NULL)
  {
    if (pvma->vm_id == (unsigned long)vmaid)
      return pvma;
    pvma = pvma->vm_next;
  }

  return NULL;
}

int __mm_swap_page(struct pcb_t *caller, addr_t vicfpn , addr_t swpfpn)
{
    __swap_cp_page(caller->krnl->mram, vicfpn, caller->krnl->active_mswp, swpfpn);
    return 0;
}

/*get_vm_area_node_at_brk - build the vm region descriptor for a size being
 * reserved at the current break (sbrk) of a vm area, without touching the
 * vma or the page table yet
 *@caller: caller
 *@vmaid: ID vm area to alloc memory region
 *@alignedsz: page-aligned size being reserved
 *
 */
struct vm_rg_struct *get_vm_area_node_at_brk(struct pcb_t *caller, int vmaid, addr_t alignedsz)
{
  struct vm_rg_struct *newrg;
  struct vm_area_struct *cur_vma;

  if (caller == NULL || caller->mm == NULL)
    return NULL;

  cur_vma = get_vma_by_num(caller->mm, vmaid);
  if (cur_vma == NULL)
    return NULL;

  newrg = init_vm_rg(cur_vma->sbrk, cur_vma->sbrk + alignedsz);
  if (newrg == NULL)
    return NULL;

  newrg->vmaid = vmaid;

  return newrg;
}

/*validate_overlap_vm_area
 *@caller: caller
 *@vmaid: ID vm area to alloc memory region
 *@vmastart: vma end
 *@vmaend: vma end
 *
 */
int validate_overlap_vm_area(struct pcb_t *caller, int vmaid, addr_t vmastart, addr_t vmaend)
{
  struct vm_area_struct *vma = caller->mm->mmap;

  /* TODO validate the planned memory area is not overlapped */
  if (vmastart >= vmaend)
  {
    return -1;
  }

  if (vma == NULL)
  {
    return -1;
  }

  /* TODO validate the planned memory area is not overlapped */

  struct vm_area_struct *cur_area = get_vma_by_num(caller->mm, vmaid);
  if (cur_area == NULL)
  {
    return -1;
  }

  while (vma != NULL)
  {
    if (vma != cur_area && OVERLAP(cur_area->vm_start, cur_area->vm_end, vma->vm_start, vma->vm_end))
    {
      return -1;
    }
    vma = vma->vm_next;
  }
  /* End TODO*/

  return 0;
}

/*inc_vma_limit - increase vm area limits to reserve space for new variable
 *@caller: caller
 *@vmaid: ID vm area to alloc memory region
 *@inc_sz: increment size (raw, not yet page-aligned)
 *
 */
int inc_vma_limit(struct pcb_t *caller, int vmaid, addr_t inc_sz)
{
  struct vm_area_struct *cur_vma;
  struct vm_rg_struct *newrg;
  addr_t alignedsz;
  addr_t old_end, new_end;

  if (caller == NULL || caller->mm == NULL)
    return -1;

  cur_vma = get_vma_by_num(caller->mm, vmaid);
  if (cur_vma == NULL)
    return -1;

#ifdef MM64
  alignedsz = PAGING64_PAGE_ALIGNSZ(inc_sz);
#else
  alignedsz = PAGING_PAGE_ALIGNSZ(inc_sz);
#endif

  /* Region reserved for the new variable(s): [sbrk, sbrk + alignedsz) */
  newrg = get_vm_area_node_at_brk(caller, vmaid, alignedsz);
  if (newrg == NULL)
    return -1;

  /* Validate the planned area does not overlap another vma */
  if (validate_overlap_vm_area(caller, vmaid, newrg->rg_start, newrg->rg_end) < 0)
  {
    free(newrg);
    return -1; /* Overlap and failed allocation */
  }

  old_end = cur_vma->vm_end;
  new_end = newrg->rg_end;

  /* Only the pages beyond what is already mapped need a fresh mapping;
   * [sbrk, vm_end) may already be backed by a frame from a previous
   * increase that overshot the exact sbrk due to page alignment. */
  if (new_end > old_end)
  {
    addr_t map_bytes = new_end - old_end;
    int incpgnum = (int)(map_bytes / PAGING64_PAGESZ);

    if (vm_map_ram(caller, 0, 0, old_end, incpgnum, NULL) != 0)
    {
      free(newrg);
      return -1; /* Not enough frames to back the new area */
    }
  }

  cur_vma->vm_end = new_end;
  cur_vma->sbrk = newrg->rg_end;

  /* The reserved region becomes available for __alloc to hand out;
   * attach it to this vma's own free list (not necessarily vma 0). */
  newrg->rg_next = cur_vma->vm_freerg_list;
  cur_vma->vm_freerg_list = newrg;

  return 0;
}

// #endif
