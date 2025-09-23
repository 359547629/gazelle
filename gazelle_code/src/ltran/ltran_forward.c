/*
* Copyright (c) Huawei Technologies Co., Ltd. 2020-2021. All rights reserved.
* gazelle is licensed under the Mulan PSL v2.
* You can use this software according to the terms and conditions of the Mulan PSL v2.
* You may obtain a copy of Mulan PSL v2 at:
*     http://license.coscl.org.cn/MulanPSL2
* THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND, EITHER EXPRESS OR
* IMPLIED, INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT, MERCHANTABILITY OR FIT FOR A PARTICULAR
* PURPOSE.
* See the Mulan PSL v2 for more details.
*/

#include <rte_arp.h>
#include <rte_eal.h>
#include <rte_common.h>
#include <rte_kni.h>
#include <rte_malloc.h>
#include <rte_ethdev.h>
#include <rte_mempool.h>
#include <rte_memory.h>
#include <rte_prefetch.h>
#include <rte_cycles.h>
#include <rte_ring.h>
#include <securec.h>

#include "dpdk_common.h"
#include "ltran_instance.h"
#include "ltran_tcp_conn.h"
#include "ltran_tcp_sock.h"
#include "ltran_stat.h"
#include "ltran_stack.h"
#include "ltran_base.h"
#include "ltran_log.h"
#include "ltran_param.h"
#include "ltran_ethdev.h"
#include "ltran_timer.h"
#include "ltran_forward.h"

#define POINTER_PER_CACHELINE     (RTE_CACHE_LINE_SIZE / sizeof(void *))
#define UPSTREAM_LOOP_TIMES 64
#define UP_ADJUST_THRESH    (GAZELLE_PACKET_READ_SIZE - 1)

__thread uint16_t g_port_index;

#if GAZELLE_USE_MY_LTRAN_LOG

static uint64_t
__my_get_tickcount_us(void)
{
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (uint64_t)ts.tv_sec * 1000000 + ts.tv_nsec / 1000;
}

static void
__log_quintuple(const char *type, struct gazelle_quintuple *q)
{
    uint8_t *src_ip = (uint8_t*)(&q->src_ip);
    uint8_t *dst_ip = (uint8_t*)(&q->dst_ip);

    MY_LTRAN_LOG("type=%s, src=%d.%d.%d.%d:%d, dest=%d.%d.%d.%d:%d\n",
        type, 
        src_ip[0], src_ip[1], src_ip[2], src_ip[3], ntohs(q->src_port),
        dst_ip[0], dst_ip[1], dst_ip[2], dst_ip[3], ntohs(q->dst_port));
}

static void
__log_mbuf(const char* tag_msg, const struct rte_mbuf *m)
{
    struct rte_ether_hdr *ethh = NULL;
    struct rte_ipv4_hdr *iph = NULL;
    uint8_t ip_version;
    const int32_t ipv4_version_offset = 4;
    const int32_t ipv4_version = 4;
    uint16_t ref_cnt = rte_mbuf_refcnt_read(m);

    ethh = rte_pktmbuf_mtod(m, struct rte_ether_hdr *);
    if (RTE_BE16(RTE_ETHER_TYPE_ARP) == ethh->ether_type) {
        MY_LTRAN_LOG("%s: m=%p, arp, pkt_len=%d, data_len=%d, buf_len=%d, nb_segs=%d, ref_cnt=%d", 
            tag_msg ? tag_msg : "", m, m->pkt_len, m->data_len, m->buf_len, m->nb_segs, ref_cnt);
        return;
    }

    iph = rte_pktmbuf_mtod_offset(m, struct rte_ipv4_hdr *, sizeof(struct rte_ether_hdr));
    ip_version = (iph->version_ihl & 0xf0) >> ipv4_version_offset;
    if (ip_version != ipv4_version) {
        MY_LTRAN_LOG("%s: m=%p, not ipv4(ip_version=%d, ether_type=%u), pkt_len=%d, data_len=%d, buf_len=%d, nb_segs=%d, ref_cnt=%d", 
            tag_msg ? tag_msg : "", m, ip_version, ethh->ether_type, m->pkt_len, m->data_len, m->buf_len, m->nb_segs, ref_cnt);
        return;
    }

    if (iph->next_proto_id != IPPROTO_TCP) {
        MY_LTRAN_LOG("%s: m=%p, not tcp(proto=%u), pkt_len=%d, data_len=%d, buf_len=%d, nb_segs=%d, ref_cnt=%d, l2_len=%u, l3_len=%u, l4_len=%u, ", 
            tag_msg ? tag_msg : "", m, iph->next_proto_id, m->pkt_len, m->data_len, m->buf_len, m->nb_segs, ref_cnt, m->l2_len, m->l3_len, m->l4_len);
        return;
    }

    struct rte_tcp_hdr *tcp_hdr = rte_pktmbuf_mtod_offset(m, struct rte_tcp_hdr *, sizeof(struct rte_ether_hdr) +
                                          sizeof(struct rte_ipv4_hdr));

    uint8_t *src_ip = (uint8_t*)(&iph->src_addr);
    uint8_t *dst_ip = (uint8_t*)(&iph->dst_addr);

    MY_LTRAN_LOG("%s, m=%p, pkt_len=%d, data_len=%d, buf_len=%d, nb_segs=%d, ref_cnt=%d, l2_len=%u, l3_len=%u, l4_len=%u, "
        "sent_seq=%u, recv_ack=%u, data_off=%u, tcp_flags=0x%X,"
        "src=%d.%d.%d.%d:%d, dest=%d.%d.%d.%d:%d\n",
        tag_msg ? tag_msg : "",
        m, m->pkt_len, m->data_len, m->buf_len, m->nb_segs, ref_cnt, m->l2_len, m->l3_len, m->l4_len,
        ntohl(tcp_hdr->sent_seq), ntohl(tcp_hdr->recv_ack), tcp_hdr->data_off, tcp_hdr->tcp_flags,
        src_ip[0], src_ip[1], src_ip[2], src_ip[3], ntohs(tcp_hdr->src_port),
        dst_ip[0], dst_ip[1], dst_ip[2], dst_ip[3], ntohs(tcp_hdr->dst_port));
}

/*
static void
__dump_hex(void *buf, int len)
{
    int i = 0;
    uint8_t *p = (uint8_t*)buf;

    printf("--------dnum hex: begin------\n");
    for (i = 0; i < len; i++) {
        printf("%02x", p[i]);
    }
    printf("\n--------dump hex: end------\n");
}
*/

#else
#define __log_quintuple(x, y)
#define __log_mbuf(x, y)
#endif

static __rte_always_inline struct gazelle_stack *get_kni_stack(void)
{
    static struct gazelle_stack kni_stack = {0};
    return &kni_stack;
}

static void calculate_ltran_latency(struct gazelle_stack *stack, const struct rte_mbuf *mbuf)
{
    struct latency_timestamp *lt;
    uint64_t latency;

    lt = &mbuf_to_private(mbuf)->lt;
    // vaild check
    if (lt->stamp != ~(lt->check)) {
        return;
    }

    // time stamp must > start time
    if (lt->stamp < get_start_time_stamp()) {
        lt->stamp = 0;
        return;
    }

    latency = get_current_time() - lt->stamp;

    stack->stack_stats.latency_total += latency;
    stack->stack_stats.latency_pkts++;
    stack->stack_stats.latency_max = (stack->stack_stats.latency_max > latency) ?
        stack->stack_stats.latency_max : latency;
    stack->stack_stats.latency_min = (stack->stack_stats.latency_min < latency) ?
        stack->stack_stats.latency_min : latency;
}

static __rte_always_inline void flush_rx_mbuf(struct gazelle_stack *stack, struct rte_mbuf *dst, struct rte_mbuf *src)
{
    copy_mbuf(dst, src);

#if GAZELLE_BUG_FIX
        if (dst->data_len < sizeof(struct rte_ether_hdr)) {
            MY_LTRAN_ERRLOG("[bug], not ETH, mbuf too short, buf->data_len=%d", dst->data_len);
        }

        dst->nb_segs = src->nb_segs;
        dst->next = NULL;

        struct rte_mbuf *nn = src->next;
        struct rte_mbuf *dd = dst;
        while (nn) {
            struct rte_mbuf *m = rte_pktmbuf_alloc(src->pool);
            if (!m) {
                rte_exit(EXIT_FAILURE, "flush_rx_mbuf alloc error\n");
            }

            copy_mbuf(m, nn);
            m->nb_segs = nn->nb_segs;
            m->next = NULL;

            stack->stack_stats.tx_bytes += nn->data_len;

            dd->next = m;
            dd = dd->next;
            nn = nn->next;
        }
#endif

    stack->stack_stats.rx_bytes += src->data_len;
    if (get_start_latency_flag() == GAZELLE_ON) {
        calculate_ltran_latency(stack, src);
    }
    rte_pktmbuf_free(src);
}

static __rte_always_inline void backup_bufs_enque_rx_ring(struct gazelle_stack *stack)
{
    uint32_t free_cnt, index, flush_cnt;
    uint32_t backup_size = BACKUP_MBUF_SIZE;
    struct rte_mbuf *free_buf[RING_MAX_SIZE];

    flush_cnt = (stack->backup_pkt_cnt < RING_MAX_SIZE) ? stack->backup_pkt_cnt : RING_MAX_SIZE;
    free_cnt = gazelle_ring_read(stack->rx_ring, (void **)free_buf, flush_cnt);

    for (uint32_t j = 0; j < free_cnt; j++) {
        index = (stack->backup_start + j) % backup_size;
        flush_rx_mbuf(stack, free_buf[j], stack->backup_pkt_buf[index]);
    }

    stack->stack_stats.rx += free_cnt;
    stack->backup_pkt_cnt -= free_cnt;
    stack->backup_start = (stack->backup_start + free_cnt) % backup_size;
    gazelle_ring_read_over(stack->rx_ring);
}

static __rte_always_inline void pktbufs_move_to_backup_bufs(struct gazelle_stack *stack, struct rte_mbuf **mbuf,
    uint32_t mbuf_cnt)
{
    uint32_t backup_size = BACKUP_MBUF_SIZE;
    uint32_t backup_tail = (stack->backup_start + stack->backup_pkt_cnt) % backup_size;
    uint32_t index, j;
    uint32_t pkt_cnt = mbuf_cnt;

    if (stack->backup_pkt_cnt + mbuf_cnt > backup_size) {
        pkt_cnt = backup_size - stack->backup_pkt_cnt;
        stack->stack_stats.rx_drop += mbuf_cnt - pkt_cnt;
        for (j = pkt_cnt; j < mbuf_cnt; j++) {
            rte_pktmbuf_free(mbuf[j]);
            mbuf[j] = NULL;
        }
    }
    stack->backup_pkt_cnt += pkt_cnt;

    for (j = 0; j < pkt_cnt; j++) {
        index = (backup_tail + j) % backup_size;
        stack->backup_pkt_buf[index] = mbuf[j];
    }
}

static __rte_always_inline uint32_t pkt_bufs_enque_rx_ring(struct gazelle_stack *stack)
{
    uint32_t free_cnt, j;
    struct rte_mbuf **cl_buffer = stack->pkt_buf;
    struct rte_mbuf *free_buf[GAZELLE_PACKET_READ_SIZE];

    free_cnt = gazelle_ring_read(stack->rx_ring, (void **)free_buf, stack->pkt_cnt);
    stack->stack_stats.rx += free_cnt;

    /* this prefetch and copy code, only 50~60 instruction, but never spend less than 70 cycle.
        even if we enlarge the PREFETCH_OFFSET, I think it because memory&cache problem. */
#define COPY_PREFETCH_OFFSET        2
#define COPY_PREFETCH_OFFSET_FORWARD    (COPY_PREFETCH_OFFSET * 2)
    if (likely(free_cnt > COPY_PREFETCH_OFFSET_FORWARD)) {
        uint8_t *src_data = NULL;
        uint8_t *dst_data = NULL;
        uint32_t free_cnt_int = free_cnt;
        /* Prefetch first packets */
        for (j = 0; j < COPY_PREFETCH_OFFSET; j++) {
            rte_prefetch0(cl_buffer[j]);
            rte_prefetch0(free_buf[j]);
        }

        for (j = 0; j < COPY_PREFETCH_OFFSET_FORWARD; j++) {
            rte_prefetch0(cl_buffer[j + COPY_PREFETCH_OFFSET]);
            rte_prefetch0(free_buf[j + COPY_PREFETCH_OFFSET]);
            src_data = rte_pktmbuf_mtod(cl_buffer[j], void*);
            dst_data = rte_pktmbuf_mtod(free_buf[j], void*);
            rte_prefetch0(src_data);
            rte_prefetch0(dst_data);
        }

        /* Prefetch and forward already prefetched packets */
        for (j = 0; j < (free_cnt_int - COPY_PREFETCH_OFFSET_FORWARD); j++) {
            rte_prefetch0(cl_buffer[j + COPY_PREFETCH_OFFSET_FORWARD]);
            rte_prefetch0(free_buf[j + COPY_PREFETCH_OFFSET_FORWARD]);
            src_data = rte_pktmbuf_mtod(cl_buffer[j + COPY_PREFETCH_OFFSET], void*);
            dst_data = rte_pktmbuf_mtod(free_buf[j + COPY_PREFETCH_OFFSET], void*);
            rte_prefetch0(src_data);
            rte_prefetch0(dst_data);
            flush_rx_mbuf(stack, free_buf[j], cl_buffer[j]);
        }

        rte_prefetch0(&stack->rx_ring->prod.tail);
        rte_prefetch0(&stack->rx_ring->prod.head);
        rte_prefetch0(&stack->rx_ring->mask);

        /* Forward remaining prefetched packets */
        for (; j < free_cnt_int; j++) {
            flush_rx_mbuf(stack, free_buf[j], cl_buffer[j]);
        }
    } else {
        for (j = 0; j < free_cnt; j++) {
            flush_rx_mbuf(stack, free_buf[j], cl_buffer[j]);
        }
    }

    if (likely(free_cnt != 0)) {
        gazelle_ring_read_over(stack->rx_ring);
    }

    return free_cnt;
}

static __rte_always_inline void flush_rx_ring(struct gazelle_stack *stack)
{
    if (unlikely(stack == get_kni_stack())) {
        // if fail, free mbuf inside
        kni_process_tx(stack->pkt_buf, stack->pkt_cnt);
        get_statistics()->port_stats[g_port_index].kni_pkt += stack->pkt_cnt;
        stack->pkt_cnt = 0;
        return;
    }

    /* first flush backup mbuf pointer avoid packet disorder */
    if (unlikely(stack->backup_pkt_cnt > 0)) {
        backup_bufs_enque_rx_ring(stack);
        /* backup can't clear. mbuf into backup */
        if (stack->backup_pkt_cnt > 0) {
            pktbufs_move_to_backup_bufs(stack, stack->pkt_buf, stack->pkt_cnt);
            stack->pkt_cnt = 0;
            return;
        }
    }

    uint32_t flush_cnt = pkt_bufs_enque_rx_ring(stack);
    /* cant't flush mbuf into backup */
    if (unlikely(flush_cnt < stack->pkt_cnt)) {
        pktbufs_move_to_backup_bufs(stack, &(stack->pkt_buf[flush_cnt]), stack->pkt_cnt - flush_cnt);
    }
    stack->pkt_cnt = 0;
}

static __rte_always_inline void enqueue_rx_packet(struct gazelle_stack* stack, struct rte_mbuf *buf)
{
#if GAZELLE_PROTOCOL_BUG_FIX
    if (buf->data_len < sizeof(struct rte_ether_hdr)) {
        MY_LTRAN_ERRLOG("[bug], not ETH, mbuf too short, buf->data_len=%d", buf->data_len);
        rte_pktmbuf_free(buf);
        return;
    }
#endif

    stack->pkt_buf[stack->pkt_cnt++] = buf;
    if (unlikely(stack->pkt_cnt >= GAZELLE_PACKET_READ_SIZE)) {
        rte_prefetch0(&stack->pkt_buf[0 * POINTER_PER_CACHELINE]);
        rte_prefetch0(&stack->pkt_buf[1 * POINTER_PER_CACHELINE]);
        rte_prefetch0(&stack->pkt_buf[2 * POINTER_PER_CACHELINE]);
        rte_prefetch0(stack->rx_ring);
        rte_prefetch0(&stack->rx_ring->prod.tail);
        rte_prefetch0(&stack->rx_ring->prod.head);
        rte_prefetch0(&stack->rx_ring->cons.head);
        rte_prefetch0(&stack->rx_ring->mask);

        flush_rx_ring(stack);
    }
}

static __rte_always_inline int32_t tcp_handle(struct rte_mbuf *m, const struct rte_ipv4_hdr *ipv4_hdr,
                                          const struct rte_tcp_hdr *tcp_hdr)
{
    struct gazelle_tcp_conn *tcp_conn = NULL;
    struct gazelle_tcp_sock *tcp_sock = NULL;
    struct gazelle_quintuple quintuple;

    quintuple.dst_ip = ipv4_hdr->dst_addr;
    quintuple.src_ip = ipv4_hdr->src_addr;
    quintuple.dst_port = tcp_hdr->dst_port;
    quintuple.src_port = tcp_hdr->src_port;
    quintuple.protocol = 0;

    tcp_conn = gazelle_conn_get_by_quintuple(gazelle_get_tcp_conn_htable(), &quintuple);
    if (likely(tcp_conn != NULL)) {
        // conn already established
        enqueue_rx_packet(tcp_conn->stack, m);
        return GAZELLE_OK;
    }

    tcp_sock = gazelle_sock_get_by_min_conn(gazelle_get_tcp_sock_htable(),
                                                     quintuple.dst_ip, quintuple.dst_port);
    if (unlikely(tcp_sock == NULL)) {
        return GAZELLE_ERR;
    }

    tcp_conn = gazelle_conn_add_by_quintuple(gazelle_get_tcp_conn_htable(), &quintuple);
    if (unlikely(tcp_conn == NULL)) {
        return GAZELLE_ERR;
    }
    tcp_conn->conn_timeout = GAZELLE_CONN_TIMEOUT;
    tcp_conn->stack = tcp_sock->stack;
    tcp_conn->sock = tcp_sock;
    tcp_conn->tid = tcp_sock->tid;
    tcp_conn->instance_cur_tick = tcp_sock->instance_cur_tick;
    tcp_conn->instance_reg_tick = tcp_sock->instance_reg_tick;

    tcp_sock->tcp_con_num++;
    enqueue_rx_packet(tcp_sock->stack, m);
    return GAZELLE_OK;
}

static struct gazelle_stack* get_icmp_handle_stack(const struct rte_mbuf *m)
{
    int32_t i;
    struct gazelle_stack** stack_array = NULL;
    struct rte_ipv4_hdr *ipv4_hdr = NULL;
    struct gazelle_instance *instance = NULL;

    ipv4_hdr = rte_pktmbuf_mtod_offset(m, struct rte_ipv4_hdr *, sizeof(struct rte_ether_hdr));
    instance = gazelle_instance_get_by_ip(get_instance_mgr(), ipv4_hdr->dst_addr);
    if (instance == NULL) {
        return NULL;
    }

    stack_array = instance->stack_array;
    for (i = 0; i < GAZELLE_MAX_STACK_ARRAY_SIZE; i++) {
        if (stack_array[i] != NULL && INSTANCE_IS_ON(stack_array[i])) {
            return stack_array[i];
        }
    }

    return NULL;
}

static __rte_always_inline int32_t icmp_handle(struct rte_mbuf *m)
{
    struct gazelle_stack *icmp_stack = NULL;
    icmp_stack = get_icmp_handle_stack(m);

    if (icmp_stack != NULL) {
        enqueue_rx_packet(icmp_stack, m);
        return GAZELLE_OK;
    }

    return GAZELLE_ERR;
}

static __rte_always_inline int32_t ipv4_handle(struct rte_mbuf *m, struct rte_ipv4_hdr *ipv4_hdr)
{
    struct rte_tcp_hdr  *tcp_hdr = NULL;
    int32_t ret = -1;

    if (likely(ipv4_hdr->next_proto_id == IPPROTO_TCP)) {
        tcp_hdr = rte_pktmbuf_mtod_offset(m, struct rte_tcp_hdr *, sizeof(struct rte_ether_hdr) +
                                          sizeof(struct rte_ipv4_hdr));
        get_statistics()->port_stats[g_port_index].tcp_pkt++;
        ret = tcp_handle(m, ipv4_hdr, tcp_hdr);
    } else if (ipv4_hdr->next_proto_id == IPPROTO_ICMP) {
        get_statistics()->port_stats[g_port_index].icmp_pkt++;
        ret = icmp_handle(m);
    }
    return ret;
}

static __rte_always_inline void arp_handle(struct rte_mbuf *m)
{
#if GAZELLE_PROTOCOL_BUG_FIX
    if (m->data_len < sizeof(struct rte_ether_hdr) + sizeof(struct rte_arp_hdr)) {
        MY_LTRAN_ERRLOG("[bug], mbuf too short, m->data_len=%d", m->data_len);
        return;
    }
#endif

    struct rte_arp_hdr *arph = rte_pktmbuf_mtod_offset(m, struct rte_arp_hdr *, sizeof(struct rte_ether_hdr));

    get_statistics()->port_stats[g_port_index].arp_pkt++;

    /* arp pkt forward to every lwip stack */
    struct gazelle_instance_mgr *mgr = get_instance_mgr();
    for (uint32_t i = 0; i < GAZELLE_MAX_INSTANCE_NUM; i++) {
        struct gazelle_instance *instance = mgr->instances[i];
        if (instance == NULL || instance->ip_addr.s_addr != arph->arp_data.arp_tip) {
            continue;
        }

        struct gazelle_stack **stack_array = instance->stack_array;
        for (uint32_t j = 0; j < instance->stack_cnt; j++) {
            if (stack_array[j] != NULL && INSTANCE_IS_ON(stack_array[j])) {
                struct rte_mbuf *m_copy = rte_pktmbuf_alloc(m->pool);
                if (m_copy == NULL) {
                    LTRAN_ERR("copy mbuf failed in arp_handle. \n");
                    return;
                }
                copy_mbuf(m_copy, m);
                // send and free m_copy in enqueue_rx_packet
                enqueue_rx_packet(stack_array[j], m_copy);
            }
        }
    }
}

static __rte_always_inline void upstream_forward_one(struct rte_mbuf *m)
{
    struct rte_ipv4_hdr *iph = NULL;
    struct rte_ether_hdr *ethh = NULL;
    uint8_t ip_version;
    const int32_t ipv4_version_offset = 4;
    const int32_t ipv4_version = 4;

    get_statistics()->port_stats[g_port_index].rx_bytes += m->data_len;

#if GAZELLE_USE_MY_LTRAN_LOG
    MY_LTRAN_LOG("dump mbuf begin");
    struct rte_mbuf *mm = m;
    while (mm) {
        __log_mbuf("upstream", mm);
        mm = mm->next;
    }
    MY_LTRAN_LOG("dump mbuf end");
#endif

#if GAZELLE_PROTOCOL_BUG_FIX
    if (m->data_len < sizeof(struct rte_ether_hdr)) {
        MY_LTRAN_ERRLOG("[bug], not ETH, mbuf too short, m->data_len=%d", m->data_len);
        rte_pktmbuf_free(m);
        return;
    }

    ethh = rte_pktmbuf_mtod(m, struct rte_ether_hdr *);
    if (unlikely(RTE_BE16(RTE_ETHER_TYPE_ARP) == ethh->ether_type)) {
        if (m->data_len < sizeof(struct rte_ether_hdr) + sizeof(struct rte_arp_hdr)) {
            MY_LTRAN_ERRLOG("[bug], arp, mbuf too short, m->data_len=%d", m->data_len);
            rte_pktmbuf_free(m);
            return;
        }
        arp_handle(m);
        // arp packets are sent to kni by default
        goto forward_to_kni;
    }

    if (m->data_len < sizeof(struct rte_ether_hdr) + sizeof(struct rte_ipv4_hdr)) {
        MY_LTRAN_ERRLOG("[bug], not IPV4, mbuf too short, m->data_len=%d", m->data_len);
        rte_pktmbuf_free(m);
        return;
    }

    iph = rte_pktmbuf_mtod_offset(m, struct rte_ipv4_hdr *, sizeof(struct rte_ether_hdr));
    ip_version = (iph->version_ihl & 0xf0) >> ipv4_version_offset;
    if (likely(ip_version == ipv4_version)) {
        int32_t ret = ipv4_handle(m, iph);
        if (ret == 0) {
            return;
        }
        // fail to process ipv4 packet
        goto forward_to_kni;
    }
#else 
    iph = rte_pktmbuf_mtod_offset(m, struct rte_ipv4_hdr *, sizeof(struct rte_ether_hdr));
    ip_version = (iph->version_ihl & 0xf0) >> ipv4_version_offset;
    if (likely(ip_version == ipv4_version)) {
        int32_t ret = ipv4_handle(m, iph);
        if (ret == 0) {
            return;
        }
        // fail to process ipv4 packet
        goto forward_to_kni;
    }

    ethh = rte_pktmbuf_mtod(m, struct rte_ether_hdr *);
    if (unlikely(RTE_BE16(RTE_ETHER_TYPE_ARP) == ethh->ether_type)) {
        arp_handle(m);
        // arp packets are sent to kni by default
        goto forward_to_kni;
    }
#endif

forward_to_kni:
    if (get_ltran_config()->dpdk.kni_switch == GAZELLE_ON) {
        enqueue_rx_packet(get_kni_stack(), m);
    }
#if GAZELLE_BUG_FIX
    else {
        rte_pktmbuf_free(m);
    }
#endif
}

static __rte_always_inline void msg_to_quintuple(struct gazelle_quintuple *transfer_qtuple,
                                                 const struct reg_ring_msg *msg)
{
    const struct gazelle_quintuple *qtuple = &msg->qtuple;

    transfer_qtuple->protocol = qtuple->protocol;
    transfer_qtuple->src_port = qtuple->dst_port;
    transfer_qtuple->src_ip   = qtuple->dst_ip;
    transfer_qtuple->dst_port = qtuple->src_port;
    transfer_qtuple->dst_ip   = qtuple->src_ip;
}

static __rte_always_inline void tcp_hash_table_del_conn(struct gazelle_quintuple *transfer_qtuple)
{
    struct gazelle_tcp_conn *tcp_conn = NULL;

    tcp_conn = gazelle_conn_get_by_quintuple(gazelle_get_tcp_conn_htable(), transfer_qtuple);
    if (tcp_conn == NULL) {
        return;
    }

    if (tcp_conn->sock != NULL) {
        if (tcp_conn->sock->tcp_con_num > 0) {
            tcp_conn->sock->tcp_con_num--;
        }
    }

    gazelle_conn_del_by_quintuple(gazelle_get_tcp_conn_htable(), transfer_qtuple);
}

static __rte_always_inline void tcp_hash_table_add_conn(struct gazelle_stack *stack,
    struct gazelle_quintuple *transfer_qtuple, uint32_t tid)
{
    struct gazelle_tcp_conn *tcp_conn = NULL;
    struct gazelle_tcp_conn_htable *conn_htable = gazelle_get_tcp_conn_htable();

    tcp_conn = gazelle_conn_get_by_quintuple(conn_htable, transfer_qtuple);
    if (tcp_conn) {
        /* When lstack is the server, conn is created in tcp_handle func. lwip send the connect command after
	     * receiving syn, and delete conn timeout. */
	    if (tcp_conn->conn_timeout >= 0) {
            tcp_conn->conn_timeout = -1;
            return;
	    } else {
	        /* del old invaild conn */
            gazelle_conn_del_by_quintuple(conn_htable, transfer_qtuple);
	    }
    }

    /* When lstack is the client, lwip send the connect command while calling connect func. conn is created
       without a timeout */
    tcp_conn = gazelle_conn_add_by_quintuple(conn_htable, transfer_qtuple);
    if (tcp_conn == NULL) {
        LTRAN_ERR("add tcp conn htable failed\n");
        return;
    }
    tcp_conn->stack = stack;
    tcp_conn->tid = tid;
    tcp_conn->conn_timeout = -1;
    tcp_conn->instance_reg_tick = stack->instance_reg_tick;
    tcp_conn->instance_cur_tick = stack->instance_cur_tick;
}



static void tcp_hash_table_modify(struct gazelle_stack *stack, const struct reg_ring_msg *msg)
{
    struct gazelle_tcp_sock *tcp_sock = NULL;
    // quintuple for ltran transfer
    struct gazelle_quintuple transfer_qtuple;

    msg_to_quintuple(&transfer_qtuple, msg);

    switch (msg->type) {
        case REG_RING_TCP_LISTEN:
            /* add sock htable */
            __log_quintuple("REG_RING_TCP_LISTEN", &transfer_qtuple);

            tcp_sock = gazelle_sock_add_by_ipporttid(gazelle_get_tcp_sock_htable(),
                transfer_qtuple.dst_ip, transfer_qtuple.dst_port, msg->tid);
            if (tcp_sock == NULL) {
                LTRAN_ERR("add tcp sock htable failed\n");
                break;
            }
            tcp_sock->instance_reg_tick = stack->instance_reg_tick;
            tcp_sock->instance_cur_tick = stack->instance_cur_tick;
            tcp_sock->stack = stack;
            break;
        case REG_RING_TCP_LISTEN_CLOSE:
            /* del sock htable */
            __log_quintuple("REG_RING_TCP_LISTEN_CLOSE", &transfer_qtuple);

            gazelle_sock_del_by_ipporttid(gazelle_get_tcp_sock_htable(),
                transfer_qtuple.dst_ip, transfer_qtuple.dst_port, msg->tid);
            break;
        case REG_RING_TCP_CONNECT:
            /* add conn htable */
            __log_quintuple("REG_RING_TCP_CONNECT", &transfer_qtuple);
            tcp_hash_table_add_conn(stack, &transfer_qtuple, msg->tid);
            break;
        case REG_RING_TCP_CONNECT_CLOSE:
            __log_quintuple("REG_RING_TCP_CONNECT_CLOSE", &transfer_qtuple);
            tcp_hash_table_del_conn(&transfer_qtuple);
            break;
        default:
            LTRAN_ERR("unknown REG_RING type\n");
            break;
    }
}

static __rte_always_inline void tcp_hash_table_handle(struct gazelle_stack *stack)
{
    void *pkts[PACKET_READ_SIZE];
    struct gazelle_tcp_sock_htable *sock_htable = gazelle_get_tcp_sock_htable();

    if (gazelle_ring_readable_count(stack->reg_ring) == 0) {
        return;
    }

    if (pthread_mutex_trylock(&sock_htable->mlock) != 0) {
        return;
    }

    uint32_t num = gazelle_ring_read(stack->reg_ring, pkts, PACKET_READ_SIZE);

    for (uint32_t i = 0; i < num; i++) {
        tcp_hash_table_modify(stack, pkts[i]);
        pkts[i] = NULL;
    }

    gazelle_ring_read_over(stack->reg_ring);
    if (pthread_mutex_unlock(&sock_htable->mlock) != 0) {
        LTRAN_WARN("write tcp_htable: unlock failed, errno %d\n", errno);
    }
}


static __rte_always_inline void flush_all_stack(void)
{
    struct gazelle_instance *instance = NULL;
    struct gazelle_stack** stack_array = NULL;
    struct gazelle_instance_mgr * instance_mgr = get_instance_mgr();

    for (uint32_t i = 0; i < instance_mgr->max_instance_num; i++) {
        instance = instance_mgr->instances[i];
        if (instance == NULL) {
            continue;
        }

        stack_array = instance->stack_array;
        for (uint32_t j = 0; j < instance->stack_cnt; j++) {
            if (stack_array[j] != NULL && INSTANCE_IS_ON(stack_array[j])) {
                tcp_hash_table_handle(stack_array[j]);
                flush_rx_ring(stack_array[j]);
            }
        }
    }
}

#define FWD_PREFETCH_OFFSET_ALREADY (FWD_PREFETCH_OFFSET * 2)
#define FWD_PREFETCH_OFFSET    2
static __rte_always_inline void upstream_forward_loop(uint32_t port_id, uint32_t queue_id)
{
    uint16_t i;
    uint16_t rx_count;
    uint32_t loop_cnt;
    uint64_t time_stamp = 0;

    struct rte_mbuf *buf[GAZELLE_PACKET_READ_SIZE] __rte_cache_aligned;
    for (loop_cnt = 0; loop_cnt < UPSTREAM_LOOP_TIMES; loop_cnt++) {
        if (get_start_latency_flag() == GAZELLE_ON) {
            time_stamp = get_current_time();
        }

        rx_count = rte_eth_rx_burst(port_id, queue_id, buf, GAZELLE_PACKET_READ_SIZE);

        if (get_start_latency_flag() == GAZELLE_ON) {
            time_stamp_into_mbuf(rx_count, buf, time_stamp);
        }

        get_statistics()->port_stats[g_port_index].rx_iter_arr[rx_count]++;
        get_statistics()->port_stats[g_port_index].rx += rx_count;

        if (unlikely(rx_count < FWD_PREFETCH_OFFSET_ALREADY)) {
            for (i = 0; i < rx_count; i++) {
                upstream_forward_one(buf[i]);
            }
            break;
        }

        /* Prefetch first packets */
        for (i = 0; i < FWD_PREFETCH_OFFSET; i++) {
            rte_prefetch0(buf[i]);
        }

        for (i = 0; i < FWD_PREFETCH_OFFSET; i++) {
            rte_prefetch0(rte_pktmbuf_mtod(buf[i], void *));
            rte_prefetch0(buf[i + FWD_PREFETCH_OFFSET]);
        }

        /* Prefetch and forward already prefetched packets */
        for (i = 0; i < (rx_count - FWD_PREFETCH_OFFSET_ALREADY); i++) {
            rte_prefetch0(rte_pktmbuf_mtod(buf[i + FWD_PREFETCH_OFFSET], void *));
            rte_prefetch0(buf[i + FWD_PREFETCH_OFFSET_ALREADY]);
            upstream_forward_one(buf[i]);
        }

        for (; i < (rx_count - FWD_PREFETCH_OFFSET); i++) {
            rte_prefetch0(rte_pktmbuf_mtod(buf[i + FWD_PREFETCH_OFFSET], void *));
            upstream_forward_one(buf[i]);
        }

        /* Forward remaining prefetched packets */
        for (; i < rx_count; i++) {
            upstream_forward_one(buf[i]);
        }

        if (rx_count < UP_ADJUST_THRESH) {
            break;
        }
    }

    // After receiving packets from the NIC for 64 times, we sends the packets in the TX queue to each thread.
    flush_all_stack();
}

void upstream_forward(const uint16_t *port)
{
    g_port_index = *port;
    uint32_t queue_id;
    uint32_t queue_num = get_ltran_config()->bond.rx_queue_num;
    uint32_t port_id = get_bond_port()[g_port_index];
    unsigned long now_time;
    unsigned long last_time = get_current_time();
    unsigned long aging_conn_last_time = last_time;
    calibrate_time();

#if GAZELLE_USE_MY_LTRAN_LOG
    uint64_t last_us = __my_get_tickcount_us();
#endif

    while (get_ltran_stop_flag() != GAZELLE_TRUE) {
        for (queue_id = 0; queue_id < queue_num; queue_id++) {
#if GAZELLE_USE_MY_LTRAN_LOG
            uint64_t us1 = __my_get_tickcount_us();
            upstream_forward_loop(port_id, queue_id);
            uint64_t us2 = __my_get_tickcount_us();
            if (us2 - us1 >= 5*1000*1000) {
                MY_LTRAN_LOG("upstream_forward_loop hung: tm=%lu, port_id=%d, queue_id=%d", 
                    (us2 - us1) / 1000000, port_id, queue_id);
            }
#else
            upstream_forward_loop(port_id, queue_id);
#endif
        }

        if (get_ltran_config()->dpdk.kni_switch == GAZELLE_ON) {
#if GAZELLE_USE_MY_LTRAN_LOG
            uint64_t us1 = __my_get_tickcount_us();
            flush_rx_ring(get_kni_stack());
            rte_kni_handle_request(get_gazelle_kni());
            uint64_t us2 = __my_get_tickcount_us();
            if (us2 - us1 >= 5*1000*1000) {
                MY_LTRAN_LOG("flush_rx_ring hung: tm=%lu", 
                    (us2 - us1) / 1000000);
            }
#else
            flush_rx_ring(get_kni_stack());
            rte_kni_handle_request(get_gazelle_kni());
#endif
        }

        now_time = get_current_time();
        if (now_time - aging_conn_last_time > GAZELLE_CONN_INTERVAL) {
            gazelle_delete_aging_conn(gazelle_get_tcp_conn_htable());
            aging_conn_last_time = now_time;
        }

        if (now_time - last_time > get_ltran_config()->tcp_conn.tcp_conn_scan_interval) {
            gazelle_detect_conn_logout(gazelle_get_tcp_conn_htable());
            gazelle_detect_sock_logout(gazelle_get_tcp_sock_htable());
            last_time = now_time;
        }

        set_rx_loop_count();

#if GAZELLE_USE_MY_LTRAN_LOG
        uint64_t curr_us = __my_get_tickcount_us();
        if (curr_us - last_us >= 1000*1000) {
            last_us = curr_us;
            MY_LTRAN_LOG("tick");
        }
#endif
    }

    LTRAN_DEBUG("ltran rx loop stop.\n");
}

static __rte_always_inline void downstream_forward_one(struct gazelle_stack *stack, uint32_t port_id, uint32_t queue_id)
{
    int32_t ret;
    uint32_t tx_pkts = 0, xxx = 0;
    uint64_t tx_bytes = 0;
    struct rte_mempool** pktmbuf_txpool = get_pktmbuf_txpool();
    uint32_t used_cnt;

    struct rte_mbuf *used_pkts[GAZELLE_PACKET_READ_SIZE];
    used_cnt = gazelle_ring_read(stack->tx_ring, (void **)used_pkts, GAZELLE_PACKET_READ_SIZE);
    if (used_cnt == 0) {
        return;
    }
    stack->stack_stats.tx += used_cnt;

    struct rte_mbuf *dst_bufs[GAZELLE_PACKET_READ_SIZE];
    ret = rte_pktmbuf_alloc_bulk(pktmbuf_txpool[g_port_index], dst_bufs, used_cnt);
    if (ret != 0) {
        /* free pkts that not have be sent. */
        LTRAN_ERR("down alloc error, rx_pkts:%u ret=%d.\n", used_cnt, ret);
        gazelle_ring_read_over(stack->tx_ring);
        stack->stack_stats.tx_drop += used_cnt;
        rte_exit(EXIT_FAILURE, "down alloc error\n");
    }

    MY_LTRAN_LOG("enter copy_mbuf, queue_id=%d, used_cnt=%d", queue_id, used_cnt);

    for (tx_pkts = 0; tx_pkts < used_cnt; tx_pkts++) {

        copy_mbuf(dst_bufs[tx_pkts], used_pkts[tx_pkts]);
        tx_bytes += used_pkts[tx_pkts]->data_len;
        stack->stack_stats.tx_bytes += used_pkts[tx_pkts]->data_len;
        __log_mbuf("downstream: dst_bufs", dst_bufs[tx_pkts]);


        xxx++;

#if GAZELLE_MBUFLIST_BUG_FIX     
        dst_bufs[tx_pkts]->nb_segs = used_pkts[tx_pkts]->nb_segs;
        dst_bufs[tx_pkts]->next = NULL;
        struct rte_mbuf *nn = used_pkts[tx_pkts]->next;
        struct rte_mbuf *dd = dst_bufs[tx_pkts];
        while (nn) {
        #if 1
            struct rte_mbuf *m = rte_pktmbuf_alloc(pktmbuf_txpool[g_port_index]);
            if (!m) {
        #else
            struct rte_mbuf *m = NULL;
            int32_t rr = rte_pktmbuf_alloc_bulk(pktmbuf_txpool[g_port_index], &m, 1);
            if (rr) {
        #endif
                MY_LTRAN_ERRLOG("rte_pktmbuf_alloc error\n");
                gazelle_ring_read_over(stack->tx_ring);
                stack->stack_stats.tx_drop += used_cnt;
                rte_exit(EXIT_FAILURE, "down alloc error\n");
            }

            copy_mbuf(m, nn);
            m->nb_segs = nn->nb_segs;
            m->next = NULL;

            tx_bytes += nn->data_len;
            stack->stack_stats.tx_bytes += nn->data_len;

            dd->next = m;
            dd = dd->next;
            nn = nn->next;

            xxx++;

            __log_mbuf("dst_bufs->next", m);
            MY_LTRAN_LOG("... copy_mbuf, queue_id=%d, used_cnt=%d, xxx=%u", queue_id, used_cnt, xxx);
        }
#endif
    }

    MY_LTRAN_LOG("leave copy_mbuf, queue_id=%d, used_cnt=%d, xxx=%u", queue_id, used_cnt, xxx);

    gazelle_ring_read_over(stack->tx_ring);

#if GAZELLE_BUG_FIX
    uint32_t npkt = rte_eth_tx_prepare(port_id, queue_id, (struct rte_mbuf **)(&dst_bufs[0]), used_cnt);
    if (npkt!= used_cnt) {
        MY_LTRAN_ERRLOG("***[BUG]*** rte_eth_tx_prepare failed: npkt=%u, used_cnt=%u", npkt, used_cnt);
    }
#endif

    MY_LTRAN_LOG("enter rte_eth_tx_burst, queue_id=%d, used_cnt=%d, xxx=%u", queue_id, used_cnt, xxx);
    /* send packets anyway. */
    tx_pkts = 0;

    while (tx_pkts < used_cnt) {
        tx_pkts += rte_eth_tx_burst(port_id, queue_id,
                                    (struct rte_mbuf **)(&dst_bufs[tx_pkts]),
                                    used_cnt - tx_pkts);
        if (unlikely(rte_errno == ENOTSUP)) {
            for (; tx_pkts < used_cnt; tx_pkts++) {
                rte_pktmbuf_free(dst_bufs[tx_pkts]);
                stack->stack_stats.tx_drop++;
            }
        }
    }

    MY_LTRAN_LOG("leave rte_eth_tx_burst, queue_id=%d, used_cnt=%d, xxx=%u", queue_id, used_cnt, xxx);

    get_statistics()->port_stats[g_port_index].tx_bytes += tx_bytes;
    get_statistics()->port_stats[g_port_index].tx += tx_pkts;
}

static __rte_always_inline void downstream_forward_loop(uint32_t port_id, uint32_t queue_id)
{
    struct gazelle_instance_mgr * instance_mgr = get_instance_mgr();
    struct gazelle_stack** stack_array = NULL;
    struct gazelle_instance *instance = NULL;

    for (uint32_t i = 0; i < instance_mgr->max_instance_num; i++) {
        instance = instance_mgr->instances[i];
        if (instance == NULL) {
            continue;
        }

        stack_array = instance->stack_array;
        for (uint32_t j = 0; j < instance->stack_cnt; j++) {
            if (stack_array[j] != NULL && INSTANCE_IS_ON(stack_array[j])) {
                downstream_forward_one(stack_array[j], port_id, queue_id);
            }
        }
    }
}

int32_t downstream_forward(uint16_t *port)
{
    g_port_index = *port;
    uint32_t port_id = get_bond_port()[g_port_index];
    uint32_t queue_num = get_ltran_config()->bond.tx_queue_num;

#if GAZELLE_USE_MY_LTRAN_LOG
    uint64_t last_us = __my_get_tickcount_us();
#endif

    while (get_ltran_stop_flag() != GAZELLE_TRUE) {
        /* kni rx means read from kni and send to nic */
        if (get_ltran_config()->dpdk.kni_switch == GAZELLE_ON &&
            get_kni_started()) {
            kni_process_rx(g_port_index);
        }

        for (uint32_t queue_id = 0; queue_id < queue_num; queue_id++) {
#if GAZELLE_USE_MY_LTRAN_LOG
            uint64_t us1 = __my_get_tickcount_us();
            //MY_LTRAN_LOG("enter downstream_forward_loop, queue_id=%d, queue_num=%d", queue_id, queue_num);
            downstream_forward_loop(port_id, queue_id);
            //MY_LTRAN_LOG("leave downstream_forward_loop, queue_id=%d, queue_num=%d", queue_id, queue_num);
            uint64_t us2 = __my_get_tickcount_us();
            if (us2 - us1 >= 5*1000*1000) {
                MY_LTRAN_LOG("downstream_forward_loop hung: tm=%lu, port_id=%d, queue_id=%d", 
                    (us2 - us1) / 1000000, port_id, queue_id);
            }
#else
            downstream_forward_loop(port_id, queue_id);
#endif
        }
        /* avoid control_thread free memory when we visit tx_ring */
        set_tx_loop_count();

#if GAZELLE_USE_MY_LTRAN_LOG
        uint64_t curr_us = __my_get_tickcount_us();
        if (curr_us - last_us >= 1000*1000) {
            last_us = curr_us;
            MY_LTRAN_LOG("tick");
        }
#endif
    }
    return 0;
}

