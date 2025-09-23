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

#define _GNU_SOURCE
#include <pthread.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include <rte_memzone.h>
#include <rte_errno.h>

#include "lwip/err.h"
#include "lwip/mem.h"
#include "lwip/memp.h"
#include "lwip/opt.h"
#include "lwip/sys.h"
#include "lwip/timeouts.h"
#include "arch/sys_arch.h"

struct sys_mutex {
    volatile unsigned int m;
};

struct sys_mutex lstack_mutex;

struct sys_sem lstack_sem;

#define MAX_THREAD_NAME 64
#define MBOX_NAME_PREFIX  "_mbox_0x"
#define MAX_MBOX_NAME_LEN (sizeof(MBOX_NAME_PREFIX) + 32) // log(UINT64_MAX) < 32

struct sys_thread {
    struct sys_thread *next;
    char name[MAX_THREAD_NAME];
    lwip_thread_fn fn;
    void *arg;
    int stacksize;
    int prio;
    pthread_t tid;
};


struct sys_mem_stats {
    uint32_t tot_len;
};

static PER_THREAD struct sys_mem_stats hugepage_stats;

static uint64_t cycles_per_ms __attribute__((aligned(64)));
static uint64_t sys_start_ms __attribute__((aligned(64)));

/*
 * Mailbox
 * */
static int mbox_wait_func(void)
{
#if LWIP_TIMERS
    sys_timer_run();
#endif /* LWIP_TIMER */
    return eth_dev_poll();
}

err_t sys_mbox_new(struct sys_mbox **mb, int size)
{
    int ret;
    struct sys_mbox *mbox;

    mbox = (struct sys_mbox *)memp_malloc(MEMP_SYS_MBOX);
    if (mbox == NULL) {
        return ERR_MEM;
    }

    mbox->flags = RING_F_SP_ENQ | RING_F_SC_DEQ;

    ret = snprintf(mbox->name, sizeof(mbox->name), MBOX_NAME_PREFIX"%"PRIXPTR, (uintptr_t)mbox);
    if (ret < 0) {
        memp_free(MEMP_SYS_MBOX, mbox);
        return ERR_VAL;
    }

    mbox->size = size;
    mbox->socket_id = rte_socket_id();
    mbox->ring = rte_ring_create(mbox->name, mbox->size, mbox->socket_id, mbox->flags);
    if (!mbox->ring) {
		RTE_LOG(ERR, EAL, "cannot create rte_ring for mbox\n");
        memp_free(MEMP_SYS_MBOX, mbox);
        return ERR_MEM;
    }
    mbox->wait_fn = mbox_wait_func;
    *mb = mbox;

    return ERR_OK;
}

void sys_mbox_free(struct sys_mbox **mb)
{
    struct sys_mbox *mbox = *mb;
    rte_ring_free(mbox->ring);
    memp_free(MEMP_SYS_MBOX, mbox);
}

err_t sys_mbox_trypost(struct sys_mbox **mb, void *msg)
{
    unsigned int n;
    struct sys_mbox *mbox = *mb;

    n = gazelle_st_ring_enqueue_busrt(mbox->ring, &msg, 1);
    if (!n)
        return ERR_BUF;
    return ERR_OK;
}

void sys_mbox_post(struct sys_mbox **mb, void *msg)
{
    struct sys_mbox *mbox = *mb;

    /* NOTE:  sys_mbox_post is used on mbox defined in src/api/tcpip.c.
    * If the ring size of mbox is greater than MEMP_NUM_TCPIP_MSG_API,
    * enqueue failure will never happen.
    * */
    if (!gazelle_st_ring_enqueue_busrt(mbox->ring, &msg, 1)) {
        LWIP_ASSERT("It is failed to post msg into mbox", 0);
    }
}

err_t sys_mbox_trypost_fromisr(sys_mbox_t *q, void *msg)
{
    return sys_mbox_trypost(q, msg);
}

uint32_t sys_arch_mbox_tryfetch(struct sys_mbox **mb, void **msg)
{
    unsigned int n;
    struct sys_mbox *mbox = *mb;

    n = gazelle_st_ring_dequeue_burst(mbox->ring, msg, 1);
    if (!n) {
        *msg = NULL;
        return SYS_MBOX_EMPTY;
    }

    return 0;
}

uint32_t sys_arch_mbox_fetch(struct sys_mbox **mb, void **msg, uint32_t timeout)
{
    unsigned int n;
    uint32_t poll_ts = 0;
    uint32_t time_needed = 0;
    struct sys_mbox *mbox = *mb;

    n = gazelle_st_ring_dequeue_burst(mbox->ring, msg, 1);

    if (timeout > 0)
        poll_ts = sys_now();

    while (!n) {
        if (timeout > 0) {
            time_needed = sys_now() - poll_ts;
            if (time_needed >= timeout) {
                return SYS_ARCH_TIMEOUT;
            }
        }

        (void)mbox->wait_fn();

        n = gazelle_st_ring_dequeue_burst(mbox->ring, msg, 1);
    }

    return time_needed;
}

int sys_mbox_empty(struct sys_mbox *mb)
{
    return rte_ring_count(mb->ring) == 0;
}

/*
 * Threads
 * */
sys_thread_t sys_thread_new(const char *name, lwip_thread_fn function, void *arg, int stacksize, int prio)
{
    int err;
    pthread_t tid;
    struct sys_thread *thread;

    thread = (struct sys_thread *)malloc(sizeof(struct sys_thread));
    if (thread == NULL) {
        LWIP_DEBUGF(SYS_DEBUG, ("sys_thread_new: malloc sys_thread failed\n"));
        rte_exit(EXIT_FAILURE, "malloc sys_thread failed\n");
    }

    err = pthread_create(&tid, NULL, (void*(*)(void *))function, arg);
    if (err > 0) {
        LWIP_DEBUGF(SYS_DEBUG, ("sys_thread_new: pthread_create failed\n"));
        rte_exit(EXIT_FAILURE, "pthread_create failed\n");
    }

    err = pthread_setname_np(tid, name);
    if (err > 0) {
        LWIP_DEBUGF(SYS_DEBUG, ("sys_thread_new: pthread_setname_np failed\n"));
    }
    thread->tid = tid;
    thread->stacksize = stacksize;
    thread->prio = prio;

    return thread;
}

/*
 * Semaphore
 * */
err_t sys_sem_new(struct sys_sem **sem, uint8_t count)
{
    *sem = (struct sys_sem *)memp_malloc(MEMP_SYS_SEM);
    if ((*sem) == NULL) {
        return ERR_MEM;
    }
    (*sem)->c = 0;
    (*sem)->wait_fn = mbox_wait_func;
    return ERR_OK;
}

void sys_sem_signal(struct sys_sem **s)
{
    struct sys_sem *sem = NULL;
    LWIP_ASSERT("invalid sem", (s != NULL) && (*s != NULL));
    sem = *s;
    ++(sem->c);
}

static uint32_t cond_wait(struct sys_sem *sem, uint32_t timeout)
{
    uint32_t used_ms = 0;
    uint32_t poll_ts;

    if (timeout == 0) {
        (void)sem->wait_fn();
        return 0;
    }

    poll_ts = sys_now();

    while (used_ms < timeout) {
        if (sem->c > 0)
            return timeout - used_ms;

        (void)sem->wait_fn();
        used_ms = sys_now() - poll_ts;
    }

    return SYS_ARCH_TIMEOUT;
}

uint32_t sys_arch_sem_wait(struct sys_sem **s, uint32_t timeout)
{
    uint32_t time_needed = 0;
    struct sys_sem *sem = NULL;
    LWIP_ASSERT("invalid sem", (s != NULL) && (*s != NULL));
    sem = *s;

    while (sem->c <= 0) {
        if (timeout > 0) {
            time_needed = cond_wait(sem, timeout);

            if (time_needed == SYS_ARCH_TIMEOUT) {
                return SYS_ARCH_TIMEOUT;
            }
        } else {
            cond_wait(sem, 0);
        }
    }

    sem->c--;
    return time_needed;
}

void sys_sem_free(struct sys_sem **s)
{
    if ((s != NULL) && (*s != SYS_SEM_NULL))
        memp_free(MEMP_SYS_SEM, *s);
}

/*
 * Mutex
 * */
err_t sys_mutex_new(struct sys_mutex **mutex)
{
    return ERR_OK;
}

void sys_mutex_lock(struct sys_mutex **mutex)
{
}

void sys_mutex_unlock(struct sys_mutex **mutex)
{
}

void sys_mutex_free(struct sys_mutex **mutex)
{
}

/* Timer from DPDK */
void sys_calibrate_tsc(void)
{
#define MS_PER_SEC  1E3
    uint64_t freq = rte_get_tsc_hz();

    if (cycles_per_ms == 0) {
        cycles_per_ms = (freq + MS_PER_SEC - 1) / MS_PER_SEC;
    }
    if (sys_start_ms == 0) {
        sys_start_ms = rte_rdtsc() / cycles_per_ms;
    }
}

uint32_t sys_now(void)
{
    uint64_t cur_ms = rte_rdtsc() / cycles_per_ms;
    return (uint32_t)(cur_ms - sys_start_ms);
}

/*
 * Critical section
 * */
sys_prot_t sys_arch_protect(void)
{
    return 0;
}

void sys_arch_unprotect(sys_prot_t pval)
{
}

extern void dump_stack(const char *msg, int fd);

/*
 * Hugepage memory manager
 * */
uint8_t *sys_hugepage_malloc(const char *name, uint32_t size)
{
    const struct rte_memzone *mz;

    mz = rte_memzone_reserve(name, size, rte_socket_id(), 0);
    if (mz == NULL) {
        MY_LWIP_ERRLOG("rte_memzone_reserve error: name=%s, size=%u, errcode=%d", name, size, rte_errno);
        dump_stack("sys_hugepage_malloc", -1);
        rte_exit(EXIT_FAILURE, "failed to reserver memory for mempool[%s]\n", name);
        return NULL;
    }

    memset(mz->addr, 0, mz->len);
    hugepage_stats.tot_len += mz->len;

    return (uint8_t*)mz->addr;
}
