#include <stdio.h>
#include <stdlib.h>
#include "queue.h"

int empty(struct queue_t *q)
{
        if (q == NULL)
                return 1;
        return (q->size == 0);
}

void enqueue(struct queue_t *q, struct pcb_t *proc)
{
        if (q == NULL || q -> size >= MAX_QUEUE_SIZE || q-> size < 0 || proc == NULL) {
                return;
        }

        q->proc[q->size++] = proc; 
}

struct pcb_t *dequeue(struct queue_t *q)
{
         //Dung fifo
        if (q == NULL || q->size <= 0 || q->size > MAX_QUEUE_SIZE) return NULL; 

        struct pcb_t *curr_proc = q->proc[0]; //lay process dau tien ra 

        if (curr_proc == NULL) return NULL;
        
        //dich cai proc len truoc 
        for (int i = 1; i < q->size; i++) {
                q->proc[i-1] = q->proc[i];
        }
        q->proc[--q->size] = NULL;

        return curr_proc;
}

struct pcb_t *purgequeue(struct queue_t *q, struct pcb_t *proc)
{
        if (q == NULL || q -> size <= 0 || proc == NULL || q->size > MAX_QUEUE_SIZE) {
                return NULL;
        }

        int pos = -1;
        for (int i = 0; i < q->size; i++) {
                if (q->proc[i] == proc) {
                        pos = i;
                        break;
                }
        }
        if (pos == -1) return NULL;
        for (int i = pos+1; i < q->size; i++) {
                q->proc[i-1] = q->proc[i];
        }
        q->proc[--q->size] = NULL;
        return proc;
}
