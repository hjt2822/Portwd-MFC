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

/* 功能：创建中继对象并复制唤醒事件句柄，初始引用计数为 1。 */
pf_relay *pf_relay_create(HANDLE wake);
/* 功能：增加中继对象的引用计数。 */
void pf_relay_retain(pf_relay *r);
/* 功能：递减引用计数，归零时释放中继对象。 */
void pf_relay_release(pf_relay *r);
/* 功能：为指定方向预留可写空间并返回可写字节数。 */
size_t pf_relay_reserve(pf_relay *r, pf_relay_direction d, void **data);
/* 功能：提交预留空间内实际写入的字节数并唤醒对端。 */
void pf_relay_commit(pf_relay *r, pf_relay_direction d, size_t bytes);
/* 功能：查看指定方向可读的连续数据块。 */
size_t pf_relay_peek(pf_relay *r, pf_relay_direction d, const void **data);
/* 功能：消费已查看的字节数并唤醒对端。 */
void pf_relay_consume(pf_relay *r, pf_relay_direction d, size_t bytes);
/* Bytes committed but not yet consumed: a read-only liveness probe. */
size_t pf_relay_pending(pf_relay *r, pf_relay_direction d);
/* 功能：标记指定方向已到达 EOF 并唤醒对端。 */
void pf_relay_eof(pf_relay *r, pf_relay_direction d);
/* 功能：查询指定方向是否已到达 EOF 且数据已排空。 */
int pf_relay_is_eof(pf_relay *r, pf_relay_direction d);
/* 功能：记录第一个中止错误码并唤醒对端。 */
void pf_relay_abort(pf_relay *r, int error);
/* 功能：返回中继的中止错误码，0 表示未中止。 */
int pf_relay_error(pf_relay *r);
/* 功能：标记中继底层连接已建立并唤醒等待方。 */
void pf_relay_connected(pf_relay *r);
/* 功能：查询中继底层连接是否已建立。 */
int pf_relay_is_connected(pf_relay *r);
/* The relay owns a duplicate wake handle, never a borrowed SSH client. */
void pf_relay_wake(pf_relay *r);
/* 功能：返回当前存活的中继对象数量。 */
LONG pf_relay_live_count(void);

#endif
