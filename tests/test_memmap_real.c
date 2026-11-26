/* Integration of syscall 17 with the real Memory/Paging64 APIs. */
#include "mm64.h"
#include "syscall.h"
#include "libmem.h"
#include <assert.h>
#include <errno.h>
#include <limits.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>

static int invoke(struct pcb_t *proc, arg_t op, arg_t a2, arg_t a3,
                  arg_t *output)
{
    struct sc_regs regs = {0};
    regs.a1 = op;
    regs.a2 = a2;
    regs.a3 = a3;
    int ret = _syscall(proc->krnl, proc->pid, 17, &regs);
    if (output != NULL)
        *output = regs.a3;
    return ret;
}

struct worker_arg {
    struct pcb_t *proc;
    addr_t address;
};

static void *worker(void *arg)
{
    struct worker_arg *w = arg;
    for (unsigned int i = 0; i < 1000; ++i) {
        arg_t value = i & 255U;
        arg_t out = 0;
        assert(libsyscall(w->proc, 17, SYSMEM_IO_WRITE,
                          w->address, value) == 0);
        assert(invoke(w->proc, SYSMEM_IO_READ, w->address, 0, &out) == 0);
        assert(out == value);
    }
    return NULL;
}

int main(void)
{
    struct krnl_t kernel = {0};
    struct memphy_struct ram = {0}, swap = {0};
    struct mm_struct mm1 = {0}, mm2 = {0};
    struct pcb_t p1 = {.pid = 41, .krnl = &kernel, .mm = &mm1};
    struct pcb_t p2 = {.pid = 42, .krnl = &kernel, .mm = &mm2};
    struct pcb_t absent = {.pid = 99, .krnl = &kernel, .mm = &mm2};
    arg_t out = 0;
    uint64_t physical = 0;
    BYTE copied = 0;

    assert(init_memphy(&ram, 8 * PAGING64_PAGESZ, 1) == 0);
    assert(init_memphy(&swap, 2 * PAGING64_PAGESZ, 1) == 0);
    kernel.mram = &ram;
    kernel.active_mswp = &swap;
    assert(init_mm(&mm1, &p1) == 0);
    assert(init_mm(&mm2, &p2) == 0);
    assert(syscall_register_process(&p1) == 0);
    assert(syscall_register_process(&p2) == 0);
    assert(syscall_register_process(&p1) == -EEXIST);
    assert(invoke(&absent, SYSMEM_INC_OP, 0, 1, NULL) == -ESRCH);
    assert(invoke(&p1, (arg_t)1 << 32, 0, 0, NULL) == -EINVAL);

    assert(invoke(&p1, SYSMEM_MAP_OP, 0, 1, NULL) == 0);
    assert(invoke(&p1, SYSMEM_MAP_OP, 1, 1, NULL) == -EINVAL);
    assert(invoke(&p1, SYSMEM_MAP_OP, 0, (arg_t)INT_MAX + 1, NULL) == -EINVAL);
    assert(invoke(&p1, SYSMEM_INC_OP, 0, 100, NULL) == 0);
    assert(mm1.mmap->sbrk == 100 && mm1.mmap->vm_end == PAGING64_PAGESZ);
    assert(mm2.mmap->sbrk == 0);
    assert(mm64_translate(&mm1, 0, 1, &physical) == 0);
    assert(invoke(&p1, SYSMEM_INC_OP, 99, 1, NULL) != 0);
    assert(invoke(&p1, SYSMEM_INC_OP, 0, 0, NULL) == -EINVAL);
    assert(invoke(&p1, SYSMEM_INC_OP, 0, 100, NULL) == 0);
    assert(mm1.mmap->sbrk == 200 && mm1.mmap->vm_end == PAGING64_PAGESZ);
    puts("PASS: MAP, INC, PID isolation and argument validation");

    assert(invoke(&p1, SYSMEM_IO_WRITE, physical, 255, NULL) == 0);
    assert(invoke(&p1, SYSMEM_IO_READ, physical, 0, &out) == 0 && out == 255);
    assert(invoke(&p1, SYSMEM_IO_READ, ram.maxsz, 123, &out) == -EINVAL);
    assert(out == 123);
    assert(invoke(&p1, SYSMEM_IO_WRITE, ram.maxsz, 0, NULL) == -EINVAL);
    /* Verify that an unowned swap frame is rejected. */
    assert(invoke(&p1, SYSMEM_SWP_OP,
                  physical / PAGING64_PAGESZ, 0, NULL) == -EACCES);

    /* Allocate a swap frame belonging to p1 before swapping. */
    addr_t swpfpn = (addr_t)-1;
    assert(MEMPHY_get_freefp_owned(&swap, &swpfpn, &mm1) == 0);
    assert(MEMPHY_frame_owned(&swap, swpfpn, &mm1));

    assert(invoke(&p1, SYSMEM_SWP_OP,
                  physical / PAGING64_PAGESZ, swpfpn, NULL) == 0);

    assert(MEMPHY_read(&swap, swpfpn * PAGING64_PAGESZ,
                       &copied) == 0 && (unsigned char)copied == 255);
    assert(invoke(&p1, SYSMEM_SWP_OP, (addr_t)-1, 0, NULL) == -EINVAL);
    assert(invoke(&p1, SYSMEM_SWP_OP, 0, 2, NULL) == -EINVAL);
    puts("PASS: real READ, WRITE, SWP and bounds checks");

    addr_t va1 = 0, va2 = 0;
    BYTE data = 0;
    uint32_t destination = 777;
    assert(__alloc(&p1, 0, 1, 100, &va1) == 0);
    assert(__alloc(&p2, 0, 1, 100, &va2) == 0);
    assert(__write(&p1, 0, 1, 99, (BYTE)255) == 0);
    assert(__write(&p2, 0, 1, 99, (BYTE)80) == 0);
    assert(__read(&p1, 0, 1, 99, &data) == 0 && (unsigned char)data == 255);
    assert(__read(&p2, 0, 1, 99, &data) == 0 && (unsigned char)data == 80);
    assert(__read(&p1, 0, 1, 100, &data) != 0);
    assert(__write(&p2, 0, 1, 100, 1) != 0);
    assert(libread(&p1, 1, 100, &destination) != 0 && destination == 777);
    assert(__read(&p1, 0, PAGING_MAX_SYMTBL_SZ, 0, &data) != 0);
    assert(__free(&p1, 0, 1) == 0);
    assert(__read(&p1, 0, 1, 0, &data) != 0);
    puts("PASS: ALLOC/READ/WRITE/FREE through real libmem and syscall 17");

    uint64_t p1_physical = 0, p2_physical = 0;
    assert(mm64_translate(&mm1, va1, 1, &p1_physical) == 0);
    assert(mm64_translate(&mm2, va2, 1, &p2_physical) == 0);

    assert(MEMPHY_frame_owned(&ram,
           p1_physical / PAGING64_PAGESZ, &mm1));
    assert(MEMPHY_frame_owned(&ram,
           p2_physical / PAGING64_PAGESZ, &mm2));

    assert(p1_physical / PAGING64_PAGESZ !=
           p2_physical / PAGING64_PAGESZ);

    pthread_t t1, t2;
    struct worker_arg a1 = {&p1, p1_physical + 10};
    struct worker_arg a2 = {&p2, p2_physical + 11};
    assert(pthread_create(&t1, NULL, worker, &a1) == 0);
    assert(pthread_create(&t2, NULL, worker, &a2) == 0);
    assert(pthread_join(t1, NULL) == 0);
    assert(pthread_join(t2, NULL) == 0);
    assert(syscall_unregister_process(&p1) == 0);
    assert(invoke(&p1, SYSMEM_IO_READ, 10, 0, NULL) == -ESRCH);
    assert(syscall_unregister_process(&p1) == -ESRCH);
    assert(syscall_unregister_process(&p2) == 0);
    puts("PASS: concurrent memmap calls and PCB lifecycle");

    /* Reclaim fixture allocations without touching group production cleanup. */
    struct mm_struct *mms[] = {&mm1, &mm2};
    for (unsigned int i = 0; i < 2; ++i) {
        struct mm_struct *mm = mms[i];
        mm64_free_tables(mm);
        while (mm->fifo_pgn != NULL) {
            struct pgn_t *node = mm->fifo_pgn;
            mm->fifo_pgn = node->pg_next;
            free(node);
        }
        while (mm->mmap != NULL) {
            struct vm_area_struct *vma = mm->mmap;
            while (vma->vm_freerg_list != NULL) {
                struct vm_rg_struct *rg = vma->vm_freerg_list;
                vma->vm_freerg_list = rg->rg_next;
                free(rg);
            }
            mm->mmap = vma->vm_next;
            free(vma);
        }
    }
    struct memphy_struct *devices[] = {&ram, &swap};
    for (unsigned int i = 0; i < 2; ++i) {
        struct memphy_struct *mp = devices[i];
        while (mp->free_fp_list != NULL) {
            struct framephy_struct *frame = mp->free_fp_list;
            mp->free_fp_list = frame->fp_next;
            free(frame);
        }
        while (mp->used_fp_list != NULL) {
            struct framephy_struct *frame = mp->used_fp_list;
            mp->used_fp_list = frame->fp_next;
            free(frame);
        }
        free(mp->storage);
    }
    return 0;
}
