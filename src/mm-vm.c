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
    struct memphy_struct *mram;
    struct memphy_struct *mswp;

    if (caller == NULL || caller->mm == NULL || caller->krnl == NULL)
      return -1;

    mram = caller->krnl->mram;
    mswp = caller->krnl->active_mswp;
    if (mram == NULL || mswp == NULL ||
        !MEMPHY_frame_owned(mram, vicfpn, caller->mm) ||
        !MEMPHY_frame_owned(mswp, swpfpn, caller->mm) ||
        MEMPHY_is_pinned(mram, vicfpn))
      return -1;

    return __swap_cp_page(mram, vicfpn, mswp, swpfpn);
}

/*get_vm_area_node_at_brk - get the requested region at the current break
 *@caller: caller
 *@vmaid: ID vm area to allocate memory from
 *@size: requested region size in bytes
 *
 */
struct vm_rg_struct *get_vm_area_node_at_brk(struct pcb_t *caller, int vmaid, addr_t size)
{
  /*
   * Xác định khoảng địa chỉ ảo dự kiến cấp tại sbrk.
   * Hàm chỉ tính ranh giới của khoảng, chưa cập nhật sbrk hoặc vm_end.
   */
  if (caller == NULL || caller->mm == NULL || size == 0)
    return NULL;

  struct vm_area_struct *cur_vma = get_vma_by_num(caller->mm, vmaid);
  if (cur_vma == NULL || size > (addr_t)-1 - cur_vma->sbrk)
    return NULL;

  struct vm_rg_struct *newrg = malloc(sizeof(*newrg));
  if (newrg == NULL)
    return NULL;

  newrg->vmaid = vmaid;
  newrg->rg_start = cur_vma->sbrk;
  newrg->rg_end = cur_vma->sbrk + size;
  newrg->rg_next = NULL;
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
  if (caller == NULL || caller->mm == NULL || vmastart >= vmaend)
    return -1;

  struct vm_area_struct *cur_area = get_vma_by_num(caller->mm, vmaid);
  if (cur_area == NULL)
    return -1;

  struct vm_area_struct *vma = caller->mm->mmap;
  while (vma != NULL)
  {
    if (vma != cur_area &&
        vmastart < vma->vm_end && vma->vm_start < vmaend)
      return -1;
    vma = vma->vm_next;
  }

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
  if (caller == NULL || caller->mm == NULL || inc_sz == 0)
    return -1;

  struct vm_area_struct *cur_vma = get_vma_by_num(caller->mm, vmaid);
  if (cur_vma == NULL || cur_vma->sbrk > cur_vma->vm_end ||
      inc_sz > (addr_t)-1 - cur_vma->sbrk)
    return -1;

  struct vm_rg_struct *newrg = get_vm_area_node_at_brk(caller, vmaid, inc_sz);
  if (newrg == NULL)
    return -1;

  addr_t new_sbrk = newrg->rg_end;
  addr_t old_vm_end = cur_vma->vm_end;
  addr_t new_vm_end = old_vm_end;
  addr_t page_size;
#ifdef MM64
  page_size = PAGING64_PAGESZ;
#else
  page_size = PAGING_PAGESZ;
#endif

  if (newrg->rg_start < newrg->rg_end &&
      validate_overlap_vm_area(caller, vmaid, newrg->rg_start, newrg->rg_end) != 0)
  {
    free(newrg);
    return -1;
  }

  if (new_sbrk > old_vm_end)
  {
    addr_t missing = new_sbrk - old_vm_end;
    addr_t page_count = missing / page_size + (missing % page_size != 0);
    if (old_vm_end % page_size != 0 ||
        page_count > ((addr_t)-1 - old_vm_end) / page_size ||
        page_count > 0x7fffffffU)
    {
      free(newrg);
      return -1;
    }

    new_vm_end = old_vm_end + page_count * page_size;
    if (validate_overlap_vm_area(caller, vmaid, old_vm_end, new_vm_end) != 0)
    {
      free(newrg);
      return -1;
    }

    /*
     * Quy ước mở rộng VMA:
     * inc_sz là số byte ALLOC yêu cầu. Dùng phần còn dư [sbrk, vm_end)
     * trước, rồi làm tròn phần thiếu theo kích thước trang.
     *
     * Nam (Paging): Chỉ ánh xạ thêm các trang bắt đầu từ vm_end cũ.
     * Nếu ánh xạ thất bại, báo lỗi và hoàn tác các ánh xạ dở dang.
     *
     * Phước (Syscall): SYSMEM_INC_OP truyền inc_sz nguyên gốc, tìm đúng
     * tiến trình theo PID và chuyển kết quả của inc_vma_limit() về __alloc().
     *
     * Khi thành công, hàm này cập nhật sbrk và cập nhật vm_end nếu có
     * thêm trang. __alloc() dùng sbrk cũ làm đầu region và chỉ ghi
     * symrgtbl sau khi syscall thành công. Nếu lỗi, giữ nguyên hai mốc.
     */
    int page_count_int = (int)page_count;
    if (vm_map_ram(caller, cur_vma->vm_start, new_vm_end, old_vm_end,
                   page_count_int, newrg) != 0)
    {
      fprintf(stderr, "[ERROR] inc_vma_limit: failed to map pages for VMA %d\n", vmaid);
      free(newrg);
      return -1;
    }
  }

  cur_vma->sbrk = new_sbrk;
  cur_vma->vm_end = new_vm_end;
  free(newrg);
  return 0;
}

// #endif
