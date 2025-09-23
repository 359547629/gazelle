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

#ifndef __LSTACK_LOG_H__
#define __LSTACK_LOG_H__

#include <stdio.h>
#include <syslog.h>
#include <rte_log.h>

#define RTE_LOGTYPE_LSTACK              RTE_LOGTYPE_USER1
#define LSTACK_EXIT(a, fmt, ...)        rte_exit(a, "%s:%d "fmt, __FUNCTION__, __LINE__, ##__VA_ARGS__)
#define LSTACK_LOG(a, b, fmt, ...)      (void)RTE_LOG(a, b, "%s:%d "fmt, __FUNCTION__, __LINE__, ##__VA_ARGS__)

#define LSTACK_INFO                     LOG_INFO
#define LSTACK_ERR                      LOG_ERR

/* before rte_eal_init */
#define LSTACK_PRE_LOG(level, fmt, ...) \
do { \
    syslog(level, ""fmt"", ##__VA_ARGS__);  \
} while (0)

static inline void lstack_prelog_init(const char *name)
{
    openlog(name, LOG_CONS | LOG_PID, LOG_USER);
}
static inline void lstack_prelog_uninit(void)
{
    closelog();
}

void my_log(const char * level, const char *func, const char *fmt, ...);

struct sockaddr;
int my_addr_to_str(char* buf, const struct sockaddr *addr, int socklen);

/// net order byte
int __my_addr_to_str(char* buf, uint32_t ip, uint16_t port);

struct rte_mbuf;
extern void __my_lstack_log_mbuf(const char* tag_msg, const struct rte_mbuf *m);

/// 开启lstack 自定义错误日志
#define GAZELLE_USE_MY_LSTACK_ERRLOG 1

/// 开启lstack 自定义日志
#define GAZELLE_USE_MY_LSTACK_LOG 0

/// 开启lstack 跟踪socketd相关调用的日志, 如: socket, connect, send, recv ...
#define GAZELLE_USE_MY_LSTACK_SOCKETCALL_LOG 0

/// 开启lstack dev自定义日志
#define GAZELLE_USE_MY_LSTACK_DEV_LOG 0

/// 开启lstack rss自定义日志
#define GAZELLE_USE_MY_LSTACK_RSS_LOG 0

#if GAZELLE_USE_MY_LSTACK_ERRLOG
    #define MYERRLOG(fmt, ...) \
        my_log("ERROR", __FUNCTION__, (fmt), ## __VA_ARGS__)

#else
    #define MYERRLOG(fmt, ...)
#endif

#if GAZELLE_USE_MY_LSTACK_DEV_LOG

    #define MY_DEV_LOG(fmt, ...) \
        my_log("DEV", __FUNCTION__, (fmt), ## __VA_ARGS__)

    #define __dev_lstack_log_mbuf    __my_lstack_log_mbuf

#else
    #define MY_DEV_LOG(fmt, ...)
    #define __dev_lstack_log_mbuf(x, y)
#endif

#if GAZELLE_USE_MY_LSTACK_RSS_LOG

    #define MY_RSS_LOG(fmt, ...) \
        my_log("RSS", __FUNCTION__, (fmt), ## __VA_ARGS__)

    #define __rss_lstack_log_mbuf    __my_lstack_log_mbuf
#else
    #define MY_RSS_LOG(fmt, ...)
    #define __rss_lstack_log_mbuf(x, y)
#endif

#if GAZELLE_USE_MY_LSTACK_LOG
    #define MYLOG(fmt, ...) \
        my_log(NULL, __FUNCTION__, (fmt), ## __VA_ARGS__)

#else
    #define MYLOG(fmt, ...)
#endif

#if GAZELLE_USE_MY_LSTACK_SOCKETCALL_LOG
    #define MY_SKCALL_LOG(fmt, ...) \
        my_log("SKCALL", __FUNCTION__, (fmt), ## __VA_ARGS__)

#else
    #define MY_SKCALL_LOG(fmt, ...)
#endif


#endif /* __LSTACK_LOG_H__ */
