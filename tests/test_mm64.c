/*
 * tests/test_mm64.c
 *
 * Unit tests for the 64-bit, 5-level demand-paged page table
 * (include/mm64.h, src/mm64.c) and its integration with src/mm-vm.c.
 *
 * Build target: `make test-mm64`.
 */
#include "mm64.h"
#include "common.h"
#include "dma.h"
#include "libmem.h"
#include "syscall.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>

#define DMA_TEST_MAX_SEGMENTS 4
#define DMA_STUB_MAX_SEGMENTS 16

static int stub_dma_rc = 0;
static size_t stub_dma_calls = 0;
static struct dma_segment_t stub_dma_segments[DMA_STUB_MAX_SEGMENTS];
static size_t stub_dma_seg_count = 0;

int _syscall(struct krnl_t *krnl, uint32_t pid, uint32_t syscall_num,
             struct sc_regs *regs)
{
  (void)krnl;
  (void)pid;
  (void)syscall_num;
  (void)regs;
  return -1;
}

static struct pcb_t *submitted_dma_caller;
static struct dma_segment_t submitted_dma_segments[DMA_TEST_MAX_SEGMENTS];
static size_t submitted_dma_count;
static unsigned int submitted_dma_calls;

int dma_submit_segments(struct pcb_t *caller,
                        const struct dma_segment_t *segments,
                        size_t count)
{
  if (caller == NULL || segments == NULL || count == 0 ||
      count > DMA_STUB_MAX_SEGMENTS)
    return -1;

  stub_dma_calls++;
  if (stub_dma_rc != 0)
    return stub_dma_rc;

  memcpy(stub_dma_segments, segments, count * sizeof(*segments));
  stub_dma_seg_count = count;
  if (count > DMA_TEST_MAX_SEGMENTS)
    return 0;

  submitted_dma_caller = caller;
  submitted_dma_count = count;
  submitted_dma_calls++;
  memcpy(submitted_dma_segments, segments, count * sizeof(*segments));
  return 0;
}

/* ------------------------------------------------------------------ */
/* Fixtures                                                            */
/* ------------------------------------------------------------------ */

/* Builds a pcb_t/krnl_t/mm_struct trio backed by a RAM of `nframes` 4KB
 * frames. Caller must call teardown_fixture() when done. */
static void setup_fixture(struct pcb_t *proc, struct krnl_t *krnl,
                           struct mm_struct *mm, struct memphy_struct *mram,
                           int nframes)
{
  memset(proc, 0, sizeof(*proc));
  memset(krnl, 0, sizeof(*krnl));
  memset(mram, 0, sizeof(*mram));

  assert(init_memphy(mram, (addr_t)nframes * PAGING64_PAGESZ, 0) == 0);

  krnl->mram = mram;
  proc->krnl = krnl;

  assert(init_mm(mm, proc) == 0);
  proc->mm = mm;
}

static void teardown_fixture(struct mm_struct *mm, struct memphy_struct *mram)
{
  struct vm_area_struct *vma = mm->mmap;
  struct pgn_t *pg = mm->fifo_pgn;

  mm64_free_tables(mm);

  while (pg != NULL)
  {
    struct pgn_t *next_pg = pg->pg_next;
    free(pg);
    pg = next_pg;
  }
  mm->fifo_pgn = NULL;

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

  /* Return every frame handed out by alloc_pages_range()/vm_map_ram()
   * back to the free list so MEMPHY_dump()/leak checks stay clean. */
  {
    struct framephy_struct *used = mram->used_fp_list;
    while (used != NULL)
    {
      addr_t fpn = used->fpn;
      used = used->fp_next;
      MEMPHY_put_freefp(mram, fpn);
    }
    mram->used_fp_list = NULL;
  }

  {
    struct framephy_struct *free_fp = mram->free_fp_list;
    while (free_fp != NULL)
    {
      struct framephy_struct *next = free_fp->fp_next;
      free(free_fp);
      free_fp = next;
    }
  }
  free(mram->storage);
}

/* ------------------------------------------------------------------ */
/* 1. Address decomposition (PDF example + round-trip)                */
/* ------------------------------------------------------------------ */

static void test_address_decompose(void)
{
  addr_t pgd, p4d, pud, pmd, pt;

  /* Worked example from the assignment PDF */
  assert(get_pd_from_address(0x39ffe1d9c9000ULL, &pgd, &p4d, &pud, &pmd, &pt) == 0);
  assert(pgd == 0x03);
  assert(p4d == 0x13f);
  assert(pud == 0x1f8);
  assert(pmd == 0x0ec);
  assert(pt  == 0x1c9);

  /* Round trip: rebuild the address from the 5 indices and the page number */
  {
    addr_t pgn = PAGING64_PGN(0x39ffe1d9c9000ULL);
    addr_t rebuilt = PAGING64_PGN_TO_ADDR(pgn);
    assert(rebuilt == (0x39ffe1d9c9000ULL & ~(addr_t)(PAGING64_PAGESZ - 1)));
  }

  /* get_pd_from_pagenum must agree with get_pd_from_address */
  {
    addr_t pgn = PAGING64_PGN(0x39ffe1d9c9000ULL);
    addr_t pgd2, p4d2, pud2, pmd2, pt2;
    assert(get_pd_from_pagenum(pgn, &pgd2, &p4d2, &pud2, &pmd2, &pt2) == 0);
    assert(pgd2 == pgd && p4d2 == p4d && pud2 == pud && pmd2 == pmd && pt2 == pt);
  }

  printf("test_address_decompose: OK\n");
}

/* ------------------------------------------------------------------ */
/* 2. Canonical address check and user/kernel separation              */
/* ------------------------------------------------------------------ */

static void test_canonical_and_user_kernel(void)
{
  struct pcb_t proc; struct krnl_t krnl; struct mm_struct mm; struct memphy_struct mram;
  uint64_t paddr;
  uint64_t noncanon = 0x12345678ULL | (0x55ULL << 56); /* top byte neither 0x00 nor 0xff */
  uint64_t kern_addr = KERNEL_BASE_ADDR + 0x1000ULL;    /* canonical, but kernel space */

  setup_fixture(&proc, &krnl, &mm, &mram, 8);

  assert(!paging64_is_canonical(noncanon));
  assert(mm64_translate(&mm, noncanon, 1, &paddr) == MM64_ERR_NONCANONICAL);

  assert(paging64_is_canonical(kern_addr));
  assert(!paging64_is_user_addr(kern_addr));
  /* user_mode=1: must be rejected before any page-table walk */
  assert(mm64_translate(&mm, kern_addr, 1, &paddr) == MM64_ERR_KERNEL);
  /* user_mode=0 (kernel itself accessing it): not a KERNEL fault, falls
   * through to UNMAPPED since nothing has been mapped there yet */
  assert(mm64_translate(&mm, kern_addr, 0, &paddr) == MM64_ERR_UNMAPPED);

  teardown_fixture(&mm, &mram);
  printf("test_canonical_and_user_kernel: OK\n");
}

/* ------------------------------------------------------------------ */
/* 3. Unmapped translation + demand allocation of the table tree       */
/* ------------------------------------------------------------------ */

static void test_translate_unmapped_and_demand_alloc(void)
{
  struct pcb_t proc; struct krnl_t krnl; struct mm_struct mm; struct memphy_struct mram;
  struct framephy_struct *frm_lst = NULL;
  struct vm_rg_struct mapped_rg;
  uint64_t paddr;
  struct mm64_tbl_stats st;
  addr_t vaddr = 0x1000; /* page 1, well within user space */

  setup_fixture(&proc, &krnl, &mm, &mram, 8);

  /* Nothing mapped yet: must fault, not crash */
  assert(mm64_translate(&mm, vaddr, 1, &paddr) == MM64_ERR_UNMAPPED);

  /* Map exactly one page on demand */
  assert((int)alloc_pages_range(&proc, 1, &frm_lst) == 0);
  assert(frm_lst != NULL);
  assert(vmap_page_range(&proc, vaddr, 1, frm_lst, &mapped_rg) == 1);

  assert(mm64_translate(&mm, vaddr, 1, &paddr) == 0);
  assert(paddr == frm_lst->fpn * PAGING64_PAGESZ);

  /* A single mapped page must create exactly one table per level */
  mm64_get_tbl_stats(&mm, &st);
  assert(st.tables[0] == 1 && st.tables[1] == 1 && st.tables[2] == 1 &&
         st.tables[3] == 1 && st.tables[4] == 1);
  assert(st.mapped_pages == 1);
  assert(st.swapped_pages == 0);

  free(frm_lst);
  teardown_fixture(&mm, &mram);
  printf("test_translate_unmapped_and_demand_alloc: OK\n");
}

/* ------------------------------------------------------------------ */
/* 4. FPN range limit (Fig.6: 13-bit field, max 8191)                  */
/* ------------------------------------------------------------------ */

static void test_fpn_range_limit(void)
{
  struct pcb_t proc; struct krnl_t krnl; struct mm_struct mm; struct memphy_struct mram;
  uint64_t paddr;
  addr_t vaddr = 0x2000;
  addr_t pgn = PAGING64_PGN(vaddr);
  addr_t pte_before, pte_after;

  setup_fixture(&proc, &krnl, &mm, &mram, 1);

  /* fpn == 8191 (max) must succeed */
  assert(pte_set_fpn(&mm, pgn, 8191, &proc) == 0);
  assert(mm64_translate(&mm, vaddr, 1, &paddr) == 0);
  assert(paddr == 8191ULL * PAGING64_PAGESZ);

  pte_before = pte_get_entry(&mm, pgn, &proc);

  /* fpn == 8192 (one past max) must be rejected and leave the PTE as-is */
  assert(pte_set_fpn(&mm, pgn, 8192, &proc) == MM64_ERR_FPN_RANGE);
  pte_after = pte_get_entry(&mm, pgn, &proc);
  assert(pte_before == pte_after);

  teardown_fixture(&mm, &mram);
  printf("test_fpn_range_limit: OK\n");
}

/* ------------------------------------------------------------------ */
/* 5. Swap flow: present -> swapped -> MM64_ERR_SWAPPED                */
/* ------------------------------------------------------------------ */

static void test_swap_flow(void)
{
  struct pcb_t proc; struct krnl_t krnl; struct mm_struct mm; struct memphy_struct mram;
  uint64_t paddr;
  addr_t vaddr = 0x3000;
  addr_t pgn = PAGING64_PGN(vaddr);
  addr_t pte;

  setup_fixture(&proc, &krnl, &mm, &mram, 2);

  assert(pte_set_fpn(&mm, pgn, 5, &proc) == 0);
  assert(mm64_translate(&mm, vaddr, 1, &paddr) == 0);

  assert(pte_set_swap(&proc, pgn, 2, 100) == 0);
  assert(mm64_translate(&mm, vaddr, 1, &paddr) == MM64_ERR_SWAPPED);

  pte = pte_get_entry(&mm, pgn, &proc);
  assert(!PTE64_IS_PRESENT(pte));
  assert(PTE64_IS_SWAPPED(pte));
  assert(PTE64_GETVAL(pte, PAGING64_PTE_SWPTYP_MASK, PAGING_PTE_SWPTYP_LOBIT) == 2);
  assert(PTE64_GETVAL(pte, PAGING64_PTE_SWPOFF_MASK, PAGING_PTE_SWPOFF_LOBIT) == 100);

  teardown_fixture(&mm, &mram);
  printf("test_swap_flow: OK\n");
}

/* ------------------------------------------------------------------ */
/* 6. Access statistics (translations / faults / table_reads / data)   */
/* ------------------------------------------------------------------ */

static void test_translate_statistics(void)
{
  struct pcb_t proc; struct krnl_t krnl; struct mm_struct mm; struct memphy_struct mram;
  uint64_t paddr;
  struct mm64_acc_stats acc;
  addr_t ok_vaddr[2] = {0x4000, 0x5000}; /* 2 distinct pages, mapped */
  addr_t pgn0 = PAGING64_PGN(ok_vaddr[0]);
  addr_t pgn1 = PAGING64_PGN(ok_vaddr[1]);

  setup_fixture(&proc, &krnl, &mm, &mram, 4);

  assert(pte_set_fpn(&mm, pgn0, 0, &proc) == 0);
  assert(pte_set_fpn(&mm, pgn1, 1, &proc) == 0);

  mm64_reset_acc_stats();

  /* 6 successful translations: 3 on each of the 2 mapped pages */
  for (int i = 0; i < 3; i++)
  {
    assert(mm64_translate(&mm, ok_vaddr[0], 1, &paddr) == 0);
    assert(mm64_translate(&mm, ok_vaddr[1], 1, &paddr) == 0);
  }
  /* 4 failed translations: unmapped page, and a kernel address */
  assert(mm64_translate(&mm, 0x6000, 1, &paddr) == MM64_ERR_UNMAPPED);
  assert(mm64_translate(&mm, 0x6000, 1, &paddr) == MM64_ERR_UNMAPPED);
  assert(mm64_translate(&mm, KERNEL_BASE_ADDR, 1, &paddr) == MM64_ERR_KERNEL);
  assert(mm64_translate(&mm, KERNEL_BASE_ADDR, 1, &paddr) == MM64_ERR_KERNEL);

  mm64_get_acc_stats(&acc);
  assert(acc.translations == 10); /* 6 ok + 4 fault */
  assert(acc.faults == 4);
  assert(acc.data_access == 6);
  /* Each of the 6 successful translations reads all 5 levels (6*5=30).
   * 0x6000 shares the same PGD/P4D/PUD/PMD branch as the two mapped
   * pages (only the PT index differs), so those 4 upper levels already
   * exist; the walk only finds a hole at the last level (the PTE
   * itself), so each unmapped fault still reads all 5 levels (2*5=10).
   * The kernel faults are rejected before any table read (0). */
  assert(acc.table_reads == 30 + 10);

  teardown_fixture(&mm, &mram);
  printf("test_translate_statistics: OK\n");
}

/* ------------------------------------------------------------------ */
/* 7. Table stats across several branches, then mm64_free_tables       */
/* ------------------------------------------------------------------ */

static void test_tbl_stats_and_free(void)
{
  struct pcb_t proc; struct krnl_t krnl; struct mm_struct mm; struct memphy_struct mram;
  struct mm64_tbl_stats st;
  /* Two pages far enough apart to land in different PGD branches */
  addr_t vaddr_a = 0x1000;                         /* PGD index 0 */
  addr_t vaddr_b = (addr_t)1 << 48;                /* PGD index 1 */
  addr_t pgn_a = PAGING64_PGN(vaddr_a);
  addr_t pgn_b = PAGING64_PGN(vaddr_b);

  setup_fixture(&proc, &krnl, &mm, &mram, 4);

  assert(pte_set_fpn(&mm, pgn_a, 0, &proc) == 0);
  assert(pte_set_fpn(&mm, pgn_b, 1, &proc) == 0);

  mm64_get_tbl_stats(&mm, &st);
  /* 1 shared PGD, but 2 separate branches below it */
  assert(st.tables[0] == 1);
  assert(st.tables[1] == 2 && st.tables[2] == 2 && st.tables[3] == 2 && st.tables[4] == 2);
  assert(st.bytes == (uint64_t)(1 + 2 + 2 + 2 + 2) * PAGING64_PAGESZ);
  assert(st.mapped_pages == 2);

  mm64_free_tables(&mm);
  assert(mm.pgd == NULL);

  /* Stats on a freed tree must report all-zero, not crash */
  mm64_get_tbl_stats(&mm, &st);
  assert(st.tables[0] == 0 && st.bytes == 0 && st.mapped_pages == 0);

  /* A translate on the now-empty mm must fail cleanly (no page table at all) */
  {
    uint64_t paddr;
    assert(mm64_translate(&mm, vaddr_a, 1, &paddr) == MM64_ERR_INVAL);
  }

  /* mm.pgd is NULL already; skip the pgd-walking part of teardown */
  teardown_fixture(&mm, &mram);
  printf("test_tbl_stats_and_free: OK\n");
}

/* ------------------------------------------------------------------ */
/* 8. alloc_pages_range rolls back frames when RAM runs out            */
/* ------------------------------------------------------------------ */

static void test_alloc_pages_range_rollback(void)
{
  struct pcb_t proc; struct krnl_t krnl; struct mm_struct mm; struct memphy_struct mram;
  struct framephy_struct *frm_lst = NULL;
  addr_t drained[16];
  int drained_before, drained_after, i;

  setup_fixture(&proc, &krnl, &mm, &mram, 3); /* only 3 frames available */

  /* Drain the free list completely to learn exactly how many frames RAM
   * has, then hand every one of them back (order does not matter). */
  drained_before = 0;
  while (drained_before < 16 && MEMPHY_get_freefp(&mram, &drained[drained_before]) == 0)
    drained_before++;
  assert(drained_before == 3);
  for (i = 0; i < drained_before; i++)
    assert(MEMPHY_put_freefp(&mram, drained[i]) == 0);

  /* Ask for more than RAM has: must fail and give back every frame taken,
   * leaking none into used_fp_list and none lost. */
  assert((int)alloc_pages_range(&proc, 10, &frm_lst) != 0);
  assert(frm_lst == NULL);
  assert(mram.used_fp_list == NULL);

  drained_after = 0;
  while (drained_after < 16 && MEMPHY_get_freefp(&mram, &drained[drained_after]) == 0)
    drained_after++;
  assert(drained_after == drained_before);
  for (i = 0; i < drained_after; i++)
    assert(MEMPHY_put_freefp(&mram, drained[i]) == 0);

  teardown_fixture(&mm, &mram);
  printf("test_alloc_pages_range_rollback: OK\n");
}

/* ------------------------------------------------------------------ */
/* 9. inc_vma_limit: growth only maps the newly needed pages           */
/* ------------------------------------------------------------------ */

static void test_inc_vma_limit(void)
{
  struct pcb_t proc; struct krnl_t krnl; struct mm_struct mm; struct memphy_struct mram;
  struct vm_area_struct *vma0;
  uint64_t paddr;

  setup_fixture(&proc, &krnl, &mm, &mram, 8);

  vma0 = get_vma_by_num(&mm, 0);
  assert(vma0 != NULL);
  assert(vma0->vm_start == 0 && vma0->vm_end == 0 && vma0->sbrk == 0);

  /* The break tracks the requested size; the VMA limit is page-aligned. */
  assert(inc_vma_limit(&proc, 0, 100) == 0);
  assert(vma0->vm_end == PAGING64_PAGESZ);
  assert(vma0->sbrk == 100);

  /* The second allocation still fits in the first mapped page. */
  assert(inc_vma_limit(&proc, 0, 100) == 0);
  assert(vma0->vm_end == PAGING64_PAGESZ);
  assert(vma0->sbrk == 200);

  /* The first page is mapped; the next page is still unmapped. */
  assert(mm64_translate(&mm, 0, 1, &paddr) == 0);
  assert(mm64_translate(&mm, PAGING64_PAGESZ, 1, &paddr) == MM64_ERR_UNMAPPED);

  /* Defensive rejects */
  assert(inc_vma_limit(NULL, 0, 100) == -1);
  assert(inc_vma_limit(&proc, 99 /* no such vma */, 100) == -1);

  teardown_fixture(&mm, &mram);
  printf("test_inc_vma_limit: OK\n");
}

/* ------------------------------------------------------------------ */
/* 10. kmalloc: kernel virtual space backed by contiguous RAM frames   */
/* ------------------------------------------------------------------ */

static void test_kmalloc_contiguous_frames(void)
{
  struct pcb_t proc;
  struct krnl_t krnl;
  struct mm_struct user_mm, kernel_mm;
  struct memphy_struct mram;
  struct vm_rg_struct *first, *second;
  addr_t alloc_addr, first_fpn, pgn, drained[8];
  uint64_t paddr;
  int i;

  setup_fixture(&proc, &krnl, &user_mm, &mram, 8);
  assert(init_mm(&kernel_mm, &proc) == 0);
  krnl.mm = &kernel_mm;

  for (i = 0; i < 8; i++)
    assert(MEMPHY_get_freefp(&mram, &drained[i]) == 0);
  for (i = 0; i < 8; i += 2)
    assert(MEMPHY_put_freefp(&mram, drained[i]) == 0);
  assert(libkmem_malloc(&proc, PAGING64_PAGESZ + 1, 0) != 0);
  assert(kernel_mm.symrgtbl[0].rg_start == kernel_mm.symrgtbl[0].rg_end);
  assert(kernel_mm.mmap->sbrk == 0);
  for (i = 1; i < 8; i += 2)
    assert(MEMPHY_put_freefp(&mram, drained[i]) == 0);

  assert(libkmem_malloc(&proc, PAGING64_PAGESZ + 1, 0) == 0);
  first = get_symrg_byid(&kernel_mm, 0);
  assert(first != NULL);
  assert(first->rg_start == KERNEL_BASE_ADDR);
  assert(first->rg_end == first->rg_start + PAGING64_PAGESZ + 1);

  assert(__kmalloc(&proc, 0, 1, PAGING64_PAGESZ, &alloc_addr) == 0);
  second = get_symrg_byid(&kernel_mm, 1);
  assert(second != NULL && alloc_addr == second->rg_start);
  assert(second->rg_start == first->rg_start + 2 * PAGING64_PAGESZ);

  pgn = PAGING64_PGN(first->rg_start);
  first_fpn = PTE64_GETVAL(pte_get_entry(&kernel_mm, pgn, &proc),
                           PAGING64_PTE_FPN_MASK, PAGING_PTE_FPN_LOBIT);
  for (i = 0; i < 3; i++)
  {
    assert(mm64_translate(&kernel_mm,
                          first->rg_start + (addr_t)i * PAGING64_PAGESZ,
                          0, &paddr) == 0);
    assert(paddr == (first_fpn + (addr_t)i) * PAGING64_PAGESZ);
  }

  alloc_addr = 123;
  assert(__kmalloc(&proc, 0, 1, 1, &alloc_addr) != 0);
  assert(alloc_addr == 0);
  assert(libkmem_malloc(&proc, 0, 2) != 0);
  assert(libkmem_malloc(&proc, 1, PAGING_MAX_SYMTBL_SZ) != 0);

  assert(MEMPHY_put_freefp_range(&mram, first_fpn, 3) == 0);
  mm64_free_tables(&kernel_mm);
  free(kernel_mm.mmap->vm_freerg_list);
  free(kernel_mm.mmap);
  teardown_fixture(&user_mm, &mram);

  printf("test_kmalloc_contiguous_frames: OK\n");
}

/* ------------------------------------------------------------------ */
/* 11. page memory access via pg_getval/pg_setval + region I/O        */
/* ------------------------------------------------------------------ */

static void test_pg_getval_setval_and_region_io(void)
{
  struct pcb_t proc; struct krnl_t krnl; struct mm_struct mm; struct memphy_struct mram;
  struct vm_area_struct *kernel_vma;
  BYTE got = 0;
  uint32_t destination = 0xdeadbeefU;
  const BYTE pattern = 0x5a;
  const addr_t region_start = 0x3000;
  const addr_t region_size = 64;
  const addr_t high_addr = 0x0000000100003000ULL;
  const addr_t kernel_addr = KERNEL_BASE_ADDR;

  setup_fixture(&proc, &krnl, &mm, &mram, 4);

  assert(pte_set_fpn(&mm, PAGING64_PGN(region_start), 0, &proc) == 0);
  assert(pte_set_fpn(&mm, PAGING64_PGN(region_start + PAGING64_PAGESZ), 1, &proc) == 0);
  assert(pte_set_fpn(&mm, PAGING64_PGN(high_addr), 2, &proc) == 0);
  assert(pte_set_fpn(&mm, PAGING64_PGN(kernel_addr), 3, &proc) == 0);
  mm.mmap->vm_start = region_start;
  mm.mmap->vm_end = region_start + PAGING64_PAGESZ;
  mm.mmap->sbrk = region_start + region_size;
  mm.symrgtbl[0].rg_start = region_start;
  mm.symrgtbl[0].rg_end = region_start + region_size;

  /* Distinct 4-KiB pages, including a high 64-bit user address, stay separate. */
  assert(pg_setval(&mm, region_start, pattern, &proc) == 0);
  assert(pg_setval(&mm, region_start + PAGING64_PAGESZ, 0x6b, &proc) == 0);
  assert(pg_setval(&mm, high_addr, 0x7c, &proc) == 0);
  assert(pg_getval(&mm, region_start, &got, &proc) == 0);
  assert(got == pattern);
  assert(pg_getval(&mm, region_start + PAGING64_PAGESZ, &got, &proc) == 0);
  assert(got == 0x6b);
  assert(pg_getval(&mm, high_addr, &got, &proc) == 0);
  assert(got == 0x7c);
  assert(mram.storage[0] == pattern);
  assert(mram.storage[PAGING64_PAGESZ] == 0x6b);
  assert(mram.storage[2 * PAGING64_PAGESZ] == 0x7c);
  assert(pg_setval(&mm, region_start + 2 * PAGING64_PAGESZ, 0x11, &proc) == -1);
  assert(mram.storage[0] == pattern);
  /* Failed user accesses preserve both the output and the underlying data. */
  assert(libread(&proc, 0, region_size, &destination) == -1);
  assert(destination == 0xdeadbeefU);
  assert(__write(&proc, 0, 0, region_size, 0x11) == -1);
  assert(mram.storage[7] == 0);

  kernel_vma = calloc(1, sizeof(*kernel_vma));
  assert(kernel_vma != NULL);
  kernel_vma->vm_id = 1;
  kernel_vma->vm_start = kernel_addr;
  kernel_vma->vm_end = kernel_addr + PAGING64_PAGESZ;
  kernel_vma->sbrk = kernel_addr + 1;
  kernel_vma->vm_mm = &mm;
  mm.mmap->vm_next = kernel_vma;
  mm.symrgtbl[1].vmaid = 1;
  mm.symrgtbl[1].rg_start = kernel_addr;
  mm.symrgtbl[1].rg_end = kernel_addr + 1;
  assert(__read(&proc, 1, 1, 0, &got) == -1);
  assert(__write(&proc, 1, 1, 0, 0x44) == -1);
  assert(mram.storage[3 * PAGING64_PAGESZ] == 0);
  assert(__free(&proc, 1, 1) == 0);
  assert(kernel_vma->vm_freerg_list != NULL);
  assert(kernel_vma->vm_freerg_list->rg_start == kernel_addr);
  assert(kernel_vma->vm_freerg_list->rg_end == kernel_addr + 1);

  assert(__write(&proc, 0, 0, 7, 0x33) == 0);
  assert(__read(&proc, 0, 0, 7, &got) == 0);
  assert(got == 0x33);

  teardown_fixture(&mm, &mram);
  printf("test_pg_getval_setval_and_region_io: OK\n");
}

/* ------------------------------------------------------------------ */
/* 12. copy_from_user across a page boundary and bounds validation     */
/* ------------------------------------------------------------------ */

static void test_copy_user_kernel(void)
{
  struct pcb_t proc;
  struct krnl_t krnl;
  struct mm_struct user_mm, kernel_mm;
  struct memphy_struct mram;
  const addr_t user_start = 0x1000;
  const addr_t kernel_start = KERNEL_BASE_ADDR;
  const BYTE from_user[] = {0x11, 0x22, 0x33, 0x44};
  BYTE got;
  int i;

  setup_fixture(&proc, &krnl, &user_mm, &mram, 4);
  assert(init_mm(&kernel_mm, &proc) == 0);
  krnl.mm = &kernel_mm;

  assert(pte_set_fpn(&user_mm, PAGING64_PGN(user_start), 0, &proc) == 0);
  assert(pte_set_fpn(&kernel_mm, PAGING64_PGN(kernel_start), 1, &proc) == 0);
  user_mm.mmap->vm_start = user_start;
  user_mm.mmap->vm_end = user_start + PAGING64_PAGESZ;
  user_mm.mmap->sbrk = user_start + sizeof(from_user);
  user_mm.symrgtbl[0].rg_start = user_start;
  user_mm.symrgtbl[0].rg_end = user_start + sizeof(from_user);

  kernel_mm.mmap->vm_start = kernel_start;
  kernel_mm.mmap->vm_end = kernel_start + PAGING64_PAGESZ;
  kernel_mm.mmap->sbrk = kernel_start + sizeof(from_user);
  kernel_mm.symrgtbl[0].rg_start = kernel_start;
  kernel_mm.symrgtbl[0].rg_end = kernel_start + sizeof(from_user);

  for (i = 0; i < (int)sizeof(from_user); i++)
    assert(pg_setval(&user_mm, user_start + (addr_t)i, from_user[i], &proc) == 0);

  assert(libkmem_copy_from_user(&proc, 0, 0, 0, sizeof(from_user)) == 0);
  for (i = 0; i < (int)sizeof(from_user); i++)
  {
    assert(pg_getval(&kernel_mm, kernel_start + (addr_t)i, &got, &proc) == 0);
    assert(got == from_user[i]);
  }

  assert(pg_setval(&kernel_mm, kernel_start + 1, 0x7a, &proc) == 0);
  assert(libkmem_copy_to_user(&proc, 0, 0, 0, sizeof(from_user)) == 0);
  assert(pg_getval(&user_mm, user_start + 1, &got, &proc) == 0);
  assert(got == 0x7a);
  assert(libkmem_copy_from_user(&proc, 0, 0, sizeof(from_user) - 1, 2) == -1);

  mm64_free_tables(&kernel_mm);
  free(kernel_mm.mmap->vm_freerg_list);
  free(kernel_mm.mmap);
  teardown_fixture(&user_mm, &mram);
  printf("test_copy_user_kernel: OK\n");
}

static void test_copy_from_user(void)
{
  struct pcb_t proc;
  struct krnl_t krnl;
  struct mm_struct user_mm, kernel_mm;
  struct memphy_struct mram;
  struct vm_rg_struct *dst_rg;
  const addr_t src_start = 0x3ffc;
  const addr_t src_size = 8;
  const uint32_t copy_offset = 1;
  const uint32_t copy_size = 6;
  BYTE got;

  setup_fixture(&proc, &krnl, &user_mm, &mram, 8);
  assert(init_mm(&kernel_mm, &proc) == 0);
  krnl.mm = &kernel_mm;

  assert(pte_set_fpn(&user_mm, PAGING64_PGN(0x3000), 6, &proc) == 0);
  assert(pte_set_fpn(&user_mm, PAGING64_PGN(0x4000), 7, &proc) == 0);
  user_mm.mmap->vm_start = 0x3000;
  user_mm.mmap->vm_end = 0x5000;
  user_mm.mmap->sbrk = 0x5000;
  user_mm.symrgtbl[1].vmaid = 0;
  user_mm.symrgtbl[1].rg_start = src_start;
  user_mm.symrgtbl[1].rg_end = src_start + src_size;

  assert(libkmem_malloc(&proc, 16, 2) == 0);
  dst_rg = get_symrg_byid(&kernel_mm, 2);
  assert(dst_rg != NULL);

  for (uint32_t i = 0; i < src_size; i++)
    assert(pg_setval(&user_mm, src_start + i, (BYTE)(0x20 + i), &proc) == 0);
  for (uint32_t i = 0; i < 16; i++)
    assert(pg_setval(&kernel_mm, dst_rg->rg_start + i, 0xee, &proc) == 0);

  assert(libkmem_copy_from_user(&proc, 1, 2, copy_offset, copy_size) == 0);
  assert(pg_getval(&kernel_mm, dst_rg->rg_start, &got, &proc) == 0);
  assert(got == (BYTE)0xee);
  for (uint32_t i = 0; i < copy_size; i++)
  {
    assert(pg_getval(&kernel_mm, dst_rg->rg_start + copy_offset + i,
                     &got, &proc) == 0);
    assert(got == (BYTE)(0x20 + copy_offset + i));
  }
  assert(pg_getval(&kernel_mm, dst_rg->rg_start + copy_offset + copy_size,
                   &got, &proc) == 0);
  assert(got == (BYTE)0xee);

  assert(libkmem_copy_from_user(&proc, 1, 2, 3, 6) == -1);
  assert(libkmem_copy_from_user(&proc, 1, 3, 0, 1) == -1);

  mm64_free_tables(&kernel_mm);
  free(kernel_mm.mmap->vm_freerg_list);
  free(kernel_mm.mmap);
  teardown_fixture(&user_mm, &mram);

  printf("test_copy_from_user: OK\n");
}

static void test_pin_protects_frame_from_swap_and_release(void)
{
  struct pcb_t proc;
  struct krnl_t krnl;
  struct mm_struct mm;
  struct memphy_struct mram;
  struct memphy_struct mswp[PAGING_MAX_MMSWP];
  struct vm_rg_struct mapped_rg;
  addr_t first_fpn, second_fpn;
  int i;

  setup_fixture(&proc, &krnl, &mm, &mram, 2);
  memset(mswp, 0, sizeof(mswp));
  for (i = 0; i < PAGING_MAX_MMSWP; i++)
    assert(init_memphy(&mswp[i], 2 * PAGING64_PAGESZ, 0) == 0);
  krnl.mswp = (struct memphy_struct **)calloc(PAGING_MAX_MMSWP,
                                              sizeof(struct memphy_struct *));
  assert(krnl.mswp != NULL);
  for (i = 0; i < PAGING_MAX_MMSWP; i++)
    krnl.mswp[i] = &mswp[i];
  krnl.active_mswp = &mswp[0];
  krnl.active_mswp_id = 0;

  assert(vm_map_ram(&proc, 0, 0, 0x1000, 1, &mapped_rg) == 0);
  assert(vm_map_ram(&proc, 0, 0, 0x2000, 1, &mapped_rg) == 0);
  first_fpn = PTE64_GETVAL(pte_get_entry(&mm, PAGING64_PGN(0x1000), &proc),
                           PAGING64_PTE_FPN_MASK, PAGING_PTE_FPN_LOBIT);
  second_fpn = PTE64_GETVAL(pte_get_entry(&mm, PAGING64_PGN(0x2000), &proc),
                            PAGING64_PTE_FPN_MASK, PAGING_PTE_FPN_LOBIT);

  assert(MEMPHY_pin_frame(&mram, first_fpn) == 0);
  assert(MEMPHY_is_pinned(&mram, first_fpn) == 1);
  assert(MEMPHY_put_freefp(&mram, first_fpn) == -1);

  /* Swap-out must skip pinned first_fpn and evict second_fpn instead. */
  assert(paging64_swap_out_one(&proc) == 0);
  assert(PTE64_IS_PRESENT(pte_get_entry(&mm, PAGING64_PGN(0x1000), &proc)));
  assert(PTE64_IS_SWAPPED(pte_get_entry(&mm, PAGING64_PGN(0x2000), &proc)));
  assert(MEMPHY_is_pinned(&mram, first_fpn) == 1);

  /* With only the pinned page left in FIFO, swap-out fails and keeps it in FIFO. */
  assert(paging64_swap_out_one(&proc) == -1);
  assert(mm.fifo_pgn != NULL && mm.fifo_pgn->pgn == PAGING64_PGN(0x1000));
  assert(MEMPHY_frame_owned(&mram, first_fpn, &mm) == 1);
  (void)second_fpn;

  assert(MEMPHY_unpin_frame(&mram, first_fpn) == 0);
  assert(MEMPHY_is_pinned(&mram, first_fpn) == 0);
  assert(paging64_swap_out_one(&proc) == 0);
  assert(PTE64_IS_SWAPPED(pte_get_entry(&mm, PAGING64_PGN(0x1000), &proc)));

  assert(free_pcb_memph(&proc) == 0);
  free(krnl.mswp);
  teardown_fixture(&mm, &mram);
  for (i = 0; i < PAGING_MAX_MMSWP; i++)
  {
    struct framephy_struct *fp = mswp[i].free_fp_list;
    while (fp != NULL)
    {
      struct framephy_struct *next = fp->fp_next;
      free(fp);
      fp = next;
    }
    free(mswp[i].storage);
  }
  printf("test_pin_protects_frame_from_swap_and_release: OK\n");
}

static void test_dma_memcpy_pins_and_swaps_in(void)
{
  struct pcb_t proc;
  struct krnl_t krnl;
  struct mm_struct user_mm, kernel_mm;
  struct memphy_struct mram;
  struct memphy_struct mswp[PAGING_MAX_MMSWP];
  struct vm_rg_struct mapped_rg;
  addr_t user_fpn, kernel_fpn;
  int i;

  setup_fixture(&proc, &krnl, &user_mm, &mram, 4);
  memset(mswp, 0, sizeof(mswp));
  for (i = 0; i < PAGING_MAX_MMSWP; i++)
    assert(init_memphy(&mswp[i], 4 * PAGING64_PAGESZ, 0) == 0);
  krnl.mswp = (struct memphy_struct **)calloc(PAGING_MAX_MMSWP,
                                              sizeof(struct memphy_struct *));
  assert(krnl.mswp != NULL);
  for (i = 0; i < PAGING_MAX_MMSWP; i++)
    krnl.mswp[i] = &mswp[i];
  krnl.active_mswp = &mswp[0];
  krnl.active_mswp_id = 0;

  assert(init_mm(&kernel_mm, &proc) == 0);
  krnl.mm = &kernel_mm;

  /* Map 1 user page and push it to swap so DMA must swap it in first. */
  user_mm.mmap->vm_start = 0x1000;
  user_mm.mmap->vm_end = 0x2000;
  user_mm.mmap->sbrk = 0x1040;
  assert(vm_map_ram(&proc, 0, 0, 0x1000, 1, &mapped_rg) == 0);
  user_mm.symrgtbl[0].rg_start = 0x1000;
  user_mm.symrgtbl[0].rg_end = 0x1040;
  assert(pg_setval(&user_mm, 0x1000, 0x5a, &proc) == 0);
  assert(paging64_swap_out_one(&proc) == 0);
  assert(PTE64_IS_SWAPPED(pte_get_entry(&user_mm, PAGING64_PGN(0x1000), &proc)));

  /* Allocate 1 owned RAM frame for kernel destination. */
  assert(MEMPHY_get_freefp_owned(&mram, &kernel_fpn, &kernel_mm) == 0);
  assert(pte_set_fpn(&kernel_mm, PAGING64_PGN(KERNEL_BASE_ADDR),
                     kernel_fpn, &proc) == 0);
  kernel_mm.mmap->vm_start = KERNEL_BASE_ADDR;
  kernel_mm.mmap->vm_end = KERNEL_BASE_ADDR + PAGING64_PAGESZ;
  kernel_mm.mmap->sbrk = KERNEL_BASE_ADDR + 0x40;
  kernel_mm.symrgtbl[0].rg_start = KERNEL_BASE_ADDR;
  kernel_mm.symrgtbl[0].rg_end = KERNEL_BASE_ADDR + 0x40;

  stub_dma_rc = 0;
  stub_dma_calls = 0;
  stub_dma_seg_count = 0;
  assert(libmem_dma_memcpy(&proc, 0, 0, 0, 16) == 0);
  assert(stub_dma_calls == 1 && stub_dma_seg_count == 1);
  assert(PTE64_IS_PRESENT(pte_get_entry(&user_mm, PAGING64_PGN(0x1000), &proc)));
  user_fpn = (addr_t)(stub_dma_segments[0].source / PAGING64_PAGESZ);
  assert(MEMPHY_is_pinned(&mram, user_fpn) == 1);
  assert(MEMPHY_is_pinned(&mram, kernel_fpn) == 1);

  assert(libmem_dma_unpin_segments(&mram, stub_dma_segments,
                                   stub_dma_seg_count) == 0);
  assert(MEMPHY_is_pinned(&mram, user_fpn) == 0);
  assert(MEMPHY_is_pinned(&mram, kernel_fpn) == 0);

  /* Failed submission must unpin both frames automatically. */
  stub_dma_rc = -1;
  assert(libmem_dma_memcpy(&proc, 0, 0, 0, 16) == -1);
  assert(MEMPHY_is_pinned(&mram, user_fpn) == 0);
  assert(MEMPHY_is_pinned(&mram, kernel_fpn) == 0);
  stub_dma_rc = 0;

  assert(MEMPHY_release_owner(&mram, &kernel_mm) == 1);
  assert(free_pcb_memph(&proc) == 0);
  free(krnl.mswp);
  mm64_free_tables(&kernel_mm);
  free(kernel_mm.mmap->vm_freerg_list);
  free(kernel_mm.mmap);
  teardown_fixture(&user_mm, &mram);
  for (i = 0; i < PAGING_MAX_MMSWP; i++)
  {
    struct framephy_struct *fp = mswp[i].free_fp_list;
    while (fp != NULL)
    {
      struct framephy_struct *next = fp->fp_next;
      free(fp);
      fp = next;
    }
    free(mswp[i].storage);
  }
  printf("test_dma_memcpy_pins_and_swaps_in: OK\n");
}

/* ------------------------------------------------------------------ */
/* DMA translation and asynchronous request submission                */
/* ------------------------------------------------------------------ */

static void test_dma_memcpy_async_submission(void)
{
  struct pcb_t proc;
  struct krnl_t krnl;
  struct mm_struct user_mm, kernel_mm;
  struct memphy_struct mram;
  struct vm_rg_struct mapped_rg;
  const addr_t src_start = 0x3ffc;
  const addr_t src_size = 8;
  const addr_t dst_start = KERNEL_BASE_ADDR;
  const BYTE sentinel = 0xee;
  addr_t dst_fpn;
  uint64_t expected_src0, expected_src1;
  uint64_t expected_dst0, expected_dst1;
  BYTE value;

  setup_fixture(&proc, &krnl, &user_mm, &mram, 8);
  assert(init_mm(&kernel_mm, &proc) == 0);
  krnl.mm = &kernel_mm;

  assert(vm_map_ram(&proc, 0, 0, 0x3000, 1, &mapped_rg) == 0);
  assert(vm_map_ram(&proc, 0, 0, 0x4000, 1, &mapped_rg) == 0);
  user_mm.mmap->vm_start = 0x3000;
  user_mm.mmap->vm_end = 0x5000;
  user_mm.mmap->sbrk = 0x5000;
  user_mm.symrgtbl[1].vmaid = 0;
  user_mm.symrgtbl[1].rg_start = src_start;
  user_mm.symrgtbl[1].rg_end = src_start + src_size;

  assert(MEMPHY_get_freefp_owned(&mram, &dst_fpn, &kernel_mm) == 0);
  assert(pte_set_fpn(&kernel_mm, PAGING64_PGN(dst_start), dst_fpn, &proc) == 0);
  kernel_mm.mmap->vm_start = dst_start;
  kernel_mm.mmap->vm_end = dst_start + PAGING64_PAGESZ;
  kernel_mm.mmap->sbrk = dst_start + src_size;
  kernel_mm.symrgtbl[2].vmaid = 0;
  kernel_mm.symrgtbl[2].rg_start = dst_start;
  kernel_mm.symrgtbl[2].rg_end = dst_start + src_size;

  assert(mm64_translate(&user_mm, src_start, 1, &expected_src0) == 0);
  assert(mm64_translate(&user_mm, src_start + 4, 1, &expected_src1) == 0);
  assert(mm64_translate(&kernel_mm, dst_start, 0,
                        &expected_dst0) == 0);
  assert(mm64_translate(&kernel_mm, dst_start + 4, 0,
                        &expected_dst1) == 0);

  for (uint32_t i = 0; i < src_size; i++)
  {
    assert(pg_setval(&user_mm, src_start + i, (BYTE)(0x20 + i), &proc) == 0);
    assert(pg_setval(&kernel_mm, dst_start + i, sentinel, &proc) == 0);
  }

  submitted_dma_caller = NULL;
  submitted_dma_count = 0;
  submitted_dma_calls = 0;
  assert(libmem_dma_memcpy(&proc, 1, 2, 0, (uint32_t)src_size) == 0);
  assert(submitted_dma_calls == 1);
  assert(submitted_dma_caller == &proc);
  assert(submitted_dma_count == 2);
  assert(submitted_dma_segments[0].source == expected_src0);
  assert(submitted_dma_segments[0].destination == expected_dst0);
  assert(submitted_dma_segments[0].length == 4);
  assert(submitted_dma_segments[1].source == expected_src1);
  assert(submitted_dma_segments[1].destination == expected_dst1);
  assert(submitted_dma_segments[1].length == 4);

  /* Submission must not synchronously modify the destination region. */
  for (uint32_t i = 0; i < src_size; i++)
  {
    assert(pg_getval(&kernel_mm, dst_start + i, &value, &proc) == 0);
    assert(value == sentinel);
  }

  /* A 5-byte request ends in a non-word-sized DMA segment and is rejected. */
  assert(libmem_dma_memcpy(&proc, 1, 2, 0, 5) == -1);
  assert(submitted_dma_calls == 1);

  mm64_free_tables(&kernel_mm);
  free(kernel_mm.mmap->vm_freerg_list);
  free(kernel_mm.mmap);
  teardown_fixture(&user_mm, &mram);

  printf("test_dma_memcpy_async_submission: OK\n");
}
int main(void)
{
  test_address_decompose();
  test_canonical_and_user_kernel();
  test_translate_unmapped_and_demand_alloc();
  test_fpn_range_limit();
  test_swap_flow();
  test_translate_statistics();
  test_tbl_stats_and_free();
  test_alloc_pages_range_rollback();
  test_inc_vma_limit();
  test_kmalloc_contiguous_frames();
  test_pg_getval_setval_and_region_io();
  test_copy_user_kernel();
  test_copy_from_user();
  test_pin_protects_frame_from_swap_and_release();
  test_dma_memcpy_pins_and_swaps_in();
  test_dma_memcpy_async_submission();

  printf("ALL test_mm64 TESTS PASSED\n");
  return 0;
}
