/*
 * Copyright (C) 2026 pdnguyen of HCMC University of Technology VNU-HCM
 *
 * demacOprx release
 * Source Code License Grant: The authors hereby grant to Licensee
 * personal permission to use and modify the Licensed Source Code
 * for the sole purpose of studying while attending the course CO2018.
 *
 * DMA Interface Header
 */

#ifndef __DMA_H__
#define __DMA_H__

#include <stdint.h>
#include <pthread.h>
#include <stddef.h>
#ifdef __cplusplus
extern "C" {
#endif

/* Forward declaration */
struct pcb_t;
/* DMA request information */

/* One physically contiguous part of a DMA transfer */
struct dma_segment_t {
    uint64_t source;
    uint64_t destination;
    uint64_t length;
};
// excute Asynchorous
struct dma_request_t {
    struct pcb_t *caller;
    uint64_t source;
    uint64_t destination;
    uint64_t length;
    struct dma_request_t *next;
    struct dma_segment_t *segments;
    size_t segment_count;
    int frames_pinned;
};
struct dma_queue_t{
    struct dma_request_t *head;
    struct dma_request_t *tail;
    pthread_mutex_t mutex;
    pthread_cond_t not_empty;
    int stopping;
};
static inline int dma_queue_init(struct dma_queue_t *queue)
{
    queue->head = NULL;
    queue->tail = NULL;
    queue->stopping = 0;
   //khoi tao mutex
    int ret = pthread_mutex_init(&queue->mutex, NULL);
    if (ret != 0) {
        return ret;
    }
   //khoi tao condition variable
    ret = pthread_cond_init(&queue->not_empty, NULL);

    if (ret != 0) {
        pthread_mutex_destroy(&queue->mutex);
    }

    return ret;
}
static inline int dma_enqueue(
    struct dma_queue_t *queue,
    struct dma_request_t *req)
{
    pthread_mutex_lock(&queue->mutex);

    if (queue->stopping) {
        pthread_mutex_unlock(&queue->mutex);
        return -1;
    }

    req->next = NULL;

    if (queue->tail == NULL) {
        queue->head = req;
        queue->tail = req;
    } else {
        queue->tail->next = req;
        queue->tail = req;
    }

    pthread_cond_signal(&queue->not_empty);

    pthread_mutex_unlock(&queue->mutex);

    return 0;
}
static inline struct dma_request_t *dma_dequeue(
    struct dma_queue_t *queue)
{   pthread_mutex_lock(&queue->mutex);
    if (queue->head == NULL) {
        pthread_mutex_unlock(&queue->mutex);
        return NULL;
    }

    struct dma_request_t *req = queue->head;

    queue->head = req->next;

    if (queue->head == NULL) {
        queue->tail = NULL;
    }

    req->next = NULL;
    pthread_mutex_unlock(&queue->mutex);
    return req;
}
static inline struct dma_request_t *dma_wait_dequeue(
    struct dma_queue_t *queue)
{
    pthread_mutex_lock(&queue->mutex);

    while (queue->head == NULL && !queue->stopping) {
        pthread_cond_wait(&queue->not_empty, &queue->mutex);
    }

    if (queue->head == NULL && queue->stopping) {
        pthread_mutex_unlock(&queue->mutex);
        return NULL;
    }

    struct dma_request_t *req = queue->head;

    queue->head = req->next;

    if (queue->head == NULL) {
        queue->tail = NULL;
    }

    req->next = NULL;

    pthread_mutex_unlock(&queue->mutex);

    return req;
}
static inline void dma_queue_stop(struct dma_queue_t *queue)
{
    pthread_mutex_lock(&queue->mutex);

    queue->stopping = 1;

    pthread_cond_broadcast(&queue->not_empty);

    pthread_mutex_unlock(&queue->mutex);
}
/*
 * do_dma - perform DMA function
 * caller: process control block
 * source: source memory address
 * destination: destination memory address
 * length: number of bytes to copy
 */
int do_dma(struct pcb_t *caller, uint64_t source, uint64_t destination, uint64_t length);
int dma_submit(
    struct pcb_t *caller,
    uint64_t source,
    uint64_t destination,
    uint64_t length
);
int dma_submit_segments(
    struct pcb_t *caller,
    const struct dma_segment_t *segments,
    size_t count
);
#ifdef __cplusplus
}
#endif

#endif /* __DMA_H__ */