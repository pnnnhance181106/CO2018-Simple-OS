/*
 * Copyright (C) 2026 pdnguyen of HCMC University of Technology VNU-HCM
 */

/* LamiaAtrium release
 * Source Code License Grant: The authors hereby grant to Licensee
 * personal permission to use and modify the Licensed Source Code
 * for the sole purpose of studying while attending the course CO2018.
 */

#include "queue.h"
#include "sched.h"
#include <pthread.h>

#include <stdlib.h>
#include <stdio.h>
static struct queue_t ready_queue;
static struct queue_t run_queue;
static pthread_mutex_t queue_lock;

static struct queue_t running_list;
#ifdef MLQ_SCHED
static struct queue_t mlq_ready_queue[MAX_PRIO];
static int slot[MAX_PRIO];
static int curr_prio = 0; 
#endif

int queue_empty(void) {
#ifdef MLQ_SCHED
	unsigned long prio;
	for (prio = 0; prio < MAX_PRIO; prio++)
		if(!empty(&mlq_ready_queue[prio])) 
			return -1;
#endif
	return (empty(&ready_queue) && empty(&run_queue));
}

void init_scheduler(void) {
#ifdef MLQ_SCHED
    int i ;
	curr_prio = 0;
	for (i = 0; i < MAX_PRIO; i ++) {
		mlq_ready_queue[i].size = 0;
		slot[i] = MAX_PRIO - i; 
	}
#endif
	ready_queue.size = 0;
	run_queue.size = 0;
	running_list.size = 0;
	pthread_mutex_init(&queue_lock, NULL);
}

//xoa process khoi running_list, khong dua process vao ready queue va khong giai phong process
void remove_proc(struct pcb_t *proc) {
	if (proc == NULL) {
		return;
	}
	pthread_mutex_lock(&queue_lock);
	purgequeue(&running_list, proc);
	pthread_mutex_unlock(&queue_lock);
}
#ifdef MLQ_SCHED

static void check_mlq_prio(const struct pcb_t *proc) {
	if (proc == NULL) {
		fprintf(stderr, "[Scheduler] PCB is NULL\n");
		exit(EXIT_FAILURE);
	}

	if (proc->prio >= MAX_PRIO) {
		fprintf(stderr, "[Scheduler] PID %lu: invalid priority %lu (expected 0..%d)\n", (unsigned long)proc->pid, (unsigned long)proc->prio, MAX_PRIO-1);
		exit(EXIT_FAILURE);
	}
}

static void check_queue_capacity(const struct queue_t *queue, const char *name) {
	if (queue->size >= MAX_QUEUE_SIZE) {
		fprintf(stderr, "[Scheduler] %s is full (capacity %d)\n", name, MAX_QUEUE_SIZE);
		exit(EXIT_FAILURE);
	}
}

/* 
 *  Stateful design for routine calling
 *  based on the priority and our MLQ policy
 *  We implement stateful here using transition technique
 *  State representation   prio = 0 .. MAX_PRIO, curr_slot = 0..(MAX_PRIO - prio)
 */
struct pcb_t *get_mlq_proc(void)
{
        struct pcb_t *proc = NULL;
		int prio;

        pthread_mutex_lock(&queue_lock);
		
		for (prio = 0; prio < MAX_PRIO; prio++) {
    if (!empty(&mlq_ready_queue[prio]))
    break;
    }

    if (prio == MAX_PRIO) {
    pthread_mutex_unlock(&queue_lock);
    return NULL;
    }

        for (int checked = 0; checked < 2 * MAX_PRIO; checked++) {
                if (!empty(&mlq_ready_queue[curr_prio]) &&
                    slot[curr_prio] > 0) {
						check_queue_capacity(&running_list, "running_list");
                        proc = dequeue(&mlq_ready_queue[curr_prio]);

                        if (proc != NULL) {
                                slot[curr_prio]--;
                                enqueue(&running_list, proc);
                        }
                        break;
                }

                curr_prio++;

                if (curr_prio == MAX_PRIO) {
                        curr_prio = 0;
                        for (int i = 0; i < MAX_PRIO; i++)
                                slot[i] = MAX_PRIO - i;
                }
        }

        pthread_mutex_unlock(&queue_lock);
        return proc;
}

//nhan con tro pcb cua proc vua het time slice, dua lai vao ready queue
void put_mlq_proc(struct pcb_t * proc) {
	pthread_mutex_lock(&queue_lock);
	check_mlq_prio(proc);
	check_queue_capacity(&mlq_ready_queue[proc->prio], "MLQ ready queue");

	proc->krnl->ready_queue = &ready_queue; //truy cap truong ready queue cua kernel
	proc->krnl->mlq_ready_queue = mlq_ready_queue; //truy cap hang doi uu tien
	proc->krnl->running_list = &running_list; //truy cap cac proc dang chay
	
	purgequeue(&running_list, proc); //xoa proc dang chay khoi running_list
	enqueue(&mlq_ready_queue[proc->prio], proc); //them lai proc vao hang doi tuong ung voi muc uu tien cua no
	pthread_mutex_unlock(&queue_lock);
}

void add_mlq_proc(struct pcb_t * proc) {
	pthread_mutex_lock(&queue_lock);
	check_mlq_prio(proc);
	check_queue_capacity(&mlq_ready_queue[proc->prio], "MLQ ready queue");
	proc->krnl->ready_queue = &ready_queue;
	proc->krnl->mlq_ready_queue = mlq_ready_queue;
	proc->krnl->running_list = &running_list;

	enqueue(&mlq_ready_queue[proc->prio], proc);
	pthread_mutex_unlock(&queue_lock);	
}

struct pcb_t * get_proc(void) {
	return get_mlq_proc();
}

void put_proc(struct pcb_t * proc) {
	return put_mlq_proc(proc);
}

void add_proc(struct pcb_t * proc) {
	return add_mlq_proc(proc);
}
#else
struct pcb_t * get_proc(void) {
	struct pcb_t * proc = NULL;

	pthread_mutex_lock(&queue_lock);
	/*TODO: get a process from [ready_queue].
	 *       It worth to protect by a mechanism.
	 * 
	 */

	pthread_mutex_unlock(&queue_lock);

	return proc;
}

void put_proc(struct pcb_t * proc) {
	proc->krnl->ready_queue = &ready_queue;
	proc->krnl->running_list = &running_list;

	/* TODO: put running proc to running_list 
	 *       It worth to protect by a mechanism.
	 * 
	 */

	pthread_mutex_lock(&queue_lock);
	enqueue(&run_queue, proc);
	pthread_mutex_unlock(&queue_lock);
}

void add_proc(struct pcb_t * proc) {
	proc->krnl->ready_queue = &ready_queue;
	proc->krnl->running_list = &running_list;

	/* TODO: put running proc to running_list 
	 *       It worth to protect by a mechanism.
	 * 
	 */

	pthread_mutex_lock(&queue_lock);
	enqueue(&ready_queue, proc);
	pthread_mutex_unlock(&queue_lock);	
}
#endif


