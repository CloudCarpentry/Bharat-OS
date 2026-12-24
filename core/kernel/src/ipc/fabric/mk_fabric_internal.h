/* SPDX-License-Identifier: MIT */
#ifndef BHARAT_IPC_FABRIC_MK_FABRIC_INTERNAL_H
#define BHARAT_IPC_FABRIC_MK_FABRIC_INTERNAL_H

/*
 * Entry points shared between the fabric translation units and their host
 * tests. Kernel code outside core/kernel/src/ipc must use ipc/mk_proto.h.
 */
#include "ipc/mk_proto.h"

kstatus_t bh_mk_mpsc_ring_init(bh_mk_mpsc_ring_t *ring, bh_mk_ring_slot_t *slots, uint32_t capacity);
kstatus_t bh_mk_mpsc_ring_enqueue(bh_mk_mpsc_ring_t *ring, const bh_mk_wire_message_t *msg);
kstatus_t bh_mk_mpsc_ring_dequeue(bh_mk_mpsc_ring_t *ring, bh_mk_wire_message_t *out_msg);

kstatus_t bh_mk_endpoint_unbind(bh_mk_endpoint_handle_t handle);

kstatus_t bh_mk_endpoint_resolve(
    bh_mk_core_fabric_t *f,
    bh_mk_endpoint_handle_t handle,
    bh_mk_endpoint_entry_t **out_entry);

kstatus_t bh_mk_tx_alloc(
    uint32_t dst_core,
    uint64_t dst_endpoint,
    uint32_t msg_class,
    uint32_t opcode,
    uint64_t deadline_ticks,
    bh_mk_tx_handle_t *out_handle);

kstatus_t bh_mk_tx_reap(bh_mk_tx_handle_t handle, kstatus_t *out_result);

kstatus_t bh_mk_replay_check_and_add(
    uint32_t src_core,
    uint64_t src_endpoint,
    uint32_t src_ep_gen,
    uint32_t txn_slot,
    uint32_t txn_gen,
    uint16_t msg_class,
    uint16_t opcode,
    uint64_t sequence,
    uint64_t timestamp);

#endif /* BHARAT_IPC_FABRIC_MK_FABRIC_INTERNAL_H */
