/*
 * Copyright (C) 2026 pdnguyen of HCMC University of Technology VNU-HCM
 *
 * demacOprx release
 * Source Code License Grant: The authors hereby grant to Licensee
 * personal permission to use and modify the Licensed Source Code
 * for the sole purpose of studying while attending the course CO2018.
 *
 * System OS module
 */
#include "cpu.h"
#include "timer.h"
#include "sched.h"
#include "syscall.h"
#include "loader.h"
#include "mm.h"
#ifdef MM64
#include "mm64.h"
#endif

#include <pthread.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <stdint.h>
#include <stdbool.h>
#include <stdatomic.h>

#include "sysbus.h"
#include "dpi_rtl.h"
#include "dma.h"

static int time_slot;
static int num_cpus;
static int done = 0;
static struct krnl_t os;
static pthread_mutex_t lifecycle_lock =
    PTHREAD_MUTEX_INITIALIZER;

static int live_processes = 0;
static atomic_int instruction_failed = ATOMIC_VAR_INIT(0);

static int os_can_stop_cpu(void)
{
    int can_stop;

    pthread_mutex_lock(&lifecycle_lock);

    can_stop = (done && live_processes == 0);

    pthread_mutex_unlock(&lifecycle_lock);

    return can_stop;
}
static struct dma_queue_t dma_queue;
/* Protect DMA states shared by CPU and DMA Worker */
static pthread_mutex_t dma_state_lock = PTHREAD_MUTEX_INITIALIZER;
/* Notify the OS when an asynchronous DMA request finishes */

static void dma_request_completed(
    struct pcb_t *caller,
    int result)
{
    if (caller == NULL)
        return;

    int need_enqueue = 0;

    pthread_mutex_lock(&dma_state_lock);

    if (caller->dma_state == DMA_PROC_SUBMITTED)
    {
        /* DMA finished before CPU entered WAITING */
        caller->dma_result = result;
        caller->dma_state = DMA_PROC_COMPLETED;
    }
    else if (caller->dma_state == DMA_PROC_WAITING)
    {
        /* CPU already yielded: wake process */
        caller->dma_result = result;
        caller->dma_state = DMA_PROC_COMPLETED;
        need_enqueue = 1;
    }

    pthread_mutex_unlock(&dma_state_lock);

    /* Do not hold dma_state_lock while calling Scheduler */
    if (need_enqueue)
    {
        add_proc(caller);
    }
}

static int dma_submit_segments_internal(
    struct pcb_t *caller,
    const struct dma_segment_t *segments,
    size_t count,
    int frames_pinned)
{
    if (caller == NULL || segments == NULL ||
        count == 0 ||
        count > SIZE_MAX / sizeof(*segments))
        return -1;

    struct dma_request_t *req = calloc(1, sizeof(*req));
    if (req == NULL)
        return -1;

    req->segments = malloc(count * sizeof(*segments));
    if (req->segments == NULL) {
        free(req);
        return -1;
    }

    for (size_t i = 0; i < count; i++) {
        if (segments[i].length == 0) {
            free(req->segments);
            free(req);
            return -1;
        }
    }

    memcpy(req->segments, segments,
           count * sizeof(*segments));

    req->caller = caller;
    req->segment_count = count;
    req->frames_pinned = frames_pinned;

    /* Keep legacy fields for compatibility */
    req->source = segments[0].source;
    req->destination = segments[0].destination;
    req->length = segments[0].length;

    pthread_mutex_lock(&dma_state_lock);

    if (caller->dma_state != DMA_PROC_IDLE) {
        pthread_mutex_unlock(&dma_state_lock);
        free(req->segments);
        free(req);
        return -1;
    }

    caller->dma_state = DMA_PROC_SUBMITTED;
    caller->dma_result = 0;

    /* Keep state protected while submitting */
    int ret = dma_enqueue(&dma_queue, req);

    if (ret != 0)
        caller->dma_state = DMA_PROC_IDLE;

    pthread_mutex_unlock(&dma_state_lock);

    if (ret != 0) {
        free(req->segments);
        free(req);
        return -1;
    }

    return 0;
}

int dma_submit_segments(
    struct pcb_t *caller,
    const struct dma_segment_t *segments,
    size_t count)
{
    return dma_submit_segments_internal(
        caller, segments, count, 1);
}

/* Compatibility wrapper for a single physical segment */
int dma_submit(
    struct pcb_t *caller,
    uint64_t source,
    uint64_t destination,
    uint64_t length)
{
    struct dma_segment_t segment = {
        .source = source,
        .destination = destination,
        .length = length
    };

    return dma_submit_segments_internal(caller, &segment, 1, 0);
}
#ifdef MM_PAGING
static unsigned long memramsz;
static unsigned long memswpsz[PAGING_MAX_MMSWP];

struct mmpaging_ld_args {
	/* A dispatched argument struct to compact many-fields passing to loader */
	int vmemsz;
	struct memphy_struct *mram;
	struct memphy_struct **mswp;
	struct memphy_struct *active_mswp;
	int active_mswp_id;
	struct timer_id_t  *timer_id;
};
#endif

static struct ld_args{
	char ** path;
	unsigned long * start_time;
#ifdef MLQ_SCHED
	unsigned long * prio;
#endif
} ld_processes;
int num_processes;

struct cpu_args {
	struct timer_id_t * timer_id;
	int id;
};

static void * cpu_routine(void * args) {
	struct timer_id_t * timer_id = ((struct cpu_args*)args)->timer_id;
	int id = ((struct cpu_args*)args)->id;
	/* Check for new process in ready queue */
	int time_left = 0;
	struct pcb_t * proc = NULL;
	while (1) {
		/* Check the status of current process */
		if (proc == NULL) {
             proc = get_proc();
}         else if (proc->pc == proc->code->size) {
			/* The porcess has finish it job */
			printf("\tCPU %d: Processed %2d has finished\n",
				id ,proc->pid);
    remove_proc(proc);

    if (syscall_unregister_process(proc) != 0) {
        fprintf(stderr, "[ERROR] Cannot unregister PID %u\n", proc->pid);
        exit(EXIT_FAILURE);
    }

    if (free_pcb_memph(proc) != 0)
{
    fprintf(stderr,
            "[ERROR] Failed to release memory for process %u\n",
            proc->pid);
    atomic_store(&instruction_failed, 1);

    /* Fail safely: PCB may still be referenced by DMA or Memory. */
    exit(EXIT_FAILURE);
}

    /* Free PCB-owned allocations only after memory cleanup succeeds. */
#ifdef MM_PAGING
    free(proc->mm);
    proc->mm = NULL;
#endif

    if (proc->code != NULL) {
        free(proc->code->text);
        free(proc->code);
        proc->code = NULL;
    }

    free(proc->page_table);
    proc->page_table = NULL;

     pthread_mutex_lock(&lifecycle_lock);

     live_processes--;

      pthread_mutex_unlock(&lifecycle_lock);

      free(proc);
			proc = get_proc();
			time_left = 0;
		}else if (time_left == 0) {
			/* The process has done its job in current time slot */
			printf("\tCPU %d: Put process %2d to run queue\n",
				id, proc->pid);
			put_proc(proc);
			proc = get_proc();
		}
		
		/* Recheck process status after loading new process */
		if (proc == NULL) {
         if (os_can_stop_cpu()) {
        printf("\tCPU %d stopped\n", id);
        break;
    }

           next_slot(timer_id);
            continue;
}        else if (time_left == 0) {
			printf("\tCPU %d: Dispatched process %2d\n",
				id, proc->pid);
			time_left = time_slot;
		}
		
		/* Run current process */
        /* Consume completion status when a process resumes */
    int dma_resume_failed = 0;

    pthread_mutex_lock(&dma_state_lock);

    if (proc->dma_state == DMA_PROC_COMPLETED)
{
    dma_resume_failed = (proc->dma_result != 0);
    proc->dma_state = DMA_PROC_IDLE;
}

    pthread_mutex_unlock(&dma_state_lock);

    if (dma_resume_failed)
{
    fprintf(stderr, "CPU %d: DMA failed for process %u\n",
            id, proc->pid);
    atomic_store(&instruction_failed, 1);

    proc->pc = proc->code->size;
    next_slot(timer_id);
    continue;
}
        /* DMA_COMPLETION_PC_GUARD:
     * DMA may complete after the process's final instruction.
     * Allow the existing PCB cleanup branch to run next iteration.
     */
    if (proc->pc == proc->code->size) {
        continue;
    }

    unsigned int executed_pc = proc->pc;

    printf("[TRACE] tick=%lu cpu=%d pid=%u prio=%lu pc=%u left=%d\n",
       (unsigned long)current_time(),
       id,
       (unsigned int)proc->pid,
       (unsigned long)proc->prio,
       executed_pc,
       time_left);

    int run_result = run(proc);

    printf("[EXEC] PID=%u PC=%u result=%d\n",
           proc->pid, executed_pc, run_result);

    if (run_result != 0) {
        fprintf(stderr,
                "[ERROR] CPU %d PID %u PC %u result=%d\n",
                id, proc->pid, executed_pc, run_result);
        atomic_store(&instruction_failed, 1);
    }

/* Check if the process submitted an asynchronous DMA request */
    int dma_wait = 0;
    int dma_failed = 0;

    pthread_mutex_lock(&dma_state_lock);

    if (proc->dma_state == DMA_PROC_SUBMITTED)
{
    /* DMA is still running: yield the CPU */
    remove_proc(proc);
    proc->dma_state = DMA_PROC_WAITING;
    dma_wait = 1;
}
   else if (proc->dma_state == DMA_PROC_COMPLETED)
{
    /* DMA finished before the CPU could yield */
    dma_failed = (proc->dma_result != 0);
    proc->dma_state = DMA_PROC_IDLE;
}

   pthread_mutex_unlock(&dma_state_lock);

    if (dma_failed)
{
    fprintf(stderr, "CPU %d: DMA failed for process %u\n",
            id, proc->pid);
    atomic_store(&instruction_failed, 1);
    proc->pc = proc->code->size;
}

    if (dma_wait)
{
    /* Worker will return this process to the ready queue */
    proc = NULL;
    time_left = 0;
}
   else
{
    time_left--;
}

   next_slot(timer_id);
		
		
	}
	detach_event(timer_id);
	pthread_exit(NULL);
}


/* Execute and verify one physical DMA segment */
static int dma_execute_segment(
    uint64_t source,
    uint64_t destination,
    uint64_t length)
{
    if (os.mram == NULL ||
        os.mram->storage == NULL ||
        os.mram->maxsz <= 0 ||
        length == 0)
    {
        return -1;
    }

    uint8_t *ram = (uint8_t *)os.mram->storage;
    uint64_t ram_size = (uint64_t)os.mram->maxsz;

    /* Check physical RAM boundaries */
    if (source >= ram_size ||
        destination >= ram_size ||
        length > ram_size - source ||
        length > ram_size - destination ||
        length > SIZE_MAX)
    {
        fprintf(stderr,
                "[DMA] Invalid physical memory range\n");
        return -1;
    }

    size_t len = (size_t)length;

    /* Save source data before DMA starts */
    uint8_t *expected = malloc(len);

    if (expected == NULL)
        return -1;

    memcpy(expected, ram + source, len);

    /* Actual hardware DMA execution */
    int result = dpi_rtl_dma_copy(
        source,
        destination,
        length
    );

    if (result != 0)
    {
        fprintf(stderr,
                "[DMA] RTL transfer failed\n");
        free(expected);
        return -1;
    }

    /* Verify destination data */
    if (memcmp(expected, ram + destination, len) != 0)
    {
        fprintf(stderr,
                "[DMA VERIFY] FAIL: Data mismatch\n");
        free(expected);
        return -1;
    }

    printf("[DMA VERIFY] PASS: %zu bytes\n", len);
printf("[DMA SEGMENT] len=%zu SRC[0]=%02X DST[0]=%02X\n",
       len,
       (unsigned)expected[0],
       (unsigned)ram[destination]);
    /* Print sample values for the 4-byte testcase */
    if (len == 4)
    {
        printf("[DMA DATA] SRC: %02X %02X %02X %02X\n",
               expected[0], expected[1],
               expected[2], expected[3]);

        printf("[DMA DATA] DST: %02X %02X %02X %02X\n",
               ram[destination],
               ram[destination + 1],
               ram[destination + 2],
               ram[destination + 3]);
    }

    free(expected);
    return 0;
}


static void *co_processor(void *arg)
{
    (void)arg;

    /* TODO: Initialize the internal Verilator RTL simulation.
     * This is necessary to ensure that the RTL simulation
     * is ready for DPI calls.
     */
    /* RTL was initialized by main before threads started. */

    while (1)
    {
        /* Wait for the next logical DMA request */
        struct dma_request_t *req =
            dma_wait_dequeue(&dma_queue);

        if (req == NULL)
            break;

        int result = 0;

        if (req->segments == NULL ||
            req->segment_count == 0)
        {
            result = -1;
        }
        else
        {
            /* Execute all physical segments */
            for (size_t i = 0;
                 i < req->segment_count;
                 i++)
            {
                const struct dma_segment_t *seg =
                    &req->segments[i];

                result = dma_execute_segment(
                    seg->source,
                    seg->destination,
                    seg->length
                );

                if (result != 0)
                {
                    fprintf(stderr,
                            "[DMA] Segment %zu/%zu failed\n",
                            i + 1,
                            req->segment_count);
                    break;
                }
            }
        }

        /* Release pinned frames before waking the process */
        if (req->frames_pinned)
        {
            if (libmem_dma_unpin_segments(
                    os.mram,
                    req->segments,
                    req->segment_count) != 0)
            {
                fprintf(stderr,
                        "[DMA] Failed to release pinned frames\n");
                result = -1;
            }
        }

        if (result == 0)
        {
            printf("DMA request completed\n");
        }
        else
        {
            printf("DMA request failed\n");
        }

        /* TODO: DMA completion callback integration.
         * Notify Scheduler only after all segments finish.
         */
        dma_request_completed(req->caller, result);

        /* Release dynamically allocated request data */
        free(req->segments);
        free(req);
    }

    return NULL;
}


static void * ld_routine(void * args) {
#ifdef MM_PAGING
	struct memphy_struct* mram = ((struct mmpaging_ld_args *)args)->mram;
	struct memphy_struct** mswp = ((struct mmpaging_ld_args *)args)->mswp;
	struct memphy_struct* active_mswp = ((struct mmpaging_ld_args *)args)->active_mswp;
	struct timer_id_t * timer_id = ((struct mmpaging_ld_args *)args)->timer_id;
#else
	struct timer_id_t * timer_id = (struct timer_id_t*)args;
#endif
	int i = 0;
  /* TODO init kernel page table directory */
#ifdef MM64
	os.krnl_pgd = (addr_t*)malloc(PAGING64_MAX_PGN * sizeof(addr_t));
	os.krnl_p4d = NULL;
	os.krnl_pud = NULL;
	os.krnl_pmd = NULL;
	os.krnl_pt = NULL;
#else
	os.krnl_pgd = (uint32_t*)malloc(PAGING_MAX_PGN * sizeof(uint32_t));
#endif
	i=0;
	printf("ld_routine\n");
	os.mram = mram;
	os.mswp = mswp;
	os.active_mswp = active_mswp;
	os.mm = (struct mm_struct*)malloc(sizeof(struct mm_struct));
	init_mm(os.mm, NULL);
	while (i < num_processes) {
		struct pcb_t * proc = load(ld_processes.path[i]);
		proc->krnl = &os;
		/* Initialize DMA state for the loaded process */
    proc->dma_state = DMA_PROC_IDLE;
    proc->dma_result = 0;

#ifdef MLQ_SCHED
	proc->prio = ld_processes.prio[i];
#endif
	while (current_time() < ld_processes.start_time[i]) {
		next_slot(timer_id);
	}
#ifdef MM_PAGING
	proc->mm = (struct mm_struct*)malloc(sizeof(struct mm_struct));
	init_mm(proc->mm, proc);
#endif
		printf("\tLoaded a process at %s, PID: %d PRIO: %ld\n",
			ld_processes.path[i], proc->pid, ld_processes.prio[i]);
		    if (syscall_register_process(proc) != 0) {
		        fprintf(stderr, "[ERROR] Cannot register PID %u\n", proc->pid);
		        exit(EXIT_FAILURE);
		    }

		    pthread_mutex_lock(&lifecycle_lock);
            live_processes++;
            pthread_mutex_unlock(&lifecycle_lock);
            add_proc(proc);
		free(ld_processes.path[i]);
		i++;
		next_slot(timer_id);
	}
	free(ld_processes.path);
	free(ld_processes.start_time);
	pthread_mutex_lock(&lifecycle_lock);
    done = 1;
    pthread_mutex_unlock(&lifecycle_lock);
	detach_event(timer_id);
	pthread_exit(NULL);
}

static void read_config(const char * path) {
	FILE * file;
	if ((file = fopen(path, "r")) == NULL) {
		printf("Cannot find configure file at %s\n", path);
		exit(1);
	}
	fscanf(file, "%d %d %d\n", &time_slot, &num_cpus, &num_processes);
	ld_processes.path = (char**)malloc(sizeof(char*) * num_processes);
	ld_processes.start_time = (unsigned long*)
		malloc(sizeof(unsigned long) * num_processes);
#ifdef MM_PAGING
	int sit;
#ifdef MM_FIXED_MEMSZ
	/* We provide here a back compatible with legacy OS simulatiom config file
         * In which, it have no addition config line for Mema, keep only one line
	 * for legacy info 
         *  [time slice] [N = Number of CPU] [M = Number of Processes to be run]
         */
        memramsz  =  0x100000000;
        memswpsz[0] = 0x1000000;
	for(sit = 1; sit < PAGING_MAX_MMSWP; sit++)
		memswpsz[sit] = 0;
#else
	/* Read input config of memory size: MEMRAM and upto 4 MEMSWP (mem swap)
	 * Format: (size=0 result non-used memswap, must have RAM and at least 1 SWAP)
	 *        MEM_RAM_SZ MEM_SWP0_SZ MEM_SWP1_SZ MEM_SWP2_SZ MEM_SWP3_SZ
	*/
	fscanf(file, FORMAT_ARG "\n", &memramsz);
	for(sit = 0; sit < PAGING_MAX_MMSWP; sit++)
		fscanf(file, FORMAT_ARG, &(memswpsz[sit])); 

       fscanf(file, "\n"); /* Final character */
#endif
#endif

#ifdef MLQ_SCHED
	ld_processes.prio = (unsigned long*)
		malloc(sizeof(unsigned long) * num_processes);
#endif
	int i;
	for (i = 0; i < num_processes; i++) {
		ld_processes.path[i] = (char*)malloc(sizeof(char) * 100);
		ld_processes.path[i][0] = '\0';
		strcat(ld_processes.path[i], "input/proc/");
		char proc[100];
#ifdef MLQ_SCHED
		fscanf(file, "%lu %s %lu\n", &ld_processes.start_time[i], proc, &ld_processes.prio[i]);
#else
		fscanf(file, "%lu %s\n", &ld_processes.start_time[i], proc);
#endif
		strcat(ld_processes.path[i], proc);
	}
}

int main(int argc, char * argv[]) {
	/* Read config */
	if (argc != 2) {
		printf("Usage: os [path to configure file]\n");
		return 1;
	}
	char path[100];
	path[0] = '\0';
	strcat(path, "input/");
	strcat(path, argv[1]);
	read_config(path);

    /* Initialize DMA RTL before any worker or CPU can submit requests. */
    if (rtl_dma_init_simulation() != 0) {
        fprintf(stderr, "[ERROR] DMA RTL initialization failed\n");
        return EXIT_FAILURE;
    }


	pthread_t * cpu = (pthread_t*)malloc(num_cpus * sizeof(pthread_t));
	pthread_t * dma = (pthread_t*)malloc(sizeof(pthread_t));
	struct cpu_args * args =
		(struct cpu_args*)malloc(sizeof(struct cpu_args) * num_cpus);
	pthread_t ld;
	
	/* Init timer */
	int i;
	for (i = 0; i < num_cpus; i++) {
		args[i].timer_id = attach_event();
		args[i].id = i;
	}
	struct timer_id_t * ld_event = attach_event();
	start_timer();

#ifdef MM_PAGING
	/* Init all MEMPHY include 1 MEMRAM and n of MEMSWP */
	int rdmflag = 1; /* By default memphy is RANDOM ACCESS MEMORY */

	struct memphy_struct mram;
	struct memphy_struct mswp[PAGING_MAX_MMSWP];
    struct memphy_struct *mswp_ptrs[PAGING_MAX_MMSWP];
	/* Create MEM RAM */
    if (init_memphy(&mram, memramsz, rdmflag) != 0) {
    fprintf(stderr, "Failed to initialize main RAM\n");
    return 1;
}

/* Attach Simple OS physical RAM to DMA System Bus */
    if (sysbus_attach_ram(mram.storage, (size_t)mram.maxsz) != 0) {
    fprintf(stderr, "Failed to attach RAM to DMA System Bus\n");
    return 1;
}

        /* Create all MEM SWAP */ 
	int sit;
for (sit = 0; sit < PAGING_MAX_MMSWP; sit++)
{
    init_memphy(&mswp[sit], memswpsz[sit], rdmflag);
    mswp_ptrs[sit] = &mswp[sit];
}
	/* In Paging mode, it needs passing the system mem to each PCB through loader*/
	struct mmpaging_ld_args *mm_ld_args = (struct mmpaging_ld_args*)malloc(sizeof(struct mmpaging_ld_args));

	mm_ld_args->timer_id = ld_event;
	mm_ld_args->mram = (struct memphy_struct *) &mram;
	mm_ld_args->mswp = mswp_ptrs;
	mm_ld_args->active_mswp = (struct memphy_struct *) &mswp[0];
        mm_ld_args->active_mswp_id = 0;


#endif

	/* Init scheduler */
	/* Initialize DMA request queue */
if (dma_queue_init(&dma_queue) != 0) {
    fprintf(stderr, "Failed to initialize DMA queue\n");
    return 1;
}
	init_scheduler();

	/* Run CPU and loader */
#ifdef MM_PAGING
	pthread_create(&ld, NULL, ld_routine, (void*)mm_ld_args);
#else
	pthread_create(&ld, NULL, ld_routine, (void*)ld_event);
#endif
	for (i = 0; i < num_cpus; i++) {
		pthread_create(&cpu[i], NULL,
			cpu_routine, (void*)&args[i]);
	}

	/* Run co-processor */
	pthread_create(dma, NULL, co_processor, NULL);

	/* Wait for CPU and loader finishing */
	for (i = 0; i < num_cpus; i++) {
		pthread_join(cpu[i], NULL);
	}
	pthread_join(ld, NULL);
	//
	dma_queue_stop(&dma_queue);
    pthread_join(*dma, NULL); 
//    /* Release DMA simulation resources */
    rtl_dma_cleanup_simulation();
	/* Detach Simple OS RAM from DMA System Bus */
    sysbus_detach_ram();
//
    /* Release DMA queue synchronization resources */
    pthread_cond_destroy(&dma_queue.not_empty);
    pthread_mutex_destroy(&dma_queue.mutex);    
	/* Stop timer */
	stop_timer();

	return atomic_load(&instruction_failed) ? EXIT_FAILURE : EXIT_SUCCESS;

}



