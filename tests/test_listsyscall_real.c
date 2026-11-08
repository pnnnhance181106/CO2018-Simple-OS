#include "syscall.h"
#include <assert.h>
#include <errno.h>
#include <stdio.h>
#include <string.h>

/* Stub used only for linking this test */
int __sys_memmap(struct krnl_t *krnl,
                 uint32_t pid,
                 struct sc_regs *regs)
{
    (void)krnl;
    (void)pid;
    (void)regs;
    return -ENOSYS;
}

int main(void)
{
    struct krnl_t krnl = {0};
    struct pcb_t proc = {0};

    proc.krnl = &krnl;
    proc.pid = 42;

    assert(syscall_table_size == 2);

    assert(strcmp(sys_call_table[0],
                  "0-sys_listsyscall") == 0);

    assert(strcmp(sys_call_table[1],
                  "17-sys_memmap") == 0);

    assert(libsyscall(&proc, 0, 0, 0, 0) == 0);

    puts("PASS: real listsyscall and syscall table");

    return 0;
}
