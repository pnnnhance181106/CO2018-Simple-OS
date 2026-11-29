#include <assert.h>
#include <errno.h>
#include <stdio.h>
#include "syscall.h"

/* Mock handlers to test dispatcher independently. */
int __sys_listsyscall(struct krnl_t *krnl,
                      uint32_t pid,
                      struct sc_regs *regs)
{
    (void)krnl;
    (void)pid;
    (void)regs;
    return 70;
}

int __sys_memmap(struct krnl_t *krnl,
                 uint32_t pid,
                 struct sc_regs *regs)
{
    (void)krnl;
    (void)pid;
    (void)regs;
    return 170;
}

int main(void)
{
    struct krnl_t krnl = {0};
    struct sc_regs regs = {0};

    assert(_syscall(&krnl, 1, 0, &regs) == 70);
    assert(_syscall(&krnl, 1, 17, &regs) == 170);

    assert(_syscall(&krnl, 1, 999, &regs) == -ENOSYS);

    assert(_syscall(NULL, 1, 0, &regs) == -EINVAL);
    assert(_syscall(&krnl, 1, 0, NULL) == -EINVAL);

    puts("PASS: System Call Dispatcher");
    return 0;
}
