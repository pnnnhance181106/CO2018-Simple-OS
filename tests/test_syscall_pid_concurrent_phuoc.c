#include "syscall.h"

#include <assert.h>
#include <errno.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>

#define THREADS 4
#define LOOPS 1500

static struct krnl_t kernel = {0};
static pthread_barrier_t start_barrier;

static void *worker(void *arg)
{
    uintptr_t id = (uintptr_t)arg;

    int rc = pthread_barrier_wait(&start_barrier);
    assert(rc == 0 || rc == PTHREAD_BARRIER_SERIAL_THREAD);

    for (int i = 0; i < LOOPS; i++)
    {
        struct pcb_t proc = {0};

        proc.pid = (uint32_t)(id * LOOPS + i + 1);
        proc.krnl = &kernel;

        /* Register PID */
        assert(syscall_register_process(&proc) == 0);

        /* Duplicate PID must be rejected */
        assert(syscall_register_process(&proc) == -EEXIST);

        /* Lookup while holding PID mutex */
        syscall_pid_lock();

        assert(
            syscall_find_process_locked(&kernel, proc.pid)
            == &proc
        );

        syscall_pid_unlock();

        /* Unregister PID */
        assert(syscall_unregister_process(&proc) == 0);

        /* PID must no longer exist */
        syscall_pid_lock();

        assert(
            syscall_find_process_locked(&kernel, proc.pid)
            == NULL
        );

        syscall_pid_unlock();
    }

    return NULL;
}

int main(void)
{
    pthread_t threads[THREADS];

    assert(
        pthread_barrier_init(
            &start_barrier, NULL, THREADS
        ) == 0
    );

    for (uintptr_t i = 0; i < THREADS; i++)
    {
        assert(
            pthread_create(
                &threads[i], NULL, worker, (void *)i
            ) == 0
        );
    }

    for (int i = 0; i < THREADS; i++)
    {
        assert(pthread_join(threads[i], NULL) == 0);
    }

    assert(pthread_barrier_destroy(&start_barrier) == 0);

    puts("PASS: 4 threads x 1500 PID lifecycles");

    return 0;
}
