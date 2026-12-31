#ifndef BHARAT_BINDER_PROTOCOL_HOST_SUPPORT_H
#define BHARAT_BINDER_PROTOCOL_HOST_SUPPORT_H

#include <stdint.h>
#include <stddef.h>
#include <string.h>

#include "compat/android/android_binder_protocol.h"

/*
 * Shared host-test helper for serialized Binder UAPI command buffers.
 * User addresses are emulated offsets inside a fixed arena, so both 32-bit
 * and 64-bit ABIs can be decoded without using the host pointer size.
 */

#define BP_ARENA_SIZE      16384U
#define BP_BWR_OFF          0x100U
#define BP_WRITE_OFF        0x200U
#define BP_PAYLOAD_OFF      0x1000U
#define BP_READ_OFF         0x2000U
#define BP_MAX_EVENTS       16U

typedef struct {
    uint8_t mem[BP_ARENA_SIZE];
    uint64_t base;
    int fail_from_call;
    int fail_to_call;
    int partial_to_fail;
    int from_calls;
    int to_calls;
} bp_user_t;

typedef struct {
    android_binder_protocol_t proto;
    bp_user_t* user;
    android_binder_abi_t abi;
} bp_ctx_t;

typedef struct {
    uint64_t write_size;
    uint64_t write_consumed;
    uint64_t write_buffer;
    uint64_t read_size;
    uint64_t read_consumed;
    uint64_t read_buffer;
} bp_bwr_t;

typedef struct {
    uint32_t cmd;
    uint32_t code;
    uint32_t flags;
    uint32_t sender_pid;
    uint32_t sender_euid;
    uint32_t payload_size;
    uint32_t raw_size;
    uint8_t payload[ANDROID_BINDER_INLINE_PAYLOAD_MAX];
} bp_event_t;

typedef struct {
    bp_user_t* user;
    android_binder_abi_t abi;
    uint8_t buf[ANDROID_BINDER_PROTO_MAX_BUFFER];
    uint32_t len;
    uint32_t payload_cursor;
} bp_writer_t;

static inline uint32_t bp_get32(const uint8_t* p) {
    return ((uint32_t)p[0]) | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static inline uint64_t bp_get64(const uint8_t* p) {
    return (uint64_t)bp_get32(p) | ((uint64_t)bp_get32(p + 4) << 32);
}

static inline void bp_put32(uint8_t* p, uint32_t v) {
    p[0] = (uint8_t)(v & 0xffU);
    p[1] = (uint8_t)((v >> 8) & 0xffU);
    p[2] = (uint8_t)((v >> 16) & 0xffU);
    p[3] = (uint8_t)((v >> 24) & 0xffU);
}

static inline void bp_put64(uint8_t* p, uint64_t v) {
    bp_put32(p, (uint32_t)v);
    bp_put32(p + 4, (uint32_t)(v >> 32));
}

static inline int bp_abi_is64(android_binder_abi_t abi) {
    return abi == ANDROID_BINDER_ABI_X86_64 ||
           abi == ANDROID_BINDER_ABI_ARM64 ||
           abi == ANDROID_BINDER_ABI_RISCV64;
}

static inline uint32_t bp_bwr_size(android_binder_abi_t abi) {
    return bp_abi_is64(abi) ? ANDROID_BINDER_BWR_SIZE_64
                            : ANDROID_BINDER_BWR_SIZE_32;
}

static inline uint32_t bp_txn_size(android_binder_abi_t abi) {
    return bp_abi_is64(abi) ? ANDROID_BINDER_TXN_SIZE_64
                            : ANDROID_BINDER_TXN_SIZE_32;
}

static inline uint32_t bp_bc_transaction(android_binder_abi_t abi) {
    return bp_abi_is64(abi) ? ANDROID_BINDER_BC_TRANSACTION_64
                            : ANDROID_BINDER_BC_TRANSACTION_32;
}

static inline uint32_t bp_bc_reply(android_binder_abi_t abi) {
    return bp_abi_is64(abi) ? ANDROID_BINDER_BC_REPLY_64
                            : ANDROID_BINDER_BC_REPLY_32;
}

static inline uint32_t bp_br_transaction(android_binder_abi_t abi) {
    return bp_abi_is64(abi) ? ANDROID_BINDER_BR_TRANSACTION_64
                            : ANDROID_BINDER_BR_TRANSACTION_32;
}

static inline uint32_t bp_br_reply(android_binder_abi_t abi) {
    return bp_abi_is64(abi) ? ANDROID_BINDER_BR_REPLY_64
                            : ANDROID_BINDER_BR_REPLY_32;
}

static inline uint32_t bp_wr_cmd(android_binder_abi_t abi) {
    return bp_abi_is64(abi) ? (uint32_t)ANDROID_BINDER_CMD_WRITE_READ_64
                            : (uint32_t)ANDROID_BINDER_CMD_WRITE_READ_32;
}

static inline void bp_user_init(bp_user_t* u, uint64_t base) {
    memset(u, 0, sizeof(*u));
    u->base = base;
}

static inline int bp_in_range(const bp_user_t* u, uint64_t addr, size_t n) {
    if (addr < u->base) {
        return 0;
    }
    uint64_t off = addr - u->base;
    if (off > sizeof(u->mem)) {
        return 0;
    }
    return n <= sizeof(u->mem) - (size_t)off;
}

static inline int bp_copy_from_cb(void* user, void* dst, uint64_t addr, size_t n) {
    bp_user_t* u = (bp_user_t*)user;
    u->from_calls++;
    if (u->fail_from_call > 0 && u->from_calls == u->fail_from_call) {
        return -1;
    }
    if (!bp_in_range(u, addr, n)) {
        return -1;
    }
    memcpy(dst, u->mem + (addr - u->base), n);
    return 0;
}

static inline int bp_copy_to_cb(void* user, uint64_t addr, const void* src, size_t n) {
    bp_user_t* u = (bp_user_t*)user;
    u->to_calls++;
    if (u->fail_to_call > 0 && u->to_calls == u->fail_to_call) {
        if (u->partial_to_fail && n > 1U && bp_in_range(u, addr, n / 2U)) {
            memcpy(u->mem + (addr - u->base), src, n / 2U);
        }
        return -1;
    }
    if (!bp_in_range(u, addr, n)) {
        return -1;
    }
    memcpy(u->mem + (addr - u->base), src, n);
    return 0;
}

static inline int bp_ctx_init(bp_ctx_t* c, bp_user_t* u, android_binder_abi_t abi,
                              uint32_t domain, uint32_t pid, uint32_t euid,
                              android_sec_sid_t sid, uint32_t home_core) {
    memset(c, 0, sizeof(*c));
    c->user = u;
    c->abi = abi;
    android_binder_protocol_config_t cfg;
    memset(&cfg, 0, sizeof(cfg));
    cfg.abi = abi;
    cfg.domain = domain;
    cfg.caller_sid = sid;
    cfg.caller_pid = pid;
    cfg.caller_euid = euid;
    cfg.home_core = home_core;
    cfg.copy.from_user = bp_copy_from_cb;
    cfg.copy.to_user = bp_copy_to_cb;
    cfg.copy.user = u;
    return android_binder_protocol_init(&c->proto, &cfg);
}

static inline void bp_put_bwr(android_binder_abi_t abi, uint8_t* p,
                              const bp_bwr_t* b) {
    if (bp_abi_is64(abi)) {
        bp_put64(p + 0, b->write_size);
        bp_put64(p + 8, b->write_consumed);
        bp_put64(p + 16, b->write_buffer);
        bp_put64(p + 24, b->read_size);
        bp_put64(p + 32, b->read_consumed);
        bp_put64(p + 40, b->read_buffer);
    } else {
        bp_put32(p + 0, (uint32_t)b->write_size);
        bp_put32(p + 4, (uint32_t)b->write_consumed);
        bp_put32(p + 8, (uint32_t)b->write_buffer);
        bp_put32(p + 12, (uint32_t)b->read_size);
        bp_put32(p + 16, (uint32_t)b->read_consumed);
        bp_put32(p + 20, (uint32_t)b->read_buffer);
    }
}

static inline void bp_get_bwr(android_binder_abi_t abi, const uint8_t* p,
                              bp_bwr_t* b) {
    if (bp_abi_is64(abi)) {
        b->write_size = bp_get64(p + 0);
        b->write_consumed = bp_get64(p + 8);
        b->write_buffer = bp_get64(p + 16);
        b->read_size = bp_get64(p + 24);
        b->read_consumed = bp_get64(p + 32);
        b->read_buffer = bp_get64(p + 40);
    } else {
        b->write_size = bp_get32(p + 0);
        b->write_consumed = bp_get32(p + 4);
        b->write_buffer = bp_get32(p + 8);
        b->read_size = bp_get32(p + 12);
        b->read_consumed = bp_get32(p + 16);
        b->read_buffer = bp_get32(p + 20);
    }
}

static inline void bp_writer_init(bp_writer_t* w, bp_user_t* u,
                                  android_binder_abi_t abi) {
    memset(w, 0, sizeof(*w));
    w->user = u;
    w->abi = abi;
    w->payload_cursor = BP_PAYLOAD_OFF;
}

static inline int bp_writer_add_txn(bp_writer_t* w, int is_reply,
                                    uint32_t handle, uint32_t code, uint32_t flags,
                                    uint32_t wire_pid, uint32_t wire_euid,
                                    const void* payload, uint32_t payload_size) {
    if (payload_size > ANDROID_BINDER_INLINE_PAYLOAD_MAX) {
        return -1;
    }
    uint32_t txn_size = bp_txn_size(w->abi);
    if (w->len + 4U + txn_size > sizeof(w->buf)) {
        return -1;
    }
    uint64_t data_addr = 0;
    if (payload_size > 0U) {
        if (w->payload_cursor + payload_size > BP_READ_OFF) {
            return -1;
        }
        memcpy(w->user->mem + w->payload_cursor, payload, payload_size);
        data_addr = w->user->base + w->payload_cursor;
        uint32_t aligned = (payload_size + 3U) & ~3U;
        w->payload_cursor += aligned;
    }

    uint8_t* p = w->buf + w->len;
    bp_put32(p, is_reply ? bp_bc_reply(w->abi) : bp_bc_transaction(w->abi));
    uint8_t* t = p + 4U;
    memset(t, 0, txn_size);
    if (bp_abi_is64(w->abi)) {
        bp_put32(t + 0, handle);
        bp_put32(t + 16, code);
        bp_put32(t + 20, flags);
        bp_put32(t + 24, wire_pid);
        bp_put32(t + 28, wire_euid);
        bp_put64(t + 32, payload_size);
        bp_put64(t + 40, 0U);
        bp_put64(t + 48, data_addr);
        bp_put64(t + 56, 0U);
    } else {
        bp_put32(t + 0, handle);
        bp_put32(t + 8, code);
        bp_put32(t + 12, flags);
        bp_put32(t + 16, wire_pid);
        bp_put32(t + 20, wire_euid);
        bp_put32(t + 24, payload_size);
        bp_put32(t + 28, 0U);
        bp_put32(t + 32, (uint32_t)data_addr);
        bp_put32(t + 36, 0U);
    }
    w->len += 4U + txn_size;
    return 0;
}

static inline int bp_ctx_user_ioctl_write_read_thread(bp_ctx_t* c,
                                                       bp_user_t* u,
                                                       uint32_t thread_id,
                                                       const bp_writer_t* w,
                                                       uint32_t read_size,
                                                       bp_bwr_t* out_bwr) {
    memset(out_bwr, 0, sizeof(*out_bwr));
    uint32_t write_size = w ? w->len : 0U;
    if (write_size > 0U) {
        memcpy(u->mem + BP_WRITE_OFF, w->buf, write_size);
    }
    bp_bwr_t bwr;
    memset(&bwr, 0, sizeof(bwr));
    bwr.write_size = write_size;
    bwr.write_buffer = write_size > 0U ? u->base + BP_WRITE_OFF : 0U;
    bwr.read_size = read_size;
    bwr.read_buffer = read_size > 0U ? u->base + BP_READ_OFF : 0U;

    uint8_t raw_bwr[ANDROID_BINDER_BWR_SIZE_64];
    memset(raw_bwr, 0, sizeof(raw_bwr));
    bp_put_bwr(c->abi, raw_bwr, &bwr);
    memcpy(u->mem + BP_BWR_OFF, raw_bwr, bp_bwr_size(c->abi));

    int rc = android_binder_protocol_ioctl_thread(&c->proto, thread_id,
                                                  bp_wr_cmd(c->abi),
                                                  u->base + BP_BWR_OFF);
    bp_get_bwr(c->abi, u->mem + BP_BWR_OFF, out_bwr);
    return rc;
}

static inline int bp_ioctl_write_read_thread(bp_ctx_t* c, uint32_t thread_id,
                                             const bp_writer_t* w,
                                             uint32_t read_size,
                                             bp_bwr_t* out_bwr) {
    return bp_ctx_user_ioctl_write_read_thread(c, c->user, thread_id, w,
                                               read_size, out_bwr);
}

static inline int bp_ioctl_write_read(bp_ctx_t* c, const bp_writer_t* w,
                                      uint32_t read_size, bp_bwr_t* out_bwr) {
    return bp_ioctl_write_read_thread(c, ANDROID_BINDER_PROTO_PRIMARY_THREAD_ID,
                                      w, read_size, out_bwr);
}

static inline int bp_ctx_send_thread(bp_ctx_t* c, uint32_t thread_id,
                                     uint32_t handle, uint32_t code,
                                     uint32_t flags, const void* payload,
                                     uint32_t payload_size, uint32_t read_size,
                                     bp_bwr_t* out_bwr) {
    bp_writer_t w;
    bp_writer_init(&w, c->user, c->abi);
    if (bp_writer_add_txn(&w, 0, handle, code, flags, 0x7777U, 0x8888U,
                          payload, payload_size) != 0) {
        return -1000;
    }
    return bp_ioctl_write_read_thread(c, thread_id, &w, read_size, out_bwr);
}

static inline int bp_ctx_send(bp_ctx_t* c, uint32_t handle, uint32_t code,
                              uint32_t flags, const void* payload,
                              uint32_t payload_size, uint32_t read_size,
                              bp_bwr_t* out_bwr) {
    return bp_ctx_send_thread(c, ANDROID_BINDER_PROTO_PRIMARY_THREAD_ID,
                              handle, code, flags, payload, payload_size,
                              read_size, out_bwr);
}

static inline int bp_ctx_reply_thread(bp_ctx_t* c, uint32_t thread_id,
                                      uint32_t code, const void* payload,
                                      uint32_t payload_size,
                                      uint32_t read_size, bp_bwr_t* out_bwr) {
    bp_writer_t w;
    bp_writer_init(&w, c->user, c->abi);
    if (bp_writer_add_txn(&w, 1, 0U, code, 0U, 0U, 0U,
                          payload, payload_size) != 0) {
        return -1000;
    }
    return bp_ioctl_write_read_thread(c, thread_id, &w, read_size, out_bwr);
}

static inline int bp_ctx_reply(bp_ctx_t* c, uint32_t code,
                               const void* payload, uint32_t payload_size,
                               uint32_t read_size, bp_bwr_t* out_bwr) {
    return bp_ctx_reply_thread(c, ANDROID_BINDER_PROTO_PRIMARY_THREAD_ID,
                               code, payload, payload_size, read_size, out_bwr);
}

static inline int bp_ctx_read_thread(bp_ctx_t* c, uint32_t thread_id,
                                     uint32_t read_size, bp_bwr_t* out_bwr) {
    return bp_ioctl_write_read_thread(c, thread_id, NULL, read_size, out_bwr);
}

static inline int bp_ctx_read(bp_ctx_t* c, uint32_t read_size, bp_bwr_t* out_bwr) {
    return bp_ctx_read_thread(c, ANDROID_BINDER_PROTO_PRIMARY_THREAD_ID,
                              read_size, out_bwr);
}

static inline int bp_user_parse_events(const bp_user_t* user,
                                       android_binder_abi_t abi,
                                       uint32_t read_consumed,
                                       bp_event_t* events,
                                       uint32_t max_events) {
    const uint8_t* buf = user->mem + BP_READ_OFF;
    uint64_t read_base = user->base + BP_READ_OFF;
    (void)read_base;
    uint32_t off = 0U;
    uint32_t count = 0U;

    while (off < read_consumed) {
        if (read_consumed - off < 4U || count >= max_events) {
            return -1;
        }
        uint32_t cmd = bp_get32(buf + off);
        bp_event_t* ev = &events[count];
        memset(ev, 0, sizeof(*ev));
        ev->cmd = cmd;

        if (cmd == ANDROID_BINDER_BR_TRANSACTION_COMPLETE ||
            cmd == ANDROID_BINDER_BR_DEAD_REPLY ||
            cmd == ANDROID_BINDER_BR_FAILED_REPLY) {
            off += 4U;
            ev->raw_size = 4U;
            count++;
            continue;
        }
        if (cmd == bp_br_transaction(abi) || cmd == bp_br_reply(abi)) {
            uint32_t txn_size = bp_txn_size(abi);
            if (read_consumed - off < 4U + txn_size) {
                return -1;
            }
            const uint8_t* t = buf + off + 4U;
            uint64_t data_size;
            uint64_t data_buffer;
            uint64_t offsets_size;
            if (bp_abi_is64(abi)) {
                ev->code = bp_get32(t + 16);
                ev->flags = bp_get32(t + 20);
                ev->sender_pid = bp_get32(t + 24);
                ev->sender_euid = bp_get32(t + 28);
                data_size = bp_get64(t + 32);
                offsets_size = bp_get64(t + 40);
                data_buffer = bp_get64(t + 48);
            } else {
                ev->code = bp_get32(t + 8);
                ev->flags = bp_get32(t + 12);
                ev->sender_pid = bp_get32(t + 16);
                ev->sender_euid = bp_get32(t + 20);
                data_size = bp_get32(t + 24);
                offsets_size = bp_get32(t + 28);
                data_buffer = bp_get32(t + 32);
            }
            if (offsets_size != 0U || data_size > sizeof(ev->payload)) {
                return -1;
            }
            ev->payload_size = (uint32_t)data_size;
            if (data_size > 0U) {
                if (!bp_in_range(user, data_buffer, (size_t)data_size)) {
                    return -1;
                }
                memcpy(ev->payload, user->mem + (data_buffer - user->base),
                       (size_t)data_size);
            }
            uint32_t payload_off = off + 4U + txn_size;
            uint32_t aligned = ((uint32_t)data_size + 3U) & ~3U;
            if (read_consumed - payload_off < aligned) {
                return -1;
            }
            off = payload_off + aligned;
            ev->raw_size = 4U + txn_size + aligned;
            count++;
            continue;
        }
        return -1;
    }
    return (int)count;
}

static inline int bp_parse_events(bp_ctx_t* c, uint32_t read_consumed,
                                  bp_event_t* events, uint32_t max_events) {
    return bp_user_parse_events(c->user, c->abi, read_consumed, events,
                                max_events);
}

#endif /* BHARAT_BINDER_PROTOCOL_HOST_SUPPORT_H */
