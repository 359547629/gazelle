/** Copyright (c) All rights reserved.
 * 
 * Author:		Fan tao tao
 * Email:	    359547629@qq.com
 * Date:		2022/09/16
 * Note:		
 *
 */
#ifdef __ND_WIN32__
#include "getopt.h"
#endif

#include "my_prot.h"

#include "my_tools.h"
#include <nd_core/nd_core.h>
#include <nd_core/nd_core.h>
#include <sys/epoll.h>


struct my_thread_s;

typedef struct 
{
    struct sockaddr_in listen_addr;
    int cnn_cnt;

    int efd;
    int listen_fd;

    /// thread
    struct my_thread_s *ths;
    int ths_cnt;
    int shutdown;
    int th_pos;
    int log_on;
}my_config_t;

my_config_t g_config;

typedef struct my_socket_s{
    nd_queue_t qnode;
    int fd;
    int rd_pos;
    int wr_pos;
    struct my_thread_s *th;

    char *snd_buf;
    char *rcv_buf;
    my_gdxq_header_t hd;

    unsigned can_wr:1;
    unsigned error:1;
    unsigned in_backlog:1;
    unsigned in_active:1; 
    unsigned is_get_hd : 1;
}my_socket_t;

typedef struct my_thread_s{
    pthread_t th;
    int active_sk_cnt;
    int tid;
    int efd;

    nd_queue_t sk_active_lst;

    nd_mutex_t sk_backlog_lock;
    nd_queue_t sk_backlog_lst;
}my_thread_t;


static int
__global_init()
{
    g_config.efd = -1;
    g_config.listen_fd = -1;
    g_config.ths = calloc(g_config.ths_cnt, sizeof(my_thread_t));

	g_config.listen_fd = my_socket_create(AF_INET, SOCK_STREAM, 
        (struct sockaddr*)&g_config.listen_addr, 
        sizeof(g_config.listen_addr));

    if (g_config.listen_fd == -1) {
        my_log("my_socket_create error");
        return -1;
    }

    socket_set_noblock(g_config.listen_fd, 1);

    g_config.efd = epoll_create(1024);
    if (g_config.efd == -1) {
        my_log("epoll_create error");
        return -1;
    }

    listen(g_config.listen_fd, 1024);

    struct epoll_event e;
    e.events = EPOLLIN | EPOLLET;
    e.data.fd = g_config.listen_fd;
    epoll_ctl(g_config.efd, EPOLL_CTL_ADD, g_config.listen_fd, &e);

	return 0;
}

static void 
__conn_close(my_socket_t *sk, int del)
{
    if (sk->fd != -1) {
        epoll_ctl(sk->th->efd, EPOLL_CTL_DEL, sk->fd, NULL);
        socket_close(sk->fd);
        sk->fd = -1;
    }

    if (sk->in_backlog) {
        sk->in_backlog = 0;
        nd_mutex_lock(&sk->th->sk_backlog_lock);
        nd_queue_remove(&sk->qnode);
        nd_mutex_unlock(&sk->th->sk_backlog_lock);
    }
    else if (sk->in_active) {
        sk->in_active = 0;
        nd_queue_remove(&sk->qnode);
        sk->th->active_sk_cnt--;
    }

    if (sk->snd_buf) {
        free(sk->snd_buf);
        sk->snd_buf = NULL;
    }

    if (sk->rcv_buf) {
        free(sk->rcv_buf);
        sk->rcv_buf = NULL;
    }
    
    if (del)
        free(sk);
}

static void
__global_uninit()
{
	if (g_config.efd != -1) close(g_config.efd);
	if (g_config.listen_fd != -1) socket_close(g_config.listen_fd);
    if (g_config.ths) free(g_config.ths);
}

static int 
__do_conn_read(my_socket_t *sk);

static int
__conn_bind_thread(int fd)
{
    my_thread_t *th;
    my_socket_t* sk;

    th = &g_config.ths[g_config.th_pos++ % g_config.ths_cnt];
    sk = calloc(1, sizeof(my_socket_t));
    sk->fd = fd;
    sk->th = th;
    sk->snd_buf = malloc(MY_GDXQ_MAX_BUF_SIZE);
    sk->rcv_buf = malloc(MY_GDXQ_MAX_BUF_SIZE);

    nd_mutex_lock(&th->sk_backlog_lock);
    nd_queue_insert_tail(&th->sk_backlog_lst, &sk->qnode);
    sk->in_backlog = 1;
    nd_mutex_unlock(&th->sk_backlog_lock);

    return 0;
}

static void
listen_loop()
{
    struct epoll_event ee[1];
    char addr_str[64];
    int n;

    while (!g_config.shutdown) {
        n = epoll_wait(g_config.efd, ee, sizeof(ee)/sizeof(ee[0]), 10);
        if (n < 1)
            continue;

        while (!g_config.shutdown) {
            struct sockaddr_in addr;
            socklen_t alen = sizeof(addr);
            int new_fd = accept(g_config.listen_fd, (struct sockaddr*)&addr, &alen);
            if (new_fd == -1) {
                break;
            }

            addr_to_str(addr_str, (struct sockaddr*)&addr, alen);
            my_log("accept a new connection: fd=%d, addr=%s\n", new_fd, addr_str);

            socket_set_tcpnodelay(new_fd, 1);
            __conn_bind_thread(new_fd);
        }
    }
}


static int
__send_ack(my_socket_t *sk)
{
    int r;

    if (!sk->can_wr || sk->error)
        return 0;

    while (!g_config.shutdown) {

        r = my_tcp_send(sk->fd, 
                sk->snd_buf + sk->wr_pos, 
                sk->hd.ack_len - sk->wr_pos);

        //my_log("[---]__send_ack r=%d, datalen=%d\n", r, sk->th->hd.ack_len - sk->wr_pos);

        if (r > 0) {
            sk->wr_pos += r;
            if (sk->wr_pos == sk->hd.ack_len ) {
                sk->wr_pos = 0;
                sk->can_wr = 0;
                break;
            }
        }

        if (r <= 0) {
            if (r == -2) {
                struct epoll_event e;
                e.events = EPOLLIN | EPOLLOUT | EPOLLET;
                e.data.ptr = sk;
                epoll_ctl(sk->th->efd, EPOLL_CTL_MOD, sk->fd, &e);
            }
            else {
                sk->error = 1;
            }
            break;
        }
    }

    return r;
}

static void
__conn_write_cb(my_socket_t *sk)
{
	__send_ack(sk);
}

static int 
__do_conn_read(my_socket_t *sk)
{
    int r = 0;

    for(;;) {
        r = my_tcp_recv(sk->fd, 
                sk->rcv_buf + sk->rd_pos, 
                MY_GDXQ_MAX_BUF_SIZE - sk->rd_pos);

        //my_log("__do_conn_read r=%d\n", r);

        if (r <= 0) {
            if (r != -2) sk->error = 1;
            break;
        }

        sk->rd_pos += r;

        if (!sk->is_get_hd) {
            if (sk->rd_pos >= MY_GDXQ_HEAD_SIZE) {
                sk->is_get_hd = 1;
                sk->hd.len = nd_ntohl(*(nd_uint32_t*)sk->rcv_buf);
                sk->hd.ack_len = nd_ntohl(*((nd_uint32_t*)sk->rcv_buf + 1));
                if (sk->hd.len > MY_GDXQ_MAX_BUF_SIZE ||
                    sk->hd.ack_len > MY_GDXQ_MAX_BUF_SIZE) {
                    my_log("__do_conn_read: error, invalid len or ack_len\n");
                    nd_assert(0);
                    sk->error = 1;
                    return -1;
                }

                *(nd_uint32_t*)sk->snd_buf = nd_htonl(sk->hd.ack_len);
                *((nd_uint32_t*)sk->snd_buf + 1) = nd_htonl(0);

                if (g_config.log_on) {
                    my_log("ping_data_len=%d, ack_data_len=%d\n", sk->hd.len, sk->hd.ack_len);
                }
            }
        }
        if (sk->is_get_hd){
            if (sk->rd_pos == sk->hd.len) {
                sk->is_get_hd = 0;
                sk->rd_pos = 0;
                sk->can_wr = 1;
                __send_ack(sk);
                break;
            }
            if (sk->rd_pos > sk->hd.len) {
                my_log("__do_conn_read: error, invalid len: sk->rd_pos=%d, sk->hd.len=%d\n", 
                    sk->rd_pos, sk->hd.len);
                nd_assert(0);
                sk->error = 1;
                return -1;
            }
        }
    }
    
    return r;
}

static void
__conn_read_cb(my_socket_t *sk)
{
    /// read event is EV_PERSIST
    __do_conn_read(sk);
}

static void
__thread_process_backlog_list(my_thread_t *th)
{
    nd_mutex_lock(&th->sk_backlog_lock);

    while (!nd_queue_is_empty(&th->sk_backlog_lst)) {
        nd_queue_t *node = nd_queue_head(&th->sk_backlog_lst);
        my_socket_t *sk = nd_container_of(node, my_socket_t, qnode);

        struct epoll_event e;

        e.events = EPOLLIN | EPOLLET;
        e.data.ptr = sk;
        epoll_ctl(th->efd, EPOLL_CTL_ADD, sk->fd, &e);

        nd_queue_remove(node);
        sk->in_backlog = 0;

        nd_queue_insert_tail(&th->sk_active_lst, &sk->qnode);
        sk->in_active = 1;

        //my_log("__thread_process_backlog_list: tid=%d\n", th->tid);
    }

    nd_mutex_unlock(&th->sk_backlog_lock); 
}

static void*
__thread_fun(void *arg)
{
    my_thread_t *t = (my_thread_t*)arg;
    struct epoll_event ee[64];
    int i, n;

    t->tid = nd_gettid();

    my_log("enter __thread_fun: tid=%d\n", t->tid);

    while (!g_config.shutdown) {
        
        __thread_process_backlog_list(t);

        n = epoll_wait(t->efd, ee, sizeof(ee)/sizeof(ee[0]), 5);
        if (n < 1) continue;

        for (i = 0; i < n; i++) {
            my_socket_t *sk = ee[i].data.ptr;
            if (ee[i].events & EPOLLIN) {
                __conn_read_cb(sk);
                if (sk->error) {
                    my_log("__conn_read_cb: conn error, closed, fd=%d, errno=%d\n", sk->fd, errno);
                    __conn_close(sk, 1);
                    continue;
                }
            }
            if (ee[i].events & EPOLLOUT) {
                /// 移除写事件
                struct epoll_event e;
                e.events = EPOLLIN | EPOLLET;
                e.data.ptr = sk;
                epoll_ctl(t->efd, EPOLL_CTL_MOD, sk->fd, &e);

                __conn_write_cb(sk);
                if (sk->error) {
                    my_log("__conn_write_cb: conn error, closed, fd=%d, errno=%d\n", sk->fd, errno);
                    __conn_close(sk, 1);
                }
            }
        }
        
    }
    
    my_log("leave __thread_fun: tid=%d\n", t->tid);
    return NULL;
}


static int
__init_th(my_thread_t *th)
{
    nd_queue_init(&th->sk_active_lst);
    nd_queue_init(&th->sk_backlog_lst);
    nd_mutex_init(&th->sk_backlog_lock);
    
    th->efd = epoll_create(1024);
    if (th->efd == -1) {
        my_log("__init_th: epoll_create error");
        return -1;
    }

    return 0;
}

static void
__uinit_th(my_thread_t *th)
{
    nd_mutex_destroy(&th->sk_backlog_lock);

    /// TODO: destroy @th->sk_active_lst
    nd_queue_t *que;
    my_socket_t *sk;
    while (!nd_queue_is_empty(&th->sk_active_lst)) {
        que = nd_queue_head(&th->sk_active_lst);
        sk = nd_queue_data(que, my_socket_t, qnode);
        nd_queue_remove(que);
        sk->in_active = 0;
        __conn_close(sk, 1);
    }

    /// TODO: destroy @th->sk_backlog_lst

    if (th->efd) close(th->efd);
}

static int
__create_th()
{
    int i;
    g_config.ths = calloc(g_config.ths_cnt, sizeof(my_thread_t));

    for (i = 0; i < g_config.ths_cnt; i++) {
        __init_th(&g_config.ths[i]);
        pthread_create(&g_config.ths[i].th, 0, __thread_fun, &g_config.ths[i]);
    }

    return 0;
}

static void
__wait_th()
{
    int i;

    g_config.shutdown = 1;

    if (!g_config.ths)
        return;

    for (i = 0; i < g_config.ths_cnt; i++) {
        pthread_join(g_config.ths[i].th, NULL);
        __uinit_th(&g_config.ths[i]);
    }

}

void signal_cb(int signal)
{
    g_config.shutdown = 1;
    if (g_config.listen_fd != -1) {
        socket_close(g_config.listen_fd);
        g_config.listen_fd = -1;
    }
}

static void
print_arg()
{
	static const char *str = "test_tcp_s [option]:\n"
                             "     -i: thread count\n"
                             "     -b: bind addr, ip:port\n"
                             "     -L: log on\n"
							 "     -h: help\n"
							 "eg: ./test_tcp_s -b 5000 -i 1 \n";
	my_log("%s", str);
}

static int
parse_arg(int argc, char **argv)
{
	int opt, baddr_valid = 1;

	while ((opt = getopt(argc, argv, "c:i:b:phL")) != -1) {
		switch (opt) {
        case 'i':
			my_log("-i, ths_cnt = %s\n", optarg);
			g_config.ths_cnt = atoi(optarg);
			break;
        case 'b':
			my_log("-b, bind addr = %s\n", optarg);
			if (0 != my_parser_addr_str(optarg, (struct sockaddr *)&g_config.listen_addr, 0))
			{
				printf("-b, invalid bind addr\n");
				return -1;
			}
			baddr_valid = 1;
            break;
        case 'L':
			my_log("-L, log on\n");
			g_config.log_on = 1;
			break;
		case 'h':
			print_arg();
			break;
		}
	}

    if (g_config.ths_cnt < 1) {
        printf("-i, invalid ths_cnt\n");
        return -1;
    }

    if (!baddr_valid) {
        printf("-b, invalid bind addr\n");
        return -1;
    }

	return 0;
}

int
main(int argc, char **argv)
{
    memset(&g_config, 0, sizeof(g_config));

    if (argc < 2) {
        print_arg();
        return -1;
    }
    
    signal(SIGINT, signal_cb);
    signal(SIGTERM, signal_cb);
	signal(SIGABRT, signal_cb);

    if (0 != parse_arg(argc, argv)) {
		printf("parse_arg error\n");
		print_arg();
		return -1;
	}

    if (0 != __global_init()) {
        printf("__global_init error\n");
		return -1;
    }

	__create_th();

    listen_loop();

    __wait_th();

do_end:
    __global_uninit();
	printf("app exit\n");
	return 0;
}
