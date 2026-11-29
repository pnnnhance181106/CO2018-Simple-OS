#include "syscall.h"
#include "libmem.h"
#include "mm.h"

#ifdef MM64
#include "mm64.h"
#define TEST_PAGE_SIZE PAGING64_PAGESZ
#else
#define TEST_PAGE_SIZE PAGING_PAGESZ
#endif

#include <assert.h>
#include <errno.h>
#include <stdio.h>

int __sys_memmap(struct krnl_t *kernel, uint32_t pid,
                 struct sc_regs *regs);


static int map_calls = 0;
static int swap_calls = 0;

/* Mock memory handlers to test syscall validation. */
int vmap_pgd_memset(struct pcb_t *p, addr_t addr, int pages)
{
    (void)p;
    (void)addr;
    (void)pages;
    map_calls++;
    return 0;
}

int inc_vma_limit(struct pcb_t *p, int id, addr_t size)
{
    (void)p;
    (void)id;
    (void)size;
    return 0;
}

int __mm_swap_page(struct pcb_t *p, addr_t ram, addr_t swap)
{
    (void)p;
    (void)ram;
    (void)swap;
    swap_calls++;
    return 0;
}

int main(void)
{
    struct mm_struct mm1 = {0};
    struct mm_struct mm2 = {0};

    BYTE ram_data[2 * TEST_PAGE_SIZE] = {0};
    BYTE swap_data[2 * TEST_PAGE_SIZE] = {0};

    struct framephy_struct ram_other = {
        .fpn = 1, .owner = &mm2
    };

    struct framephy_struct ram_own = {
        .fpn = 0, .owner = &mm1,
        .fp_next = &ram_other
    };

    struct framephy_struct swap_other = {
        .fpn = 1, .owner = &mm2
    };

    struct framephy_struct swap_own = {
        .fpn = 0, .owner = &mm1,
        .fp_next = &swap_other
    };

    struct memphy_struct ram = {
        .storage = ram_data,
        .maxsz = sizeof(ram_data),
        .rdmflg = 1,
        .used_fp_list = &ram_own
    };

    struct memphy_struct swap = {
        .storage = swap_data,
        .maxsz = sizeof(swap_data),
        .rdmflg = 1,
        .used_fp_list = &swap_own
    };

    struct krnl_t kernel = {
        .mram = &ram,
        .active_mswp = &swap
    };

    struct pcb_t p1 = {
        .pid = 101,
        .krnl = &kernel,
        .mm = &mm1
    };

    struct sc_regs regs = {0};

    assert(syscall_register_process(&p1) == 0);

    /* MAP: reject zero pages. */
    regs.a1 = SYSMEM_MAP_OP;
    regs.a2 = 0;
    regs.a3 = 0;

    assert(__sys_memmap(&kernel, 101, &regs) == -EINVAL);
    assert(map_calls == 0);

    /* MAP: reject unaligned addresses. */
    regs.a2 = 1;
    regs.a3 = 1;

    assert(__sys_memmap(&kernel, 101, &regs) == -EINVAL);
    assert(map_calls == 0);

    /* MAP: valid user address. */
    regs.a2 = 0;
    regs.a3 = 1;

    assert(__sys_memmap(&kernel, 101, &regs) == 0);
    assert(map_calls == 1);

#ifdef MM64
    /* MAP: reject kernel address. */
    regs.a2 = KERNEL_BASE_ADDR;
    regs.a3 = 1;

    assert(__sys_memmap(&kernel, 101, &regs) == -EACCES);
    assert(map_calls == 1);
#endif

    /* SWP: valid ownership for both frames. */
    regs.a1 = SYSMEM_SWP_OP;
    regs.a2 = 0;
    regs.a3 = 0;

    assert(__sys_memmap(&kernel, 101, &regs) == 0);
    assert(swap_calls == 1);

    /* SWP: RAM frame belongs to another PID. */
    regs.a2 = 1;
    regs.a3 = 0;

    assert(__sys_memmap(&kernel, 101, &regs) == -EACCES);
    assert(swap_calls == 1);

    /* SWP: SWAP frame belongs to another PID. */
    regs.a2 = 0;
    regs.a3 = 1;

    assert(__sys_memmap(&kernel, 101, &regs) == -EACCES);
    assert(swap_calls == 1);

    /* SWP: invalid RAM frame. */
    regs.a2 = 2;
    regs.a3 = 0;

    assert(__sys_memmap(&kernel, 101, &regs) == -EINVAL);
    assert(swap_calls == 1);

    /* SWP: invalid SWAP frame. */
    regs.a2 = 0;
    regs.a3 = 2;

    assert(__sys_memmap(&kernel, 101, &regs) == -EINVAL);
    assert(swap_calls == 1);

    assert(syscall_unregister_process(&p1) == 0);

    puts("PASS: Syscall 17 MAP/SWP validation and ownership");
    return 0;
}
