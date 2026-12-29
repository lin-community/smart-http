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
#include <strings.h>
#include <sys/event.h>
#include <sys/socket.h>
#include <sys/types.h>
#include <time.h>
#include <unistd.h>

/*
 * Histogram design (exact up to 10s, O(1) record, zero sampling error):
 *   [0 .. 9999]        : 1 us resolution  (0 .. 9,999 us)
 *   [10000 .. 18999]   : 10 us resolution (10,000 .. 99,999 us)
 *   [19000 .. 28899]   : 1 ms resolution  (100 ms .. 9,999 ms)
 *   [28900]            : >= 10,000 ms overflow
 */
#define HIST_BINS 28901
#define RBUF_CAP  (64 * 1024)

static inline int hist_bin(uint64_t us) {
    if (us < 10000) return (int)us;
    if (us < 100000) return 10000 + (int)((us - 10000) / 10);
    if (us < 10000000) return 19000 + (int)((us - 100000) / 1000);
    return 28900;
}

static inline uint64_t hist_bin_to_us(int b) {
    if (b < 10000) return (uint64_t)b;
    if (b < 19000) return 10000 + (uint64_t)(b - 10000) * 10;
    if (b < 28900) return 100000 + (uint64_t)(b - 19000) * 1000;
    return 10000000;
}

static inline uint64_t now_ns(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000000ULL + (uint64_t)ts.tv_nsec;
}

typedef struct {
    int fd;
    int connecting;
    int write_armed;
    size_t write_off;
    int resp_in_batch;
    int close_after;
    uint64_t batch_start_ns;
    size_t rlen;
    char rbuf[RBUF_CAP];
} Conn;

typedef struct {
    int tid;
    const char *host;
    int port;
    int conns;
    int pipeline;
    const char *req_buf;
    size_t req_len;
    uint64_t *start_ns_ptr;
    uint64_t warmup_ns;
    uint64_t duration_ns;

    pthread_mutex_t *gate_mu;
    pthread_cond_t *gate_cv;
    int *ready_count;
    int total_threads;
    int *go_flag;

    uint64_t ok_reqs;
    uint64_t err_io;
    uint64_t err_status;
    uint64_t reconnects;
    uint64_t bytes_rx;
    uint64_t lat_count;
    uint64_t hist[HIST_BINS];
} WorkerArgs;

static int set_nonblock_nodelay(int fd) {
    int fl = fcntl(fd, F_GETFL, 0);
    if (fl < 0 || fcntl(fd, F_SETFL, fl | O_NONBLOCK) < 0) return -1;
    int one = 1;
    setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));
    return 0;
}

static void conn_close(Conn *c) {
    if (c->fd >= 0) {
        close(c->fd);
        c->fd = -1;
    }
    c->connecting = 0;
    c->write_armed = 0;
    c->write_off = 0;
    c->resp_in_batch = 0;
    c->close_after = 0;
    c->rlen = 0;
}

static int conn_start_connect(Conn *c, int kq, const struct sockaddr_in *addr) {
    conn_close(c);
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) return -1;
    if (set_nonblock_nodelay(fd) < 0) {
        close(fd);
        return -1;
    }
    int rc = connect(fd, (const struct sockaddr *)addr, sizeof(*addr));
    c->fd = fd;
    if (rc == 0) {
        c->connecting = 0;
        struct kevent ev[2];
        EV_SET(&ev[0], fd, EVFILT_READ, EV_ADD | EV_CLEAR, 0, 0, c);
        EV_SET(&ev[1], fd, EVFILT_WRITE, EV_ADD | EV_CLEAR, 0, 0, c);
        kevent(kq, ev, 2, NULL, 0, NULL);
        c->write_armed = 1;
        return 0;
    }
    if (errno == EINPROGRESS) {
        c->connecting = 1;
        struct kevent ev[2];
        EV_SET(&ev[0], fd, EVFILT_READ, EV_ADD | EV_CLEAR, 0, 0, c);
        EV_SET(&ev[1], fd, EVFILT_WRITE, EV_ADD | EV_CLEAR, 0, 0, c);
        kevent(kq, ev, 2, NULL, 0, NULL);
        c->write_armed = 1;
        return 0;
    }
    close(fd);
    c->fd = -1;
    return -1;
}

static int conn_try_write(Conn *c, int kq, WorkerArgs *wa, uint64_t now) {
    if (c->write_off == 0) {
        c->batch_start_ns = now;
    }
    while (c->write_off < wa->req_len) {
        ssize_t n = write(c->fd, wa->req_buf + c->write_off, wa->req_len - c->write_off);
        if (n > 0) {
            c->write_off += (size_t)n;
        } else if (n < 0 && errno == EINTR) {
            continue;
        } else if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
            if (!c->write_armed) {
                struct kevent ev;
                EV_SET(&ev, c->fd, EVFILT_WRITE, EV_ADD | EV_CLEAR, 0, 0, c);
                kevent(kq, &ev, 1, NULL, 0, NULL);
                c->write_armed = 1;
            }
            return 0;
        } else {
            return -1;
        }
    }
    if (c->write_armed) {
        struct kevent ev;
        EV_SET(&ev, c->fd, EVFILT_WRITE, EV_DELETE, 0, 0, NULL);
        kevent(kq, &ev, 1, NULL, 0, NULL);
        c->write_armed = 0;
    }
    return 1; /* full batch written */
}

/*
 * Parse as many complete HTTP/1.1 responses as possible in c->rbuf[0..c->rlen).
 * Returns:
 *   0  -> OK, continue
 *  -1  -> protocol/status error
 *   1  -> Connection: close received after completing >= 1 valid response
 */
static int conn_parse_responses(Conn *c, WorkerArgs *wa, uint64_t now, int *batch_done) {
    size_t pos = 0;
    *batch_done = 0;

    while (c->rlen - pos >= 12) {
        const char *p = c->rbuf + pos;
        size_t rem = c->rlen - pos;

        /* Find end of headers \r\n\r\n */
        const char *hdr_end = NULL;
        for (size_t i = 0; i + 3 < rem; i++) {
            if (p[i] == '\r' && p[i + 1] == '\n' && p[i + 2] == '\r' && p[i + 3] == '\n') {
                hdr_end = p + i + 4;
                break;
            }
        }
        if (!hdr_end) {
            break; /* need more bytes */
        }

        /* Strictly validate HTTP/1.1 200 */
        if (memcmp(p, "HTTP/1.1 200", 12) != 0) {
            wa->err_status++;
            return -1;
        }

        /* Scan headers for Content-Length and Connection: close */
        long content_len = 0;
        int is_close = 0;
        const char *line = strstr(p, "\r\n");
        if (line && line < hdr_end) {
            line += 2;
            while (line + 2 < hdr_end) {
                const char *eol = strstr(line, "\r\n");
                if (!eol || eol >= hdr_end) break;
                size_t llen = (size_t)(eol - line);
                if (llen >= 15 && strncasecmp(line, "Content-Length:", 15) == 0) {
                    const char *v = line + 15;
                    while (v < eol && (*v == ' ' || *v == '\t')) v++;
                    content_len = strtol(v, NULL, 10);
                    if (content_len < 0) content_len = 0;
                } else if (llen >= 11 && strncasecmp(line, "Connection:", 11) == 0) {
                    const char *v = line + 11;
                    while (v < eol && (*v == ' ' || *v == '\t')) v++;
                    if ((size_t)(eol - v) >= 5 && strncasecmp(v, "close", 5) == 0) {
                        is_close = 1;
                    }
                }
                line = eol + 2;
            }
        }

        size_t hdr_bytes = (size_t)(hdr_end - p);
        size_t total_resp = hdr_bytes + (size_t)content_len;
        if (rem < total_resp) {
            break; /* incomplete body */
        }

        /* Valid complete 200 OK response! */
        pos += total_resp;
        wa->ok_reqs++;
        wa->bytes_rx += total_resp;
        c->resp_in_batch++;
        if (is_close) {
            c->close_after = 1;
        }

        if (c->resp_in_batch >= wa->pipeline) {
            if (*wa->start_ns_ptr > 0 && c->batch_start_ns >= *wa->start_ns_ptr) {
                uint64_t lat_us = (now > c->batch_start_ns) ? ((now - c->batch_start_ns) / 1000ULL) : 0;
                wa->hist[hist_bin(lat_us)]++;
                wa->lat_count++;
            }
            c->resp_in_batch = 0;
            c->write_off = 0;
            *batch_done = 1;
            if (c->close_after) {
                break;
            }
        } else if (is_close) {
            /* Server closed keep-alive mid-pipeline (e.g. maxKeepAliveRequests reached) */
            if (*wa->start_ns_ptr > 0 && c->batch_start_ns >= *wa->start_ns_ptr) {
                uint64_t lat_us = (now > c->batch_start_ns) ? ((now - c->batch_start_ns) / 1000ULL) : 0;
                wa->hist[hist_bin(lat_us)]++;
                wa->lat_count++;
            }
            break;
        }
    }

    if (pos > 0) {
        size_t rem = c->rlen - pos;
        if (rem > 0) {
            memmove(c->rbuf, c->rbuf + pos, rem);
        }
        c->rlen = rem;
    }

    if (c->close_after) {
        return 1;
    }
    return 0;
}

static void *worker_main(void *arg) {
    WorkerArgs *wa = (WorkerArgs *)arg;
    int kq = kqueue();
    if (kq < 0) {
        perror("kqueue");
        return NULL;
    }

    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_port = htons((uint16_t)wa->port);
    if (inet_pton(AF_INET, wa->host, &addr.sin_addr) != 1) {
        fprintf(stderr, "invalid host %s\n", wa->host);
        close(kq);
        return NULL;
    }

    Conn *conns = (Conn *)calloc((size_t)wa->conns, sizeof(Conn));
    for (int i = 0; i < wa->conns; i++) {
        conns[i].fd = -1;
    }

    /*
     * When warmup_ns > 0, connect all keep-alive sockets in paced batches first
     * so we don't overflow low listen backlogs (e.g. macOS kern.ipc.somaxconn=128),
     * warm up on those exact established sockets, then reset counters at t=0.
     */
    int warmup_active = (wa->warmup_ns > 0);
    int connected_started = 0;
    struct kevent events[256];
    struct timespec ts;

    if (warmup_active) {
        const int batch_sz = 16; /* gentle per-thread connect wave to stay under somaxconn=128 */
        while (connected_started < wa->conns) {
            int limit = connected_started + batch_sz;
            if (limit > wa->conns) limit = wa->conns;
            for (int i = connected_started; i < limit; i++) {
                if (conn_start_connect(&conns[i], kq, &addr) < 0) {
                    /* Retry once after brief yield during setup */
                    usleep(2000);
                    (void)conn_start_connect(&conns[i], kq, &addr);
                }
            }
            connected_started = limit;
            /* Pump kqueue briefly so this wave completes handshake before next wave */
            uint64_t pump_until = now_ns() + 15000000ULL;
            while (now_ns() < pump_until) {
                int all_connected = 1;
                for (int i = 0; i < connected_started; i++) {
                    if (conns[i].fd < 0 || conns[i].connecting) {
                        all_connected = 0;
                        break;
                    }
                }
                if (all_connected) break;
                ts.tv_sec = 0;
                ts.tv_nsec = 2000000L;
                int nev = kevent(kq, NULL, 0, events, 256, &ts);
                uint64_t now = now_ns();
                for (int i = 0; i < nev; i++) {
                    Conn *c = (Conn *)events[i].udata;
                    if (!c || c->fd < 0) continue;
                    if (events[i].flags & EV_ERROR) {
                        conn_start_connect(c, kq, &addr);
                        continue;
                    }
                    if (events[i].filter == EVFILT_WRITE) {
                        if (c->connecting) {
                            int soerr = 0;
                            socklen_t slen = sizeof(soerr);
                            if (getsockopt(c->fd, SOL_SOCKET, SO_ERROR, &soerr, &slen) < 0 || soerr != 0) {
                                conn_start_connect(c, kq, &addr);
                                continue;
                            }
                            c->connecting = 0;
                        }
                        if (c->write_off < wa->req_len && c->resp_in_batch == 0) {
                            if (conn_try_write(c, kq, wa, now) < 0) {
                                conn_start_connect(c, kq, &addr);
                                continue;
                            }
                        } else if (c->write_armed) {
                            struct kevent ev;
                            EV_SET(&ev, c->fd, EVFILT_WRITE, EV_DELETE, 0, 0, NULL);
                            kevent(kq, &ev, 1, NULL, 0, NULL);
                            c->write_armed = 0;
                        }
                    } else if (events[i].filter == EVFILT_READ) {
                        while (c->rlen < RBUF_CAP) {
                            ssize_t n = read(c->fd, c->rbuf + c->rlen, RBUF_CAP - c->rlen);
                            if (n > 0) {
                                c->rlen += (size_t)n;
                                int batch_done = 0;
                                int pr = conn_parse_responses(c, wa, now, &batch_done);
                                if (pr != 0) {
                                    conn_start_connect(c, kq, &addr);
                                    break;
                                }
                                if (batch_done) {
                                    if (conn_try_write(c, kq, wa, now) < 0) {
                                        conn_start_connect(c, kq, &addr);
                                        break;
                                    }
                                }
                            } else if (n == 0) {
                                conn_start_connect(c, kq, &addr);
                                break;
                            } else if (errno == EINTR) {
                                continue;
                            } else if (errno == EAGAIN || errno == EWOULDBLOCK) {
                                break;
                            } else {
                                conn_start_connect(c, kq, &addr);
                                break;
                            }
                        }
                    }
                }
            }
            usleep(1000);
        }

        /* Run warmup window on established sockets */
        uint64_t warmup_end_ns = now_ns() + wa->warmup_ns;
        while (now_ns() < warmup_end_ns) {
            uint64_t now = now_ns();
            uint64_t rem_ns = warmup_end_ns - now;
            if (rem_ns > 50000000ULL) rem_ns = 50000000ULL;
            ts.tv_sec = (time_t)(rem_ns / 1000000000ULL);
            ts.tv_nsec = (long)(rem_ns % 1000000000ULL);

            int nev = kevent(kq, NULL, 0, events, 256, &ts);
            now = now_ns();
            if (nev < 0) {
                if (errno == EINTR) continue;
                break;
            }
            for (int i = 0; i < nev; i++) {
                Conn *c = (Conn *)events[i].udata;
                if (!c || c->fd < 0) continue;
                if (events[i].flags & EV_ERROR) {
                    conn_start_connect(c, kq, &addr);
                    continue;
                }
                if (events[i].filter == EVFILT_WRITE) {
                    if (c->connecting) {
                        int soerr = 0;
                        socklen_t slen = sizeof(soerr);
                        if (getsockopt(c->fd, SOL_SOCKET, SO_ERROR, &soerr, &slen) < 0 || soerr != 0) {
                            conn_start_connect(c, kq, &addr);
                            continue;
                        }
                        c->connecting = 0;
                    }
                    if (c->write_off < wa->req_len && c->resp_in_batch == 0) {
                        if (conn_try_write(c, kq, wa, now) < 0) {
                            conn_start_connect(c, kq, &addr);
                            continue;
                        }
                    } else if (c->write_armed) {
                        struct kevent ev;
                        EV_SET(&ev, c->fd, EVFILT_WRITE, EV_DELETE, 0, 0, NULL);
                        kevent(kq, &ev, 1, NULL, 0, NULL);
                        c->write_armed = 0;
                    }
                } else if (events[i].filter == EVFILT_READ) {
                    while (c->rlen < RBUF_CAP) {
                        ssize_t n = read(c->fd, c->rbuf + c->rlen, RBUF_CAP - c->rlen);
                        if (n > 0) {
                            c->rlen += (size_t)n;
                            int batch_done = 0;
                            int pr = conn_parse_responses(c, wa, now, &batch_done);
                            if (pr != 0) {
                                conn_start_connect(c, kq, &addr);
                                break;
                            }
                            if (batch_done) {
                                if (conn_try_write(c, kq, wa, now) < 0) {
                                    conn_start_connect(c, kq, &addr);
                                    break;
                                }
                            }
                        } else if (n == 0) {
                            conn_start_connect(c, kq, &addr);
                            break;
                        } else if (errno == EINTR) {
                            continue;
                        } else if (errno == EAGAIN || errno == EWOULDBLOCK) {
                            break;
                        } else {
                            conn_start_connect(c, kq, &addr);
                            break;
                        }
                    }
                }
            }
        }

        /* Reset all counters before synchronized measurement gate */
        wa->ok_reqs = 0;
        wa->err_io = 0;
        wa->err_status = 0;
        wa->reconnects = 0;
        wa->bytes_rx = 0;
        wa->lat_count = 0;
        memset(wa->hist, 0, sizeof(wa->hist));
    }

    /* Synchronize all threads at start gate */
    pthread_mutex_lock(wa->gate_mu);
    (*wa->ready_count)++;
    if (*wa->ready_count == wa->total_threads) {
        *wa->start_ns_ptr = now_ns();
        *wa->go_flag = 1;
        pthread_cond_broadcast(wa->gate_cv);
    } else {
        while (!*wa->go_flag) {
            pthread_cond_wait(wa->gate_cv, wa->gate_mu);
        }
    }
    pthread_mutex_unlock(wa->gate_mu);

    uint64_t end_ns = *wa->start_ns_ptr + wa->duration_ns;

    if (!warmup_active) {
        for (int i = 0; i < wa->conns; i++) {
            if (conn_start_connect(&conns[i], kq, &addr) < 0) {
                wa->err_io++;
            }
        }
    }

    while (1) {
        uint64_t now = now_ns();
        if (now >= end_ns) break;
        uint64_t rem_ns = end_ns - now;
        if (rem_ns > 50000000ULL) rem_ns = 50000000ULL; /* max 50ms poll slice */
        ts.tv_sec = (time_t)(rem_ns / 1000000000ULL);
        ts.tv_nsec = (long)(rem_ns % 1000000000ULL);

        int nev = kevent(kq, NULL, 0, events, 256, &ts);
        now = now_ns();
        if (nev < 0) {
            if (errno == EINTR) continue;
            break;
        }

        for (int i = 0; i < nev; i++) {
            Conn *c = (Conn *)events[i].udata;
            if (!c || c->fd < 0) continue;

            if (events[i].flags & EV_ERROR) {
                wa->err_io++;
                wa->reconnects++;
                conn_start_connect(c, kq, &addr);
                continue;
            }

            if (events[i].filter == EVFILT_WRITE) {
                if (c->connecting) {
                    int soerr = 0;
                    socklen_t slen = sizeof(soerr);
                    if (getsockopt(c->fd, SOL_SOCKET, SO_ERROR, &soerr, &slen) < 0 || soerr != 0) {
                        wa->err_io++;
                        wa->reconnects++;
                        conn_start_connect(c, kq, &addr);
                        continue;
                    }
                    c->connecting = 0;
                }
                if (c->write_off < wa->req_len && c->resp_in_batch == 0) {
                    if (conn_try_write(c, kq, wa, now) < 0) {
                        wa->err_io++;
                        wa->reconnects++;
                        conn_start_connect(c, kq, &addr);
                        continue;
                    }
                } else if (c->write_armed) {
                    struct kevent ev;
                    EV_SET(&ev, c->fd, EVFILT_WRITE, EV_DELETE, 0, 0, NULL);
                    kevent(kq, &ev, 1, NULL, 0, NULL);
                    c->write_armed = 0;
                }
            } else if (events[i].filter == EVFILT_READ) {
                int need_reconnect = 0;
                int had_error = 0;
                while (1) {
                    if (c->rlen >= RBUF_CAP) {
                        had_error = 1;
                        need_reconnect = 1;
                        break;
                    }
                    ssize_t n = read(c->fd, c->rbuf + c->rlen, RBUF_CAP - c->rlen);
                    if (n > 0) {
                        c->rlen += (size_t)n;
                        int batch_done = 0;
                        int pr = conn_parse_responses(c, wa, now, &batch_done);
                        if (pr < 0) {
                            need_reconnect = 1;
                            break;
                        }
                        if (pr == 1) {
                            need_reconnect = 1;
                            break;
                        }
                        if (batch_done && now < end_ns) {
                            if (conn_try_write(c, kq, wa, now) < 0) {
                                had_error = 1;
                                need_reconnect = 1;
                                break;
                            }
                        }
                    } else if (n == 0) {
                        /* Clean EOF from server */
                        if (c->rlen > 0 || (c->resp_in_batch > 0 && !c->close_after)) {
                            /* Mid-batch close: if server had maxKeepAliveRequests, reconnect */
                        }
                        need_reconnect = 1;
                        break;
                    } else if (errno == EINTR) {
                        continue;
                    } else if (errno == EAGAIN || errno == EWOULDBLOCK) {
                        break;
                    } else {
                        had_error = 1;
                        need_reconnect = 1;
                        break;
                    }
                }
                if (need_reconnect && now < end_ns) {
                    if (had_error) wa->err_io++;
                    wa->reconnects++;
                    conn_start_connect(c, kq, &addr);
                }
            }
        }
    }

    for (int i = 0; i < wa->conns; i++) {
        conn_close(&conns[i]);
    }
    free(conns);
    close(kq);
    return NULL;
}

static uint64_t percentile_us(const uint64_t *hist, uint64_t total, double pct) {
    if (total == 0) return 0;
    uint64_t target = (uint64_t)((double)total * pct);
    if (target == 0) target = 1;
    uint64_t acc = 0;
    for (int i = 0; i < HIST_BINS; i++) {
        acc += hist[i];
        if (acc >= target) {
            return hist_bin_to_us(i);
        }
    }
    return hist_bin_to_us(HIST_BINS - 1);
}

int main(int argc, char **argv) {
    signal(SIGPIPE, SIG_IGN);

    const char *host = "127.0.0.1";
    int port = 18080;
    const char *path = "/ping";
    int threads = 4;
    int conns = 64;
    int duration_s = 5;
    int warmup_s = 0;
    int pipeline = 1;

    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "-host") == 0 && i + 1 < argc) host = argv[++i];
        else if (strcmp(argv[i], "-port") == 0 && i + 1 < argc) port = atoi(argv[++i]);
        else if (strcmp(argv[i], "-path") == 0 && i + 1 < argc) path = argv[++i];
        else if (strcmp(argv[i], "-t") == 0 && i + 1 < argc) threads = atoi(argv[++i]);
        else if (strcmp(argv[i], "-c") == 0 && i + 1 < argc) conns = atoi(argv[++i]);
        else if (strcmp(argv[i], "-d") == 0 && i + 1 < argc) duration_s = atoi(argv[++i]);
        else if (strcmp(argv[i], "-w") == 0 && i + 1 < argc) warmup_s = atoi(argv[++i]);
        else if (strcmp(argv[i], "-p") == 0 && i + 1 < argc) pipeline = atoi(argv[++i]);
        else {
            fprintf(stderr, "Usage: %s -host 127.0.0.1 -port P -path /ping -t T -c C -w W -d S -p P\n", argv[0]);
            return 2;
        }
    }

    if (threads < 1) threads = 1;
    if (conns < threads) conns = threads;
    if (pipeline < 1) pipeline = 1;
    if (pipeline > 64) pipeline = 64;
    if (duration_s < 1) duration_s = 1;
    if (warmup_s < 0) warmup_s = 0;

    char single_req[512];
    int slen = snprintf(single_req, sizeof(single_req),
                        "GET %s HTTP/1.1\r\nHost: %s\r\nConnection: keep-alive\r\n\r\n",
                        path, host);
    size_t batch_len = (size_t)slen * (size_t)pipeline;
    char *req_buf = (char *)malloc(batch_len + 1);
    for (int i = 0; i < pipeline; i++) {
        memcpy(req_buf + (size_t)i * (size_t)slen, single_req, (size_t)slen);
    }
    req_buf[batch_len] = '\0';

    pthread_mutex_t gate_mu = PTHREAD_MUTEX_INITIALIZER;
    pthread_cond_t gate_cv = PTHREAD_COND_INITIALIZER;
    int ready_count = 0;
    int go_flag = 0;
    uint64_t start_ns = 0;

    WorkerArgs *args = (WorkerArgs *)calloc((size_t)threads, sizeof(WorkerArgs));
    pthread_t *tids = (pthread_t *)calloc((size_t)threads, sizeof(pthread_t));

    int base_c = conns / threads;
    int rem_c = conns % threads;

    for (int i = 0; i < threads; i++) {
        args[i].tid = i;
        args[i].host = host;
        args[i].port = port;
        args[i].conns = base_c + (i < rem_c ? 1 : 0);
        args[i].pipeline = pipeline;
        args[i].req_buf = req_buf;
        args[i].req_len = batch_len;
        args[i].start_ns_ptr = &start_ns;
        args[i].warmup_ns = (uint64_t)warmup_s * 1000000000ULL;
        args[i].duration_ns = (uint64_t)duration_s * 1000000000ULL;
        args[i].gate_mu = &gate_mu;
        args[i].gate_cv = &gate_cv;
        args[i].ready_count = &ready_count;
        args[i].total_threads = threads;
        args[i].go_flag = &go_flag;
        pthread_create(&tids[i], NULL, worker_main, &args[i]);
    }

    for (int i = 0; i < threads; i++) {
        pthread_join(tids[i], NULL);
    }
    uint64_t end_ns = now_ns();
    double wall_s = (double)(end_ns - start_ns) / 1e9;

    uint64_t total_ok = 0, total_err_io = 0, total_err_st = 0, total_reconn = 0, total_bytes = 0, total_lat = 0;
    uint64_t *merged_hist = (uint64_t *)calloc(HIST_BINS, sizeof(uint64_t));
    for (int i = 0; i < threads; i++) {
        total_ok += args[i].ok_reqs;
        total_err_io += args[i].err_io;
        total_err_st += args[i].err_status;
        total_reconn += args[i].reconnects;
        total_bytes += args[i].bytes_rx;
        total_lat += args[i].lat_count;
        for (int b = 0; b < HIST_BINS; b++) {
            merged_hist[b] += args[i].hist[b];
        }
    }

    double rps = wall_s > 0.0 ? (double)total_ok / wall_s : 0.0;
    double mbps = wall_s > 0.0 ? ((double)total_bytes / (1024.0 * 1024.0)) / wall_s : 0.0;
    uint64_t p50 = percentile_us(merged_hist, total_lat, 0.50);
    uint64_t p95 = percentile_us(merged_hist, total_lat, 0.95);
    uint64_t p99 = percentile_us(merged_hist, total_lat, 0.99);

    printf("RESULT wall_s=%.4f ok=%llu err=%llu err_io=%llu err_status=%llu reconnects=%llu rps=%.1f bytes_per_sec=%.0f mib_s=%.2f p50_us=%llu p95_us=%llu p99_us=%llu t=%d c=%d p=%d\n",
           wall_s,
           (unsigned long long)total_ok,
           (unsigned long long)(total_err_io + total_err_st),
           (unsigned long long)total_err_io,
           (unsigned long long)total_err_st,
           (unsigned long long)total_reconn,
           rps,
           wall_s > 0.0 ? (double)total_bytes / wall_s : 0.0,
           mbps,
           (unsigned long long)p50,
           (unsigned long long)p95,
           (unsigned long long)p99,
           threads, conns, pipeline);

    free(merged_hist);
    free(tids);
    free(args);
    free(req_buf);
    return 0;
}
