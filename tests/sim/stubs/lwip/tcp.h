// Test stub (tests/sim): the part of lwIP's raw TCP API that web.c uses, on the computer's own sockets (sim_net.c).
#pragma once
#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
#include "lwip/ip_addr.h"
typedef int8_t err_t;
typedef uint16_t u16_t;
enum { ERR_OK = 0, ERR_MEM = -1, ERR_VAL = -6, ERR_ABRT = -13 };
#define TCP_MSS 1460
#define TCP_WRITE_FLAG_COPY 1
#define TCP_WRITE_FLAG_MORE 2
#define IPADDR_TYPE_ANY 0
#define IP_ANY_TYPE ((const ip_addr_t *)0)
#define SIM_SEND_BUFFER (8 * TCP_MSS)
struct pbuf { uint16_t tot_len; const uint8_t *data; };
struct tcp_pcb;
typedef err_t (*tcp_accept_fn)(void *arg, struct tcp_pcb *pcb, err_t err);
typedef err_t (*tcp_recv_fn)(void *arg, struct tcp_pcb *pcb, struct pbuf *p, err_t err);
typedef err_t (*tcp_sent_fn)(void *arg, struct tcp_pcb *pcb, u16_t len);
typedef err_t (*tcp_poll_fn)(void *arg, struct tcp_pcb *pcb);
typedef void (*tcp_err_fn)(void *arg, err_t err);
struct tcp_pcb {
    bool used;
    int fd;
    void *arg;
    tcp_accept_fn accept; tcp_recv_fn recv; tcp_sent_fn sent; tcp_poll_fn poll; tcp_err_fn err;
    ip_addr_t local_ip, remote_ip;
    uint8_t out[SIM_SEND_BUFFER];
    uint32_t out_n;
    uint64_t t_poll, poll_every;
};
struct tcp_pcb *tcp_new_ip_type(int type);
err_t tcp_bind(struct tcp_pcb *pcb, const ip_addr_t *ip, u16_t port);
struct tcp_pcb *tcp_listen_with_backlog(struct tcp_pcb *pcb, int backlog);
err_t tcp_write(struct tcp_pcb *pcb, const void *data, u16_t len, int flags);
err_t tcp_close(struct tcp_pcb *pcb);
void tcp_abort(struct tcp_pcb *pcb);
void tcp_poll(struct tcp_pcb *pcb, tcp_poll_fn f, int half_seconds);
static inline void tcp_arg(struct tcp_pcb *p, void *arg) { p->arg = arg; }
static inline void tcp_accept(struct tcp_pcb *p, tcp_accept_fn f) { p->accept = f; }
static inline void tcp_recv(struct tcp_pcb *p, tcp_recv_fn f) { p->recv = f; }
static inline void tcp_sent(struct tcp_pcb *p, tcp_sent_fn f) { p->sent = f; }
static inline void tcp_err(struct tcp_pcb *p, tcp_err_fn f) { p->err = f; }
static inline void tcp_recved(struct tcp_pcb *p, u16_t n) { (void)p; (void)n; }
static inline err_t tcp_output(struct tcp_pcb *p) { (void)p; return ERR_OK; }
static inline uint32_t tcp_sndbuf(const struct tcp_pcb *p) { return SIM_SEND_BUFFER - p->out_n; }
static inline uint32_t tcp_sndqueuelen(const struct tcp_pcb *p) { return p->out_n; }
static inline uint8_t pbuf_get_at(const struct pbuf *p, u16_t i) { return p->data[i]; }
u16_t pbuf_copy_partial(const struct pbuf *p, void *dst, u16_t len, u16_t offset);
static inline void pbuf_free(struct pbuf *p) { (void)p; }
