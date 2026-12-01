/*
 * net.h - TCP helpers: whole-message send/receive, listen, connect.
 */
#ifndef CP1_NET_H
#define CP1_NET_H

#include <stddef.h>
#include <stdint.h>
#include <sys/socket.h>
#include "protocol.h"

/* Send exactly `len` bytes, looping over partial writes.
 * Returns 1 on success, -1 on error (e.g. the peer went away). */
int send_all(int fd, const void *buf, size_t len);

/* Receive exactly `len` bytes, looping over partial reads.
 * Returns 1 on success, 0 if the peer closed the connection before
 * the first byte (clean end), -1 on error or if it closed mid-message. */
int recv_all(int fd, void *buf, size_t len);

/* Encode and send one 32-byte message. Same return values as send_all. */
int send_msg(int fd, const Message *msg);

/* Receive and decode one 32-byte message. Returns 1, 0 or -1 like recv_all.
 * If the type is unknown, still returns 1 (check msg->type yourself). */
int recv_msg(int fd, Message *msg);

/* Create a listening TCP socket on all interfaces at `port`
 * (0 = let the OS choose; read it with tcp_local_port).
 * Returns the socket, or -1 on error (message printed with perror). */
int tcp_listen(uint16_t port);

/* Accept one connection on a listening socket (SIGPIPE disabled on it).
 * Returns the connected socket, or -1 with errno set. */
int tcp_accept(int listen_fd);

/* Connect to host:port ("localhost", 9000). Returns the socket or -1. */
int tcp_connect(const char *host, uint16_t port);

/* The local port a socket is bound to, or 0 on error. */
uint16_t tcp_local_port(int fd);

/* ---- UDP (market data) ----------------------------------------------
 * A UDP datagram is always delivered whole or not at all, so no loops are
 * needed. But datagrams can be lost or reordered: sequence numbers exist
 * so the receiver can detect gaps. */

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

/* Encode and send one message as one datagram. Returns 1 or -1. */
int udp_send_msg(int fd, const NetAddr *to, const Message *msg);

/* Receive one datagram. Returns 1 if it was exactly MSG_SIZE bytes (decoded
 * into *msg, sender in *from if not NULL), 0 if it had the wrong size
 * (ignored), -1 on error (EAGAIN with MSG_DONTWAIT when nothing is waiting).
 * `flags` is passed to recvfrom (0 or MSG_DONTWAIT). */
int udp_recv_msg(int fd, Message *msg, NetAddr *from, int flags);

/* Same address and port? (used to ignore a repeated SUBSCRIBE) */
int net_addr_equal(const NetAddr *a, const NetAddr *b);

#endif /* CP1_NET_H */
