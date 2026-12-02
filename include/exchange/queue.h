/* queue.h — a bounded, blocking, thread-safe FIFO queue (Session 17).
 *
 * CONTRACT: do not change this file.
 *
 * Items are copied in and out by value (item_size bytes each), so the
 * queue never holds pointers into a thread's stack.
 */
#ifndef EXCHANGE_QUEUE_H
#define EXCHANGE_QUEUE_H

#include <stddef.h>

typedef struct Queue Queue; /* opaque: defined in src/queue.c */

/* NULL if capacity or item_size is 0, or out of memory. */
Queue *queue_create(size_t capacity, size_t item_size);

/* Only once no thread is using the queue any more. NULL does nothing. */
void queue_destroy(Queue *q);

/* Copy *item in. BLOCKS while the queue is full.
 * 0 on success; -1 if the queue is (or becomes) closed. */
int queue_push(Queue *q, const void *item);

/* Copy the oldest item into *out. BLOCKS while the queue is empty.
 * 0 on success; -1 once the queue is closed AND empty. Items pushed before
 * queue_close are still delivered. */
int queue_pop(Queue *q, void *out);

/* No more pushes. Wakes every thread blocked in push or pop. */
void queue_close(Queue *q);

/* Number of items currently queued. */
size_t queue_size(Queue *q);

#endif /* EXCHANGE_QUEUE_H */
