/*
 * http.c - HTTP/HTTPS file downloader for Nintendo Switch
 *
 * Transport:
 *   HTTP  -> BSD sockets (socketInitializeDefault + nifmInitialize)
 *   HTTPS -> BSD sockets + libnx SSL service (system CA store)
 *
 * Supported:
 *   - Content-Length streaming with progress bar
 *   - Transfer-Encoding: chunked
 *   - Up to MAX_REDIRECTS automatic 3xx redirects
 *   - ssl_verify=false: SslOptionType_SkipDefaultVerify [FW 5.0.0+]
 *     accepts self-signed and untrusted certificates
 *
 * Not supported (to keep the code simple):
 *   - HTTP/2, keep-alive across requests, compression
 */

#include "http.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>    /* strncasecmp */
#include <ctype.h>
#include <errno.h>
#include <unistd.h>
#include <fcntl.h>
#include <sys/socket.h>
#include <sys/select.h>
#include <netdb.h>
#include <arpa/inet.h>

#include <switch.h>

/* ── Tuning ─────────────────────────────────────────────────────── */
#define MAX_REDIRECTS      5
#define HEADER_MAX         8192           /* max header block size     */
#define BODY_BUF           (128 * 1024)   /* 128 KB receive chunks     */
#define SOCKET_RCVBUF      (256 * 1024)   /* kernel recv buffer        */
#define CONNECT_TIMEOUT_S  10
#define PROGRESS_INTERVAL  (256 * 1024)   /* redraw every 256 KB       */
#define MAX_URL_LEN        2048

/* ── URL parser ─────────────────────────────────────────────────── */
typedef struct {
    bool https;
    char host[256];
    int  port;
    char path[MAX_URL_LEN];
} ParsedUrl;

static bool parse_url(const char *url, ParsedUrl *out) {
    memset(out, 0, sizeof(*out));

    const char *p = url;
    if (strncasecmp(p, "https://", 8) == 0) {
        out->https = true;  p += 8;
    } else if (strncasecmp(p, "http://", 7) == 0) {
        out->https = false; p += 7;
    } else {
        return false;
    }

    const char *slash = strchr(p, '/');
    const char *colon = strchr(p, ':');

    size_t hlen;
    if (colon && (!slash || colon < slash)) {
        hlen = (size_t)(colon - p);
        out->port = atoi(colon + 1);
    } else {
        hlen = slash ? (size_t)(slash - p) : strlen(p);
        out->port = out->https ? 443 : 80;
    }

    if (hlen == 0 || hlen >= sizeof(out->host)) return false;
    memcpy(out->host, p, hlen);

    if (slash)
        strncpy(out->path, slash, sizeof(out->path) - 1);
    else
        strcpy(out->path, "/");

    return true;
}

/* ── Connection abstraction ─────────────────────────────────────── */
/*
 * peek[] holds bytes received along with the headers that belong to
 * the body.  conn_recv() drains this buffer first before calling into
 * the socket / SSL layer, so every body reader gets a consistent view.
 */
typedef struct {
    int           sockfd;
    bool          ssl_active;
    SslContext    ssl_ctx;
    SslConnection ssl_conn;
    int           ssl_out_fd;
    char          peek[HEADER_MAX];
    int           peek_len;
    int           peek_pos;
} Conn;

static int tcp_connect(const char *host, int port) {
    char port_s[12];
    snprintf(port_s, sizeof(port_s), "%d", port);

    struct addrinfo hints;
    memset(&hints, 0, sizeof(hints));
    hints.ai_family   = AF_INET;       /* IPv4 only */
    hints.ai_socktype = SOCK_STREAM;

    struct addrinfo *res = NULL;
    int gai_rc = getaddrinfo(host, port_s, &hints, &res);
    if (gai_rc != 0) {
        printf("    [net] getaddrinfo: %s\n", gai_strerror(gai_rc));
        consoleUpdate(NULL);
        return -1;
    }

    int fd = -1;
    for (struct addrinfo *ai = res; ai; ai = ai->ai_next) {
        struct sockaddr_in *sa = (struct sockaddr_in *)ai->ai_addr;
        printf("    [net] trying %s:%d\n", inet_ntoa(sa->sin_addr), port);
        consoleUpdate(NULL);

        fd = socket(ai->ai_family, ai->ai_socktype, ai->ai_protocol);
        if (fd < 0) {
            printf("    [net] socket(): %s\n", strerror(errno));
            consoleUpdate(NULL);
            continue;
        }

        /* Enlarge kernel receive buffer for better throughput */
        int rcvbuf = SOCKET_RCVBUF;
        setsockopt(fd, SOL_SOCKET, SO_RCVBUF, &rcvbuf, sizeof(rcvbuf));

        /* Non-blocking connect with timeout */
        int flags = fcntl(fd, F_GETFL, 0);
        fcntl(fd, F_SETFL, flags | O_NONBLOCK);

        int ret = connect(fd, ai->ai_addr, ai->ai_addrlen);
        if (ret == 0) {
            fcntl(fd, F_SETFL, flags);  /* restore blocking */
            break;
        }
        if (errno != EINPROGRESS) {
            printf("    [net] connect(): %s (errno %d)\n",
                   strerror(errno), errno);
            consoleUpdate(NULL);
            close(fd); fd = -1;
            continue;
        }

        fd_set wset;
        FD_ZERO(&wset);
        FD_SET(fd, &wset);
        struct timeval tv = { .tv_sec = CONNECT_TIMEOUT_S, .tv_usec = 0 };
        ret = select(fd + 1, NULL, &wset, NULL, &tv);
        if (ret <= 0) {
            printf("    [net] connect timed out after %ds\n",
                   CONNECT_TIMEOUT_S);
            consoleUpdate(NULL);
            close(fd); fd = -1;
            continue;
        }

        int err = 0;
        socklen_t errlen = sizeof(err);
        getsockopt(fd, SOL_SOCKET, SO_ERROR, &err, &errlen);
        if (err != 0) {
            printf("    [net] connect(): %s (errno %d)\n",
                   strerror(err), err);
            consoleUpdate(NULL);
            close(fd); fd = -1;
            continue;
        }

        fcntl(fd, F_SETFL, flags);  /* restore blocking */
        break;
    }
    freeaddrinfo(res);
    return fd;
}

static bool conn_open(const ParsedUrl *url, Conn *c, bool ssl_verify) {
    memset(c, 0, sizeof(*c));
    c->sockfd = c->ssl_out_fd = -1;

    c->sockfd = tcp_connect(url->host, url->port);
    if (c->sockfd < 0) return false;
    if (!url->https)   return true;

    /* ── HTTPS: libnx SSL service ─────────────────────────────── */
    if (R_FAILED(sslInitialize(3))) goto fail_sock;

    if (R_FAILED(sslCreateContext(&c->ssl_ctx, SslVersion_Auto)))
        goto fail_ssl_exit;

    if (R_FAILED(sslContextCreateConnection(&c->ssl_ctx, &c->ssl_conn)))
        goto fail_ctx;

    if (R_FAILED(sslConnectionSetHostName(&c->ssl_conn,
                                           url->host, strlen(url->host))))
        goto fail_conn;

    if (!ssl_verify) {
        sslConnectionSetOption(&c->ssl_conn, SslOptionType_SkipDefaultVerify, true);
        sslConnectionSetVerifyOption(&c->ssl_conn, 0);
    }

    c->ssl_out_fd = socketSslConnectionSetSocketDescriptor(&c->ssl_conn,
                                                            c->sockfd);
    if (c->ssl_out_fd < 0 && errno != ENOENT) goto fail_conn;

    if (R_FAILED(sslConnectionDoHandshake(&c->ssl_conn, NULL, NULL, NULL, 0)))
        goto fail_conn;

    c->ssl_active = true;
    return true;

fail_conn:
    if (c->ssl_out_fd >= 0) close(c->ssl_out_fd);
    sslConnectionClose(&c->ssl_conn);
fail_ctx:
    sslContextClose(&c->ssl_ctx);
fail_ssl_exit:
    sslExit();
fail_sock:
    close(c->sockfd); c->sockfd = -1;
    return false;
}

static void conn_close(Conn *c) {
    if (c->ssl_active) {
        if (c->ssl_out_fd >= 0) close(c->ssl_out_fd);
        sslConnectionClose(&c->ssl_conn);
        sslContextClose(&c->ssl_ctx);
        sslExit();
    }
    if (c->sockfd >= 0) close(c->sockfd);
}

static ssize_t conn_send(Conn *c, const void *buf, size_t len) {
    if (c->ssl_active) {
        u32 sent = 0;
        Result rc = sslConnectionWrite(&c->ssl_conn, buf, (u32)len, &sent);
        return R_FAILED(rc) ? -1 : (ssize_t)sent;
    }
    return send(c->sockfd, buf, len, 0);
}

/* Raw read from socket / SSL — no peek buffer */
static ssize_t conn_recv_raw(Conn *c, void *buf, size_t max) {
    if (c->ssl_active) {
        u32 got = 0;
        Result rc = sslConnectionRead(&c->ssl_conn, buf, (u32)max, &got);
        return R_FAILED(rc) ? -1 : (ssize_t)got;
    }
    return recv(c->sockfd, buf, max, 0);
}

/*
 * Buffered read — drains peek[] first (body bytes captured during
 * chunk-based header reading), then falls through to conn_recv_raw.
 */
static ssize_t conn_recv(Conn *c, void *buf, size_t max) {
    if (c->peek_pos < c->peek_len) {
        size_t avail = (size_t)(c->peek_len - c->peek_pos);
        size_t take  = avail < max ? avail : max;
        memcpy(buf, c->peek + c->peek_pos, take);
        c->peek_pos += (int)take;
        return (ssize_t)take;
    }
    return conn_recv_raw(c, buf, max);
}

static bool conn_recv1(Conn *c, unsigned char *b) {
    return conn_recv(c, b, 1) == 1;
}

/* ── Header reading (chunk-based, not byte-by-byte) ─────────────── */
/*
 * Read in large chunks until \r\n\r\n is found.
 * Any bytes past the header end are stored in c->peek[] so the body
 * readers see a seamless byte stream via conn_recv().
 *
 * This replaces the previous byte-by-byte loop which issued one IPC
 * call per byte — extremely slow on the Switch BSD socket service.
 */
static bool read_headers(Conn *c, char *buf, int max, int *len) {
    *len = 0;
    for (;;) {
        ssize_t r = conn_recv_raw(c, buf + *len, (size_t)(max - *len - 1));
        if (r <= 0) return false;
        *len += (int)r;
        buf[*len] = '\0';

        char *end = strstr(buf, "\r\n\r\n");
        if (end) {
            int hdr_end = (int)(end - buf) + 4;
            int extra   = *len - hdr_end;
            if (extra > 0 && extra <= HEADER_MAX) {
                memcpy(c->peek, buf + hdr_end, (size_t)extra);
                c->peek_len = extra;
                c->peek_pos = 0;
            }
            *len = hdr_end;
            buf[*len] = '\0';
            return true;
        }
        if (*len >= max - 1) return false; /* header overflow */
    }
}

/* ── Header value lookup (case-insensitive) ─────────────────────── */
static const char *find_header(const char *hdr, const char *name) {
    size_t nl = strlen(name);
    const char *p = hdr;
    while (*p) {
        if (strncasecmp(p, name, nl) == 0 && p[nl] == ':') {
            const char *v = p + nl + 1;
            while (*v == ' ' || *v == '\t') v++;
            return v;
        }
        while (*p && *p != '\n') p++;
        if (*p == '\n') p++;
    }
    return NULL;
}

static int parse_status(const char *hdr) {
    const char *sp = strchr(hdr, ' ');
    return sp ? atoi(sp + 1) : -1;
}

static long long get_content_length(const char *hdr) {
    const char *v = find_header(hdr, "Content-Length");
    return v ? atoll(v) : -1;
}

static bool is_chunked(const char *hdr) {
    const char *v = find_header(hdr, "Transfer-Encoding");
    return v && strncasecmp(v, "chunked", 7) == 0;
}

static bool get_location(const char *hdr, char *out, int max) {
    const char *v = find_header(hdr, "Location");
    if (!v) return false;
    const char *end = v;
    while (*end && *end != '\r' && *end != '\n') end++;
    int len = (int)(end - v);
    if (len <= 0 || len >= max) return false;
    memcpy(out, v, len); out[len] = '\0';
    return true;
}

/* ── Progress bar (throttled) ────────────────────────────────────── */
/*
 * consoleUpdate() is expensive — it redraws the full framebuffer.
 * Throttle: redraw only when the displayed percentage changes (known
 * size) or every PROGRESS_INTERVAL bytes (unknown size).
 * Call with done==-1 to reset state between downloads.
 */
static int       s_last_pct  = -1;
static long long s_last_step = -1;

static void progress_reset(void) {
    s_last_pct  = -1;
    s_last_step = -1;
}

static void show_progress(long long done, long long total) {
    if (total > 0) {
        int pct = (int)((done * 100) / total);
        if (pct == s_last_pct) return;
        s_last_pct = pct;
        int fill = pct * 38 / 100;
        printf("\r  [");
        for (int i = 0; i < 38; i++) putchar(i < fill ? '#' : '-');
        printf("] %3d%%  (%lld / %lld KB)", pct, done / 1024, total / 1024);
    } else {
        long long step = done / PROGRESS_INTERVAL;
        if (step == s_last_step) return;
        s_last_step = step;
        printf("\r  Received: %lld KB", done / 1024);
    }
    consoleUpdate(NULL);
}

/* ── Body readers ────────────────────────────────────────────────── */

/* Fixed Content-Length */
static long long read_body_length(Conn *c, FILE *fp, long long total) {
    char *buf = malloc(BODY_BUF);
    if (!buf) return -1;

    long long done = 0;
    while (done < total) {
        size_t want = (size_t)(total - done);
        if (want > BODY_BUF) want = BODY_BUF;
        ssize_t r = conn_recv(c, buf, want);
        if (r <= 0) break;
        fwrite(buf, 1, (size_t)r, fp);
        done += r;
        show_progress(done, total);
    }
    free(buf);
    return done;
}

/* Transfer-Encoding: chunked */
static long long read_body_chunked(Conn *c, FILE *fp) {
    char *buf = malloc(BODY_BUF);
    if (!buf) return -1;

    long long total = 0;

    for (;;) {
        /* Read chunk-size line (hex digits terminated by \r\n) */
        char size_line[24]; int sl = 0;
        for (;;) {
            unsigned char b;
            if (!conn_recv1(c, &b)) goto done;
            if (b == '\n') break;
            if (b != '\r' && sl < (int)sizeof(size_line) - 1)
                size_line[sl++] = (char)b;
        }
        size_line[sl] = '\0';

        long chunk = strtol(size_line, NULL, 16);
        if (chunk <= 0) break;

        long rem = chunk;
        while (rem > 0) {
            size_t want = (size_t)(rem < BODY_BUF ? rem : BODY_BUF);
            ssize_t r = conn_recv(c, buf, want);
            if (r <= 0) goto done;
            fwrite(buf, 1, (size_t)r, fp);
            total += r; rem -= r;
        }

        /* Consume trailing \r\n after chunk data */
        unsigned char crlf[2];
        conn_recv(c, crlf, 2);

        show_progress(total, -1);
    }
done:
    free(buf);
    return total;
}

/* No Content-Length, no chunked: read until connection closes */
static long long read_body_close(Conn *c, FILE *fp) {
    char *buf = malloc(BODY_BUF);
    if (!buf) return -1;

    long long total = 0;
    ssize_t r;
    while ((r = conn_recv(c, buf, BODY_BUF)) > 0) {
        fwrite(buf, 1, (size_t)r, fp);
        total += r;
        show_progress(total, -1);
    }
    free(buf);
    return total;
}

/* ── Core download logic (recursive for redirects) ───────────────── */
/* Writes to sink if given, otherwise creates out_path once the server answered 200 */
static int do_download(const char *url, const char *out_path, FILE *sink,
                       bool ssl_verify, int depth) {
    if (depth > MAX_REDIRECTS) {
        printf("[ERROR] Too many redirects (>%d).\n", MAX_REDIRECTS);
        return -1;
    }

    ParsedUrl pu;
    if (!parse_url(url, &pu)) {
        printf("[ERROR] Cannot parse URL: %.80s\n", url);
        return -1;
    }

    Conn c;
    printf("  Connecting: %s:%d ...", pu.host, pu.port);
    consoleUpdate(NULL);

    if (!conn_open(&pu, &c, ssl_verify)) {
        printf(" FAILED\n");
        return -1;
    }
    printf(" OK\n");
    consoleUpdate(NULL);

    /* ── Build and send HTTP request ──────────────────────────── */
    char req[3072];
    snprintf(req, sizeof(req),
        "GET %s HTTP/1.1\r\n"
        "Host: %s\r\n"
        "User-Agent: NXSimpleDownloader/1.0\r\n"
        "Accept: */*\r\n"
        "Connection: close\r\n"
        "\r\n",
        pu.path, pu.host);

    if (conn_send(&c, req, strlen(req)) < 0) {
        printf("[ERROR] Failed to send request.\n");
        conn_close(&c); return -1;
    }

    /* ── Read response headers ────────────────────────────────── */
    char *hdr = malloc(HEADER_MAX + 1);
    if (!hdr) { conn_close(&c); return -1; }

    int hdr_len = 0;
    if (!read_headers(&c, hdr, HEADER_MAX, &hdr_len)) {
        printf("[ERROR] Failed to read response headers.\n");
        free(hdr); conn_close(&c); return -1;
    }

    int status = parse_status(hdr);
    printf("  HTTP %d\n", status);
    consoleUpdate(NULL);

    /* ── Follow redirect ──────────────────────────────────────── */
    if (status == 301 || status == 302 || status == 303 ||
        status == 307 || status == 308) {
        char location[MAX_URL_LEN];
        if (get_location(hdr, location, sizeof(location))) {
            printf("  -> %s\n", location);
            free(hdr); conn_close(&c);
            return do_download(location, out_path, sink, ssl_verify, depth + 1);
        }
        printf("[ERROR] Redirect without Location header.\n");
        free(hdr); conn_close(&c); return status;
    }

    if (status != 200) {
        printf("[ERROR] Unexpected HTTP status: %d\n", status);
        free(hdr); conn_close(&c); return status;
    }

    long long content_length = get_content_length(hdr);
    bool chunked = is_chunked(hdr);

    if (content_length > 0)
        printf("  Size: %lld KB\n", content_length / 1024);
    else
        printf("  Size: unknown%s\n", chunked ? " (chunked)" : "");
    consoleUpdate(NULL);

    free(hdr);

    /* ── Open output file (overwrite if exists) ───────────────── */
    FILE *fp = sink ? sink : fopen(out_path, "wb");
    if (!fp) {
        printf("[ERROR] Cannot create file: %s\n", out_path);
        conn_close(&c); return -1;
    }

    printf("  Downloading...\n");
    consoleUpdate(NULL);

    progress_reset();

    long long received;
    if (chunked)
        received = read_body_chunked(&c, fp);
    else if (content_length > 0)
        received = read_body_length(&c, fp, content_length);
    else
        received = read_body_close(&c, fp);

    if (!sink) fclose(fp);
    conn_close(&c);

    printf("\n");
    if (received < 0) {
        printf("[ERROR] Read error during download.\n");
        return -1;
    }

    printf("[OK] %lld KB received.\n", received / 1024);
    return 200;
}

/* ── Public API ──────────────────────────────────────────────────── */
int http_download(const char *url, const char *out_path, bool ssl_verify) {
    return do_download(url, out_path, NULL, ssl_verify, 0);
}

int http_download_to(const char *url, FILE *fp, bool ssl_verify) {
    return do_download(url, NULL, fp, ssl_verify, 0);
}
