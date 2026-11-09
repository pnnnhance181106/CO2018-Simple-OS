#include "mm.h"
#include "syscall.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>

int _syscall(struct krnl_t *krnl, uint32_t pid, uint32_t nr, struct sc_regs *regs)
{
  (void)krnl;
  (void)pid;
  (void)nr;
  (void)regs;
  assert(!"region reuse test must not need to grow the VMA");
  return -1;
}

int print_pgtbl(struct pcb_t *caller, addr_t start, addr_t end)
{
  (void)caller;
  (void)start;
  (void)end;
  return 0;
}

addr_t pte_get_entry(struct mm_struct *mm, addr_t pgn, struct pcb_t *caller)
{
  (void)mm;
  (void)pgn;
  (void)caller;
  return 0;
}

int MEMPHY_get_freefp(struct memphy_struct *mp, addr_t *fpn)
{
  (void)mp;
  (void)fpn;
  return -1;
}

int MEMPHY_put_freefp(struct memphy_struct *mp, addr_t fpn)
{
  (void)mp;
  (void)fpn;
  return -1;
}

int enlist_pgn_node(struct pgn_t **pgnlist, addr_t pgn)
{
  (void)pgnlist;
  (void)pgn;
  return -1;
}

int __swap_cp_page(struct memphy_struct *src, addr_t srcfpn,
                   struct memphy_struct *dst, addr_t dstfpn)
{
  (void)src;
  (void)srcfpn;
  (void)dst;
  (void)dstfpn;
  return -1;
}

static void init_fixture(struct mm_struct *mm, struct vm_area_struct *vma,
                         struct pcb_t *caller)
{
  *mm = (struct mm_struct){0};
  *vma = (struct vm_area_struct){0};
  *caller = (struct pcb_t){0};
  vma->vm_id = 0;
  mm->mmap = vma;
  caller->mm = mm;
}

static struct vm_rg_struct *make_region(addr_t start, addr_t end,
                                        struct vm_rg_struct *next)
{
  struct vm_rg_struct *region = malloc(sizeof(*region));
  assert(region != NULL);
  region->vmaid = 0;
  region->rg_start = start;
  region->rg_end = end;
  region->rg_next = next;
  return region;
}

static void release_region_list(struct vm_rg_struct *region)
{
  while (region != NULL)
  {
    struct vm_rg_struct *next = region->rg_next;
    free(region);
    region = next;
  }
}

static void test_symbol_lookup(void)
{
  struct mm_struct mm = {0};

  assert(get_symrg_byid(&mm, 0) == &mm.symrgtbl[0]);
  assert(get_symrg_byid(&mm, PAGING_MAX_SYMTBL_SZ - 1) ==
         &mm.symrgtbl[PAGING_MAX_SYMTBL_SZ - 1]);
  assert(get_symrg_byid(&mm, -1) == NULL);
  assert(get_symrg_byid(&mm, PAGING_MAX_SYMTBL_SZ) == NULL);
  assert(get_symrg_byid(NULL, 0) == NULL);
}

static void test_enlist_regions(void)
{
  struct mm_struct mm = {0};
  struct vm_area_struct vma = {0};
  struct vm_rg_struct first = {.rg_start = 10, .rg_end = 20};
  struct vm_rg_struct second = {.rg_start = 30, .rg_end = 40};
  struct vm_rg_struct invalid = {.rg_start = 40, .rg_end = 40};

  mm.mmap = &vma;
  assert(enlist_vm_freerg_list(&mm, &first) == 0);
  assert(vma.vm_freerg_list == &first);
  assert(first.rg_next == NULL);
  assert(enlist_vm_freerg_list(&mm, &second) == 0);
  assert(vma.vm_freerg_list == &second);
  assert(second.rg_next == &first);
  assert(enlist_vm_freerg_list(&mm, &invalid) == -1);
  assert(vma.vm_freerg_list == &second);
  assert(enlist_vm_freerg_list(NULL, &first) == -1);
}

static void test_find_and_consume_regions(void)
{
  struct mm_struct mm;
  struct vm_area_struct vma;
  struct pcb_t caller;
  struct vm_rg_struct result;
  struct vm_rg_struct *small;
  struct vm_rg_struct *large;

  init_fixture(&mm, &vma, &caller);
  small = make_region(10, 14, NULL);
  large = make_region(100, 120, NULL);
  small->rg_next = large;
  vma.vm_freerg_list = small;

  assert(get_free_vmrg_area(&caller, 0, 8, &result) == 0);
  assert(result.rg_start == 100 && result.rg_end == 108);
  assert(vma.vm_freerg_list == small && small->rg_next == large);
  assert(large->rg_start == 108);

  assert(get_free_vmrg_area(&caller, 0, 12, &result) == 0);
  assert(result.rg_start == 108 && result.rg_end == 120);
  assert(vma.vm_freerg_list == small && small->rg_next == NULL);

  assert(get_free_vmrg_area(&caller, 0, 5, &result) == -1);
  assert(vma.vm_freerg_list == small && small->rg_start == 10);
  assert(get_free_vmrg_area(&caller, 0, 0, &result) == -1);
  assert(get_free_vmrg_area(&caller, 0, 4, &result) == 0);
  assert(result.rg_start == 10 && result.rg_end == 14);
  assert(vma.vm_freerg_list == NULL);
  assert(get_free_vmrg_area(&caller, 0, 1, &result) == -1);

  release_region_list(vma.vm_freerg_list);
}

static void test_free_clears_symbol_and_enlists_region(void)
{
  struct mm_struct mm;
  struct vm_area_struct vma;
  struct pcb_t caller;
  struct vm_rg_struct *existing;
  struct vm_rg_struct *symbol;
  struct vm_rg_struct *freed;

  init_fixture(&mm, &vma, &caller);
  existing = make_region(50, 60, NULL);
  vma.vm_freerg_list = existing;
  symbol = &mm.symrgtbl[3];
  symbol->rg_start = 20;
  symbol->rg_end = 30;

  assert(__free(&caller, 0, 3) == 0);
  assert(symbol->rg_start == 0 && symbol->rg_end == 0);
  assert(symbol->rg_next == NULL);
  freed = vma.vm_freerg_list;
  assert(freed->rg_start == 20 && freed->rg_end == 30);
  assert(freed->rg_next == existing);

  assert(__free(&caller, 0, 3) == -1);
  assert(__free(&caller, 0, PAGING_MAX_SYMTBL_SZ) == -1);

  mm.symrgtbl[4].rg_start = 0;
  mm.symrgtbl[4].rg_end = 8;
  assert(__free(&caller, 0, 4) == 0);
  assert(vma.vm_freerg_list->rg_start == 0);
  assert(vma.vm_freerg_list->rg_end == 8);
  assert(vma.vm_freerg_list->rg_next == freed);
  release_region_list(vma.vm_freerg_list);
}

static void test_alloc_reuses_free_region(void)
{
  struct mm_struct mm;
  struct vm_area_struct vma;
  struct pcb_t caller;
  addr_t address = 0;

  init_fixture(&mm, &vma, &caller);
  vma.vm_freerg_list = make_region(200, 240, NULL);

  assert(__alloc(&caller, 0, 7, 16, &address) == 0);
  assert(address == 200);
  assert(mm.symrgtbl[7].rg_start == 200);
  assert(mm.symrgtbl[7].rg_end == 216);
  assert(mm.symrgtbl[7].rg_next == NULL);
  assert(vma.vm_freerg_list->rg_start == 216);
  assert(vma.vm_freerg_list->rg_end == 240);

  assert(__alloc(&caller, 0, PAGING_MAX_SYMTBL_SZ, 8, &address) == -1);
  assert(__alloc(&caller, 0, 8, 0, &address) == -1);
  release_region_list(vma.vm_freerg_list);
}

static void test_alloc_free_alloc_reuses_same_region(void)
{
  struct mm_struct mm;
  struct vm_area_struct vma;
  struct pcb_t caller;
  addr_t first_address = 0;
  addr_t reused_address = 0;

  init_fixture(&mm, &vma, &caller);
  vma.vm_freerg_list = make_region(300, 340, NULL);

  assert(__alloc(&caller, 0, 9, 16, &first_address) == 0);
  assert(first_address == 300);
  assert(__free(&caller, 0, 9) == 0);
  assert(mm.symrgtbl[9].rg_start == 0 && mm.symrgtbl[9].rg_end == 0);
  assert(vma.vm_freerg_list->rg_start == 300);
  assert(vma.vm_freerg_list->rg_end == 316);

  assert(__alloc(&caller, 0, 9, 16, &reused_address) == 0);
  assert(reused_address == first_address);
  assert(mm.symrgtbl[9].rg_start == first_address);
  assert(mm.symrgtbl[9].rg_end == first_address + 16);
  assert(vma.vm_freerg_list->rg_start == 316);
  assert(vma.vm_freerg_list->rg_end == 340);

  release_region_list(vma.vm_freerg_list);
}

static void test_alloc_rejects_used_id_and_missing_vma(void)
{
  struct mm_struct mm;
  struct vm_area_struct vma;
  struct pcb_t caller;
  struct vm_rg_struct *free_region;
  addr_t address = 0;

  init_fixture(&mm, &vma, &caller);
  free_region = make_region(400, 440, NULL);
  vma.vm_freerg_list = free_region;

  assert(__alloc(&caller, 0, 2, 8, &address) == 0);
  assert(address == 400);
  assert(__alloc(&caller, 0, 2, 8, &address) == -1);
  assert(mm.symrgtbl[2].rg_start == 400);
  assert(mm.symrgtbl[2].rg_end == 408);
  assert(free_region->rg_start == 408 && free_region->rg_end == 440);

  assert(get_vma_by_num(&mm, 1) == NULL);
  assert(__alloc(&caller, 1, 3, 8, &address) == -1);
  assert(mm.symrgtbl[3].rg_start == 0 && mm.symrgtbl[3].rg_end == 0);
  assert(free_region->rg_start == 408 && free_region->rg_end == 440);

  assert(get_vma_by_num(NULL, 0) == NULL);
  assert(get_vma_by_num(&mm, -1) == NULL);
  release_region_list(vma.vm_freerg_list);
}

int main(void)
{
  test_symbol_lookup();
  test_enlist_regions();
  test_find_and_consume_regions();
  test_free_clears_symbol_and_enlists_region();
  test_alloc_reuses_free_region();
  test_alloc_free_alloc_reuses_same_region();
  test_alloc_rejects_used_id_and_missing_vma();
  puts("VM region list tests passed");
  return 0;
}
