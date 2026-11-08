#include "common.h"
#include "syscall.h"
#include <assert.h>
#include <errno.h>
#include <stdio.h>

static int list_calls = 0;
static int mem_calls = 0;

/* Mock handler for testing syscall dispatch */
int __sys_listsyscall(struct krnl_t *krnl,
                      uint32_t pid,
                      struct sc_regs *regs)
{
    assert(krnl != NULL);
    assert(pid == 42);
    assert(regs != NULL);

    list_calls++;
    return 0;
}

/* Mock memmap handler */
int __sys_memmap(struct krnl_t *krnl,
                 uint32_t pid,
                 struct sc_regs *regs)
{
    assert(krnl != NULL);
    assert(pid == 42);
    assert(regs != NULL);

    assert(regs->a1 == 1);
    assert(regs->a2 == 2);
    assert(regs->a3 == 3);

    assert(regs->a4 == 0);
    assert(regs->a5 == 0);
    assert(regs->a6 == 0);

    assert(regs->orig_ax == 17);

    mem_calls++;
    return 7;
}

int main(void)
{
    struct krnl_t krnl = {0};
    struct pcb_t proc = {0};
    struct pcb_t no_kernel = {0};
    struct sc_regs regs = {0};

    proc.krnl = &krnl;
    proc.pid = 42;

    /* Invalid kernel or register pointers */
    assert(_syscall(NULL, 42, 0, &regs) == -EINVAL);
    assert(_syscall(&krnl, 42, 0, NULL) == -EINVAL);

    /* Invalid process pointers */
    assert(libsyscall(NULL, 0, 0, 0, 0) == -EINVAL);
    assert(libsyscall(&no_kernel, 0, 0, 0, 0) == -EINVAL);

    /* Valid system call numbers */
    assert(libsyscall(&proc, 0, 0, 0, 0) == 0);
    assert(list_calls == 1);

    assert(libsyscall(&proc, 17, 1, 2, 3) == 7);
    assert(mem_calls == 1);

    /* Unsupported system call numbers */
    assert(libsyscall(&proc, 101, 0, 0, 0) == -ENOSYS);
    assert(libsyscall(&proc, 440, 0, 0, 0) == -ENOSYS);

    puts("PASS: syscall dispatcher, parameters, errors (mock handlers)");

    return 0;
}
