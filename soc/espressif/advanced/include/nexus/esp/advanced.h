/**
 * \file            advanced.h
 * \brief           Explicit single-instance ESP peripheral owners
 * \author          Nexus Team
 */
#ifndef NEXUS_ESP_ADVANCED_H
#define NEXUS_ESP_ADVANCED_H
#include "nexus/core/status.h"

#ifdef __cplusplus
extern "C" {
#endif

/**
 * \brief           Zero before first use. Never copy or move a retained owner.
 * \note            One private hardware slot per class. Use one serialized
 *                  task with a running scheduler, pinned to the same CPU for
 *                  setup, operations and teardown, including shared GPIO/UART
 *                  setup. Only request
 *                  board-approved pins. IDF may allocate on setup. Any error
 *                  with retained set requires close, retrying failed teardown
 *                  before releasing storage. A failed IDF channel deletion can
 *                  leave RMT quarantined until reset. A subsequent close
 *                  returns NX_ERROR_STATE. raw retains the last IDF failure.
 *                  Supply valid disjoint data buffers. No user buffer is kept.
 */
typedef struct {
    int raw;
    bool retained;
} nx_esp_adc_t;
typedef struct {
    int raw;
    bool retained;
} nx_esp_pcnt_t;
typedef struct {
    int raw;
    bool retained;
} nx_esp_mcpwm_t;
typedef struct {
    int raw;
    bool retained;
} nx_esp_rmt_t;
typedef struct {
    int raw;
    bool retained;
} nx_esp_twai_t;
typedef struct {
    int raw;
    bool retained;
} nx_esp_partition_t;

/** \brief ADC1, 12 dB attenuation. Zero Hz selects oneshot. */
nx_result_t nx_esp_adc_open(nx_esp_adc_t* owner, int pin, uint32_t hz);
nx_result_t nx_esp_adc_read(nx_esp_adc_t* owner, int* raw);
/** \brief Nonblocking single-channel continuous capture, raw IDF result bytes.
 */
nx_result_t nx_esp_adc_capture(nx_esp_adc_t* owner, void* data, size_t capacity,
                               size_t* used);
nx_result_t nx_esp_adc_close(nx_esp_adc_t* owner);

/** \brief Rising-edge hardware count, wraps to zero at 32767. */
nx_result_t nx_esp_pcnt_open(nx_esp_pcnt_t* owner, int pin);
nx_result_t nx_esp_pcnt_read(nx_esp_pcnt_t* owner, int* count);
nx_result_t nx_esp_pcnt_close(nx_esp_pcnt_t* owner);

/** \brief Active-high edge-aligned PWM. Require 0 < high < period. */
nx_result_t nx_esp_mcpwm_open(nx_esp_mcpwm_t* owner, int pin,
                              uint16_t period_us, uint16_t high_us);
nx_result_t nx_esp_mcpwm_set(nx_esp_mcpwm_t* owner, uint16_t high_us);
nx_result_t nx_esp_mcpwm_close(nx_esp_mcpwm_t* owner);

/** \brief RMT TX at 1 MHz. One high/low pulse, each 1..32767 us. */
nx_result_t nx_esp_rmt_open(nx_esp_rmt_t* owner, int pin, bool dma);
nx_result_t nx_esp_rmt_send(nx_esp_rmt_t* owner, uint16_t high_us,
                            uint16_t low_us);
nx_result_t nx_esp_rmt_drain(nx_esp_rmt_t* owner);
nx_result_t nx_esp_rmt_close(nx_esp_rmt_t* owner);

/** \brief Classical TWAI standard data frames. Send copies one pending frame.
 */
nx_result_t nx_esp_twai_open(nx_esp_twai_t* owner, int tx, int rx,
                             uint32_t bitrate);
nx_result_t nx_esp_twai_send(nx_esp_twai_t* owner, uint16_t id,
                             const uint8_t* data, size_t bytes);
/** \brief Poll a single standard RX frame. New arrivals while full, extended
 *         frames and remote frames increase the cumulative drop count.
 */
typedef struct {
    uint16_t id;
    uint8_t size;
    uint8_t data[8];
} nx_esp_twai_message_t;
nx_result_t nx_esp_twai_receive(nx_esp_twai_t* owner,
                                nx_esp_twai_message_t* message,
                                uint32_t* dropped);
nx_result_t nx_esp_twai_drain(nx_esp_twai_t* owner);
nx_result_t nx_esp_twai_recover(nx_esp_twai_t* owner);
/** \brief May return BUSY after disabling interrupts. Let the FreeRTOS timer
 *         daemon run, then retry with the same owner. Do not spin at priority.
 */
nx_result_t nx_esp_twai_close(nx_esp_twai_t* owner);

/** \brief Named data/undefined flash partitions only. Never auto-erase. */
nx_result_t nx_esp_partition_open(nx_esp_partition_t* owner, const char* label,
                                  bool writable);
nx_result_t nx_esp_partition_read(nx_esp_partition_t* owner, size_t offset,
                                  void* data, size_t bytes);
nx_result_t nx_esp_partition_write(nx_esp_partition_t* owner, size_t offset,
                                   const void* data, size_t bytes);
nx_result_t nx_esp_partition_erase(nx_esp_partition_t* owner, size_t offset,
                                   size_t bytes);
nx_result_t nx_esp_partition_close(nx_esp_partition_t* owner);

#ifdef __cplusplus
}
#endif
#endif
