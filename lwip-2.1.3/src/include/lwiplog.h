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

#ifndef __LWIPLOG_H__
#define __LWIPLOG_H__

#include <stdio.h>
#include <sys/syscall.h>
#include <unistd.h>

#include <rte_log.h>

#include "lwipopts.h"

#if GAZELLE_USE_DPDK_LOG

#define LWIP_LOG_WARN   LWIP_DBG_LEVEL_WARNING
#define LWIP_LOG_ERROR  LWIP_DBG_LEVEL_SERIOUS
#define LWIP_LOG_FATAL  LWIP_DBG_LEVEL_SEVERE

#define LWIP_PLATFORM_LOG(level, fmt, ...) \
do { \
    if ((level) & LWIP_LOG_FATAL) { \
        RTE_LOG(ERR, EAL, fmt, ##__VA_ARGS__); \
        abort();                             \
    } else if ((level) & LWIP_LOG_ERROR) { \
        RTE_LOG(ERR, EAL, fmt, ##__VA_ARGS__); \
    } else if ((level) & LWIP_LOG_WARN) { \
        RTE_LOG(WARNING, EAL, fmt, ##__VA_ARGS__); \
    } else { \
        RTE_LOG(INFO, EAL, fmt, ##__VA_ARGS__); \
    } \
} while(0)


#define LWIP_PLATFORM_DIAG(x)

#define ESC_ARGS(...) __VA_ARGS__
#define STRIP_BRACES(args) args

#define LWIP_PLATFORM_ASSERT(x) \
do { LWIP_PLATFORM_LOG(LWIP_LOG_FATAL, "Assertion \"%s\" failed at line %d in %s\n", \
     x, __LINE__, __FILE__); abort();} while(0)

#else

#define LWIP_PLATFORM_LOG(debug, message)

#endif /* GAZELLE_USE_DPDK_LOG */

extern void my_lwip_log(const char *func, const char *fmt, ...);

#if GAZELLE_USE_MY_LWIP_LOG

#define MY_LWIP_LOG(fmt, ...) \
	my_lwip_log(__FUNCTION__, (fmt), ## __VA_ARGS__);

#else
    #define MY_LWIP_LOG(fmt, ...)
#endif 

#if GAZELLE_USE_MY_LWIP_TEST_LOG

#define MY_LWIP_TEST_LOG(fmt, ...) \
	my_lwip_log(__FUNCTION__, (fmt), ## __VA_ARGS__);

#else
    #define MY_LWIP_TEST_LOG(fmt, ...)
#endif 

///
#if GAZELLE_USE_MY_LWIP_ERRLOG

#define MY_LWIP_ERRLOG(fmt, ...) \
	my_lwip_log(__FUNCTION__, (fmt), ## __VA_ARGS__);

#else
    #define MY_LWIP_ERRLOG(fmt, ...)
#endif

///
#if GAZELLE_USE_MY_LWIP_RSSLOG

#define MY_LWIP_RSSLOG(fmt, ...) \
	my_lwip_log(__FUNCTION__, (fmt), ## __VA_ARGS__);

#else
    #define MY_LWIP_RSSLOG(fmt, ...)
#endif 

#endif /* __LWIPLOG_H__ */
