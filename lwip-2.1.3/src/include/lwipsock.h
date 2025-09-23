/*
 * Copyright (c) 2001-2004 Swedish Institute of Computer Science.
 * All rights reserved.
 *
 * Redistribution and use in source and binary forms, with or without modification,
 * are permitted provided that the following conditions are met:
 *
 * 1. Redistributions of source code must retain the above copyright notice,
 *    this list of conditions and the following disclaimer.
 * 2. Redistributions in binary form must reproduce the above copyright notice,
 *    this list of conditions and the following disclaimer in the documentation
 *    and/or other materials provided with the distribution.
 * 3. The name of the author may not be used to endorse or promote products
 *    derived from this software without specific prior written permission.
 *
 * THIS SOFTWARE IS PROVIDED BY THE AUTHOR ``AS IS'' AND ANY EXPRESS OR IMPLIED
 * WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE IMPLIED WARRANTIES OF
 * MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE ARE DISCLAIMED. IN NO EVENT
 * SHALL THE AUTHOR BE LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL,
 * EXEMPLARY, OR CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT
 * OF SUBSTITUTE GOODS OR SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS
 * INTERRUPTION) HOWEVER CAUSED AND ON ANY THEORY OF LIABILITY, WHETHER IN
 * CONTRACT, STRICT LIABILITY, OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING
 * IN ANY WAY OUT OF THE USE OF THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY
 * OF SUCH DAMAGE.
 *
 * This file is part of the lwIP TCP/IP stack.
 *
 * Author: Huawei Technologies
 *
 */

#ifndef __LWIPSOCK_H__
#define __LWIPSOCK_H__

#include <semaphore.h>
#include "lwip/opt.h"
#include "lwip/api.h"

#include "eventpoll.h"

/* move some definitions to the lwipsock.h for libnet to use, and
 * at the same time avoid conflict between lwip/sockets.h and sys/socket.h
 */

/* --------------------------------------------------
 * the following definition is copied from lwip/priv/tcpip_priv.h
 * --------------------------------------------------
 */

/** This is overridable for the rare case where more than 255 threads
 * select on the same socket...
 */
#ifndef SELWAIT_T
#define SELWAIT_T u8_t
#endif

union lwip_sock_lastdata {
  struct netbuf *netbuf;
  struct pbuf *pbuf;
};

#if GAZELLE_ENABLE
struct protocol_stack;
struct wakeup_poll;
struct rte_ring;
#include <rte_common.h>
#include <rte_memzone.h>

// 8M
#define SAME_NODE_RING_LEN (unsigned long long)(8388608)
#define SAME_NODE_RING_MASK (unsigned long long)(8388608 - 1)
#define RING_NAME_LEN 32
struct same_node_ring {
    const struct rte_memzone *mz;
    unsigned long long sndbegin;
    unsigned long long sndend;
};
#endif

/** Contains all internal pointers and states used for a socket */
struct lwip_sock {
  /** sockets currently are built on netconns, each socket has one netconn */
  struct netconn *conn;
  /** data that was left from the previous read */
  union lwip_sock_lastdata lastdata;
#if LWIP_SOCKET_SELECT || LWIP_SOCKET_POLL
  /** number of times data was received, set by event_callback(),
      tested by the receive and select functions */
  s16_t rcvevent;
  /** number of times data was ACKed (free send buffer), set by event_callback(),
      tested by select */
  u16_t sendevent;
  /** error happened for this socket, set by event_callback(), tested by select */
  u16_t errevent;
  /** counter of how many threads are waiting for this socket using select */
  SELWAIT_T select_waiting;
#endif /* LWIP_SOCKET_SELECT || LWIP_SOCKET_POLL */
#if LWIP_NETCONN_FULLDUPLEX
  /* counter of how many threads are using a struct lwip_sock (not the 'int') */
  u8_t fd_used;
  /* status of pending close/delete actions */
  u8_t fd_free_pending;
#define LWIP_SOCK_FD_FREE_TCP  1
#define LWIP_SOCK_FD_FREE_FREE 2
#endif

#if GAZELLE_ENABLE
  char pad0 __rte_cache_aligned;
  /* app thread use */
  struct pbuf *recv_lastdata; /* unread data in one pbuf */
  uint16_t remain_len;
  uint32_t epoll_events; /* registered events, EPOLLONESHOT write frequently */
  volatile uint32_t events; /* available events */
  struct list_node event_list;

  char pad1 __rte_cache_aligned;
  /* app and stack thread all use */
  uint32_t call_num; /* avoid sock too much send rpc msg*/
  char pad2 __rte_cache_aligned;
  /* stack thread all use */
  struct list_node recv_list;
  struct pbuf *send_lastdata;
  struct pbuf *send_pre_del;
  sem_t snd_ring_sem;

  char pad3 __rte_cache_aligned;
  /* nerver change */
  struct wakeup_poll *wakeup;
  epoll_data_t ep_data;
  struct lwip_sock *listen_next; /* listenfd list */
  struct protocol_stack *stack;
  struct rte_ring *recv_ring;
  struct rte_ring *send_ring;

  /* same node send data ring */
  struct same_node_ring *same_node_rx_ring;
  const struct rte_memzone *same_node_rx_ring_mz;
  struct same_node_ring *same_node_tx_ring;
  const struct rte_memzone *same_node_tx_ring_mz;
  uint8_t already_bind_numa;
#endif

#if GAZELLE_HAS_SOCKOPT_RINGSIZE
  uint32_t send_ring_size;
#endif

#if GAZELLE_ENABLE_BLOCK
  struct list_node send_list;
  void *accept_cdt;
  void *accept_mutex;
  volatile int64_t accept_ref;
  void (*gazelle_blockmode_free)(struct lwip_sock *sk);
  void (*gazelle_blockmode_close)(struct lwip_sock *sk);
  int is_cnnted;
  void *cnnd_cdt;
  void *cnnd_mutex;
  volatile int64_t cnnd_ref;

  void *rd_cdt;
  void *rd_mutex;
  volatile int64_t rd_ref;
  volatile int rd_waiting;

  void *wr_cdt;
  void *wr_mutex;
  volatile int wr_waiting;
  volatile int64_t wr_ref;
#endif
};

#if GAZELLE_ENABLE
static inline unsigned same_node_ring_count(struct lwip_sock *sock)
{
  const unsigned long long cur_begin = __atomic_load_n(&sock->same_node_rx_ring->sndbegin, __ATOMIC_RELAXED);
  const unsigned long long cur_end = __atomic_load_n(&sock->same_node_rx_ring->sndend, __ATOMIC_RELAXED);

  return cur_end - cur_begin;
}
#endif

#ifdef GAZELLE_ENABLE_BLOCK
static inline unsigned same_node_tx_ring_count(struct lwip_sock *sock)
{
    unsigned long long cur_begin = __atomic_load_n(&sock->same_node_tx_ring->sndbegin, __ATOMIC_ACQUIRE);
    unsigned long long cur_end = sock->same_node_tx_ring->sndend;

    return (cur_end >= cur_begin + SAME_NODE_RING_LEN) ? 0 : (SAME_NODE_RING_LEN - (cur_end - cur_begin));
}
#endif

#ifndef set_errno
#define set_errno(err) do { if (err) { errno = (err); } } while(0)
#endif


/* --------------------------------------------------
 * --------------- LIBNET references ----------------
 * --------------------------------------------------
 */
#if GAZELLE_ENABLE
extern uint32_t sockets_num;
extern struct lwip_sock *sockets;
extern void gazelle_connected_callback(struct netconn *conn);
extern void add_recv_list(int32_t fd);
extern ssize_t read_lwip_data(struct lwip_sock *sock, int32_t flags, u8_t apiflags);
extern struct pbuf *write_lwip_data(struct lwip_sock *sock, uint16_t remain_size, uint8_t *apiflags);
extern void gazelle_init_sock(int32_t fd);
extern void gazelle_clean_sock(int32_t fd);
extern void write_lwip_over(struct lwip_sock *sock);
extern void netif_poll(struct netif *netif);
extern err_t netif_loop_output(struct netif *netif, struct pbuf *p);
extern err_t find_same_node_memzone(struct tcp_pcb *pcb, struct lwip_sock *nsock);
extern err_t same_node_memzone_create(const struct rte_memzone **zone, int size, int port, char *name, char *);
extern err_t same_node_ring_create(struct rte_ring **ring, int size, int port, char *name, char *rx);
extern err_t create_same_node_ring(struct tcp_pcb *pcb);
extern err_t find_same_node_ring(struct tcp_pcb *pcb);
extern void gazelle_free_pbuf(struct pbuf *pbuf);
extern void lstack_calculate_aggregate(int type, uint32_t len);
#endif /* GAZELLE_ENABLE */

struct lwip_sock *get_socket(int s);
struct lwip_sock *get_socket_by_fd(int s);
void lwip_sock_init(void);
void lwip_exit(void);

#if GAZELLE_SAME_RING_BUG_FIX
struct rte_ring;
extern int32_t release_my_same_ring_info(struct tcp_pcb *pcb, struct rte_ring *ring, int free_memzone);
#endif

#endif /* __LWIPSOCK_H__ */
