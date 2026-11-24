#include "syscall.h"

#include <assert.h>
#include <errno.h>
#include <stdio.h>

int main(void)
{
    struct krnl_t kernel = {0};

    struct pcb_t p1 = {.pid = 1, .krnl = &kernel};
    struct pcb_t p2 = {.pid = 2, .krnl = &kernel};
    struct pcb_t duplicate = {.pid = 1, .krnl = &kernel};

    assert(syscall_register_process(&p1) == 0);
    assert(syscall_register_process(&p2) == 0);

    assert(syscall_register_process(&duplicate) == -EEXIST);

    syscall_pid_lock();

    assert(syscall_find_process_locked(&kernel, 1) == &p1);
    assert(syscall_find_process_locked(&kernel, 2) == &p2);
    assert(syscall_find_process_locked(&kernel, 99) == NULL);

    syscall_pid_unlock();

    assert(syscall_unregister_process(&p1) == 0);
    assert(syscall_unregister_process(&p1) == -ESRCH);
    assert(syscall_unregister_process(&p2) == 0);

    puts("PASS: PID Registry");
    return 0;
}
