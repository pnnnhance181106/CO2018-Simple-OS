/*
 * Copyright (C) 2026 pdnguyen of HCMC University of Technology VNU-HCM
 */

/* LamiaAtrium release
 * Source Code License Grant: The authors hereby grant to Licensee
 * personal permission to use and modify the Licensed Source Code
 * for the sole purpose of studying while attending the course CO2018.
 */

/*
 * PAGING based Memory Management
 * Memory management unit mm/mm.c
 */

#include "mm64.h"
#include <pthread.h>
#include <stdint.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

#if defined(MM64)

/*
 * 64-bit multi-level paging (PGD -> P4D -> PUD -> PMD -> PT), see mm64.h.
 *
 * - Every table has 512 entries of 8 bytes (4KB) and is allocated on demand:
 *   a table exists only when a page below it has been mapped.
 * - mm->pgd is the root. mm->p4d, pud, pmd and pt keep the first table
 *   created at their level (they are what print_pgtbl dumps).
 * - One lock protects every page-table tree and the access statistics.
 *   Callers may hold other locks (libmem) when they come here, and nothing
 *   below calls back into them.
 * - Frames are taken from caller->krnl->mram.
 */

static pthread_mutex_t mm64_lock = PTHREAD_MUTEX_INITIALIZER;
static struct mm64_acc_stats mm64_acc;

/* Directory entry <-> next level table */
#define MM64_TBL(ent) ((uint64_t *)(uintptr_t)(ent))
#define MM64_ENT(tbl) ((uint64_t)(uintptr_t)(tbl))

/* Bits 0..25 of a PTE: the FPN of a page in RAM or the swap type/offset of a
 * swapped page (the two share the same bits, Fig 6) */
#define MM64_PTE_FIELDS_MASK \
  (PAGING64_PTE_FPN_MASK | PAGING64_PTE_SWPTYP_MASK | PAGING64_PTE_SWPOFF_MASK)

static uint64_t *new_table(void)
{
  return (uint64_t *)calloc(PAGING64_PD_ENTRIES, sizeof(uint64_t));
}

/* A page number must give back a canonical address when shifted */
static int check_pgn(uint64_t pgn)
{
  if (pgn >> (MM64_BITS_PER_LONG - PAGING64_ADDR_PT_SHIFT))
    return MM64_ERR_NONCANONICAL;
  if (!paging64_is_canonical(PAGING64_PGN_TO_ADDR(pgn)))
    return MM64_ERR_NONCANONICAL;
  return 0;
}

static struct mm_struct *pick_mm(struct mm_struct *mm, struct pcb_t *caller)
{
  if (mm != NULL)
    return mm;
  return caller != NULL ? caller->mm : NULL;
}

/*
 * walk_locked - find the PTE slot of a page, mm64_lock must be held
 * @mm     : address space
 * @pgn    : page number (already checked with check_pgn)
 * @create : allocate the missing tables (demand allocation)
 * @ret    : address of the PTE, NULL if a table is missing (no create) or
 *           if the host is out of memory
 */
static uint64_t *walk_locked(struct mm_struct *mm, uint64_t pgn, int create)
{
  uint64_t va = PAGING64_PGN_TO_ADDR(pgn);
  uint64_t idx[PAGING64_LEVELS];
  uint64_t **first[PAGING64_LEVELS - 1];
  uint64_t *table;
  int lvl;

  if (mm == NULL)
    return NULL;

  idx[0] = PAGING64_ADDR_PGD(va);
  idx[1] = PAGING64_ADDR_P4D(va);
  idx[2] = PAGING64_ADDR_PUD(va);
  idx[3] = PAGING64_ADDR_PMD(va);
  idx[4] = PAGING64_ADDR_PT(va);
  first[0] = &mm->p4d;
  first[1] = &mm->pud;
  first[2] = &mm->pmd;
  first[3] = &mm->pt;

  if (mm->pgd == NULL)
  {
    if (!create)
      return NULL;
    mm->pgd = new_table();
    if (mm->pgd == NULL)
      return NULL;
  }

  table = mm->pgd;
  for (lvl = 0; lvl < PAGING64_LEVELS - 1; lvl++)
  {
    uint64_t *ent = &table[idx[lvl]];

    if (*ent == 0)
    {
      uint64_t *next;

      if (!create)
        return NULL;
      next = new_table();
      if (next == NULL)
        return NULL;
      *ent = MM64_ENT(next);
      if (*first[lvl] == NULL)
        *first[lvl] = next;
    }
    table = MM64_TBL(*ent);
  }

  return &table[idx[PAGING64_LEVELS - 1]];
}

/* Make a PTE point to a frame in RAM */
static int pte_make_present(uint64_t *pte, uint64_t fpn)
{
  if (fpn > PAGING64_PTE_FPN_MAX)
    return MM64_ERR_FPN_RANGE;

  PTE64_CLRBIT(*pte, MM64_PTE_FIELDS_MASK); /* drop a stale swap type/offset */
  PTE64_SETBIT(*pte, PAGING64_PTE_PRESENT_MASK);
  PTE64_CLRBIT(*pte, PAGING64_PTE_SWAPPED_MASK);
  PTE64_SETVAL(*pte, fpn, PAGING64_PTE_FPN_MASK, PAGING_PTE_FPN_LOBIT);

  return 0;
}

/* Make a PTE describe a page that lives in a swap device */
static int pte_make_swapped(uint64_t *pte, int swptyp, uint64_t swpoff)
{
  if (swptyp < 0 ||
      (uint64_t)swptyp > (PAGING64_PTE_SWPTYP_MASK >> PAGING_PTE_SWPTYP_LOBIT) ||
      swpoff > (PAGING64_PTE_SWPOFF_MASK >> PAGING_PTE_SWPOFF_LOBIT))
    return MM64_ERR_FPN_RANGE;

  PTE64_CLRBIT(*pte, MM64_PTE_FIELDS_MASK);
  PTE64_CLRBIT(*pte, PAGING64_PTE_PRESENT_MASK);
  PTE64_SETBIT(*pte, PAGING64_PTE_SWAPPED_MASK);
  PTE64_SETVAL(*pte, swptyp, PAGING64_PTE_SWPTYP_MASK, PAGING_PTE_SWPTYP_LOBIT);
  PTE64_SETVAL(*pte, swpoff, PAGING64_PTE_SWPOFF_MASK, PAGING_PTE_SWPOFF_LOBIT);

  return 0;
}

/*
 * init_pte - Initialize PTE entry
 * @swp != 0 : page swapped out (PRESENT cleared, SWAPPED set, swptyp/swpoff)
 * @pre != 0 : page in RAM at frame fpn (frame 0 is a valid frame)
 * otherwise the PTE is left untouched
 */
int init_pte(addr_t *pte,
             int pre,    // present
             addr_t fpn,    // FPN
             int drt,    // dirty
             int swp,    // swap
             int swptyp, // swap type
             addr_t swpoff) // swap offset
{
  uint64_t val;
  int ret;

  if (pte == NULL)
    return MM64_ERR_INVAL;

  val = *pte;

  if (swp != 0)
    ret = pte_make_swapped(&val, swptyp, swpoff);
  else if (pre != 0)
    ret = pte_make_present(&val, fpn);
  else
    return 0;

  if (ret != 0)
    return ret;

  if (drt != 0)
    PTE64_SETBIT(val, PAGING64_PTE_DIRTY_MASK);
  else
    PTE64_CLRBIT(val, PAGING64_PTE_DIRTY_MASK);

  *pte = val;

  return 0;
}


/*
 * get_pd_from_pagenum - Parse address to 5 page directory level
 * @pgn   : pagenumer
 * @pgd   : page global directory
 * @p4d   : page level directory
 * @pud   : page upper directory
 * @pmd   : page middle directory
 * @pt    : page table
 * @ret   : 0, or MM64_ERR_NONCANONICAL (the indexes are still returned)
 */
int get_pd_from_address(addr_t addr, addr_t* pgd, addr_t* p4d, addr_t* pud, addr_t* pmd, addr_t* pt)
{
	if (pgd == NULL || p4d == NULL || pud == NULL || pmd == NULL || pt == NULL)
		return MM64_ERR_INVAL;

	/* Extract page direactories */
	*pgd = PAGING64_ADDR_PGD(addr);
	*p4d = PAGING64_ADDR_P4D(addr);
	*pud = PAGING64_ADDR_PUD(addr);
	*pmd = PAGING64_ADDR_PMD(addr);
	*pt = PAGING64_ADDR_PT(addr);

	return paging64_is_canonical(addr) ? 0 : MM64_ERR_NONCANONICAL;
}

/*
 * get_pd_from_pagenum - Parse page number to 5 page directory level
 * @pgn   : pagenumer
 * @pgd   : page global directory
 * @p4d   : page level directory
 * @pud   : page upper directory
 * @pmd   : page middle directory
 * @pt    : page table
 */
int get_pd_from_pagenum(addr_t pgn, addr_t* pgd, addr_t* p4d, addr_t* pud, addr_t* pmd, addr_t* pt)
{
	/* Shift the address to get page num and perform the mapping*/
	return get_pd_from_address(pgn << PAGING64_ADDR_PT_SHIFT,
                         pgd,p4d,pud,pmd,pt);
}


/*
 * pte_set_swap - Set PTE entry for swapped page
 * @caller : caller, its process address space is used
 * @pgn    : page number
 * @swptyp : swap type
 * @swpoff : swap offset
 */
int pte_set_swap(struct pcb_t *caller, addr_t pgn, int swptyp, addr_t swpoff)
{
  struct mm_struct *mm = pick_mm(NULL, caller);
  uint64_t *pte;
  int ret;

  if (mm == NULL)
    return MM64_ERR_INVAL;
  ret = check_pgn(pgn);
  if (ret != 0)
    return ret;

  pthread_mutex_lock(&mm64_lock);
  pte = walk_locked(mm, pgn, 1);
  ret = (pte == NULL) ? MM64_ERR_NOMEM : pte_make_swapped(pte, swptyp, swpoff);
  pthread_mutex_unlock(&mm64_lock);

  return ret;
}

/*
 * pte_set_fpn - Set PTE entry for on-line page
 * @mm    : address space (caller->mm when NULL)
 * @pgn   : page number
 * @fpn   : frame page number (FPN), at most PAGING64_PTE_FPN_MAX
 * @caller: caller
 */
int pte_set_fpn(struct mm_struct *mm, addr_t pgn, addr_t fpn, struct pcb_t *caller)
{
  uint64_t *pte;
  int ret;

  mm = pick_mm(mm, caller);
  if (mm == NULL)
    return MM64_ERR_INVAL;
  ret = check_pgn(pgn);
  if (ret != 0)
    return ret;

  pthread_mutex_lock(&mm64_lock);
  pte = walk_locked(mm, pgn, 1);
  ret = (pte == NULL) ? MM64_ERR_NOMEM : pte_make_present(pte, fpn);
  pthread_mutex_unlock(&mm64_lock);

  return ret;
}


/* Get PTE page table entry
 * @mm     : address space (caller->mm when NULL)
 * @pgn    : page number
 * @caller: caller
 * @ret    : the value of the page table entry, 0 if the page was never mapped
 *           (nothing is allocated)
 **/
addr_t pte_get_entry(struct mm_struct *mm, addr_t pgn, struct pcb_t *caller)
{
  uint64_t *pte;
  addr_t val = 0;

  mm = pick_mm(mm, caller);
  if (mm == NULL || check_pgn(pgn) != 0)
    return 0;

  pthread_mutex_lock(&mm64_lock);
  pte = walk_locked(mm, pgn, 0);
  if (pte != NULL)
    val = *pte;
  pthread_mutex_unlock(&mm64_lock);

  return val;
}

/* Set PTE page table entry
 * @mm      : address space (caller->mm when NULL)
 * @pgn     : page number
 * @pte_val : the new value of the entry
 * @ret     : 0 or a MM64_ERR_* code
 **/
int pte_set_entry(struct mm_struct *mm, addr_t pgn, uint64_t pte_val, struct pcb_t *caller)
{
  uint64_t *pte;
  int ret;

  mm = pick_mm(mm, caller);
  if (mm == NULL)
    return MM64_ERR_INVAL;
  ret = check_pgn(pgn);
  if (ret != 0)
    return ret;

  pthread_mutex_lock(&mm64_lock);
  pte = walk_locked(mm, pgn, 1);
  if (pte != NULL)
    *pte = pte_val;
  pthread_mutex_unlock(&mm64_lock);

  return (pte == NULL) ? MM64_ERR_NOMEM : 0;
}

/*
 * mm64_get_pte - address of the PTE of a page
 * @create : allocate the missing tables
 * @ret    : NULL when the page has no table (or the page number is not valid)
 * The pointer stays valid until mm64_free_tables.
 */
uint64_t *mm64_get_pte(struct mm_struct *mm, uint64_t pgn, int create)
{
  uint64_t *pte;

  if (mm == NULL || check_pgn(pgn) != 0)
    return NULL;

  pthread_mutex_lock(&mm64_lock);
  pte = walk_locked(mm, pgn, create);
  pthread_mutex_unlock(&mm64_lock);

  return pte;
}

static void free_table(uint64_t *table, int lvl)
{
  unsigned i;

  if (table == NULL)
    return;

  if (lvl < PAGING64_LEVELS - 1)
  {
    for (i = 0; i < PAGING64_PD_ENTRIES; i++)
    {
      if (table[i] != 0)
        free_table(MM64_TBL(table[i]), lvl + 1);
    }
  }
  free(table);
}

/* Give back the frame of every mapped entry below @table and clear it */
static int release_table(uint64_t *table, int lvl, struct memphy_struct *mram,
                         struct memphy_struct *swp, struct mm64_release_stats *rs)
{
  unsigned i;
  int ret = 0;

  for (i = 0; i < PAGING64_PD_ENTRIES; i++)
  {
    uint64_t ent = table[i];

    if (ent == 0)
      continue;

    if (lvl < PAGING64_LEVELS - 1)
    {
      if (release_table(MM64_TBL(ent), lvl + 1, mram, swp, rs) != 0)
        ret = -1;
      continue;
    }

    /* PT level: the entry is a PTE */
    if (PTE64_IS_PRESENT(ent))
    {
      addr_t fpn = PTE64_GETVAL(ent, PAGING64_PTE_FPN_MASK, PAGING_PTE_FPN_LOBIT);

      if (MEMPHY_put_freefp(mram, fpn) == 0)
        rs->ram_frames++;
      else
        ret = -1;
    }
    else if (PTE64_IS_SWAPPED(ent))
    {
      addr_t off = PTE64_GETVAL(ent, PAGING64_PTE_SWPOFF_MASK, PAGING_PTE_SWPOFF_LOBIT);

      if (swp != NULL && MEMPHY_put_freefp(swp, off) == 0)
        rs->swap_frames++;
      else
        ret = -1;
    }
    table[i] = 0; /* a second call finds nothing left to release */
  }
  return ret;
}

/*
 * NOTE: NOT USED any more. Kept only for reference / its unit tests.
 * Process teardown now goes through free_pcb_memph() (libmem.c), which gives
 * the frames back with MEMPHY_release_owner() and then calls
 * mm64_free_tables(). Do not call this from new code.
 *
 * mm64_release_frames - return every frame an address space still owns
 * @mm   : address space
 * @mram : RAM device that gets the frames of present pages
 * @swp  : swap device that gets the frames of swapped pages (the swap type
 *         in the PTE is ignored: all of them go to this one device)
 * @out  : optional, number of frames given back
 * @ret  : 0, or -1 if a frame could not be returned (the others still are)
 *
 * Only the entries that map something are touched: a page that was never
 * mapped has no frame to give back. Each entry is cleared afterwards, so the
 * call can be repeated. The tables stay: call mm64_free_tables next.
 */
int mm64_release_frames(struct mm_struct *mm, struct memphy_struct *mram,
                        struct memphy_struct *swp, struct mm64_release_stats *out)
{
  struct mm64_release_stats rs = {0, 0};
  int ret = 0;

  if (mm == NULL || mram == NULL)
    return -1;

  pthread_mutex_lock(&mm64_lock);
  if (mm->pgd != NULL)
    ret = release_table(mm->pgd, 0, mram, swp, &rs);
  pthread_mutex_unlock(&mm64_lock);

  if (out != NULL)
    *out = rs;
  return ret;
}

/* mm64_free_tables - release every page table of an address space */
void mm64_free_tables(struct mm_struct *mm)
{
  if (mm == NULL)
    return;

  pthread_mutex_lock(&mm64_lock);
  free_table(mm->pgd, 0);
  mm->pgd = NULL;
  mm->p4d = NULL;
  mm->pud = NULL;
  mm->pmd = NULL;
  mm->pt = NULL;
  pthread_mutex_unlock(&mm64_lock);
}


/*
 * mm64_translate - the MMU: virtual address -> physical address of RAM
 * @mm        : address space
 * @vaddr     : virtual address
 * @user_mode : non-zero for a user mode access, which cannot reach the
 *              kernel space (PDF p.15: only copy_from_user/copy_to_user can)
 * @paddr     : frame number * page size + offset
 * @ret       : 0, or MM64_ERR_NONCANONICAL / KERNEL / UNMAPPED / SWAPPED
 *              (the last one: the page is in a swap device)
 *
 * Nothing is allocated. Each entry read counts as one page-table read and a
 * successful translation as one data access (mm64_acc_stats).
 */
int mm64_translate(struct mm_struct *mm, uint64_t vaddr, int user_mode, uint64_t *paddr)
{
  uint64_t idx[PAGING64_LEVELS];
  uint64_t *table;
  uint64_t ent;
  int lvl;
  int ret;

  pthread_mutex_lock(&mm64_lock);
  mm64_acc.translations++;

  if (mm == NULL || mm->pgd == NULL || paddr == NULL)
  {
    ret = MM64_ERR_INVAL;
    goto fault;
  }
  if (!paging64_is_canonical(vaddr))
  {
    ret = MM64_ERR_NONCANONICAL;
    goto fault;
  }
  if (user_mode && paging64_is_kernel_addr(vaddr))
  {
    ret = MM64_ERR_KERNEL;
    goto fault;
  }

  idx[0] = PAGING64_ADDR_PGD(vaddr);
  idx[1] = PAGING64_ADDR_P4D(vaddr);
  idx[2] = PAGING64_ADDR_PUD(vaddr);
  idx[3] = PAGING64_ADDR_PMD(vaddr);
  idx[4] = PAGING64_ADDR_PT(vaddr);

  table = mm->pgd;
  for (lvl = 0; lvl < PAGING64_LEVELS; lvl++)
  {
    ent = table[idx[lvl]];
    mm64_acc.table_reads++;

    if (lvl < PAGING64_LEVELS - 1)
    {
      if (ent == 0)
      {
        ret = MM64_ERR_UNMAPPED;
        goto fault;
      }
      table = MM64_TBL(ent);
    }
  }

  /* ent is the PTE */
  if (!PTE64_IS_PRESENT(ent))
  {
    ret = PTE64_IS_SWAPPED(ent) ? MM64_ERR_SWAPPED : MM64_ERR_UNMAPPED;
    goto fault;
  }

  *paddr = (PTE64_GETVAL(ent, PAGING64_PTE_FPN_MASK, PAGING_PTE_FPN_LOBIT)
            << PAGING64_ADDR_PT_SHIFT) | PAGING64_ADDR_OFFST(vaddr);
  mm64_acc.data_access++;
  pthread_mutex_unlock(&mm64_lock);

  return 0;

fault:
  mm64_acc.faults++;
  pthread_mutex_unlock(&mm64_lock);

  return ret;
}


static void stat_table(const uint64_t *table, int lvl, struct mm64_tbl_stats *st)
{
  unsigned i;

  st->tables[lvl]++;
  st->bytes += PAGING64_PD_BYTES;

  for (i = 0; i < PAGING64_PD_ENTRIES; i++)
  {
    if (table[i] == 0)
      continue;

    st->used[lvl]++;
    if (lvl < PAGING64_LEVELS - 1)
      stat_table(MM64_TBL(table[i]), lvl + 1, st);
    else if (PTE64_IS_PRESENT(table[i]))
      st->mapped_pages++;
    else if (PTE64_IS_SWAPPED(table[i]))
      st->swapped_pages++;
  }
}

/* mm64_get_tbl_stats - size of the page tables of an address space */
void mm64_get_tbl_stats(struct mm_struct *mm, struct mm64_tbl_stats *st)
{
  if (st == NULL)
    return;

  memset(st, 0, sizeof(*st));
  if (mm == NULL)
    return;

  pthread_mutex_lock(&mm64_lock);
  if (mm->pgd != NULL)
    stat_table(mm->pgd, 0, st);
  pthread_mutex_unlock(&mm64_lock);
}

void mm64_get_acc_stats(struct mm64_acc_stats *st)
{
  if (st == NULL)
    return;

  pthread_mutex_lock(&mm64_lock);
  *st = mm64_acc;
  pthread_mutex_unlock(&mm64_lock);
}

void mm64_reset_acc_stats(void)
{
  pthread_mutex_lock(&mm64_lock);
  memset(&mm64_acc, 0, sizeof(mm64_acc));
  pthread_mutex_unlock(&mm64_lock);
}

/* mm64_print_stats - statistics for the report, every line starts with [MM64-STAT] */
void mm64_print_stats(struct mm_struct *mm)
{
  static const char *const name[PAGING64_LEVELS] = {"PGD", "P4D", "PUD", "PMD", "PT"};
  struct mm64_tbl_stats ts;
  struct mm64_acc_stats as;
  uint64_t total = 0;
  int lvl;

  mm64_get_tbl_stats(mm, &ts);
  mm64_get_acc_stats(&as);

  for (lvl = 0; lvl < PAGING64_LEVELS; lvl++)
    total += ts.tables[lvl];

  printf("[MM64-STAT] page tables: %llu tables, %llu bytes (%u bytes per table)\n",
         (unsigned long long)total, (unsigned long long)ts.bytes,
         (unsigned)PAGING64_PD_BYTES);
  for (lvl = 0; lvl < PAGING64_LEVELS; lvl++)
  {
    printf("[MM64-STAT]   %s: %llu tables, %llu of %llu entries used\n", name[lvl],
           (unsigned long long)ts.tables[lvl], (unsigned long long)ts.used[lvl],
           (unsigned long long)ts.tables[lvl] * PAGING64_PD_ENTRIES);
  }
  printf("[MM64-STAT] pages: %llu in RAM, %llu swapped out\n",
         (unsigned long long)ts.mapped_pages, (unsigned long long)ts.swapped_pages);
  printf("[MM64-STAT] one flat table for the %d-bit address space: %llu TiB\n",
         PAGING64_CPU_BUS_WIDTH,
         (unsigned long long)(((1ULL << (PAGING64_CPU_BUS_WIDTH - PAGING64_ADDR_PT_SHIFT))
                               * sizeof(uint64_t)) >> 40));
  printf("[MM64-STAT] translations (all processes): %llu, faults: %llu\n",
         (unsigned long long)as.translations, (unsigned long long)as.faults);
  printf("[MM64-STAT] memory accesses (all processes): %llu = %llu page-table reads + %llu data accesses\n",
         (unsigned long long)(as.table_reads + as.data_access),
         (unsigned long long)as.table_reads, (unsigned long long)as.data_access);
}


/*
 * vmap_pgd_memset - map a range of page at aligned address
 *
 * Reserves the page tables of the range: every table on the way of the pgnum
 * pages is created, but no frame is attached. The PTEs that exist are kept.
 * @ret : 0 or a MM64_ERR_* code
 */
int vmap_pgd_memset(struct pcb_t *caller,           // process call
                    addr_t addr,                       // start address which is aligned to pagesz
                    int pgnum)                      // num of mapping page
{
  struct mm_struct *mm;
  uint64_t pgn;
  int pgit;
  int ret = 0;

  if (caller == NULL || caller->mm == NULL || pgnum < 0)
    return MM64_ERR_INVAL;
  if (addr & PAGING64_ADDR_OFFST_MASK)
    return MM64_ERR_INVAL; /* not aligned to the page size */

  mm = caller->mm;
  pgn = PAGING64_PGN(addr);

  pthread_mutex_lock(&mm64_lock);
  for (pgit = 0; pgit < pgnum; pgit++)
  {
    ret = check_pgn(pgn + pgit);
    if (ret != 0)
      break;
    if (walk_locked(mm, pgn + pgit, 1) == NULL)
    {
      ret = MM64_ERR_NOMEM;
      break;
    }
  }
  pthread_mutex_unlock(&mm64_lock);

  return ret;
}

/*
 * vmap_page_range - map a range of page at aligned address
 * @ret : the number of pages mapped (less than pgnum if the frames run out or
 *        a page cannot be mapped), ret_rg is [addr, addr + mapped * page size)
 */
addr_t vmap_page_range(struct pcb_t *caller,           // process call
                    addr_t addr,                       // start address which is aligned to pagesz // start
                    int pgnum,                      // num of mapping page
                    struct framephy_struct *frames, // list of the mapped frames
                    struct vm_rg_struct *ret_rg)    // return mapped region, the real mapped fp
{                                                   // no guarantee all given pages are mapped
  struct framephy_struct *fpit = frames;
  struct mm_struct *mm;
  uint64_t pgn;
  int pgit = 0;

  if (ret_rg != NULL)
  {
    ret_rg->vmaid = 0; /* only the first vm area is used */
    ret_rg->rg_start = addr;
    ret_rg->rg_end = addr;
    ret_rg->rg_next = NULL;
  }

  if (caller == NULL || caller->mm == NULL || pgnum <= 0 ||
      (addr & PAGING64_ADDR_OFFST_MASK))
    return 0;

  mm = caller->mm;
  pgn = PAGING64_PGN(addr);

  for (pgit = 0; pgit < pgnum && fpit != NULL; pgit++, fpit = fpit->fp_next)
  {
    if (pte_set_fpn(mm, pgn + pgit, fpit->fpn, caller) != 0)
      break;

    if (enlist_pgn_node(&mm->fifo_pgn, pgn + pgit) != 0)
    {
      pte_set_entry(mm, pgn + pgit, 0, caller);
      break;
    }
  }

  if (ret_rg != NULL)
    ret_rg->rg_end = addr + (addr_t)pgit * PAGING64_PAGESZ;

  return pgit;
}

/* Give every frame of a list back to the device and free the list */
static void release_frames(struct memphy_struct *mram, struct framephy_struct *fp)
{
  while (fp != NULL)
  {
    struct framephy_struct *next = fp->fp_next;

    if (mram != NULL)
      MEMPHY_put_freefp(mram, fp->fpn);
    free(fp);
    fp = next;
  }
}

/*
 * alloc_pages_range - allocate req_pgnum of frame in ram
 * @caller    : caller
 * @req_pgnum : request page num
 * @frm_lst   : frame list
 * @ret       : 0, MM64_ERR_NOMEM (-3000) if the RAM cannot give req_pgnum
 *              frames that a PTE can hold (nothing is kept then), or
 *              MM64_ERR_INVAL
 */
addr_t alloc_pages_range(struct pcb_t *caller, int req_pgnum, struct framephy_struct **frm_lst)
{
  struct framephy_struct *head = NULL;
  struct framephy_struct **tail = &head;
  struct memphy_struct *mram;
  int pgit;

  if (frm_lst == NULL)
    return (addr_t)MM64_ERR_INVAL;
  *frm_lst = NULL;

  if (caller == NULL || caller->mm == NULL || caller->krnl == NULL ||
      caller->krnl->mram == NULL || req_pgnum < 0)
    return (addr_t)MM64_ERR_INVAL;
  mram = caller->krnl->mram;

  for (pgit = 0; pgit < req_pgnum; pgit++)
  {
    struct framephy_struct *node;
    addr_t fpn;

    if (MEMPHY_get_freefp_range_owned(mram, 1, PAGING64_PTE_FPN_MAX,
                                     &fpn, caller->mm) != 0)
    {
      if (paging64_swap_out_one(caller) != 0 ||
          MEMPHY_get_freefp_range_owned(mram, 1, PAGING64_PTE_FPN_MAX,
                                        &fpn, caller->mm) != 0)
        goto nomem;
    }

    node = (fpn > PAGING64_PTE_FPN_MAX) ? NULL : malloc(sizeof(struct framephy_struct));
    if (node == NULL)
    {
      /* A frame beyond the FPN field of the PTE (or no host memory): unusable */
      MEMPHY_put_freefp(mram, fpn);
      goto nomem;
    }

    node->fpn = fpn;
    node->fp_next = NULL;
    node->owner = NULL;
    *tail = node;
    tail = &node->fp_next;
  }

  *frm_lst = head;
  return 0;

nomem:
  release_frames(mram, head);
  return (addr_t)MM64_ERR_NOMEM;
}

/*
 * vm_map_ram - do the mapping all vm are to ram storage device
 * @caller    : caller
 * @astart    : vm area start
 * @aend      : vm area end
 * @mapstart  : start mapping point
 * @incpgnum  : number of mapped page
 * @ret_rg    : returned region
 * @ret       : 0, or (addr_t)-1 when the pages could not all be mapped
 *              (the frames that are not mapped are given back)
 */
addr_t vm_map_ram(struct pcb_t *caller, addr_t astart, addr_t aend, addr_t mapstart, int incpgnum, struct vm_rg_struct *ret_rg)
{
  addr_t pgn_start;
  unsigned char *created;
  int pgit;

  (void)astart;
  (void)aend;

  if (caller == NULL || caller->mm == NULL || caller->krnl == NULL ||
      caller->krnl->mram == NULL || incpgnum < 0 ||
      (mapstart & PAGING64_ADDR_OFFST_MASK))
    return (addr_t)-1;
  if (ret_rg != NULL)
  {
    ret_rg->vmaid = 0;
    ret_rg->rg_start = mapstart;
    ret_rg->rg_end = mapstart;
    ret_rg->rg_next = NULL;
  }
  if (incpgnum == 0)
    return 0;

  if ((addr_t)incpgnum >
      ((addr_t)-1 - mapstart) / PAGING64_PAGESZ)
    return (addr_t)-1;

  created = (unsigned char *)calloc((size_t)incpgnum, sizeof(*created));
  if (created == NULL)
    return (addr_t)-1;

  pgn_start = PAGING64_PGN(mapstart);
  for (pgit = 0; pgit < incpgnum; pgit++)
  {
    addr_t va = mapstart + (addr_t)pgit * PAGING64_PAGESZ;
    addr_t pgn = pgn_start + (addr_t)pgit;
    struct framephy_struct *one_frame = NULL;
    uint64_t old_pte = pte_get_entry(caller->mm, pgn, caller);

    if (old_pte != 0)
      goto rollback;
    if (alloc_pages_range(caller, 1, &one_frame) != 0)
      goto rollback;
    if (vmap_page_range(caller, va, 1, one_frame, NULL) != 1)
    {
      release_frames(caller->krnl->mram, one_frame);
      goto rollback;
    }

    free(one_frame);
    created[pgit] = 1;
  }

  free(created);
  if (ret_rg != NULL)
    ret_rg->rg_end = mapstart + (addr_t)incpgnum * PAGING64_PAGESZ;
  return 0;

rollback:
  for (pgit = 0; pgit < incpgnum; pgit++)
  {
    addr_t pgn;
    uint64_t pte;
    if (!created[pgit])
      continue;

    pgn = PAGING64_PGN(mapstart) + (addr_t)pgit;
    pte = pte_get_entry(caller->mm, pgn, caller);
    if (PTE64_IS_PRESENT(pte))
    {
      addr_t fpn = PTE64_GETVAL(pte, PAGING64_PTE_FPN_MASK,
                                PAGING_PTE_FPN_LOBIT);
      if (MEMPHY_put_freefp(caller->krnl->mram, fpn) != 0)
        fprintf(stderr, "[ERROR] vm_map_ram: failed to return RAM frame\n");
    }
    else if (PTE64_IS_SWAPPED(pte))
    {
      uint32_t swpid = (uint32_t)PTE64_GETVAL(
          pte, PAGING64_PTE_SWPTYP_MASK, PAGING_PTE_SWPTYP_LOBIT);
      addr_t swpoff = PTE64_GETVAL(pte, PAGING64_PTE_SWPOFF_MASK,
                                   PAGING_PTE_SWPOFF_LOBIT);
      struct memphy_struct *mswp = NULL;
      if (caller->krnl->mswp != NULL && swpid < PAGING_MAX_MMSWP)
        mswp = caller->krnl->mswp[swpid];
      else if (swpid == caller->krnl->active_mswp_id)
        mswp = caller->krnl->active_mswp;
      if (mswp == NULL || MEMPHY_put_freefp(mswp, swpoff) != 0)
        fprintf(stderr, "[ERROR] vm_map_ram: failed to return swap frame\n");
    }
    if (pte_set_entry(caller->mm, pgn, 0, caller) != 0)
      fprintf(stderr, "[ERROR] vm_map_ram: failed to clear rolled-back PTE\n");

    {
      struct pgn_t **link = &caller->mm->fifo_pgn;
      while (*link != NULL)
      {
        if ((*link)->pgn == pgn)
        {
          struct pgn_t *removed = *link;
          *link = removed->pg_next;
          free(removed);
        }
        else
          link = &(*link)->pg_next;
      }
    }
  }

  free(created);
  return (addr_t)-1;
}

/* Swap copy content page from source frame to destination frame
 * @mpsrc  : source memphy
 * @srcfpn : source physical page number (FPN)
 * @mpdst  : destination memphy
 * @dstfpn : destination physical page number (FPN)
 **/
int __swap_cp_page(struct memphy_struct *mpsrc, addr_t srcfpn,
                   struct memphy_struct *mpdst, addr_t dstfpn)
{
  int cellidx;
  addr_t addrsrc, addrdst;
#ifdef MM64
  for (cellidx = 0; cellidx < PAGING64_PAGESZ; cellidx++)
  {
    addrsrc = srcfpn * PAGING64_PAGESZ + cellidx;
    addrdst = dstfpn * PAGING64_PAGESZ + cellidx;
#else
  for (cellidx = 0; cellidx < PAGING64_PAGESZ; cellidx++)
  {
    addrsrc = srcfpn * PAGING64_PAGESZ + cellidx;
    addrdst = dstfpn * PAGING64_PAGESZ + cellidx;
#endif

    BYTE data;
    if (MEMPHY_read(mpsrc, addrsrc, &data) != 0 ||
        MEMPHY_write(mpdst, addrdst, data) != 0)
      return -1;
  }

  return 0;
}

/*
 *Initialize a empty Memory Management instance
 * @mm:     self mm
 * @caller: mm owner
 *
 * The callers give a malloc'ed struct, so everything is cleared here. Only the
 * PGD is allocated: the other tables come with the first mapped page.
 */
int init_mm(struct mm_struct *mm, struct pcb_t *caller)
{
  struct vm_area_struct *vma0;
  struct vm_rg_struct *first_rg;

  (void)caller;

  if (mm == NULL)
    return MM64_ERR_INVAL;

  memset(mm, 0, sizeof(struct mm_struct));

  mm->pgd = new_table();
  if (mm->pgd == NULL)
    return MM64_ERR_NOMEM;

  vma0 = malloc(sizeof(struct vm_area_struct));
  if (vma0 == NULL)
  {
    free(mm->pgd);
    mm->pgd = NULL;
    return MM64_ERR_NOMEM;
  }

  /* By default the owner comes with at least one vma */
  vma0->vm_id = 0;
  vma0->vm_start = 0;
  vma0->vm_end = vma0->vm_start;
  vma0->sbrk = vma0->vm_start;
  vma0->vm_freerg_list = NULL;
  first_rg = init_vm_rg(vma0->vm_start, vma0->vm_end);
  if (first_rg == NULL)
  {
    free(vma0);
    free(mm->pgd);
    mm->pgd = NULL;
    return MM64_ERR_NOMEM;
  }
  enlist_vm_rg_node(&vma0->vm_freerg_list, first_rg);

  vma0->vm_next = NULL;

  /* Point vma owner backward */
  vma0->vm_mm = mm;

  mm->mmap = vma0;

  return 0;
}

struct vm_rg_struct *init_vm_rg(addr_t rg_start, addr_t rg_end)
{
  struct vm_rg_struct *rgnode = malloc(sizeof(struct vm_rg_struct));

  if (rgnode == NULL)
    return NULL;

  rgnode->vmaid = 0;
  rgnode->rg_start = rg_start;
  rgnode->rg_end = rg_end;
  rgnode->rg_next = NULL;

  return rgnode;
}

int enlist_vm_rg_node(struct vm_rg_struct **rglist, struct vm_rg_struct *rgnode)
{
  rgnode->rg_next = *rglist;
  *rglist = rgnode;

  return 0;
}

int enlist_pgn_node(struct pgn_t **plist, addr_t pgn)
{
  struct pgn_t *pnode = malloc(sizeof(struct pgn_t));

  if (pnode == NULL)
    return -1;

  pnode->pgn = pgn;
  pnode->pg_next = *plist;
  *plist = pnode;

  return 0;
}

int print_list_fp(struct framephy_struct *ifp)
{
  struct framephy_struct *fp = ifp;

  printf("print_list_fp: ");
  if (fp == NULL) { printf("NULL list\n"); return -1;}
  printf("\n");
  while (fp != NULL)
  {
    printf("fp[" FORMAT_ADDR "]\n", fp->fpn);
    fp = fp->fp_next;
  }
  printf("\n");
  return 0;
}

int print_list_rg(struct vm_rg_struct *irg)
{
  struct vm_rg_struct *rg = irg;

  printf("print_list_rg: ");
  if (rg == NULL) { printf("NULL list\n"); return -1; }
  printf("\n");
  while (rg != NULL)
  {
    printf("rg[" FORMAT_ADDR "->"  FORMAT_ADDR "]\n", rg->rg_start, rg->rg_end);
    rg = rg->rg_next;
  }
  printf("\n");
  return 0;
}

int print_list_vma(struct vm_area_struct *ivma)
{
  struct vm_area_struct *vma = ivma;

  printf("print_list_vma: ");
  if (vma == NULL) { printf("NULL list\n"); return -1; }
  printf("\n");
  while (vma != NULL)
  {
    printf("va[" FORMAT_ADDR "->" FORMAT_ADDR "]\n", vma->vm_start, vma->vm_end);
    vma = vma->vm_next;
  }
  printf("\n");
  return 0;
}

int print_list_pgn(struct pgn_t *ip)
{
  printf("print_list_pgn: ");
  if (ip == NULL) { printf("NULL list\n"); return -1; }
  printf("\n");
  while (ip != NULL)
  {
    printf("va[" FORMAT_ADDR "]-\n", ip->pgn);
    ip = ip->pg_next;
  }
  printf("\n");
  return 0;
}

/* List the PTEs of [start, end) that exist: only the tables that exist and
 * overlap the range are visited, so a huge range stays cheap */
static void dump_table(const uint64_t *table, int lvl, uint64_t base,
                       uint64_t start, uint64_t end)
{
  unsigned shift = PAGING64_ADDR_OFFST_HIBIT + 1 +
                   PAGING64_PD_BITS * (PAGING64_LEVELS - 1 - lvl);
  unsigned i;

  for (i = 0; i < PAGING64_PD_ENTRIES; i++)
  {
    uint64_t lo, hi;

    if (table[i] == 0)
      continue;

    lo = base | ((uint64_t)i << shift);
    if (lvl == 0 && i >= PAGING64_PD_ENTRIES / 2)
      lo |= 0xFE00000000000000ULL; /* canonical: sign extension of bit 56 */
    hi = lo + (((uint64_t)1 << shift) - 1);

    if (hi < start || lo >= end)
      continue;

    if (lvl < PAGING64_LEVELS - 1)
      dump_table(MM64_TBL(table[i]), lvl + 1, lo, start, end);
    else if (PTE64_IS_PRESENT(table[i]))
      printf("  page 0x%016llx: pte=0x%016llx present fpn=%llu\n",
             (unsigned long long)lo, (unsigned long long)table[i],
             (unsigned long long)PTE64_GETVAL(table[i], PAGING64_PTE_FPN_MASK,
                                              PAGING_PTE_FPN_LOBIT));
    else if (PTE64_IS_SWAPPED(table[i]))
      printf("  page 0x%016llx: pte=0x%016llx swapped type=%llu offset=%llu\n",
             (unsigned long long)lo, (unsigned long long)table[i],
             (unsigned long long)PTE64_GETVAL(table[i], PAGING64_PTE_SWPTYP_MASK,
                                              PAGING_PTE_SWPTYP_LOBIT),
             (unsigned long long)PTE64_GETVAL(table[i], PAGING64_PTE_SWPOFF_MASK,
                                              PAGING_PTE_SWPOFF_LOBIT));
    else
      printf("  page 0x%016llx: pte=0x%016llx\n",
             (unsigned long long)lo, (unsigned long long)table[i]);
  }
}

/*
 * print_pgtbl - dump the page table of the caller
 *
 * Always prints the first table of PGD, P4D, PUD and PMD. When [start, end) is
 * a real range (end is not (addr_t)-1) the pages mapped in it are listed too.
 */
int print_pgtbl(struct pcb_t *caller, addr_t start, addr_t end)
{
  struct mm_struct *mm;

  if (caller == NULL || caller->mm == NULL)
    return MM64_ERR_INVAL;
  mm = caller->mm;

  pthread_mutex_lock(&mm64_lock);
  printf(" PDG=%016llx P4g=%016llx PUD=%016llx PMD=%016llx\n",
         (unsigned long long)(uintptr_t)mm->pgd, (unsigned long long)(uintptr_t)mm->p4d,
         (unsigned long long)(uintptr_t)mm->pud, (unsigned long long)(uintptr_t)mm->pmd);

  if (end != (addr_t)-1 && start < end && mm->pgd != NULL)
    dump_table(mm->pgd, 0, 0, start, end);
  pthread_mutex_unlock(&mm64_lock);

  return 0;
}

#endif  //def MM64
