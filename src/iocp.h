#ifndef PF_IOCP_H
#define PF_IOCP_H

#include "relay.h"

typedef struct pf_iocp pf_iocp;

/* Starts Winsock and a completion worker. */
int pf_iocp_start(pf_iocp **out);
/* Queues a loopback ConnectEx. Retains relay on success; caller keeps its ref.
   Concurrent submissions are safe; stop must not race API callers. */
int pf_iocp_connect(pf_iocp *engine, pf_relay *relay,
                    unsigned short port, unsigned timeout_ms);
/* Adopts an already-connected socket (SOCKS client) and starts relay I/O.
   On success the engine owns the socket; on failure the caller still does. */
int pf_iocp_attach(pf_iocp *engine, pf_relay *relay, SOCKET socket);
/* Cancels sockets, drains every accepted operation, joins and destroys. */
void pf_iocp_stop(pf_iocp *engine);

#endif
