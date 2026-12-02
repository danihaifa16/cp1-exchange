/* net.h — socket helpers shared by the exchange and the bot.
 *
 * CONTRACT for the first four functions (they are unit-tested).
 * tcp_listen / tcp_connect are yours to shape: they are not tested directly.
 */
#ifndef EXCHANGE_NET_H
#define EXCHANGE_NET_H

#include <stddef.h>
#include <stdint.h>

#include "exchange/protocol.h"

/* TCP is a byte STREAM, not a message stream: send() may write fewer bytes
 * than asked, and recv() may return any number of bytes from 1 up.
 * These loops are what turns a stream back into whole messages. */

/* Send all len bytes. 0 on success, -1 on error. */
int send_all(int fd, const void *buf, size_t len);

/* Receive exactly len bytes.
 * Returns 1 when all len bytes arrived,
 *         0 if the peer closed the connection before sending any byte,
 *        -1 on error, or if the peer closed in the MIDDLE of the bytes. */
int recv_all(int fd, void *buf, size_t len);

/* One whole message. send_msg: 0 / -1.  recv_msg: 1 / 0 / -1 as recv_all,
 * and -1 if the bytes do not decode. */
int send_msg(int fd, const Message *m);
int recv_msg(int fd, Message *m);

/* A listening TCP socket on all interfaces, with SO_REUSEADDR set.
 * Returns the fd, or -1. */
int tcp_listen(uint16_t port, int backlog);

/* A TCP socket connected to host:port. Returns the fd, or -1. */
int tcp_connect(const char *host, uint16_t port);

#endif /* EXCHANGE_NET_H */
