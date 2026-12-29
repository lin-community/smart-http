#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <pthread.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/event.h>
#include <sys/socket.h>
#include <sys/types.h>
#include <unistd.h>

#define MAX_BATCH 64
#define RBUF_SZ   16384

static const char SINGLE_RESP[] =
    "HTTP/1.1 200 OK\r\n"
    "Content-Type: text/plain\r\n"
    "Content-Length: 13\r\n"
    "Connection: keep-alive\r\n"
    "\r\n"
    "Hello, World!";

static char *g_resp_batch[MAX_BATCH + 1];
static size_t g_resp_len[MAX_BATCH + 1];

typedef struct {
    int fd;
    size_t rlen;
    char rbuf[RBUF_SZ];
    const char *wptr;
    size_t wrem;
    int w_armed;
} SConn;

typedef struct {
    int kq;
} Worker;

static void init_resp_batches(void) {
    size_t slen = sizeof(SINGLE_RESP) - 1;
    for (int k = 1; k <= MAX_BATCH; k++) {
        g_resp_len[k] = slen * (size_t)k;
        g_resp_batch[k] = (char *)malloc(g_resp_len[k]);
        for (int j = 0; j < k; j++) {
            memcpy(g_resp_batch[k] + (size_t)j * slen, SINGLE_RESP, slen);
        }
    }
}

static void close_sconn(SConn *c) {
    if (c->fd >= 0) close(c->fd);
    free(c);
}

static void *worker_loop(void *arg) {
    Worker *w = (Worker *)arg;
    struct kevent evs[128];

    while (1) {
        int n = kevent(w->kq, NULL, 0, evs, 128, NULL);
        if (n < 0) {
            if (errno == EINTR) continue;
            break;
        }
        for (int i = 0; i < n; i++) {
            SConn *c = (SConn *)evs[i].udata;
            if (!c) continue;

            if (evs[i].flags & EV_ERROR) {
                close_sconn(c);
                continue;
            }

            if (evs[i].filter == EVFILT_WRITE) {
                int dead = 0;
                while (c->wrem > 0) {
                    ssize_t wr = write(c->fd, c->wptr, c->wrem);
                    if (wr > 0) {
                        c->wptr += wr;
                        c->wrem -= (size_t)wr;
                    } else if (wr < 0 && errno == EINTR) {
                        continue;
                    } else if (wr < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
                        break;
                    } else {
                        dead = 1;
                        break;
                    }
                }
                if (dead) {
                    close_sconn(c);
                    continue;
                }
                if (c->wrem == 0 && c->w_armed) {
                    struct kevent ev;
                    EV_SET(&ev, c->fd, EVFILT_WRITE, EV_DELETE, 0, 0, NULL);
                    kevent(w->kq, &ev, 1, NULL, 0, NULL);
                    c->w_armed = 0;
                }
            } else if (evs[i].filter == EVFILT_READ) {
                int dead = 0;
                while (1) {
                    if (c->rlen >= RBUF_SZ) {
                        dead = 1;
                        break;
                    }
                    ssize_t rd = read(c->fd, c->rbuf + c->rlen, RBUF_SZ - c->rlen);
                    if (rd > 0) {
                        c->rlen += (size_t)rd;
                        int count = 0;
                        size_t pos = 0;
                        while (pos + 3 < c->rlen && count < MAX_BATCH) {
                            /* Find \r\n\r\n */
                            size_t j = pos;
                            int found = 0;
                            for (; j + 3 < c->rlen; j++) {
                                if (c->rbuf[j] == '\r' && c->rbuf[j + 1] == '\n' &&
                                    c->rbuf[j + 2] == '\r' && c->rbuf[j + 3] == '\n') {
                                    pos = j + 4;
                                    count++;
                                    found = 1;
                                    break;
                                }
                            }
                            if (!found) break;
                        }
                        if (pos > 0) {
                            size_t rem = c->rlen - pos;
                            if (rem > 0) memmove(c->rbuf, c->rbuf + pos, rem);
                            c->rlen = rem;
                        }
                        if (count > 0) {
                            const char *out = g_resp_batch[count];
                            size_t out_len = g_resp_len[count];
                            size_t off = 0;
                            while (off < out_len) {
                                ssize_t wr = write(c->fd, out + off, out_len - off);
                                if (wr > 0) {
                                    off += (size_t)wr;
                                } else if (wr < 0 && errno == EINTR) {
                                    continue;
                                } else if (wr < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
                                    c->wptr = out + off;
                                    c->wrem = out_len - off;
                                    if (!c->w_armed) {
                                        struct kevent ev;
                                        EV_SET(&ev, c->fd, EVFILT_WRITE, EV_ADD | EV_CLEAR, 0, 0, c);
                                        kevent(w->kq, &ev, 1, NULL, 0, NULL);
                                        c->w_armed = 1;
                                    }
                                    break;
                                } else {
                                    dead = 1;
                                    break;
                                }
                            }
                            if (dead) break;
                        }
                    } else if (rd == 0) {
                        dead = 1;
                        break;
                    } else if (errno == EINTR) {
                        continue;
                    } else if (errno == EAGAIN || errno == EWOULDBLOCK) {
                        break;
                    } else {
                        dead = 1;
                        break;
                    }
                }
                if (dead) {
                    close_sconn(c);
                    continue;
                }
            }
        }
    }
    return NULL;
}

int main(int argc, char **argv) {
    signal(SIGPIPE, SIG_IGN);
    int port = 18080;
    int workers = 8;
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "-port") == 0 && i + 1 < argc) port = atoi(argv[++i]);
        else if (strcmp(argv[i], "-workers") == 0 && i + 1 < argc) workers = atoi(argv[++i]);
    }
    if (workers < 1) workers = 1;

    init_resp_batches();

    Worker *ws = (Worker *)calloc((size_t)workers, sizeof(Worker));
    pthread_t *tids = (pthread_t *)calloc((size_t)workers, sizeof(pthread_t));
    for (int i = 0; i < workers; i++) {
        ws[i].kq = kqueue();
        pthread_create(&tids[i], NULL, worker_loop, &ws[i]);
    }

    int lfd = socket(AF_INET, SOCK_STREAM, 0);
    int one = 1;
    setsockopt(lfd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_port = htons((uint16_t)port);
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (bind(lfd, (struct sockaddr *)&addr, sizeof(addr)) < 0) {
        perror("bind");
        return 1;
    }
    if (listen(lfd, 4096) < 0) {
        perror("listen");
        return 1;
    }

    fprintf(stderr, "c_http_server listening on 127.0.0.1:%d workers=%d\n", port, workers);
    fflush(stderr);

    unsigned int rr = 0;
    while (1) {
        int cfd = accept(lfd, NULL, NULL);
        if (cfd < 0) {
            if (errno == EINTR) continue;
            break;
        }
        int fl = fcntl(cfd, F_GETFL, 0);
        fcntl(cfd, F_SETFL, fl | O_NONBLOCK);
        setsockopt(cfd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));

        SConn *c = (SConn *)calloc(1, sizeof(SConn));
        c->fd = cfd;
        int widx = (int)(rr++ % (unsigned int)workers);
        struct kevent ev;
        EV_SET(&ev, cfd, EVFILT_READ, EV_ADD | EV_CLEAR, 0, 0, c);
        kevent(ws[widx].kq, &ev, 1, NULL, 0, NULL);
    }
    return 0;
}
