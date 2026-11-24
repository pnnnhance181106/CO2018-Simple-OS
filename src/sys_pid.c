#include "syscall.h"

#include <errno.h>
#include <pthread.h>
#include <stdlib.h>

struct pid_entry
{
    struct pcb_t *proc;
    struct pid_entry *next;
};

static struct pid_entry *pid_head = NULL;
static pthread_mutex_t pid_lock = PTHREAD_MUTEX_INITIALIZER;

void syscall_pid_lock(void)
{
    pthread_mutex_lock(&pid_lock);
}

void syscall_pid_unlock(void)
{
    pthread_mutex_unlock(&pid_lock);
}

/* The caller must hold pid_lock while using the returned PCB. */
struct pcb_t *
syscall_find_process_locked(struct krnl_t *krnl, uint32_t pid)
{
    struct pid_entry *entry;

    for (entry = pid_head; entry != NULL; entry = entry->next)
    {
        if (entry->proc->krnl == krnl &&
            entry->proc->pid == pid)
            return entry->proc;
    }

    return NULL;
}

int syscall_register_process(struct pcb_t *proc)
{
    struct pid_entry *entry;

    if (proc == NULL || proc->krnl == NULL)
        return -EINVAL;

    entry = malloc(sizeof(*entry));
    if (entry == NULL)
        return -ENOMEM;

    syscall_pid_lock();

    if (syscall_find_process_locked(proc->krnl, proc->pid) != NULL)
    {
        syscall_pid_unlock();
        free(entry);
        return -EEXIST;
    }

    entry->proc = proc;
    entry->next = pid_head;
    pid_head = entry;

    syscall_pid_unlock();
    return 0;
}

int syscall_unregister_process(struct pcb_t *proc)
{
    struct pid_entry **link;
    struct pid_entry *entry;

    if (proc == NULL)
        return -EINVAL;

    syscall_pid_lock();

    link = &pid_head;

    while (*link != NULL && (*link)->proc != proc)
        link = &(*link)->next;

    if (*link == NULL)
    {
        syscall_pid_unlock();
        return -ESRCH;
    }

    entry = *link;
    *link = entry->next;

    syscall_pid_unlock();
    free(entry);

    return 0;
}
