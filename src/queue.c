/*
 * queue.c - bounded blocking FIFO with a mutex and two condition variables.
 *
 * The rule for every function that touches the fields:
 *   1. lock the mutex
 *   2. while the condition we need is false: wait on the matching condvar
 *      (pthread_cond_wait unlocks the mutex while sleeping and locks it
 *       again before returning)
 *   3. change the fields
 *   4. signal the *other* condvar, because we may have made it true
 *   5. unlock
 */
#include "exchange/queue.h"

#include <pthread.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

/* Opaque in queue.h: only this file sees the fields. */
struct Queue {
    unsigned char *items;     /* capacity * item_size bytes, used as a circle */
    size_t item_size;         /* size of one item in bytes */
    size_t capacity;          /* max number of items */
    size_t head;              /* index of the oldest item (next to pop) */
    size_t count;             /* how many items are in the queue now */
    bool closed;              /* set by queue_close(); no more pushes */
    pthread_mutex_t lock;     /* protects every field above */
    pthread_cond_t not_full;  /* signalled when count drops below capacity */
    pthread_cond_t not_empty; /* signalled when count rises above 0 */
};

/* Allocate the queue and its storage, create the mutex and condvars.
 * NULL if capacity or item_size is 0, or out of memory. */
Queue *queue_create(size_t capacity, size_t item_size) {
    if (capacity == 0 || item_size == 0 || capacity > SIZE_MAX / item_size) {
        return NULL; /* the last test: capacity * item_size would overflow */
    }
    Queue *q = malloc(sizeof *q);
    if (q == NULL) {
        return NULL;
    }
    q->items = malloc(capacity * item_size);
    if (q->items == NULL) {
        free(q);
        return NULL;
    }
    q->item_size = item_size;
    q->capacity = capacity;
    q->head = 0;
    q->count = 0;
    q->closed = false;
    if (pthread_mutex_init(&q->lock, NULL) != 0) {
        free(q->items);
        free(q);
        return NULL;
    }
    if (pthread_cond_init(&q->not_full, NULL) != 0) {
        pthread_mutex_destroy(&q->lock);
        free(q->items);
        free(q);
        return NULL;
    }
    if (pthread_cond_init(&q->not_empty, NULL) != 0) {
        pthread_cond_destroy(&q->not_full);
        pthread_mutex_destroy(&q->lock);
        free(q->items);
        free(q);
        return NULL;
    }
    return q;
}

/* Destroy the sync objects and free the storage. */
void queue_destroy(Queue *q) {
    if (q == NULL) {
        return;
    }
    pthread_cond_destroy(&q->not_empty);
    pthread_cond_destroy(&q->not_full);
    pthread_mutex_destroy(&q->lock);
    free(q->items);
    free(q);
}

/* Add one item at the back. Sleeps on not_full while the queue is full.
 * 0, or -1 if the queue is (or becomes) closed. */
int queue_push(Queue *q, const void *item) {
    pthread_mutex_lock(&q->lock);
    /* `while`, not `if`: after waking up we must re-check, because the
     * wake-up may be spurious or another producer may have filled the slot. */
    while (q->count == q->capacity && !q->closed) {
        pthread_cond_wait(&q->not_full, &q->lock);
    }
    if (q->closed) {
        pthread_mutex_unlock(&q->lock);
        return -1;
    }
    /* The back of the circle is `count` places after the head. */
    size_t tail = (q->head + q->count) % q->capacity;
    memcpy(q->items + tail * q->item_size, item, q->item_size);
    q->count++;
    pthread_cond_signal(&q->not_empty); /* a consumer may be waiting */
    pthread_mutex_unlock(&q->lock);
    return 0;
}

/* Take the oldest item from the front. Sleeps on not_empty while empty.
 * 0, or -1 once the queue is closed AND empty. */
int queue_pop(Queue *q, void *item) {
    pthread_mutex_lock(&q->lock);
    while (q->count == 0 && !q->closed) {
        pthread_cond_wait(&q->not_empty, &q->lock);
    }
    if (q->count == 0) {
        /* Only possible when closed: nothing left, tell the consumer to stop. */
        pthread_mutex_unlock(&q->lock);
        return -1;
    }
    memcpy(item, q->items + q->head * q->item_size, q->item_size);
    q->head = (q->head + 1) % q->capacity; /* wrap around at the end */
    q->count--;
    pthread_cond_signal(&q->not_full); /* a producer may be waiting */
    pthread_mutex_unlock(&q->lock);
    return 0;
}

/* Mark closed and wake *all* sleepers (broadcast, not signal),
 * so every blocked push and pop re-checks and sees `closed`. */
void queue_close(Queue *q) {
    pthread_mutex_lock(&q->lock);
    q->closed = true;
    pthread_cond_broadcast(&q->not_full);
    pthread_cond_broadcast(&q->not_empty);
    pthread_mutex_unlock(&q->lock);
}

/* Read count under the lock (reading it without the lock would be a data race). */
size_t queue_size(Queue *q) {
    pthread_mutex_lock(&q->lock);
    size_t n = q->count;
    pthread_mutex_unlock(&q->lock);
    return n;
}
