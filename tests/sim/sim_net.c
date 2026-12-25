// The part of lwIP that web.c uses, on the computer's own sockets. Listens on 127.0.0.1 only.
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include "pico/stdlib.h"
#include "lwip/tcp.h"
#include "sim.h"

#define PCBS 24
int sim_port;
static struct tcp_pcb pcbs[PCBS];
static struct tcp_pcb *listener;

struct tcp_pcb *tcp_new_ip_type(int type) {
    (void)type;
    for (int i = 0; i < PCBS; i++) if (!pcbs[i].used) {
        memset(&pcbs[i], 0, sizeof pcbs[i]);
        pcbs[i].used = true; pcbs[i].fd = -1;
        return &pcbs[i];
    }
    return NULL;
}

err_t tcp_bind(struct tcp_pcb *p, const ip_addr_t *ip, u16_t port) {
    (void)ip; (void)port;                                        // the port of the simulator instead of 80
    p->fd = socket(AF_INET, SOCK_STREAM, 0);
    int on = 1;
    setsockopt(p->fd, SOL_SOCKET, SO_REUSEADDR, &on, sizeof on);
    struct sockaddr_in a = { .sin_family = AF_INET, .sin_port = htons((uint16_t)sim_port), .sin_addr.s_addr = htonl(INADDR_LOOPBACK) };
    socklen_t n = sizeof a;
    if (bind(p->fd, (struct sockaddr *)&a, sizeof a) || getsockname(p->fd, (struct sockaddr *)&a, &n)) return ERR_VAL;
    sim_port = ntohs(a.sin_port);
    return ERR_OK;
}

struct tcp_pcb *tcp_listen_with_backlog(struct tcp_pcb *p, int backlog) {
    listen(p->fd, backlog);
    fcntl(p->fd, F_SETFL, O_NONBLOCK);
    return listener = p;
}

err_t tcp_write(struct tcp_pcb *p, const void *data, u16_t len, int flags) {
    (void)flags;
    if (len > tcp_sndbuf(p)) return ERR_MEM;
    memcpy(p->out + p->out_n, data, len);
    p->out_n += len;
    return ERR_OK;
}

static uint32_t send_some(struct tcp_pcb *p) {
    ssize_t n = p->out_n ? send(p->fd, p->out, p->out_n, MSG_NOSIGNAL) : 0;
    if (n <= 0) return 0;
    memmove(p->out, p->out + n, p->out_n - (size_t)n);
    p->out_n -= (uint32_t)n;
    return (uint32_t)n;
}

err_t tcp_close(struct tcp_pcb *p) { send_some(p); close(p->fd); p->used = false; return ERR_OK; }

void tcp_abort(struct tcp_pcb *p) {
    struct linger hard = { 1, 0 };                               // a reset, so that the other end sees a broken connection
    setsockopt(p->fd, SOL_SOCKET, SO_LINGER, &hard, sizeof hard);
    close(p->fd); p->used = false;
}

void tcp_poll(struct tcp_pcb *p, tcp_poll_fn f, int half_seconds) {
    p->poll = f; p->poll_every = (uint64_t)half_seconds * 500000u; p->t_poll = time_us_64();
}

u16_t pbuf_copy_partial(const struct pbuf *p, void *dst, u16_t len, u16_t offset) {
    memcpy(dst, p->data + offset, len);
    return len;
}

void sim_net(void) {
    if (!listener) return;
    int fd;
    while ((fd = accept(listener->fd, NULL, NULL)) >= 0) {
        struct tcp_pcb *p = tcp_new_ip_type(IPADDR_TYPE_ANY);
        if (!p) { close(fd); break; }
        fcntl(fd, F_SETFL, O_NONBLOCK);
        p->fd = fd;
        listener->accept(listener->arg, p, ERR_OK);
    }
    for (int i = 0; i < PCBS; i++) {
        struct tcp_pcb *p = &pcbs[i];
        if (!p->used || p == listener) continue;
        if (p->recv) {
            uint8_t b[TCP_MSS];
            ssize_t n = recv(p->fd, b, sizeof b, 0);
            struct pbuf in = { .tot_len = (uint16_t)(n > 0 ? n : 0), .data = b };
            if (n > 0) p->recv(p->arg, p, &in, ERR_OK);
            else if (n == 0) p->recv(p->arg, p, NULL, ERR_OK);
            else if (errno != EAGAIN && errno != EWOULDBLOCK) {   // broken: gone before the error function is called, as in lwIP
                tcp_err_fn e = p->err; void *arg = p->arg;
                close(p->fd); p->used = false;
                if (e) e(arg, ERR_ABRT);
            }
        }
        if (!p->used) continue;
        uint32_t sent = send_some(p);
        if (sent && p->sent) p->sent(p->arg, p, (u16_t)sent);
        if (p->used && p->poll && time_us_64() - p->t_poll >= p->poll_every) {
            p->t_poll = time_us_64();
            p->poll(p->arg, p);
        }
    }
}

void sim_net_wait(int ms) {
    struct pollfd f[PCBS + 1] = { { .fd = 0, .events = POLLIN } };
    nfds_t n = 1;
    for (int i = 0; i < PCBS; i++) if (pcbs[i].used)
        f[n++] = (struct pollfd){ .fd = pcbs[i].fd, .events = (short)(POLLIN | (pcbs[i].out_n ? POLLOUT : 0)) };
    poll(f, n, ms);
}
