/**
 * \file controller.h
 * \brief Static state and cold configuration for timer input capture.
 * \author Nexus Team
 */
#ifndef NX_IO_PRIVATE_TIMER_CAPTURE_CONTROLLER_H
#define NX_IO_PRIVATE_TIMER_CAPTURE_CONTROLLER_H
#include "nexus/io/timer_capture.h"
/** \brief Exact silicon input selection; filter is the reviewed hardware code.
 */
typedef enum {
    NX_TIMER_EDGE_RISING = 0,
    NX_TIMER_EDGE_FALLING,
    NX_TIMER_EDGE_BOTH
} nx_timer_edge_t;
/**
 * \brief Cold immutable capture facts from the single typed assembly.
 * \note Assembly owns the enabled clock, reviewed AF pin and vector lease.
 *       Exclusive requires every other controller writer to be quiescent.
 *       Clock frequency is the fixed SoC profile, not a physical measurement.
 */
typedef struct {
    uint32_t timer_hz;
    uint32_t tick_hz;
    nx_timer_edge_t edge;
    uint8_t filter;
    bool exclusive;
    uint8_t channel; /**< Exact TI1--TI4 input selected by the Board route. */
} nx_timer_capture_config_t;
/**
 * \brief Exact caller storage; zero initialize and never mutate internals.
 * \note IRQ receives this explicit identity from generated static dispatch.
 *       No global registry or implicit vector ownership exists.
 *       config != NULL marks an acquired cold session before any timer write;
 *       initialized marks successful readback and admits hot controls/IRQ.
 *       A failed constructor retains config until stop, publisher withdrawal
 *       and private release prove detachment. Pure refusal keeps zero storage.
 */
typedef struct {
    const nx_timer_capture_config_t* config;
    nx_timer_capture_event_t* events;
    size_t capacity;
    size_t head;
    size_t tail;
    size_t count;
    uint32_t loss_incidents;
    uint32_t pending_flags;
    bool initialized;
    bool running;
    bool draining;
} nx_timer_capture_controller_t;
#endif
