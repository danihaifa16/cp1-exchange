/* Tests for queue.c: FIFO order, wrap-around, blocking when full/empty,
 * close semantics, and many producers + one consumer (run under TSan). */
#include <stdatomic.h>
#include <stdint.h>
#include <string.h>
#include <unistd.h>

#include "queue.h"
#include "test.h"

/* Items come out in the order they went in, also after wrapping around. */
static void test_fifo_and_wraparound(void) {
    Queue q;
    CHECK_EQ(queue_init(&q, 3, sizeof(int)), 0);
    int out;
    for (int round = 0; round < 5; round++) { /* 5 rounds of 2 forces wrapping */
        int a = round * 10, b = round * 10 + 1;
        CHECK(queue_push(&q, &a));
        CHECK(queue_push(&q, &b));
        CHECK_EQ(queue_size(&q), 2);
        CHECK(queue_pop(&q, &out));
        CHECK_EQ(out, a);
        CHECK(queue_pop(&q, &out));
        CHECK_EQ(out, b);
    }
    CHECK_EQ(queue_size(&q), 0);
    queue_destroy(&q);
}

/* Bad arguments are refused. */
static void test_init_errors(void) {
    Queue q;
    CHECK_EQ(queue_init(&q, 0, 4), -1);
    CHECK_EQ(queue_init(&q, 4, 0), -1);
    CHECK_EQ(queue_init(NULL, 4, 4), -1);
}

/* Items are copied by value: a struct survives the trip intact. */
typedef struct {
    int a;
    char name[16];
    double d;
} Thing;

static void test_struct_items(void) {
    Queue q;
    queue_init(&q, 2, sizeof(Thing));
    Thing in = {7, "hello", 2.5}, out;
    queue_push(&q, &in);
    memset(&in, 0, sizeof in); /* changing the original must not matter */
    queue_pop(&q, &out);
    CHECK_EQ(out.a, 7);
    CHECK(strcmp(out.name, "hello") == 0);
    CHECK(out.d == 2.5);
    queue_destroy(&q);
}

/* ---- blocking behaviour -------------------------------------------- */

static atomic_int g_pushed_flag;

/* Thread that pushes into a full queue: must block until main pops. */
static void *push_one(void *arg) {
    Queue *q = arg;
    int v = 99;
    queue_push(q, &v);
    atomic_store(&g_pushed_flag, 1);
    return NULL;
}

static void test_push_blocks_when_full(void) {
    Queue q;
    queue_init(&q, 1, sizeof(int));
    int v = 1, out;
    queue_push(&q, &v); /* now full */
    atomic_store(&g_pushed_flag, 0);
    pthread_t t;
    pthread_create(&t, NULL, push_one, &q);
    usleep(100 * 1000); /* give the thread time to (wrongly) get through */
    CHECK_EQ(atomic_load(&g_pushed_flag), 0); /* still blocked */
    queue_pop(&q, &out);                      /* make room */
    pthread_join(t, NULL);
    CHECK_EQ(atomic_load(&g_pushed_flag), 1);
    queue_pop(&q, &out);
    CHECK_EQ(out, 99);
    queue_destroy(&q);
}

/* Thread that pops from an empty queue: must block until something arrives. */
static void *pop_one(void *arg) {
    Queue *q = arg;
    int v = -1;
    bool ok = queue_pop(q, &v);
    return (void *)(intptr_t)(ok ? v : -1000);
}

static void test_pop_blocks_when_empty(void) {
    Queue q;
    queue_init(&q, 4, sizeof(int));
    pthread_t t;
    pthread_create(&t, NULL, pop_one, &q);
    usleep(50 * 1000);
    int v = 5;
    queue_push(&q, &v);
    void *ret;
    pthread_join(t, &ret);
    CHECK_EQ((intptr_t)ret, 5);
    queue_destroy(&q);
}

/* close() wakes a blocked consumer, which then gets false. */
static void test_close_wakes_consumer(void) {
    Queue q;
    queue_init(&q, 4, sizeof(int));
    pthread_t t;
    pthread_create(&t, NULL, pop_one, &q);
    usleep(50 * 1000);
    queue_close(&q);
    void *ret;
    pthread_join(t, &ret);
    CHECK_EQ((intptr_t)ret, -1000);
    queue_destroy(&q);
}

/* close() wakes a blocked producer, whose push then fails. */
static void *push_expect_fail(void *arg) {
    Queue *q = arg;
    int v = 1;
    return (void *)(intptr_t)queue_push(q, &v);
}

static void test_close_wakes_producer(void) {
    Queue q;
    queue_init(&q, 1, sizeof(int));
    int v = 0;
    queue_push(&q, &v);
    pthread_t t;
    pthread_create(&t, NULL, push_expect_fail, &q);
    usleep(50 * 1000);
    queue_close(&q);
    void *ret;
    pthread_join(t, &ret);
    CHECK_EQ((intptr_t)ret, 0); /* push returned false */
    queue_destroy(&q);
}

/* After close, leftover items can still be drained, then pop returns false. */
static void test_close_drains(void) {
    Queue q;
    queue_init(&q, 4, sizeof(int));
    int a = 1, b = 2, out;
    queue_push(&q, &a);
    queue_push(&q, &b);
    queue_close(&q);
    CHECK(!queue_push(&q, &a));
    CHECK(queue_pop(&q, &out));
    CHECK_EQ(out, 1);
    CHECK(queue_pop(&q, &out));
    CHECK_EQ(out, 2);
    CHECK(!queue_pop(&q, &out));
    queue_destroy(&q);
}

/* ---- many producers, one consumer ----------------------------------- */

enum { PRODUCERS = 8, PER_PRODUCER = 20000 };

typedef struct {
    int producer;
    int seq;
} Item;

typedef struct {
    Queue *q;
    int id;
} ProducerArg;

static void *producer(void *arg) {
    ProducerArg *pa = arg;
    for (int i = 0; i < PER_PRODUCER; i++) {
        Item it = {pa->id, i};
        queue_push(pa->q, &it);
    }
    return NULL;
}

/* Small capacity so producers block often. The consumer checks that
 * nothing is lost or duplicated and that each producer's items stay in order. */
static void test_many_producers_one_consumer(void) {
    Queue q;
    queue_init(&q, 16, sizeof(Item));
    pthread_t th[PRODUCERS];
    ProducerArg args[PRODUCERS];
    for (int i = 0; i < PRODUCERS; i++) {
        args[i] = (ProducerArg){&q, i};
        pthread_create(&th[i], NULL, producer, &args[i]);
    }
    int next_seq[PRODUCERS] = {0};
    int in_order = 1;
    for (int n = 0; n < PRODUCERS * PER_PRODUCER; n++) {
        Item it;
        queue_pop(&q, &it);
        if (it.seq != next_seq[it.producer]) {
            in_order = 0;
        }
        next_seq[it.producer] = it.seq + 1;
    }
    for (int i = 0; i < PRODUCERS; i++) {
        pthread_join(th[i], NULL);
        CHECK_EQ(next_seq[i], PER_PRODUCER);
    }
    CHECK(in_order);
    CHECK_EQ(queue_size(&q), 0);
    queue_destroy(&q);
}

int main(void) {
    RUN(test_fifo_and_wraparound);
    RUN(test_init_errors);
    RUN(test_struct_items);
    RUN(test_push_blocks_when_full);
    RUN(test_pop_blocks_when_empty);
    RUN(test_close_wakes_consumer);
    RUN(test_close_wakes_producer);
    RUN(test_close_drains);
    RUN(test_many_producers_one_consumer);
    return TEST_SUMMARY();
}
