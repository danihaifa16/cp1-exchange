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
#include "queue.h"

#include <stdlib.h>
#include <string.h>

/* Allocate storage and create the mutex and condvars. */
int queue_init(Queue *q, size_t capacity, size_t item_size) {
    if (q == NULL || capacity == 0 || item_size == 0) {
        return -1;
    }
    q->items = malloc(capacity * item_size);
    if (q->items == NULL) {
        return -1;
    }
    q->item_size = item_size;
    q->capacity = capacity;
    q->head = 0;
    q->count = 0;
    q->closed = false;
    pthread_mutex_init(&q->lock, NULL);
    pthread_cond_init(&q->not_full, NULL);
    pthread_cond_init(&q->not_empty, NULL);
    return 0;
}

/* Destroy the sync objects and free the storage. */
void queue_destroy(Queue *q) {
    pthread_cond_destroy(&q->not_empty);
    pthread_cond_destroy(&q->not_full);
    pthread_mutex_destroy(&q->lock);
    free(q->items);
    q->items = NULL;
}

/* Add one item at the back. Sleeps on not_full while the queue is full. */
bool queue_push(Queue *q, const void *item) {
    pthread_mutex_lock(&q->lock);
    /* `while`, not `if`: after waking up we must re-check, because the
     * wake-up may be spurious or another producer may have filled the slot. */
    while (q->count == q->capacity && !q->closed) {
        pthread_cond_wait(&q->not_full, &q->lock);
    }
    if (q->closed) {
        pthread_mutex_unlock(&q->lock);
        return false;
    }
    /* The back of the circle is `count` places after the head. */
    size_t tail = (q->head + q->count) % q->capacity;
    memcpy(q->items + tail * q->item_size, item, q->item_size);
    q->count++;
    pthread_cond_signal(&q->not_empty); /* a consumer may be waiting */
    pthread_mutex_unlock(&q->lock);
    return true;
}

/* Take the oldest item from the front. Sleeps on not_empty while empty. */
bool queue_pop(Queue *q, void *item) {
    pthread_mutex_lock(&q->lock);
    while (q->count == 0 && !q->closed) {
        pthread_cond_wait(&q->not_empty, &q->lock);
    }
    if (q->count == 0) {
        /* Only possible when closed: nothing left, tell the consumer to stop. */
        pthread_mutex_unlock(&q->lock);
        return false;
    }
    memcpy(item, q->items + q->head * q->item_size, q->item_size);
    q->head = (q->head + 1) % q->capacity; /* wrap around at the end */
    q->count--;
    pthread_cond_signal(&q->not_full); /* a producer may be waiting */
    pthread_mutex_unlock(&q->lock);
    return true;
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
