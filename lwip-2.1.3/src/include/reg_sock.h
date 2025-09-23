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

#ifndef __REG_SOCK_H__
#define __REG_SOCK_H__

enum reg_ring_type {
    REG_RING_TCP_LISTEN = 0,
    REG_RING_TCP_LISTEN_CLOSE,
    REG_RING_TCP_CONNECT,
    REG_RING_TCP_CONNECT_CLOSE,
    RING_REG_MAX,
};

struct gazelle_quintuple {
	uint32_t protocol;
    /* net byte order */
    uint16_t src_port;
    uint16_t dst_port;
    uint32_t src_ip;
    uint32_t dst_ip;
};

static inline const char*
__my_reg_type_2str(enum reg_ring_type reg_type)
{
  switch (reg_type)
  {
  case REG_RING_TCP_LISTEN:
    return "LISTEN";
  case REG_RING_TCP_LISTEN_CLOSE:
    return "LISTEN_CLOSE";
  case REG_RING_TCP_CONNECT:
    return "CONNECT";
  case REG_RING_TCP_CONNECT_CLOSE:
    return "CONNECT_CLOSE";
  case RING_REG_MAX:
    return "REG_MAX";
  default:
    return "UNKNOW";
  }
}

struct reg_ring_msg {
    enum reg_ring_type type;

    uint32_t tid;
    struct gazelle_quintuple qtuple;
};

extern int vdev_reg_xmit(enum reg_ring_type type, struct gazelle_quintuple *qtuple);
extern bool port_in_stack_queue(uint32_t src_ip, uint32_t dst_ip, uint16_t src_port, uint16_t dst_port);

#endif /* __REG_SOCK_H__ */
