#include "relay.h"

#include <assert.h>
#include <stdint.h>
#include <stdlib.h>

/* Each index has exactly one writer. Interlocked operations publish payload
   storage before the opposite endpoint observes an index advance. Unsigned
   subtraction keeps occupancy correct across index wraparound. */
typedef struct {
    volatile LONG produced;
    volatile LONG consumed;
    volatile LONG eof;
    size_t reserved;
    size_t exposed;
    unsigned char bytes[PF_RELAY_CAPACITY];
} relay_queue;

struct pf_relay {
    volatile LONG refs;
    volatile LONG error;
    volatile LONG connected;
    HANDLE wake;
    relay_queue queues[2];
};

static volatile LONG live_count;

static uint32_t load_index(volatile LONG *index)
{
    return (uint32_t)InterlockedCompareExchange(index, 0, 0);
}

static relay_queue *queue_of(pf_relay *r, pf_relay_direction d)
{
    assert(d == PF_RELAY_TO_LOCAL || d == PF_RELAY_TO_SSH);
    return &r->queues[d];
}

pf_relay *pf_relay_create(HANDLE wake)
{
    pf_relay *r = calloc(1, sizeof(*r));

    if (r == NULL)
        return NULL;
    if (wake != NULL &&
        !DuplicateHandle(GetCurrentProcess(), wake, GetCurrentProcess(),
                         &r->wake, 0, FALSE, DUPLICATE_SAME_ACCESS)) {
        free(r);
        return NULL;
    }
    r->refs = 1;
    InterlockedIncrement(&live_count);
    return r;
}

void pf_relay_retain(pf_relay *r)
{
    InterlockedIncrement(&r->refs);
}

void pf_relay_release(pf_relay *r)
{
    if (r == NULL)
        return;
    if (InterlockedDecrement(&r->refs) == 0) {
        if (r->wake != NULL)
            CloseHandle(r->wake);
        InterlockedDecrement(&live_count);
        free(r);
    }
}

void pf_relay_wake(pf_relay *r)
{
    if (r->wake != NULL)
        SetEvent(r->wake);
}

size_t pf_relay_reserve(pf_relay *r, pf_relay_direction d, void **data)
{
    relay_queue *q = queue_of(r, d);
    uint32_t produced = load_index(&q->produced);
    uint32_t used = produced - load_index(&q->consumed);
    size_t offset = produced % PF_RELAY_CAPACITY;
    size_t n;

    *data = NULL;
    assert(q->reserved == 0);
    assert(used <= PF_RELAY_CAPACITY);
    if (pf_relay_error(r) || load_index(&q->eof))
        return 0;
    n = PF_RELAY_CAPACITY - used;
    if (n > PF_RELAY_BLOCK)
        n = PF_RELAY_BLOCK;
    if (n > PF_RELAY_CAPACITY - offset)
        n = PF_RELAY_CAPACITY - offset;
    q->reserved = n;
    if (n != 0)
        *data = q->bytes + offset;
    return n;
}

void pf_relay_commit(pf_relay *r, pf_relay_direction d, size_t bytes)
{
    relay_queue *q = queue_of(r, d);
    uint32_t produced = load_index(&q->produced);

    assert(bytes <= q->reserved);
    q->reserved = 0;
    InterlockedExchange(&q->produced, (LONG)(produced + (uint32_t)bytes));
    pf_relay_wake(r);
}

size_t pf_relay_peek(pf_relay *r, pf_relay_direction d, const void **data)
{
    relay_queue *q = queue_of(r, d);
    uint32_t consumed = load_index(&q->consumed);
    uint32_t used = load_index(&q->produced) - consumed;
    size_t offset = consumed % PF_RELAY_CAPACITY;
    size_t n = used;

    assert(used <= PF_RELAY_CAPACITY);
    if (n > PF_RELAY_BLOCK)
        n = PF_RELAY_BLOCK;
    if (n > PF_RELAY_CAPACITY - offset)
        n = PF_RELAY_CAPACITY - offset;
    q->exposed = n;
    *data = n != 0 ? q->bytes + offset : NULL;
    return n;
}

void pf_relay_consume(pf_relay *r, pf_relay_direction d, size_t bytes)
{
    relay_queue *q = queue_of(r, d);
    uint32_t consumed = load_index(&q->consumed);

    assert(bytes <= q->exposed);
    q->exposed = 0;
    InterlockedExchange(&q->consumed, (LONG)(consumed + (uint32_t)bytes));
    pf_relay_wake(r);
}

size_t pf_relay_pending(pf_relay *r, pf_relay_direction d)
{
    relay_queue *q = queue_of(r, d);
    uint32_t consumed = load_index(&q->consumed);

    /* Read-only: safe from either side while the queues keep their
       single-producer/single-consumer discipline. Reading the consumer side
       first keeps the subtraction from wrapping if the queue drains between
       the two loads; the result may overstate bytes still queued, which is
       the harmless direction for a liveness probe. */
    return (size_t)(load_index(&q->produced) - consumed);
}

void pf_relay_eof(pf_relay *r, pf_relay_direction d)
{
    relay_queue *q = queue_of(r, d);

    assert(q->reserved == 0);
    InterlockedExchange(&q->eof, 1);
    pf_relay_wake(r);
}

int pf_relay_is_eof(pf_relay *r, pf_relay_direction d)
{
    relay_queue *q = queue_of(r, d);

    return load_index(&q->eof) &&
           load_index(&q->consumed) == load_index(&q->produced);
}

void pf_relay_abort(pf_relay *r, int error)
{
    InterlockedCompareExchange(&r->error, error != 0 ? error : -1, 0);
    pf_relay_wake(r);
}

int pf_relay_error(pf_relay *r)
{
    return (int)InterlockedCompareExchange(&r->error, 0, 0);
}

void pf_relay_connected(pf_relay *r)
{
    InterlockedExchange(&r->connected, 1);
    pf_relay_wake(r);
}

int pf_relay_is_connected(pf_relay *r)
{
    return (int)InterlockedCompareExchange(&r->connected, 0, 0);
}

LONG pf_relay_live_count(void)
{
    return InterlockedCompareExchange(&live_count, 0, 0);
}
