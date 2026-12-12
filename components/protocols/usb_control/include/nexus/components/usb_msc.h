/**
 * \file            usb_msc.h
 * \brief           Caller-owned read-only USB MSC Bulk-Only Transport
 * \author          Nexus Team
 */
#ifndef NEXUS_COMPONENTS_USB_MSC_H
#define NEXUS_COMPONENTS_USB_MSC_H
#include "nexus/io/block.h"
#include "nexus/io/usb_profile.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    NX_USB_MSC_COMMAND,
    NX_USB_MSC_DATA_IN,
    NX_USB_MSC_STATUS,
    NX_USB_MSC_RECOVERY
} nx_usb_msc_phase_t;

/** \brief Application-owned storage; no heap, worker or controller owner. */
typedef struct {
    const nx_usb_endpoint_port_t *in, *out;
    const nx_block_port_t* media;
    uint8_t* sector;
    nx_usb_request_t packet;
    nx_time_us_t deadline;
    uint32_t timeout_us, tag, residue, bytes_left, lba;
    uint16_t offset, length;
    uint8_t wire[64], status, sense_key, sense_code, halted, clear_needed,
        halt_pending;
    nx_usb_msc_phase_t phase;
    bool pending, sectors, loaded, terminate, phase_error, reset_seen,
        clear_sense;
} nx_usb_msc_t;

/** \brief Bind a zeroed object to one full-speed bulk pair and 512-byte medium.
 * \note The caller owns USB descriptors, EP0, endpoint activation, the media
 *       session and shutdown order. All operations use the same serialized
 *       privileged task. Sector and state storage are distinct and outlive
 *       every packet, including cancellation or refused controller shutdown.
 *       The activated medium must be READY, with at most UINT32_MAX sectors.
 */
nx_result_t nx_usb_msc_initialize(nx_usb_msc_t* msc,
                                  const nx_usb_device_profile_t* profile,
                                  const nx_block_port_t* media, uint8_t* sector,
                                  size_t capacity, uint32_t timeout_us);
/** \brief Progress at most one packet or media read in the active interface.
 * \note Idle CBW admission has no deadline. One bounded deadline covers each
 *       command's data and status. Ambiguous packet completion requires BOT
 *       Reset Recovery. The class holds packet storage until settlement.
 */
nx_result_t nx_usb_msc_step(nx_usb_msc_t* msc);
/** \brief Cancel the current packet and wait for actual settlement.
 * \note BUSY requires controller service and retry with the same storage.
 *       Call link_reset after proved endpoint reset or deactivation.
 */
nx_result_t nx_usb_msc_quiesce(nx_usb_msc_t* msc);
/** \brief Forget the previous session after proved endpoint withdrawal. */
nx_result_t nx_usb_msc_link_reset(nx_usb_msc_t* msc);
/** \brief Handle BOT class Reset before its EP0 status ACK.
 * \note Keep hardware halt and DATA toggle until the host clears both halts.
 */
nx_result_t nx_usb_msc_reset(nx_usb_msc_t* msc);
/** \brief Apply an endpoint feature before the corresponding EP0 status ACK. */
nx_result_t nx_usb_msc_halt(nx_usb_msc_t* msc, bool in, bool value);
/** \brief Query the class-owned halt state for standard GET_STATUS. */
bool nx_usb_msc_halted(const nx_usb_msc_t* msc, bool in);

#ifdef __cplusplus
}
#endif
#endif
