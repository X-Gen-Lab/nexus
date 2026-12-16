/**
 * \file            modbus_rtu.h
 * \brief           Bounded Modbus RTU core and explicit RS485 ports
 * \author          Nexus Team
 */
#ifndef NX_MODBUS_RTU_H
#define NX_MODBUS_RTU_H

#include "nexus/components/modbus_registers.h"
#include "nexus/core/status.h"

#ifdef __cplusplus
extern "C" {
#endif

#define NX_MODBUS_ADU_MAX 256u

/* The owner keeps one live monotonic microsecond domain through stop. Report
 * an unavailable clock as UINT64_MAX. Zero can be a valid first reading.
 * All deadlines are finite and absolute. Enforce expiry including equality
 * inside each port call. Clock and direction callbacks must be bounded.
 *
 * Even a failed write may retain TX. Successful drain observes the final
 * stop bit. Successful abort_and_settle proves the transmitter is quiet.
 * Both must withdraw IRQ, DMA and callback references before success.
 * Until settlement, keep DE asserted and TX intact. direction(false) must
 * leave the transceiver in receive mode.
 */
typedef struct {
    void* context;
    uint64_t (*now_us)(void*);
    bool (*direction)(void*, bool transmit);
    bool (*write)(void*, const uint8_t*, size_t, uint64_t deadline_us);
    bool (*drain)(void*, uint64_t deadline_us);
    bool (*abort_and_settle)(void*, uint64_t deadline_us);
} nx_modbus_rs485_port_t;

typedef enum {
    NX_MODBUS_RX_IDLE = 0,
    NX_MODBUS_RX_FRAME,
    NX_MODBUS_RX_DISCARD,
    NX_MODBUS_LINK_FAULTED,
    NX_MODBUS_LINK_BUSY
} nx_modbus_link_state_t;

typedef struct {
    uint64_t frames;
    uint64_t accepted;
    uint64_t crc_errors;
    uint64_t timing_errors;
    uint64_t overflows;
    uint64_t exceptions;
    uint64_t broadcasts;
    uint64_t tx_errors;
    uint64_t clock_errors;
} nx_modbus_counters_t;

typedef struct {
    uint8_t address; /* 1..247; zero is broadcast, never a device identity. */
    uint32_t baudrate;
    uint8_t bits_per_character; /* start + data + parity + stop, e.g. 11. */
    uint32_t tx_timeout_us;
    uint32_t abort_timeout_us;
    nx_modbus_registers_t registers;
    nx_modbus_rs485_port_t port;
} nx_modbus_config_t;

/* Zero-initialize before first use. Only read diagnostics between calls.
 * primary records the last TX attempt. cleanup tracks the latest settlement
 * or receive-mode restoration result, including explicit retries.
 */
typedef struct {
    nx_modbus_config_t config;
    nx_modbus_counters_t counters;
    nx_modbus_link_state_t state;
    nx_result_t primary;
    nx_result_t cleanup;
    uint32_t t1_5_us;
    uint32_t t3_5_us;
    uint64_t last_byte_us;
    uint64_t last_event_us;
    uint16_t rx_length;
    uint16_t tx_length;
    uint8_t rx[NX_MODBUS_ADU_MAX];
    uint8_t tx[NX_MODBUS_ADU_MAX];
    uint16_t values[NX_MODBUS_REGISTER_MAX];
    bool initialized;
    uint8_t cleanup_step;
} nx_modbus_rtu_t;

/**
 * \brief           Compute standard Modbus CRC16 over caller bytes
 * \param[in]       bytes: Input, NULL only when length is zero
 * \param[in]       length: Byte count
 * \return          CRC16; zero for invalid NULL input with nonzero length
 */
uint16_t nx_modbus_crc16(const uint8_t* bytes, size_t length);
/**
 * \brief           Initialize an unused or fully quiesced protocol instance
 * \param[in,out]   server: Initially zeroed storage, no live transport borrow
 * \param[in]       config: Explicit register/RS485 ports and finite budgets
 * \return          True when initialized into RX silence acquisition
 * \note            Serialize all calls in one task. Keep port contexts and
 *                  one ready clock domain live through stop. A faulted live
 *                  instance rejects initialization until recover or stop.
 */
bool nx_modbus_rtu_init(nx_modbus_rtu_t* server,
                        const nx_modbus_config_t* config);
/**
 * \brief           Feed an externally timestamped UART byte
 * \param[in,out]   server: Initialized instance, serialized by caller
 * \param[in]       byte: Wire byte
 * \param[in]       arrival_us: Capture timestamp in port monotonic domain
 * \return          True if byte joined the frame, false for discard/error
 * \note            Task-only. IRQ queues are external, bounded and explicit;
 *                  queue overflow must call rx_error. No live UART discovery or
 *                  ISR callback.
 */
bool nx_modbus_rtu_feed(nx_modbus_rtu_t* server, uint8_t byte,
                        uint64_t arrival_us);
/**
 * \brief           Service RTU silence and bounded synchronous RS485 response
 * \param[in,out]   server: Initialized instance, single execution owner
 * \param[in]       now_us: Snapshot in the same monotonic domain
 * \return          True for successful progress, false for clock/transport
 *                  error
 * \note            Task-only. Write and drain share a finite deadline.
 *                  Failed settlement retains TX bytes and asserted DE in
 *                  LINK_FAULTED. Keep the instance and ports live until
 *                  recover or stop succeeds. Inspect primary and cleanup
 *                  separately before the next reply.
 */
bool nx_modbus_rtu_poll(nx_modbus_rtu_t* server, uint64_t now_us);
/**
 * \brief           Discard an errored or overrun receive frame
 * \param[in,out]   server: Initialized serialized instance
 * \param[in]       now_us: Error timestamp in port's monotonic domain
 * \note            Task-only. Does not discard a retained faulted TX borrow.
 */
void nx_modbus_rtu_rx_error(nx_modbus_rtu_t* server, uint64_t now_us);
/**
 * \brief           Settle retained TX then restore receive silence acquisition
 * \param[in,out]   server: Initialized serialized instance with live ports
 * \return          True only after settlement and return to receive mode
 * \note            Task-only. Retry unfinished cleanup with a fresh finite
 *                  abort budget. A retry preserves the original TX result.
 */
bool nx_modbus_rtu_recover(nx_modbus_rtu_t* server);
/**
 * \brief           Settle the port before reclaiming protocol storage
 * \param[in,out]   server: Initialized, exclusively owned instance
 * \return          True when no transport borrow remains and instance is
 *                  stopped; false preserves fault state, TX bytes and all port
 *                  lifetime obligations
 * \note            Stop future feed/poll users first. Repeated stop returns
 *                  false without touching the port after successful stop.
 */
bool nx_modbus_rtu_stop(nx_modbus_rtu_t* server);

#ifdef __cplusplus
}
#endif
#endif
