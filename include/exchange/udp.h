/*
 * udp.h - OUR socket helpers beyond the contract in net.h: accepting
 * connections, and UDP for market data. Implemented in net.c.
 *
 * A UDP datagram is always delivered whole or not at all, so no loops are
 * needed. But datagrams can be lost or reordered: sequence numbers exist
 * so the receiver can detect gaps.
 */
#ifndef EXCHANGE_UDP_H
#define EXCHANGE_UDP_H

#include <stdint.h>
#include <sys/socket.h>

#include "exchange/protocol.h"

/* Accept one connection on a listening socket (SIGPIPE off, TCP_NODELAY on).
 * Returns the connected socket, or -1 with errno set. */
int tcp_accept(int listen_fd);

/* The local port a socket is bound to, or 0 on error. */
uint16_t tcp_local_port(int fd);

/* A peer address (IPv4 or IPv6) and its length, as the socket API wants it. */
typedef struct {
    struct sockaddr_storage addr;
    socklen_t len;
} NetAddr;

/* A UDP socket bound to `port` on all IPv4 interfaces (0 = any free port).
 * Returns the socket or -1. */
int udp_bind(uint16_t port);

/* Resolve host:port to an IPv4 address for sendto(). Returns 0 or -1. */
int udp_resolve(const char *host, uint16_t port, NetAddr *out);

/* Encode and send one message as one datagram. Returns 0 or -1
 * (same convention as send_msg in net.h). */
int udp_send_msg(int fd, const NetAddr *to, const Message *msg);

/* Receive one datagram. Returns 1 if it was exactly MSG_SIZE bytes with a
 * known type (decoded into *msg, sender in *from if not NULL), 0 if it was
 * not a valid message (ignored), -1 on error (EAGAIN with MSG_DONTWAIT when
 * nothing is waiting). `flags` is passed to recvfrom (0 or MSG_DONTWAIT). */
int udp_recv_msg(int fd, Message *msg, NetAddr *from, int flags);

/* Same address and port? (used to ignore a repeated SUBSCRIBE) */
int net_addr_equal(const NetAddr *a, const NetAddr *b);

#endif /* EXCHANGE_UDP_H */
