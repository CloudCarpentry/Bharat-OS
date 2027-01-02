// SPDX-License-Identifier: MIT
#ifndef BHARAT_DRIVER_USB_MSC_VIRTUAL_H
#define BHARAT_DRIVER_USB_MSC_VIRTUAL_H

/*
 * Deterministic host-only virtual USB mass-storage device (WP5).
 *
 * The virtual device implements the transport vtable consumed by the
 * production BOT engine. It decodes CBW packets with the production codec,
 * runs SCSI commands through the production target executor, and returns
 * CSW packets built with the production codec. It never touches hardware,
 * allocates memory, or sleeps.
 */

#include "usb_msc_bot.h"
#include "usb_msc_scsi.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    uint8_t *disk;
    size_t disk_size;
    uint32_t block_size;
    uint64_t block_count;
    uint8_t max_lun;
    uint8_t device_type; /* 0x00 direct-access, 0x05 CD-ROM */
    bool removable;
    bool medium_present;
    bool write_protected;
    bool not_ready;
    bool unit_attention;
    const char *vendor;
    const char *product;
    const char *revision;
    uint64_t async_delay_ns;       /* 0 = synchronous completion */
    bool async_cancel_in_progress; /* cancel returns IN_PROGRESS */
} bh_usb_msc_virtual_config_t;

typedef enum {
    BH_USB_MSC_VPHASE_READY_CBW = 0,
    BH_USB_MSC_VPHASE_DATA_IN,
    BH_USB_MSC_VPHASE_DATA_OUT,
    BH_USB_MSC_VPHASE_SEND_CSW
} bh_usb_msc_virtual_phase_t;

enum {
    BH_USB_MSC_STALL_PHASE_ANY = 0,
    BH_USB_MSC_STALL_PHASE_CBW = 1,
    BH_USB_MSC_STALL_PHASE_DATA = 2,
    BH_USB_MSC_STALL_PHASE_CSW = 3
};

typedef struct {
    bh_usb_msc_scsi_target_t target;
    uint8_t *disk;
    size_t disk_size;
    bool connected;
    bh_usb_msc_virtual_phase_t phase;
    uint8_t cdb[16];
    size_t cdb_len;
    uint8_t lun;
    uint32_t cbw_tag;
    uint32_t cbw_data_len;
    uint8_t cbw_flags;
    size_t expected_bytes;
    bh_usb_msc_dir_t direction;
    uint32_t csw_residue;
    uint8_t csw_status;

    /* One-shot and persistent fault injection controls. */
    bool inject_invalid_csw_signature;
    bool inject_wrong_csw_tag;
    bool inject_invalid_residue;
    bool inject_phase_error;
    bool inject_short_transfer;
    size_t short_transfer_bytes;
    bool inject_stall_next;
    uint8_t inject_stall_phase;
    bool inject_disconnect_next;
    uint8_t inject_disconnect_phase;
    bool inject_reset_next;
    uint8_t inject_reset_phase;
    bh_usb_msc_status_t inject_transport_status_next;

    uint64_t async_delay_ns;
    bool async_cancel_in_progress;

    /* Pending asynchronous completion. */
    bool pending_valid;
    bool pending_cancelled;
    uint64_t pending_ready_ns;
    bh_usb_msc_completion_t pending_comp;

    uint64_t now_ns;
    uint64_t commands;
    uint64_t resets;
    uint64_t disconnects;
    uint64_t stalls;
} bh_usb_msc_virtual_t;

bh_usb_msc_status_t bh_usb_msc_virtual_init(bh_usb_msc_virtual_t *vdev,
                                            const bh_usb_msc_virtual_config_t *config);

/* Reset BOT protocol state (device reset or BOT reset recovery). */
bh_usb_msc_status_t bh_usb_msc_virtual_reset(bh_usb_msc_virtual_t *vdev);

void bh_usb_msc_virtual_disconnect(bh_usb_msc_virtual_t *vdev);
bh_usb_msc_status_t bh_usb_msc_virtual_reconnect(bh_usb_msc_virtual_t *vdev);

void bh_usb_msc_virtual_advance_ns(bh_usb_msc_virtual_t *vdev, uint64_t delta_ns);

const bh_usb_msc_transport_ops_t *bh_usb_msc_virtual_transport_ops(void);

/*
 * Deliver a due asynchronous completion to the BOT engine, then run the BOT
 * deadline check at the virtual device's current time.
 */
bh_usb_msc_status_t bh_usb_msc_virtual_step(bh_usb_msc_virtual_t *vdev,
                                            bh_usb_msc_bot_t *bot);

/*
 * Remove one due asynchronous completion without delivering it to a BOT
 * engine. Returns true when a completion was returned.
 */
bool bh_usb_msc_virtual_take_completion(bh_usb_msc_virtual_t *vdev, uint64_t now_ns,
                                        bh_usb_msc_completion_t *out);

/* Inject an arbitrary (for example stale or duplicate) completion into BOT. */
bh_usb_msc_status_t bh_usb_msc_virtual_inject_completion(bh_usb_msc_virtual_t *vdev,
                                                        bh_usb_msc_bot_t *bot,
                                                        const bh_usb_msc_completion_t *comp);

#ifdef __cplusplus
}
#endif

#endif /* BHARAT_DRIVER_USB_MSC_VIRTUAL_H */
