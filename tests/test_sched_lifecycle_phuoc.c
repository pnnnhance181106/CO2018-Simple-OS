#include "queue.h"
#include "sched.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>

int main(void)
{
    struct krnl_t kernel = {0};

    init_scheduler();

    for (int i = 1; i <= 120; i++)
    {
        struct pcb_t *proc = calloc(1, sizeof(*proc));
        assert(proc != NULL);

        proc->pid = i;
        proc->prio = 15;
        proc->krnl = &kernel;

        add_proc(proc);

        assert(get_proc() == proc);
        assert(kernel.running_list != NULL);
        assert(kernel.running_list->size == 1);

        /* Simulate yielding while waiting for DMA. */
        remove_proc(proc);
        assert(kernel.running_list->size == 0);

        /* Simulate DMA completion and redispatch. */
        add_proc(proc);

        assert(get_proc() == proc);
        assert(kernel.running_list->size == 1);

        /* Finish the process safely. */
        remove_proc(proc);
        assert(kernel.running_list->size == 0);

        free(proc);
    }

    puts("PASS: 120 PCB lifecycles");
    return 0;
}
