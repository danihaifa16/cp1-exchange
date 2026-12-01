/*
 * queue.h - a bounded, blocking, thread-safe FIFO queue.
 *
 * Many producers, one consumer (but it is safe for many consumers too).
 * Items are copied in and out by value (memcpy of item_size bytes), so the
 * same queue code works for any struct.
 *
 * Built from one mutex and two condition variables. This is NOT the
 * lock-free ring buffer of stretch goal X5.
 */
#ifndef CP1_QUEUE_H
#define CP1_QUEUE_H

#include <pthread.h>
#include <stdbool.h>
#include <stddef.h>

typedef struct {
    unsigned char *items;     /* capacity * item_size bytes, used as a circle */
    size_t item_size;         /* size of one item in bytes */
    size_t capacity;          /* max number of items */
    size_t head;              /* index of the oldest item (next to pop) */
    size_t count;             /* how many items are in the queue now */
    bool closed;              /* set by queue_close(); no more pushes */
    pthread_mutex_t lock;     /* protects every field above */
    pthread_cond_t not_full;  /* signalled when count drops below capacity */
    pthread_cond_t not_empty; /* signalled when count rises above 0 */
} Queue;

/* Prepare an empty queue. Returns 0 on success, -1 on bad arguments or no memory. */
int queue_init(Queue *q, size_t capacity, size_t item_size);

/* Free the queue's memory. No thread may be using it any more. */
void queue_destroy(Queue *q);

/* Copy *item into the queue. Blocks while the queue is full.
 * Returns true if pushed, false if the queue is (or became) closed. */
bool queue_push(Queue *q, const void *item);

/* Copy the oldest item into *item and remove it. Blocks while the queue is empty.
 * Returns true if an item was popped, false if the queue is closed AND empty. */
bool queue_pop(Queue *q, void *item);

/* Close the queue: wake every waiting thread, make future pushes fail.
 * Items already inside can still be popped. */
void queue_close(Queue *q);

/* Number of items in the queue right now (for tests and statistics). */
size_t queue_size(Queue *q);

#endif /* CP1_QUEUE_H */
