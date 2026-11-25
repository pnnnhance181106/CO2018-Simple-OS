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

/* Mock only the memory operations not tested here. */
int vmap_pgd_memset(struct pcb_t *p, addr_t addr, int pages)
{
    (void)p; (void)addr; (void)pages;
    return -1;
}

int inc_vma_limit(struct pcb_t *p, int id, addr_t size)
{
    (void)p; (void)id; (void)size;
    return -1;
}

int __mm_swap_page(struct pcb_t *p, addr_t ram, addr_t swap)
{
    (void)p; (void)ram; (void)swap;
    return -1;
}

int main(void)
{
    struct mm_struct mm1 = {0}, mm2 = {0};
    BYTE data[2 * TEST_PAGE_SIZE] = {0};

    struct framephy_struct frame2 = {
        .fpn = 1, .owner = &mm2
    };

    struct framephy_struct frame1 = {
        .fpn = 0, .owner = &mm1, .fp_next = &frame2
    };

    struct memphy_struct ram = {
        .storage = data,
        .maxsz = sizeof(data),
        .rdmflg = 1,
        .used_fp_list = &frame1
    };

    struct krnl_t kernel = {.mram = &ram};

    struct pcb_t p1 = {
        .pid = 101, .krnl = &kernel, .mm = &mm1
    };

    struct pcb_t p2 = {
        .pid = 202, .krnl = &kernel, .mm = &mm2
    };

    struct sc_regs regs = {0};

    assert(syscall_register_process(&p1) == 0);
    assert(syscall_register_process(&p2) == 0);

    data[0] = 42;
    data[TEST_PAGE_SIZE] = 99;

    /* PID 101 reads its own RAM. */
    regs.a1 = SYSMEM_IO_READ;
    regs.a2 = 0;
    assert(__sys_memmap(&kernel, 101, &regs) == 0);
    assert(regs.a3 == 42);

    /* PID 101 cannot read PID 202's RAM. */
    regs.a2 = TEST_PAGE_SIZE;
    assert(__sys_memmap(&kernel, 101, &regs) == -EACCES);

    /* PID 202 can read its own RAM. */
    assert(__sys_memmap(&kernel, 202, &regs) == 0);
    assert(regs.a3 == 99);

    /* PID 202 cannot overwrite PID 101's RAM. */
    regs.a1 = SYSMEM_IO_WRITE;
    regs.a2 = 0;
    regs.a3 = 55;
    assert(__sys_memmap(&kernel, 202, &regs) == -EACCES);
    assert(data[0] == 42);

    /* PID 101 can write its own RAM. */
    assert(__sys_memmap(&kernel, 101, &regs) == 0);
    assert(data[0] == 55);

    /* PID 101 cannot overwrite PID 202's RAM. */
    regs.a2 = TEST_PAGE_SIZE;
    regs.a3 = 77;
    assert(__sys_memmap(&kernel, 101, &regs) == -EACCES);
    assert(data[TEST_PAGE_SIZE] == 99);

    /* PID 202 can write its own RAM. */
    assert(__sys_memmap(&kernel, 202, &regs) == 0);
    assert(data[TEST_PAGE_SIZE] == 77);

    /* Out-of-bounds address and unknown PID. */
    regs.a2 = sizeof(data);
    assert(__sys_memmap(&kernel, 101, &regs) == -EINVAL);
    assert(__sys_memmap(&kernel, 999, &regs) == -ESRCH);

    assert(syscall_unregister_process(&p1) == 0);
    assert(syscall_unregister_process(&p2) == 0);

    puts("PASS: Syscall 17 READ/WRITE ownership isolation");
    return 0;
}
