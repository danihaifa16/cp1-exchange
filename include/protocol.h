/*
 * protocol.h - the 32-byte, big-endian wire protocol.
 *
 * Every message between exchange and bot is exactly MSG_SIZE bytes.
 * We never send a C struct directly: we encode each field byte by byte.
 * Byte layout (see ASSUMPTIONS.md, it is our guess):
 *
 *   offset  size  field
 *        0     1  type      (MsgType)
 *        1     1  side      (Side)
 *        2     1  flags     (ORDER_IOC, ...)
 *        3     1  reason    (RejectReason)
 *        4     8  symbol    (ASCII, '\0'-padded)
 *       12     8  order_id  (big-endian uint64)
 *       20     4  price     (big-endian uint32)
 *       24     4  qty       (big-endian uint32)
 *       28     4  aux       (big-endian uint32, meaning depends on type)
 */
#ifndef CP1_PROTOCOL_H
#define CP1_PROTOCOL_H

#include <stdint.h>
#include "types.h"

#define MSG_SIZE 32

/* Byte offsets of each field inside the 32 bytes. */
#define OFF_TYPE     0
#define OFF_SIDE     1
#define OFF_FLAGS    2
#define OFF_REASON   3
#define OFF_SYMBOL   4
#define OFF_ORDER_ID 12
#define OFF_PRICE    20
#define OFF_QTY      24
#define OFF_AUX      28

/* Message types. Client -> exchange: NEW_ORDER, CANCEL.
 * Exchange -> client: everything else. */
typedef enum {
    MSG_NEW_ORDER = 1, /* place an order */
    MSG_CANCEL = 2,    /* cancel one of my resting orders (symbol + order_id) */
    MSG_ACK = 3,       /* order accepted */
    MSG_REJECT = 4,    /* request refused; reason field says why */
    MSG_FILL = 5,      /* one of my orders traded (qty = traded, aux = still open) */
    MSG_CANCELED = 6,  /* order cancelled (qty = amount cancelled) */
    MSG_BOOK = 7       /* market data: price=bid, qty=bid size, aux=ask, order_id=ask size */
} MsgType;

/* A decoded message: the same fields as the wire, as normal C values. */
typedef struct {
    uint8_t type;
    uint8_t side;
    uint8_t flags;
    uint8_t reason;
    char symbol[SYMBOL_LEN + 1]; /* always '\0'-terminated after decode */
    uint64_t order_id;
    uint32_t price;
    uint32_t qty;
    uint32_t aux;
} Message;

/* Big-endian helpers: write/read an integer at p, most significant byte first. */
void put_u32(uint8_t *p, uint32_t value);
void put_u64(uint8_t *p, uint64_t value);
uint32_t get_u32(const uint8_t *p);
uint64_t get_u64(const uint8_t *p);

/* Turn a Message into exactly MSG_SIZE bytes. */
void msg_encode(const Message *msg, uint8_t out[MSG_SIZE]);

/* Turn MSG_SIZE bytes into a Message.
 * Returns 0 on success, -1 if the type byte is not a known MsgType
 * (all fields are still filled in, so the caller can reply with a REJECT). */
int msg_decode(const uint8_t in[MSG_SIZE], Message *out);

/* Human-readable name of a message type, for logs ("NEW_ORDER", "?" if unknown). */
const char *msg_type_name(uint8_t type);

#endif /* CP1_PROTOCOL_H */
