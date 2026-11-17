#ifndef PF_RELAY_H
#define PF_RELAY_H

#include <stddef.h>
#include <windows.h>

#define PF_RELAY_BLOCK 65536
#define PF_RELAY_CAPACITY 262144

typedef struct pf_relay pf_relay;

/* SPSC queues: SSH produces TO_LOCAL, IOCP produces TO_SSH. The producer
   reserves writable storage, then commits; the consumer peeks then consumes.
   Reservations count against capacity and remain stable until commit. */
typedef enum { PF_RELAY_TO_LOCAL, PF_RELAY_TO_SSH } pf_relay_direction;

pf_relay *pf_relay_create(HANDLE wake);
void pf_relay_retain(pf_relay *r);
void pf_relay_release(pf_relay *r);
size_t pf_relay_reserve(pf_relay *r, pf_relay_direction d, void **data);
void pf_relay_commit(pf_relay *r, pf_relay_direction d, size_t bytes);
size_t pf_relay_peek(pf_relay *r, pf_relay_direction d, const void **data);
void pf_relay_consume(pf_relay *r, pf_relay_direction d, size_t bytes);
/* Bytes committed but not yet consumed: a read-only liveness probe. */
size_t pf_relay_pending(pf_relay *r, pf_relay_direction d);
void pf_relay_eof(pf_relay *r, pf_relay_direction d);
int pf_relay_is_eof(pf_relay *r, pf_relay_direction d);
void pf_relay_abort(pf_relay *r, int error);
int pf_relay_error(pf_relay *r);
void pf_relay_connected(pf_relay *r);
int pf_relay_is_connected(pf_relay *r);
/* The relay owns a duplicate wake handle, never a borrowed SSH client. */
void pf_relay_wake(pf_relay *r);
LONG pf_relay_live_count(void);

#endif
