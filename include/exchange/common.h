/*
 * common.h - OUR additions to the course vocabulary (not part of the
 * contract in types.h / protocol.h, which we must not change).
 */
#ifndef EXCHANGE_COMMON_H
#define EXCHANGE_COMMON_H

#include <stdint.h>

#include "exchange/protocol.h"

/* The id a bot chooses for its order (the wire `id` field). The exchange
 * maps it to its own OrderId; bots never see that one. */
typedef uint32_t ClientOrderId;

/* Trader names travel in the 8-byte symbol field of LOGIN. */
#define NAME_LEN SYMBOL_LEN

/* Readable name of a message type for logs: "NEW_ORDER", ..., "?" if unknown.
 * Implemented in protocol.c. */
const char *msg_type_name(int type);

#endif /* EXCHANGE_COMMON_H */
