/*
 * 64-bit (5-level) paging definitions.
 *
 * Virtual address layout (PDF p.16, Fig 5 / Table 2), 57-bit address space:
 *   63..57 : sign extension of bit 56 (canonical address, PDF p.15)
 *   56..48 : PGD     47..39 : P4D     38..30 : PUD
 *   29..21 : PMD     20..12 : PT      11..0  : page offset (4KB page)
 *
 * Table layout used by mm64.c:
 *   - every level is one table of 512 entries x 8 bytes = 4KB
 *   - an entry of PGD/P4D/PUD/PMD holds the address (cast to uint64_t) of the
 *     next-level table; 0 means "no table" (demand allocation)
 *   - an entry of PT is a PTE with the format of Fig 6 (PDF p.18)
 */
#ifndef MM64_H
#define MM64_H

#include "mm.h"

#define MM64_BITS_PER_LONG 64

#define PAGING64_CPU_BUS_WIDTH 57 /* 57-bit virtual address, 5 levels: 128 PiB */
#define PAGING64_PAGESZ        4096 /* 4KB page, 12-bit offset */

/* 64-bit mask of bits h..l (GENMASK in bitops.h is 32-bit only) */
#define GENMASK64(h, l) \
	(((~0ULL) << (l)) & (~0ULL >> (MM64_BITS_PER_LONG - (h) - 1)))

/* Pages covered by one PMD entry (2MB / 4KB) = entries in one table (512) */
#define PAGING64_MAX_PGN  (DIV_ROUND_UP(BIT_ULL(21), PAGING64_PAGESZ))
#define PAGING64_PAGE_ALIGNSZ(sz) (DIV_ROUND_UP(sz, PAGING64_PAGESZ) * PAGING64_PAGESZ)

/* Table geometry */
#define PAGING64_LEVELS     5                          /* PGD, P4D, PUD, PMD, PT */
#define PAGING64_PD_BITS    9
#define PAGING64_PD_ENTRIES (1U << PAGING64_PD_BITS)   /* 512 */
#define PAGING64_PD_BYTES   (PAGING64_PD_ENTRIES * sizeof(uint64_t)) /* 4096 */

/* Bit positions of every field of the virtual address */
#define PAGING64_ADDR_OFFST_LOBIT 0
#define PAGING64_ADDR_OFFST_HIBIT 11

#define PAGING64_ADDR_PT_SHIFT  12
#define PAGING64_ADDR_PT_LOBIT  12
#define PAGING64_ADDR_PT_HIBIT  20

#define PAGING64_ADDR_PMD_SHIFT 21
#define PAGING64_ADDR_PMD_LOBIT 21
#define PAGING64_ADDR_PMD_HIBIT 29

#define PAGING64_ADDR_PUD_SHIFT 30
#define PAGING64_ADDR_PUD_LOBIT 30
#define PAGING64_ADDR_PUD_HIBIT 38

#define PAGING64_ADDR_P4D_SHIFT 39
#define PAGING64_ADDR_P4D_LOBIT 39
#define PAGING64_ADDR_P4D_HIBIT 47

#define PAGING64_ADDR_PGD_SHIFT 48
#define PAGING64_ADDR_PGD_LOBIT 48
#define PAGING64_ADDR_PGD_HIBIT 56

/* Masks of every field */
#define PAGING64_ADDR_OFFST_MASK GENMASK64(PAGING64_ADDR_OFFST_HIBIT, PAGING64_ADDR_OFFST_LOBIT)
#define PAGING64_ADDR_PT_MASK    GENMASK64(PAGING64_ADDR_PT_HIBIT, PAGING64_ADDR_PT_LOBIT)
#define PAGING64_ADDR_PMD_MASK   GENMASK64(PAGING64_ADDR_PMD_HIBIT, PAGING64_ADDR_PMD_LOBIT)
#define PAGING64_ADDR_PUD_MASK   GENMASK64(PAGING64_ADDR_PUD_HIBIT, PAGING64_ADDR_PUD_LOBIT)
#define PAGING64_ADDR_P4D_MASK   GENMASK64(PAGING64_ADDR_P4D_HIBIT, PAGING64_ADDR_P4D_LOBIT)
#define PAGING64_ADDR_PGD_MASK   GENMASK64(PAGING64_ADDR_PGD_HIBIT, PAGING64_ADDR_PGD_LOBIT)

/* Extract the index of every level (and the offset) from a virtual address */
#define PAGING64_ADDR_OFFST(addr) \
	(((uint64_t)(addr) & PAGING64_ADDR_OFFST_MASK) >> PAGING64_ADDR_OFFST_LOBIT)
#define PAGING64_ADDR_PT(addr) \
	(((uint64_t)(addr) & PAGING64_ADDR_PT_MASK) >> PAGING64_ADDR_PT_LOBIT)
#define PAGING64_ADDR_PMD(addr) \
	(((uint64_t)(addr) & PAGING64_ADDR_PMD_MASK) >> PAGING64_ADDR_PMD_LOBIT)
#define PAGING64_ADDR_PUD(addr) \
	(((uint64_t)(addr) & PAGING64_ADDR_PUD_MASK) >> PAGING64_ADDR_PUD_LOBIT)
#define PAGING64_ADDR_P4D(addr) \
	(((uint64_t)(addr) & PAGING64_ADDR_P4D_MASK) >> PAGING64_ADDR_P4D_LOBIT)
#define PAGING64_ADDR_PGD(addr) \
	(((uint64_t)(addr) & PAGING64_ADDR_PGD_MASK) >> PAGING64_ADDR_PGD_LOBIT)

/* Page number (address >> 12) and back. PAGING_PGN in mm.h is the 32-bit one. */
#define PAGING64_PGN(addr)         ((uint64_t)(addr) >> PAGING64_ADDR_PT_SHIFT)
#define PAGING64_PGN_TO_ADDR(pgn)  ((uint64_t)(pgn) << PAGING64_ADDR_PT_SHIFT)

/*
 * PTE (Fig 6, PDF p.18). Same bit positions as the PAGING_PTE_* macros of
 * mm.h, but 64-bit safe: ~BIT(n) and GENMASK() in bitops.h are 32-bit, so
 * CLRBIT/SETVAL on a 64-bit entry would silently clear its upper 32 bits.
 * A swapped page has PRESENT = 0 and SWAPPED = 1.
 */
#define PAGING64_PTE_PRESENT_MASK BIT_ULL(31)
#define PAGING64_PTE_SWAPPED_MASK BIT_ULL(30)
#define PAGING64_PTE_DIRTY_MASK   BIT_ULL(28)
#define PAGING64_PTE_FPN_MASK     GENMASK64(PAGING_PTE_FPN_HIBIT, PAGING_PTE_FPN_LOBIT)
#define PAGING64_PTE_SWPTYP_MASK  GENMASK64(PAGING_PTE_SWPTYP_HIBIT, PAGING_PTE_SWPTYP_LOBIT)
#define PAGING64_PTE_SWPOFF_MASK  GENMASK64(PAGING_PTE_SWPOFF_HIBIT, PAGING_PTE_SWPOFF_LOBIT)

/* Largest frame number a PTE can hold: 13 bits -> 8191 (32MB of 4KB frames) */
#define PAGING64_PTE_FPN_MAX \
	(PAGING64_PTE_FPN_MASK >> PAGING_PTE_FPN_LOBIT)

/* 64-bit safe helpers; "v" must be an lvalue without side effects */
#define PTE64_SETBIT(v, mask)  ((v) |= (uint64_t)(mask))
#define PTE64_CLRBIT(v, mask)  ((v) &= ~(uint64_t)(mask))
#define PTE64_GETVAL(v, mask, lobit) \
	((((uint64_t)(v)) & (uint64_t)(mask)) >> (lobit))
#define PTE64_SETVAL(v, val, mask, lobit) \
	((v) = ((v) & ~(uint64_t)(mask)) | \
	       ((((uint64_t)(val)) << (lobit)) & (uint64_t)(mask)))

#define PTE64_IS_PRESENT(pte) (((uint64_t)(pte) & PAGING64_PTE_PRESENT_MASK) != 0)
#define PTE64_IS_SWAPPED(pte) (((uint64_t)(pte) & PAGING64_PTE_SWAPPED_MASK) != 0)

/*
 * User / kernel split. The kernel space is the upper canonical half, which
 * starts at PGD index 256. PDF p.21 lets the configuration choose
 * KERNEL_BASE_ADDR but its default ("Table ??") is a broken reference, so the
 * default is the first address of the upper half (Linux layout, PDF p.29).
 * Override with -DKERNEL_BASE_ADDR=...
 */
#ifndef KERNEL_BASE_ADDR
#define KERNEL_BASE_ADDR 0xff00000000000000ULL
#endif

/* Canonical: bits 63..57 are all equal to bit 56, i.e. bits 63..56 are 0x00 or 0xff */
static inline int paging64_is_canonical(uint64_t addr)
{
	uint64_t top = addr >> PAGING64_ADDR_PGD_HIBIT;
	return top == 0 || top == 0xff;
}

static inline int paging64_is_kernel_addr(uint64_t addr)
{
	return paging64_is_canonical(addr) && addr >= (uint64_t)KERNEL_BASE_ADDR;
}

static inline int paging64_is_user_addr(uint64_t addr)
{
	return paging64_is_canonical(addr) && addr < (uint64_t)KERNEL_BASE_ADDR;
}

/* Error codes of the 64-bit paging API (0 = success) */
#define MM64_ERR_INVAL        (-1)    /* bad argument / no page table */
#define MM64_ERR_NONCANONICAL (-2)    /* address is not canonical */
#define MM64_ERR_KERNEL       (-3)    /* user mode access to a kernel address */
#define MM64_ERR_UNMAPPED     (-4)    /* a level is missing or the page is not mapped */
#define MM64_ERR_SWAPPED      (-5)    /* page is in the swap device, not in RAM */
#define MM64_ERR_FPN_RANGE    (-6)    /* frame number or swap type/offset does not fit in the PTE */
#define MM64_ERR_NOMEM        (-3000) /* out of memory (same value as vm_map_ram) */

/* Page-table statistics of one address space, measured by walking its tree */
struct mm64_tbl_stats {
	uint64_t tables[PAGING64_LEVELS]; /* tables per level, [0] = PGD ... [4] = PT */
	uint64_t used[PAGING64_LEVELS];   /* non-empty entries per level */
	uint64_t bytes;                   /* total size of all tables */
	uint64_t mapped_pages;            /* PT entries that are present in RAM */
	uint64_t swapped_pages;           /* PT entries that are in swap */
};

/* Memory-access statistics of the translations done so far (all processes) */
struct mm64_acc_stats {
	uint64_t translations; /* translations attempted */
	uint64_t table_reads;  /* page-table entries read (<= 5 per translation) */
	uint64_t data_access;  /* successful translations: one data access each */
	uint64_t faults;       /* translations that failed */
};

/* Frames given back by mm64_release_frames (NOT USED, see above) */
struct mm64_release_stats {
	uint64_t ram_frames;  /* frames of present pages, returned to RAM */
	uint64_t swap_frames; /* frames of swapped pages, returned to swap */
};

#ifdef __cplusplus
extern "C" {
#endif

/* Implemented in mm64.c */
/* NOT USED: replaced by free_pcb_memph() + MEMPHY_release_owner(); kept for reference */
int mm64_release_frames(struct mm_struct *mm, struct memphy_struct *mram,
                        struct memphy_struct *swp, struct mm64_release_stats *out);
int mm64_translate(struct mm_struct *mm, uint64_t vaddr, int user_mode, uint64_t *paddr);
uint64_t *mm64_get_pte(struct mm_struct *mm, uint64_t pgn, int create);
void mm64_free_tables(struct mm_struct *mm);
void mm64_get_tbl_stats(struct mm_struct *mm, struct mm64_tbl_stats *st);
void mm64_get_acc_stats(struct mm64_acc_stats *st);
void mm64_reset_acc_stats(void);
void mm64_print_stats(struct mm_struct *mm);

#ifdef __cplusplus
}
#endif

#endif /* MM64_H */
