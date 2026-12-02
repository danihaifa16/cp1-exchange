/*
 * net.c - TCP helpers.
 *
 * TCP gives you a stream of bytes, not messages: one send() of 32 bytes
 * may arrive as recv() calls of 20 + 12 bytes. send_all/recv_all hide
 * that by looping until the whole message has gone through.
 */
#include "exchange/net.h"
#include "exchange/udp.h"

#include <errno.h>
#include <netdb.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

/* Linux has the MSG_NOSIGNAL send flag; macOS uses the SO_NOSIGPIPE socket
 * option instead. Either way: a dead peer gives an error, not a crash. */
#ifndef MSG_NOSIGNAL
#define MSG_NOSIGNAL 0
#endif

/* Turn off SIGPIPE on this socket (macOS) and send small messages
 * immediately instead of waiting to batch them (TCP_NODELAY). */
static void tune_socket(int fd) {
    int one = 1;
#ifdef SO_NOSIGPIPE
    setsockopt(fd, SOL_SOCKET, SO_NOSIGPIPE, &one, sizeof one);
#endif
    setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof one);
}

/* Loop until all `len` bytes are written. */
int send_all(int fd, const void *buf, size_t len) {
    const unsigned char *p = buf; /* bytes, so we can do pointer arithmetic */
    size_t sent = 0;
    while (sent < len) {
        ssize_t n = send(fd, p + sent, len - sent, MSG_NOSIGNAL);
        if (n < 0) {
            if (errno == EINTR) {
                continue; /* interrupted by a signal: just try again */
            }
            return -1;
        }
        sent += (size_t)n; /* n may be less than asked: loop for the rest */
    }
    return 0; /* contract (net.h): 0 = everything sent */
}

/* Loop until all `len` bytes are read. */
int recv_all(int fd, void *buf, size_t len) {
    unsigned char *p = buf;
    size_t got = 0;
    while (got < len) {
        ssize_t n = recv(fd, p + got, len - got, 0);
        if (n == 0) {
            /* Peer closed. Clean if nothing of this message had arrived yet. */
            return got == 0 ? 0 : -1;
        }
        if (n < 0) {
            if (errno == EINTR) {
                continue;
            }
            return -1;
        }
        got += (size_t)n;
    }
    return 1;
}

/* Message -> 32 bytes -> socket. */
int send_msg(int fd, const Message *msg) {
    uint8_t wire[MSG_SIZE];
    if (msg_encode(msg, wire) != 0) {
        return -1; /* never put a malformed message on the wire */
    }
    return send_all(fd, wire, MSG_SIZE);
}

/* Socket -> 32 bytes -> Message. */
int recv_msg(int fd, Message *msg) {
    uint8_t wire[MSG_SIZE];
    int r = recv_all(fd, wire, MSG_SIZE);
    if (r != 1) {
        return r;
    }
    if (msg_decode(wire, msg) != 0) {
        return -1; /* contract (net.h): bytes that do not decode are an error */
    }
    return 1;
}

/* socket() + SO_REUSEADDR + bind() + listen(). */
int tcp_listen(uint16_t port, int backlog) {
    int fd = socket(AF_INET, SOCK_STREAM, 0); /* IPv4, TCP */
    if (fd < 0) {
        perror("socket");
        return -1;
    }
    /* Allow restarting the server immediately on the same port. */
    int one = 1;
    setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);

    struct sockaddr_in addr;
    memset(&addr, 0, sizeof addr);
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_ANY); /* every interface; htonl = to big-endian */
    addr.sin_port = htons(port);              /* port numbers are big-endian too */

    if (bind(fd, (struct sockaddr *)&addr, sizeof addr) < 0) {
        perror("bind");
        close(fd);
        return -1;
    }
    if (listen(fd, backlog) < 0) { /* up to `backlog` connections waiting for accept() */
        perror("listen");
        close(fd);
        return -1;
    }
    return fd;
}

/* accept() one connection and tune it like a client socket.
 * Returns the new socket, or -1 (errno tells why, e.g. EINTR). */
int tcp_accept(int listen_fd) {
    int fd = accept(listen_fd, NULL, NULL); /* NULL: we don't need the peer address */
    if (fd >= 0) {
        tune_socket(fd);
    }
    return fd;
}

/* getaddrinfo() + socket() + connect(), trying each address returned. */
int tcp_connect(const char *host, uint16_t port) {
    char port_str[8];
    snprintf(port_str, sizeof port_str, "%u", (unsigned)port);

    struct addrinfo hints;
    memset(&hints, 0, sizeof hints);
    hints.ai_family = AF_UNSPEC;     /* IPv4 or IPv6, whichever works */
    hints.ai_socktype = SOCK_STREAM; /* TCP */

    struct addrinfo *list = NULL;
    int err = getaddrinfo(host, port_str, &hints, &list);
    if (err != 0) {
        fprintf(stderr, "getaddrinfo(%s): %s\n", host, gai_strerror(err));
        return -1;
    }
    int fd = -1;
    /* "localhost" may resolve to ::1 and 127.0.0.1: try each until one connects. */
    for (struct addrinfo *a = list; a != NULL; a = a->ai_next) {
        fd = socket(a->ai_family, a->ai_socktype, a->ai_protocol);
        if (fd < 0) {
            continue;
        }
        if (connect(fd, a->ai_addr, a->ai_addrlen) == 0) {
            break; /* connected */
        }
        close(fd);
        fd = -1;
    }
    freeaddrinfo(list);
    if (fd < 0) {
        fprintf(stderr, "could not connect to %s:%u\n", host, (unsigned)port);
        return -1;
    }
    tune_socket(fd);
    return fd;
}

/* getsockname() tells us which port we ended up on (useful with port 0). */
uint16_t tcp_local_port(int fd) {
    struct sockaddr_in addr;
    socklen_t len = sizeof addr;
    if (getsockname(fd, (struct sockaddr *)&addr, &len) < 0) {
        return 0;
    }
    return ntohs(addr.sin_port);
}

/* ---- UDP --------------------------------------------------------------- */

/* socket(UDP) + bind to the port on every IPv4 interface. */
int udp_bind(uint16_t port) {
    int fd = socket(AF_INET, SOCK_DGRAM, 0);
    if (fd < 0) {
        perror("socket(udp)");
        return -1;
    }
    int one = 1;
    setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
    struct sockaddr_in addr;
    memset(&addr, 0, sizeof addr);
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_ANY);
    addr.sin_port = htons(port);
    if (bind(fd, (struct sockaddr *)&addr, sizeof addr) < 0) {
        perror("bind(udp)");
        close(fd);
        return -1;
    }
    return fd;
}

/* getaddrinfo for an IPv4 UDP destination (the exchange binds IPv4 only). */
int udp_resolve(const char *host, uint16_t port, NetAddr *out) {
    char port_str[8];
    snprintf(port_str, sizeof port_str, "%u", (unsigned)port);
    struct addrinfo hints;
    memset(&hints, 0, sizeof hints);
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_DGRAM;
    struct addrinfo *list = NULL;
    int err = getaddrinfo(host, port_str, &hints, &list);
    if (err != 0 || list == NULL) {
        fprintf(stderr, "getaddrinfo(%s): %s\n", host, gai_strerror(err));
        return -1;
    }
    memset(out, 0, sizeof *out);
    memcpy(&out->addr, list->ai_addr, list->ai_addrlen);
    out->len = (socklen_t)list->ai_addrlen;
    freeaddrinfo(list);
    return 0;
}

/* One message = one datagram. */
int udp_send_msg(int fd, const NetAddr *to, const Message *msg) {
    uint8_t wire[MSG_SIZE];
    if (msg_encode(msg, wire) != 0) {
        return -1;
    }
    ssize_t n = sendto(fd, wire, MSG_SIZE, 0, (const struct sockaddr *)&to->addr, to->len);
    return n == MSG_SIZE ? 0 : -1;
}

/* One datagram in. A buffer one byte larger than a message lets us tell
 * "exactly 32 bytes" from "more than 32 bytes" (the rest would be cut off). */
int udp_recv_msg(int fd, Message *msg, NetAddr *from, int flags) {
    uint8_t buf[MSG_SIZE + 1];
    NetAddr tmp;
    NetAddr *src = (from != NULL) ? from : &tmp;
    src->len = sizeof src->addr;
    ssize_t n = recvfrom(fd, buf, sizeof buf, flags, (struct sockaddr *)&src->addr, &src->len);
    if (n < 0) {
        return -1;
    }
    if (n != MSG_SIZE) {
        return 0;
    }
    if (msg_decode(buf, msg) != 0) {
        return 0; /* not one of our messages: ignored like a wrong size */
    }
    return 1;
}

/* Compare family, address and port (IPv4 or IPv6). */
int net_addr_equal(const NetAddr *a, const NetAddr *b) {
    if (a->addr.ss_family != b->addr.ss_family) {
        return 0;
    }
    if (a->addr.ss_family == AF_INET) {
        const struct sockaddr_in *x = (const struct sockaddr_in *)&a->addr;
        const struct sockaddr_in *y = (const struct sockaddr_in *)&b->addr;
        return x->sin_port == y->sin_port && x->sin_addr.s_addr == y->sin_addr.s_addr;
    }
    if (a->addr.ss_family == AF_INET6) {
        const struct sockaddr_in6 *x = (const struct sockaddr_in6 *)&a->addr;
        const struct sockaddr_in6 *y = (const struct sockaddr_in6 *)&b->addr;
        return x->sin6_port == y->sin6_port &&
               memcmp(&x->sin6_addr, &y->sin6_addr, sizeof x->sin6_addr) == 0;
    }
    return 0;
}
