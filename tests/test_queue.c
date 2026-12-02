/* test_queue.c — public tests for the blocking queue.
 *
 * Run these under ThreadSanitizer too:
 *     cmake -S . -B build-tsan -DCP1_SANITIZE=thread && cmake --build build-tsan
 *     ctest --test-dir build-tsan --output-on-failure
 */
#include "cp1_test.h"
#include "exchange/queue.h"

#include <pthread.h>
#include <time.h>
#include <unistd.h>

static void sleep_ms(long ms)
{
    struct timespec ts = {ms / 1000, (ms % 1000) * 1000000L};
    nanosleep(&ts, NULL);
}

static void test_create_rejects_zero(void)
{
    CHECK(queue_create(0, sizeof(int)) == NULL);
    CHECK(queue_create(4, 0) == NULL);
    queue_destroy(NULL);
}

static void test_fifo_and_wraparound(void)
{
    Queue *q = queue_create(3, sizeof(int));
    CHECK(q != NULL);
    if (q == NULL) return;
    int next_in = 0, next_out = 0, v;
    for (int round = 0; round < 10; round++) { /* goes round the ring several times */
        while (queue_size(q) < 3) {
            CHECK(queue_push(q, &next_in) == 0);
            next_in++;
        }
        for (int k = 0; k < 2; k++) {
            CHECK(queue_pop(q, &v) == 0);
            CHECK(v == next_out);
            next_out++;
        }
    }
    CHECK(queue_size(q) == 1);
    queue_destroy(q);
}

typedef struct {
    double price;
    char   tag[13];
} Wide; /* items are not always ints */

static void test_item_size_respected(void)
{
    Queue *q = queue_create(2, sizeof(Wide));
    if (q == NULL) return;
    Wide a = {1.5, "first"}, b = {2.5, "second"}, out;
    queue_push(q, &a);
    queue_push(q, &b);
    CHECK(queue_pop(q, &out) == 0 && out.price == 1.5 && out.tag[0] == 'f');
    CHECK(queue_pop(q, &out) == 0 && out.price == 2.5 && out.tag[0] == 's');
    queue_destroy(q);
}

static void test_close_drains_then_fails(void)
{
    Queue *q = queue_create(4, sizeof(int));
    if (q == NULL) return;
    int one = 1, two = 2, v = 0;
    queue_push(q, &one);
    queue_push(q, &two);
    queue_close(q);
    CHECK(queue_push(q, &one) == -1);
    CHECK(queue_pop(q, &v) == 0 && v == 1);
    CHECK(queue_pop(q, &v) == 0 && v == 2);
    CHECK(queue_pop(q, &v) == -1);
    queue_destroy(q);
}

static void *pop_one(void *arg)
{
    Queue *q = arg;
    int    v;
    return (void *)(long)queue_pop(q, &v);
}

static void test_close_wakes_blocked_consumer(void)
{
    Queue *q = queue_create(4, sizeof(int));
    if (q == NULL) return;
    pthread_t t;
    pthread_create(&t, NULL, pop_one, q);
    sleep_ms(50); /* let it block on the empty queue */
    queue_close(q);
    void *r;
    pthread_join(t, &r);
    CHECK((long)r == -1);
    queue_destroy(q);
}

#define PRODUCERS 4
#define CONSUMERS 3
#define PER_PRODUCER 20000

typedef struct {
    Queue    *q;
    long long sum;
    long      count;
} Worker;

static void *produce(void *arg)
{
    Worker *w = arg;
    for (int i = 1; i <= PER_PRODUCER; i++) queue_push(w->q, &i);
    return NULL;
}

static void *consume(void *arg)
{
    Worker *w = arg;
    int     v;
    while (queue_pop(w->q, &v) == 0) {
        w->sum += v;
        w->count++;
    }
    return NULL;
}

static void test_many_producers_many_consumers(void)
{
    Queue *q = queue_create(8, sizeof(int)); /* small: producers block often */
    if (q == NULL) return;
    pthread_t pt[PRODUCERS], ct[CONSUMERS];
    Worker    pw[PRODUCERS], cw[CONSUMERS];
    for (int i = 0; i < CONSUMERS; i++) {
        cw[i] = (Worker){q, 0, 0};
        pthread_create(&ct[i], NULL, consume, &cw[i]);
    }
    for (int i = 0; i < PRODUCERS; i++) {
        pw[i] = (Worker){q, 0, 0};
        pthread_create(&pt[i], NULL, produce, &pw[i]);
    }
    for (int i = 0; i < PRODUCERS; i++) pthread_join(pt[i], NULL);
    queue_close(q);
    long long sum   = 0;
    long      count = 0;
    for (int i = 0; i < CONSUMERS; i++) {
        pthread_join(ct[i], NULL);
        sum += cw[i].sum;
        count += cw[i].count;
    }
    CHECK(count == (long)PRODUCERS * PER_PRODUCER);
    CHECK(sum == (long long)PRODUCERS * PER_PRODUCER * (PER_PRODUCER + 1) / 2);
    queue_destroy(q);
}

int main(void)
{
    alarm(20); /* a deadlock is a failure, not a hang */
    test_create_rejects_zero();
    test_fifo_and_wraparound();
    test_item_size_respected();
    test_close_drains_then_fails();
    test_close_wakes_blocked_consumer();
    test_many_producers_many_consumers();
    return CP1_TEST_REPORT();
}
