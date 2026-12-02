/**
 * \file            eth_mac.c
 * \brief           Direct-register DMA descriptor ownership and progress
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-10-11
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#include "eth_mac.h"
#include "eth_clock.h"
#include "nexus/arch/arch.h"
#ifdef NX_ETH_NORMAL_VLAN
#include "eth_frames_validation.h"
#ifndef NX_ETH_RESET_RETIRE
#error "Normal VLAN requires the F107 reset-based withdrawal path"
#endif
#endif
#ifdef NX_ETH_NATIVE
#include "ethernet_access.h"
#endif
#include <string.h>

enum {
    MAC_CONTROL = 0x00U,
    MAC_FILTER = 0x04U,
    MDIO_CONTROL = 0x10U,
    MDIO_DATA = 0x14U,
    MAC_VLAN_TAG = 0x1CU,
    MAC_DEBUG = 0x34U,
    MAC_INTERRUPT_MASK = 0x3CU,
    MAC_ADDRESS_HIGH = 0x40U,
    MAC_ADDRESS_LOW = 0x44U,
#ifdef NX_ETH_NORMAL_PTP
    PTP_CONTROL = 0x0700U,
    PTP_INCREMENT = 0x0704U,
    PTP_SECONDS = 0x0708U,
    PTP_SUBSECONDS = 0x070CU,
    PTP_UPDATE_SECONDS = 0x0710U,
    PTP_UPDATE_SUBSECONDS = 0x0714U,
    PTP_ADDEND = 0x0718U,
#endif
    DMA_BUS = 0x1000U,
    DMA_TX_POLL = 0x1004U,
    DMA_RX_POLL = 0x1008U,
    DMA_RX_TABLE = 0x100CU,
    DMA_TX_TABLE = 0x1010U,
    DMA_STATUS = 0x1014U,
    DMA_CONTROL = 0x1018U,
    DMA_INTERRUPTS = 0x101CU
};
#define OWN              UINT32_C(0x80000000)
#define DMA_SECOND_FRAME UINT32_C(0x00000004)
#define TX_CHAIN         UINT32_C(0x00100000)
#define TX_FRAME         UINT32_C(0x70100000)
#define RX_CHAIN         UINT32_C(0x00004000)
#define DMA_TX           UINT32_C(0x00002000)
#define DMA_RX           UINT32_C(0x00000002)
#define DMA_FLUSH        UINT32_C(0x00100000)
#define DMA_PROCESS      UINT32_C(0x007E0000)
#define TX_PROCESS       UINT32_C(0x00700000)
#define TX_DEBUG         UINT32_C(0x01770000)
#define RX_DEBUG         UINT32_C(0x00000077)
#define DMA_SOURCES      UINT32_C(0x0001A1E3)
#define DMA_W1C          UINT32_C(0x0001E7FF)
#define DMA_FATAL        UINT32_C(0x00002000)

#ifdef NX_ETH_NORMAL_TX_SG
#if !defined(NX_ETH_NORMAL_VLAN) || !defined(NX_ETH_RESET_RETIRE)
#error "Normal scatter-gather requires the F107 frame owner"
#endif
#define TX_LAST          UINT32_C(0x20000000)
#define TX_IRQ           UINT32_C(0x40000000)
#define TX_MAX_FRAGMENTS 4U
#endif

#ifdef NX_ETH_NORMAL_PTP
#ifndef NX_ETH_NORMAL_TX_SG
#error "Normal PTP requires the F107 frame ring"
#endif
#define TX_RING_END          (UINT32_C(1) << 21U)
#define RX_RING_END          (UINT32_C(1) << 15U)
#define TX_STAMP_ENABLE      (UINT32_C(1) << 25U)
#define TX_STAMP_VALID       (UINT32_C(1) << 17U)
#define PTP_RUNNING          UINT32_C(3)
#define PTP_SET_TIME         UINT32_C(4)
#define PTP_LOAD_ADDEND      UINT32_C(32)
#define PTP_HCLK_HZ          UINT32_C(72000000)
#define PTP_INCREMENT_BINARY UINT32_C(64)
#define PTP_BINARY_SECOND    (UINT32_C(1) << 31U)
#define PTP_NS_PER_SECOND    UINT64_C(1000000000)
#define PTP_WRAP_NS          ((UINT64_C(1) << 32U) * PTP_NS_PER_SECOND)
#define PTP_AMBIGUOUS_US     ((UINT64_C(1) << 31U) * UINT64_C(1000000))
#endif

#ifdef NX_ETH_NORMAL_VLAN
#define TX_CHECKSUM_IPV4_HEADER (UINT32_C(1) << 22U)
#define RX_WIRE_MAX             (NX_ETH_RX_STORAGE_MIN + 4U)
#define RX_ROW_MIN              (RX_WIRE_MAX + 2U)
#else
#define RX_WIRE_MAX NX_ETH_RX_STORAGE_MIN
#define RX_ROW_MIN  NX_ETH_RX_STORAGE_MIN
#endif

_Static_assert(sizeof(nx_eth_descriptor_t) == 16U, "normal descriptor stride");

static bool task_context(void) {
    return nx_arch_is_privileged() && !nx_arch_in_isr() &&
           !nx_arch_irq_is_masked();
}
static bool span(const void* pointer, size_t size) {
    return pointer != NULL && size != 0U &&
           (uintptr_t)pointer <= UINTPTR_MAX - size;
}
static bool overlaps(const void* a, size_t asize, const void* b, size_t bsize) {
    return (uintptr_t)a < (uintptr_t)b + bsize &&
           (uintptr_t)b < (uintptr_t)a + asize;
}
static uint32_t address(const void* pointer) {
    return (uint32_t)(uintptr_t)pointer;
}
/** \brief Advance within the validated nonempty descriptor ring. */
static size_t ring_next(size_t index, size_t count) {
    return index + 1U == count ? 0U : index + 1U;
}
#ifdef NX_ETH_NORMAL_TX_SG
/** \brief Advance within a ring by at most its capacity. */
static size_t tx_index(const nx_eth_mac_t* mac, size_t first, size_t offset) {
    size_t index = first + offset;
    return index < mac->tx_count ? index : index - mac->tx_count;
}
#endif
static nx_result_t domain(nx_eth_mac_t* mac, const void* data, size_t length,
                          nx_dma_direction_t direction) {
    if (!NX_ETH_HOST_ADDRESSES && ((uintptr_t)data > UINT32_MAX ||
                                   length > UINT32_MAX - (uintptr_t)data)) {
        return NX_ERROR_PERMISSION;
    }
    return nx_dma_buffer_validate(mac->regions, mac->region_count, data, length,
                                  4U, direction);
}
static uint32_t read_reg(nx_eth_mac_t* mac, unsigned offset) {
    return NX_ETH_READ(mac->registers, offset);
}
static void write_reg(nx_eth_mac_t* mac, unsigned offset, uint32_t value) {
#ifdef NX_ETH_SINGLE_FRAME
    /* GD32F47x/F42x Rev1.7 §2.14.4 also applies to read/modify/write. */
    if (offset == DMA_CONTROL)
        value &= ~DMA_SECOND_FRAME;
#endif
    NX_ETH_WRITE(mac->registers, offset, value);
    if (offset == MAC_CONTROL || offset == MAC_FILTER ||
        offset == MAC_ADDRESS_HIGH || offset == MAC_ADDRESS_LOW ||
        offset == DMA_BUS || offset == DMA_CONTROL) {
        /* ES0182 2.16.6 requires four TX/RX clocks, not four HCLKs.
         * At 10 Mbit/s the MAC clock is 2.5 MHz (RM0090 Figure 358),
         * including RMII's internal REF_CLK/20 divider. Each volatile
         * Device read takes at least one HCLK. Two microseconds therefore
         * exceed the worst-case 1.6 us without depending on SysTick, a
         * running scheduler or a mutable delay state. The GD32 leaf keeps
         * this conservative control-write discipline; this is not a claim
         * that ST's erratum applies to GD32 silicon. Poll/W1C writes on the
         * packet path do not incur this control-path guard. */
        uint32_t cycles =
            mac->hclk_hz / 500000U + (mac->hclk_hz % 500000U != 0U ? 1U : 0U);
        while (cycles-- != 0U)
            (void)NX_ETH_READ(mac->registers, offset);
    }
}
/** \brief Verify visible control bits after the internal clock guard. */
static bool write_checked(nx_eth_mac_t* mac, unsigned offset, uint32_t value,
                          uint32_t mask) {
#ifdef NX_ETH_SINGLE_FRAME
    if (offset == DMA_CONTROL) {
        value &= ~DMA_SECOND_FRAME;
        mask |= DMA_SECOND_FRAME;
    }
#endif
    write_reg(mac, offset, value);
    (void)read_reg(mac, offset);
    (void)read_reg(mac, offset);
    return (read_reg(mac, offset) & mask) == (value & mask);
}
#ifdef NX_ETH_NORMAL_PTP
/** \brief Keep the hardware handshake inside the platform start deadline. */
static nx_result_t ptp_wait(nx_eth_mac_t* mac, uint32_t bits,
                            nx_time_us_t deadline) {
    while ((read_reg(mac, PTP_CONTROL) & bits) != 0U) {
        if (nx_deadline_expired(deadline, nx_time_now_us()))
            return NX_ERROR_TIMEOUT;
        NX_ETH_POLL(mac);
    }
    return nx_deadline_expired(deadline, nx_time_now_us()) ? NX_ERROR_TIMEOUT
                                                           : NX_SUCCESS;
}

/** \brief RM0008 29.8.3 uses a 31-bit binary fraction of one second. */
static nx_result_t ptp_start(nx_eth_mac_t* mac, nx_time_us_t deadline) {
    const uint64_t scale = (uint64_t)PTP_HCLK_HZ * PTP_INCREMENT_BINARY;
    const uint32_t addend =
        (uint32_t)(((UINT64_C(1) << 63U) + scale / 2U) / scale);
    if (!write_checked(mac, PTP_INCREMENT, PTP_INCREMENT_BINARY, 0xffU) ||
        !write_checked(mac, PTP_ADDEND, addend, UINT32_MAX) ||
        !write_checked(mac, PTP_CONTROL, PTP_RUNNING | PTP_LOAD_ADDEND,
                       PTP_RUNNING))
        return NX_ERROR_IO;
    nx_result_t result = ptp_wait(mac, PTP_LOAD_ADDEND, deadline);
    if (result != NX_SUCCESS)
        return result;
    write_reg(mac, PTP_UPDATE_SECONDS, 0U);
    write_reg(mac, PTP_UPDATE_SUBSECONDS, 0U);
    if (!write_checked(mac, PTP_CONTROL, PTP_RUNNING | PTP_SET_TIME,
                       PTP_RUNNING))
        return NX_ERROR_IO;
    result = ptp_wait(mac, PTP_SET_TIME, deadline);
    if (result == NX_SUCCESS) {
        ++mac->clock_epoch;
        mac->clock_observed = false;
        mac->clock_observed_us = nx_time_now_us();
        mac->clock_wrap_ns = 0U;
    }
    return result;
}

static uint32_t binary_to_ns(uint32_t subseconds) {
    return (uint32_t)(((uint64_t)subseconds * PTP_NS_PER_SECOND) >> 31U);
}

/** \brief Extend seconds only across a fresh, unambiguous observation. */
static nx_result_t ptp_observe(nx_eth_mac_t* mac, nx_time_us_t now,
                               nx_io_timestamp_t* output) {
    if (now < mac->clock_observed_us ||
        now - mac->clock_observed_us >= PTP_AMBIGUOUS_US)
        return NX_ERROR_STATE;
    if ((read_reg(mac, PTP_CONTROL) & (PTP_RUNNING | PTP_SET_TIME)) !=
        PTP_RUNNING)
        return NX_ERROR_IO;
    uint32_t seconds = 0U;
    uint32_t subseconds = 0U;
    bool coherent = false;
    for (unsigned attempt = 0U; attempt < 4U; ++attempt) {
        seconds = read_reg(mac, PTP_SECONDS);
        subseconds = read_reg(mac, PTP_SUBSECONDS);
        if (seconds == read_reg(mac, PTP_SECONDS)) {
            coherent = true;
            break;
        }
    }
    if (!coherent || subseconds >= PTP_BINARY_SECOND)
        return NX_ERROR_IO;
    const uint32_t ns = binary_to_ns(subseconds);
    uint64_t wrap = mac->clock_wrap_ns;
    if (mac->clock_observed) {
        if ((uint32_t)(seconds - mac->clock_last_seconds) >=
                PTP_BINARY_SECOND ||
            (seconds == mac->clock_last_seconds && ns < mac->clock_last_ns))
            return NX_ERROR_STATE;
        if (seconds < mac->clock_last_seconds) {
            if (wrap > UINT64_MAX - PTP_WRAP_NS)
                return NX_ERROR_EXHAUSTED;
            wrap += PTP_WRAP_NS;
        }
    }
    const uint64_t low = (uint64_t)seconds * PTP_NS_PER_SECOND + ns;
    if (wrap > UINT64_MAX - low)
        return NX_ERROR_EXHAUSTED;
    mac->clock_observed = true;
    mac->clock_observed_us = now;
    mac->clock_last_seconds = seconds;
    mac->clock_last_ns = ns;
    mac->clock_wrap_ns = wrap;
    *output =
        (nx_io_timestamp_t){.ticks = wrap + low,
                            .ticks_per_second = PTP_NS_PER_SECOND,
                            .domain = mac->clock_domain,
                            .epoch = mac->clock_epoch,
                            .source = NX_IO_TIMESTAMP_SERVICE_OBSERVATION};
    return NX_SUCCESS;
}

/** \brief Read replaced descriptor words before returning their storage. */
static nx_io_timestamp_t ptp_capture(nx_eth_mac_t* mac,
                                     const nx_eth_descriptor_t* descriptor,
                                     nx_time_us_t armed, nx_time_us_t now,
                                     uint32_t* flags) {
    const uint32_t subseconds = descriptor->buffer;
    const uint32_t seconds = descriptor->next;
    if (subseconds == UINT32_MAX && seconds == UINT32_MAX)
        return (nx_io_timestamp_t){0};
    nx_io_timestamp_t current;
    if (subseconds < PTP_BINARY_SECOND && now >= armed &&
        now - armed < PTP_AMBIGUOUS_US &&
        ptp_observe(mac, now, &current) == NX_SUCCESS) {
        uint64_t wrap = mac->clock_wrap_ns;
        if (seconds > mac->clock_last_seconds &&
            seconds - mac->clock_last_seconds >= PTP_BINARY_SECOND &&
            wrap >= PTP_WRAP_NS)
            wrap -= PTP_WRAP_NS;
        const uint64_t low =
            (uint64_t)seconds * PTP_NS_PER_SECOND + binary_to_ns(subseconds);
        if (wrap <= UINT64_MAX - low && wrap + low <= current.ticks &&
            current.ticks - (wrap + low) < PTP_WRAP_NS / 2U) {
            current.ticks = wrap + low;
            current.source = NX_IO_TIMESTAMP_HARDWARE_EVENT;
            return current;
        }
    }
    *flags |= NX_ETH_FRAMES_CAPTURE_CORRUPT;
    return (nx_io_timestamp_t){0};
}
#endif

static void saturate(uint64_t* value) {
    if (*value != UINT64_MAX) {
        ++*value;
    }
}
static bool control_overlap(nx_eth_mac_t* mac, const void* data,
                            size_t length) {
    return (mac->wake != NULL &&
            overlaps(data, length, mac->wake, sizeof(*mac->wake))) ||
           overlaps(data, length, (const void*)mac->registers, 0x1060U) ||
           overlaps(data, length, mac, sizeof(*mac)) ||
           overlaps(data, length, mac->regions,
                    mac->region_count * sizeof(*mac->regions)) ||
           overlaps(data, length, mac->tx_descriptors,
                    mac->tx_count * sizeof(*mac->tx_descriptors)) ||
           overlaps(data, length, mac->rx_descriptors,
                    mac->rx_count * sizeof(*mac->rx_descriptors)) ||
           overlaps(data, length, mac->tx_slots,
                    mac->tx_count * sizeof(*mac->tx_slots)) ||
           overlaps(data, length, mac->rx_slots,
                    mac->rx_count * sizeof(*mac->rx_slots));
}
#ifndef NX_ETH_NORMAL_TX_SG
/** \brief A single-descriptor frame carries one contiguous borrowed payload. */
static const uint8_t* request_data(const nx_eth_mac_request_t* request) {
#ifdef NX_ETH_NORMAL_VLAN
    return request->fragments[0].data;
#else
    return request->data;
#endif
}
#endif

static size_t request_length(const nx_eth_mac_request_t* request) {
#ifdef NX_ETH_NORMAL_TX_SG
    size_t length = 0U;
    for (size_t i = 0U; i < request->fragment_count; ++i)
        length += request->fragments[i].length;
    return length;
#elif defined(NX_ETH_NORMAL_VLAN)
    return request->fragments[0].length;
#else
    return request->length;
#endif
}

#ifdef NX_ETH_NORMAL_TX_SG
/** \brief Check against the whole outstanding frame while IRQ is masked. */
static bool borrowed_overlap(const nx_eth_mac_request_t* request,
                             const void* data, size_t size) {
    const nx_eth_fragment_t* fragments = request->fragments;
    if (overlaps(data, size, request, sizeof(*request)) ||
        overlaps(data, size, fragments,
                 request->fragment_count * sizeof(*fragments)))
        return true;
    for (size_t i = 0U; i < request->fragment_count; ++i)
        if (overlaps(data, size, fragments[i].data, fragments[i].length))
            return true;
    return false;
}
#endif

static bool output_overlap(nx_eth_mac_t* mac, const void* output,
                           size_t length) {
    if (!span(output, length) || control_overlap(mac, output, length))
        return true;
    for (size_t i = 0U; i < mac->rx_count; ++i)
        if (overlaps(output, length, mac->rx_slots[i].data,
                     mac->rx_slots[i].capacity))
            return true;
    for (size_t i = 0U; i < mac->tx_count; ++i) {
        nx_arch_irq_state_t guard = nx_arch_irq_save();
        const nx_eth_mac_request_t* request = mac->tx_slots[i].request;
        bool conflict = request != NULL &&
#ifdef NX_ETH_NORMAL_TX_SG
                        borrowed_overlap(request, output, length);
#else
                        (overlaps(output, length, request, sizeof(*request)) ||
#ifdef NX_ETH_NORMAL_VLAN
                         overlaps(output, length, request->fragments,
                                  sizeof(*request->fragments)) ||
#endif
                         overlaps(output, length, request_data(request),
                                  request_length(request)));
#endif
        nx_arch_irq_restore(guard);
        if (conflict)
            return true;
    }
    return false;
}
#ifdef NX_ETH_HARDWARE_COUNTERS
bool nx_eth_mac_counter_output(nx_eth_mac_t* mac, const void* output,
                               size_t bytes) {
    return span(output, bytes) && !output_overlap(mac, output, bytes);
}
#endif

static nx_result_t validate_storage(nx_eth_mac_t* mac) {
    if (mac == NULL || mac->registers == 0U || mac->tx_count == 0U ||
        mac->rx_count == 0U || mac->region_count == 0U ||
        mac->tx_count > SIZE_MAX / sizeof(*mac->tx_descriptors) ||
        mac->tx_count > SIZE_MAX / sizeof(*mac->tx_slots) ||
        mac->rx_count > SIZE_MAX / sizeof(*mac->rx_descriptors) ||
        mac->rx_count > SIZE_MAX / sizeof(*mac->rx_slots) ||
        mac->region_count > SIZE_MAX / sizeof(*mac->regions) ||
        mac->drain_timeout_us == 0U || mac->hclk_hz < 25000000U ||
        mac->hclk_hz > 240000000U || (mac->address[0] & 1U) != 0U ||
        mac->epoch == UINT64_MAX) {
        return NX_ERROR_INVALID;
    }
#ifdef NX_ETH_NORMAL_PTP
    if (mac->clock_domain == 0U || mac->hclk_hz != PTP_HCLK_HZ)
        return NX_ERROR_INVALID;
    if (mac->clock_epoch == UINT32_MAX)
        return NX_ERROR_EXHAUSTED;
#endif
    unsigned nonzero = 0U;
    for (unsigned i = 0U; i < 6U; ++i)
        nonzero |= mac->address[i];
    if (nonzero == 0U)
        return NX_ERROR_INVALID;
    const void* pointers[6] = {
        mac,           mac->regions, mac->tx_descriptors, mac->rx_descriptors,
        mac->tx_slots, mac->rx_slots};
    const size_t sizes[6] = {sizeof(*mac),
                             mac->region_count * sizeof(*mac->regions),
                             mac->tx_count * sizeof(*mac->tx_descriptors),
                             mac->rx_count * sizeof(*mac->rx_descriptors),
                             mac->tx_count * sizeof(*mac->tx_slots),
                             mac->rx_count * sizeof(*mac->rx_slots)};
    for (unsigned i = 0U; i < 6U; ++i) {
        if (!span(pointers[i], sizes[i]))
            return NX_ERROR_INVALID;
        for (unsigned j = 0U; j < i; ++j)
            if (overlaps(pointers[i], sizes[i], pointers[j], sizes[j]))
                return NX_ERROR_INVALID;
    }
    nx_result_t result =
        nx_irq_wake_validate(NULL, &mac->irq_policy, &mac->source);
    if (result != NX_SUCCESS)
        return result;
    for (unsigned i = 2U; i < 4U; ++i) {
        result = domain(mac, pointers[i], sizes[i], NX_DMA_FROM_DEVICE);
        if (result == NX_SUCCESS)
            result = domain(mac, pointers[i], sizes[i], NX_DMA_TO_DEVICE);
        if (result != NX_SUCCESS)
            return result;
    }
    for (size_t i = 0U; i < mac->tx_count; ++i)
        if (mac->tx_slots[i].request != NULL)
            return NX_ERROR_BUSY;
    for (size_t i = 0U; i < mac->rx_count; ++i) {
        nx_eth_rx_slot_t* slot = &mac->rx_slots[i];
        if (!span(slot->data, slot->capacity) || slot->capacity < RX_ROW_MIN ||
            slot->capacity > 8191U ||
#ifdef NX_ETH_NORMAL_VLAN
            (slot->capacity & 3U) != 0U ||
#endif
            control_overlap(mac, slot->data, slot->capacity))
            return NX_ERROR_INVALID;
        if (slot->state != NX_ETH_RX_DMA)
            return NX_ERROR_BUSY;
        result = domain(mac, slot->data, slot->capacity, NX_DMA_FROM_DEVICE);
        if (result != NX_SUCCESS)
            return result;
        for (size_t j = 0U; j < i; ++j)
            if (overlaps(slot->data, slot->capacity, mac->rx_slots[j].data,
                         mac->rx_slots[j].capacity))
                return NX_ERROR_INVALID;
    }
    return NX_SUCCESS;
}
static void rearm(nx_eth_mac_t* mac, size_t index) {
    nx_eth_rx_slot_t* slot = &mac->rx_slots[index];
    slot->state = NX_ETH_RX_DMA;
    slot->length = 0U;
#ifdef NX_ETH_NORMAL_PTP
    nx_eth_descriptor_t* descriptor = &mac->rx_descriptors[index];
    descriptor->buffer = address(slot->data);
    descriptor->next = 0U;
    slot->timestamp_us = nx_time_now_us();
#endif
    nx_arch_dmb();
    NX_ETH_DESCRIPTOR_STATUS(&mac->rx_descriptors[index], OWN);
    nx_arch_dsb();
    write_reg(mac, DMA_RX_POLL, 0U);
}

nx_result_t nx_eth_mac_initialize(nx_eth_mac_t* mac, nx_time_us_t deadline) {
    if (!task_context())
        return NX_ERROR_CONTEXT;
    if (deadline == NX_DEADLINE_NEVER)
        return NX_ERROR_INVALID;
    nx_result_t result = validate_storage(mac);
    if (result != NX_SUCCESS)
        return result;
    if (mac->snapshot.started || mac->retained)
        return NX_ERROR_BUSY;
    if (nx_deadline_expired(deadline, nx_time_now_us()))
        return NX_ERROR_TIMEOUT;
    if ((read_reg(mac, DMA_CONTROL) & (DMA_TX | DMA_RX)) != 0U ||
        (read_reg(mac, DMA_STATUS) & DMA_PROCESS) != 0U ||
        (read_reg(mac, MAC_CONTROL) & 12U) != 0U ||
        (read_reg(mac, MDIO_CONTROL) & 1U) != 0U ||
        read_reg(mac, DMA_TX_TABLE) != 0U || read_reg(mac, DMA_RX_TABLE) != 0U)
        return NX_ERROR_BUSY;
    for (size_t i = 0U; i < mac->tx_count; ++i)
        if ((mac->tx_descriptors[i].status & OWN) != 0U)
            return NX_ERROR_BUSY;
    for (size_t i = 0U; i < mac->rx_count; ++i)
        if ((mac->rx_descriptors[i].status & OWN) != 0U)
            return NX_ERROR_BUSY;
    mac->retained = true;
    write_reg(mac, DMA_BUS, 1U);
    while ((read_reg(mac, DMA_BUS) & 1U) != 0U) {
        if (nx_deadline_expired(deadline, nx_time_now_us()))
            return NX_ERROR_TIMEOUT;
        NX_ETH_POLL(mac);
    }
    if (nx_deadline_expired(deadline, nx_time_now_us()))
        return NX_ERROR_TIMEOUT;
    mac->mdio_divider = nx_eth_mdio_divider(mac->hclk_hz);
    bool valid = write_checked(mac, DMA_BUS, 32U << 8U, UINT32_MAX) &&
                 write_checked(mac, MAC_CONTROL, 0U, UINT32_C(0x02FFFFFF)) &&
                 write_checked(mac, MAC_FILTER, 0U, UINT32_MAX) &&
                 write_checked(mac, MAC_INTERRUPT_MASK, 0x208U, 0x208U) &&
                 write_checked(mac, DMA_INTERRUPTS, 0U, DMA_SOURCES) &&
                 write_checked(mac, DMA_CONTROL,
                               (1U << 25U) | (1U << 21U) | 128U, UINT32_MAX);
    uint32_t low =
        (uint32_t)mac->address[0] | ((uint32_t)mac->address[1] << 8U) |
        ((uint32_t)mac->address[2] << 16U) | ((uint32_t)mac->address[3] << 24U);
    uint32_t high =
        (uint32_t)mac->address[4] | ((uint32_t)mac->address[5] << 8U);
    valid = write_checked(mac, MAC_ADDRESS_LOW, low, UINT32_MAX) && valid;
    valid = write_checked(mac, MAC_ADDRESS_HIGH, high | OWN, 0xFFFFU) && valid;
#ifdef NX_ETH_NORMAL_VLAN
    /* Reset VLAN-ID zero admits all C-tags and enables their 1522 B limit. */
    valid = valid && read_reg(mac, MAC_VLAN_TAG) == 0U;
#endif
    if (!valid)
        return NX_ERROR_IO;
#ifdef NX_ETH_NORMAL_PTP
    result = ptp_start(mac, deadline);
    if (result != NX_SUCCESS)
        return result;
#endif
    for (size_t i = 0U; i < mac->tx_count; ++i) {
        nx_eth_descriptor_t* d = &mac->tx_descriptors[i];
        d->control = 0U;
        d->buffer = 0U;
#ifdef NX_ETH_NORMAL_PTP
        d->next = 0U;
        NX_ETH_DESCRIPTOR_STATUS(d, i + 1U == mac->tx_count ? TX_RING_END : 0U);
#else
        d->next = address(&mac->tx_descriptors[ring_next(i, mac->tx_count)]);
        NX_ETH_DESCRIPTOR_STATUS(d, TX_CHAIN);
#endif
        mac->tx_slots[i].terminal = NX_SUCCESS;
    }
    for (size_t i = 0U; i < mac->rx_count; ++i) {
        nx_eth_descriptor_t* d = &mac->rx_descriptors[i];
#ifdef NX_ETH_NORMAL_PTP
        d->control = (uint32_t)mac->rx_slots[i].capacity |
                     (i + 1U == mac->rx_count ? RX_RING_END : 0U);
#else
        d->control = RX_CHAIN | (uint32_t)mac->rx_slots[i].capacity;
        d->buffer = address(mac->rx_slots[i].data);
        d->next = address(&mac->rx_descriptors[ring_next(i, mac->rx_count)]);
#endif
        mac->rx_slots[i].length = 0U;
        rearm(mac, i);
    }
    nx_arch_dsb();
    valid = write_checked(mac, DMA_RX_TABLE, address(mac->rx_descriptors),
                          UINT32_MAX) &&
            write_checked(mac, DMA_TX_TABLE, address(mac->tx_descriptors),
                          UINT32_MAX);
    if (!valid)
        return NX_ERROR_IO;
    write_reg(mac, DMA_STATUS, DMA_W1C);
    mac->snapshot = (nx_eth_state_t){0};
#ifdef NX_ETH_NORMAL_VLAN
    mac->quarantined = false;
#endif
    mac->snapshot.started = true;
    mac->tx_producer = mac->tx_consumer = mac->rx_producer = 0U;
#ifdef NX_ETH_NORMAL_TX_SG
    mac->tx_descriptors_used = 0U;
#endif
    mac->rx_consumer = mac->rx_ready_tail = SIZE_MAX;
    mac->tx_closing = false;
    mac->flush_started = false;
    mac->drain_deadline = NX_DEADLINE_NEVER;
    if (mac->irq_control != NULL) {
        result = mac->irq_control(mac, true);
        if (result != NX_SUCCESS) {
            mac->snapshot.closing = true;
            return result;
        }
    }
    if (!write_checked(mac, DMA_INTERRUPTS, DMA_SOURCES, DMA_SOURCES)) {
        mac->snapshot.closing = true;
        return NX_ERROR_IO;
    }
    return NX_SUCCESS;
}
/** \brief Close first; descriptor withdrawal only follows engine readback. */
static void close_tx(nx_eth_mac_t* mac, nx_result_t terminal,
                     nx_time_us_t now) {
    if (!mac->tx_closing) {
        mac->tx_closing = true;
        if (nx_deadline_finite_after(now, mac->drain_timeout_us,
                                     &mac->drain_deadline) != NX_SUCCESS)
            mac->drain_deadline = 0U;
        mac->flush_started = false;
    }
    if (terminal == NX_ERROR_IO)
        mac->snapshot.link.up = false;
    write_reg(mac, DMA_CONTROL, read_reg(mac, DMA_CONTROL) & ~DMA_TX);
    write_reg(mac, MAC_CONTROL, read_reg(mac, MAC_CONTROL) & ~8U);
#ifdef NX_ETH_RESET_RETIRE
    mac->snapshot.closing = true;
    write_reg(mac, DMA_CONTROL, read_reg(mac, DMA_CONTROL) & ~DMA_RX);
    write_reg(mac, MAC_CONTROL, read_reg(mac, MAC_CONTROL) & ~4U);
#endif
    nx_arch_dsb();
}
#ifndef NX_ETH_RESET_RETIRE
static bool tx_quiet(nx_eth_mac_t* mac) {
    if ((read_reg(mac, DMA_CONTROL) & DMA_TX) != 0U ||
        (read_reg(mac, DMA_STATUS) & TX_PROCESS) != 0U ||
        (read_reg(mac, MAC_CONTROL) & 8U) != 0U)
        return false;
    if (!mac->flush_started) {
        /* ES0182 2.16.3: FTF may only follow an already empty TX FIFO.
         * Flushing a nonempty FIFO cannot manufacture withdrawal proof. */
        if ((read_reg(mac, MAC_DEBUG) & TX_DEBUG) != 0U)
            return false;
        write_reg(mac, DMA_CONTROL, read_reg(mac, DMA_CONTROL) | DMA_FLUSH);
        nx_arch_dsb();
        mac->flush_started = true;
    }
    return (read_reg(mac, DMA_CONTROL) & DMA_FLUSH) == 0U &&
           (read_reg(mac, MAC_DEBUG) & TX_DEBUG) == 0U;
}
#endif
static void quarantine(nx_eth_mac_t* mac, nx_eth_mac_request_t* request) {
    (void)nx_request_transition(&request->base, NX_REQUEST_QUARANTINED);
#ifdef NX_ETH_NORMAL_VLAN
    mac->quarantined = true;
#else
    (void)mac;
#endif
}

static void progress_tx(nx_eth_mac_t* mac, nx_time_us_t now) {
    if (mac->snapshot.pending_tx == 0U)
        return;
    size_t index = mac->tx_consumer;
    nx_eth_tx_slot_t* slot = &mac->tx_slots[index];
    nx_eth_mac_request_t* request = slot->request;
    if (request == NULL)
        return;
#ifdef NX_ETH_NORMAL_TX_SG
    nx_eth_descriptor_t* d = &mac->tx_descriptors[tx_index(
        mac, index, request->fragment_count - 1U)];
#else
    nx_eth_descriptor_t* d = &mac->tx_descriptors[index];
#endif
    uint32_t status = d->status;
    nx_arch_dmb();
    if (slot->terminal == NX_SUCCESS && mac->tx_closing)
        slot->terminal =
            mac->snapshot.link.up ? NX_ERROR_CANCELLED : NX_ERROR_IO;
    if ((status & OWN) != 0U && slot->terminal == NX_SUCCESS &&
        nx_deadline_expired(request->base.deadline, now)) {
        slot->terminal = NX_ERROR_TIMEOUT;
        close_tx(mac, NX_ERROR_CANCELLED, now);
    }
    bool completed = (status & OWN) == 0U && slot->terminal == NX_SUCCESS;
    if (!completed && mac->tx_closing) {
        (void)nx_request_transition(&request->base, NX_REQUEST_DRAINING);
#ifndef NX_ETH_RESET_RETIRE
        if (tx_quiet(mac)) {
            NX_ETH_DESCRIPTOR_STATUS(d, status & ~OWN);
            nx_arch_dsb();
            completed = (d->status & OWN) == 0U;
        }
#endif
        if (!completed && nx_deadline_expired(mac->drain_deadline, now))
            quarantine(mac, request);
    }
    if (!completed)
        return;
    nx_result_t terminal = slot->terminal;
    if ((status & OWN) == 0U && terminal == NX_ERROR_CANCELLED &&
        !mac->snapshot.fatal_bus_error && !mac->snapshot.transmit_underflow)
        terminal = NX_SUCCESS;
#ifdef NX_ETH_RESET_RETIRE
    /* RM0008 29.6.7 writes the final frame status to the last descriptor. */
    if (terminal == NX_SUCCESS && (status & 0x8000U) != 0U)
#else
    if (terminal == NX_SUCCESS &&
        ((status & 0x8000U) != 0U || (status & 0x30000000U) != 0x30000000U))
#endif
        terminal = NX_ERROR_IO;
    size_t transferred = terminal == NX_SUCCESS ? request_length(request) : 0U;
#ifdef NX_ETH_NORMAL_PTP
    if (terminal == NX_SUCCESS && request->timestamp_requested &&
        (status & TX_STAMP_VALID) != 0U)
        request->stamp = ptp_capture(mac, d, slot->admitted_us, now,
                                     &request->capture_flags);
#endif
#ifdef NX_ETH_NORMAL_TX_SG
    const size_t fragments = request->fragment_count;
    for (size_t i = 0U; i < fragments; ++i) {
        nx_eth_descriptor_t* completed_descriptor =
            &mac->tx_descriptors[tx_index(mac, index, i)];
        completed_descriptor->buffer = 0U;
        completed_descriptor->control = 0U;
#ifdef NX_ETH_NORMAL_PTP
        completed_descriptor->next = 0U;
        NX_ETH_DESCRIPTOR_STATUS(completed_descriptor, 0U);
#else
        NX_ETH_DESCRIPTOR_STATUS(completed_descriptor, TX_CHAIN);
#endif
    }
    mac->tx_descriptors_used -= fragments;
#else
    d->buffer = 0U;
    d->control = 0U;
    NX_ETH_DESCRIPTOR_STATUS(d, TX_CHAIN);
#endif
    nx_arch_dsb();
    slot->request = NULL;
    slot->terminal = NX_SUCCESS;
    mac->snapshot.pending_tx--;
#ifdef NX_ETH_NORMAL_TX_SG
    mac->tx_consumer = tx_index(mac, index, fragments);
#else
    mac->tx_consumer = ring_next(index, mac->tx_count);
#endif
    nx_request_settle(&request->base, terminal, transferred);
}
static void progress_rx(nx_eth_mac_t* mac, nx_time_us_t now) {
    if (mac->snapshot.closing || !mac->snapshot.link.up)
        return;
    size_t index = mac->rx_producer;
    nx_eth_rx_slot_t* slot = &mac->rx_slots[index];
    nx_eth_descriptor_t* d = &mac->rx_descriptors[index];
    uint32_t status = d->status;
    if (slot->state != NX_ETH_RX_DMA || (status & OWN) != 0U)
        return;
    nx_arch_dmb();
    size_t length = (status >> 16U) & 0x3FFFU;
    uint32_t flags = 0U;
    if ((status & 0x300U) != 0x300U)
        flags |= NX_ETH_RX_FRAGMENT;
    if ((status & 2U) != 0U)
        flags |= NX_ETH_RX_CRC;
    if (length < NX_ETH_FRAME_MIN + 4U || length > RX_WIRE_MAX ||
        length > slot->capacity || (status & 0x1000U) != 0U)
        flags |= NX_ETH_RX_LENGTH;
    if ((status & 0x8000U) != 0U && flags == 0U)
        flags |= NX_ETH_RX_DMA_ERROR;
#ifdef NX_ETH_NORMAL_VLAN
    if (flags == 0U) {
        const nx_eth_fragment_t fragment = {slot->data, length - 4U};
        if (!nx_eth_frames_valid(&fragment, 1U, NULL, &slot->vlan) ||
            slot->vlan.present != ((status & 0x400U) != 0U))
            flags |= NX_ETH_RX_UNSUPPORTED;
    }
#else
    if ((status & 0x400U) != 0U)
        flags |= NX_ETH_RX_UNSUPPORTED;
    if (flags == 0U && !nx_eth_frame_valid(slot->data, length - 4U))
        flags |= NX_ETH_RX_UNSUPPORTED;
#endif
    if (flags != 0U) {
        saturate(&mac->snapshot.discarded);
        mac->snapshot.receive_flags |= flags;
        rearm(mac, index);
    } else if (mac->epoch == UINT64_MAX) {
        mac->snapshot.receive_flags |= NX_ETH_RX_BACKPRESSURE;
        mac->snapshot.closing = true;
        close_tx(mac, NX_ERROR_IO, now);
    } else {
        slot->epoch = ++mac->epoch;
        slot->length = length - 4U;
#ifdef NX_ETH_NORMAL_PTP
        slot->capture_flags = 0U;
        slot->stamp =
            ptp_capture(mac, d, slot->timestamp_us, now, &slot->capture_flags);
#elif !defined(NX_ETH_NORMAL_VLAN)
        slot->timestamp_us = now;
#endif
        slot->state = NX_ETH_RX_READY;
        slot->ready_next = SIZE_MAX;
        if (mac->rx_consumer == SIZE_MAX)
            mac->rx_consumer = index;
        else
            mac->rx_slots[mac->rx_ready_tail].ready_next = index;
        mac->rx_ready_tail = index;
        saturate(&mac->snapshot.received);
    }
    mac->rx_producer = ring_next(index, mac->rx_count);
}
static void progress(nx_eth_mac_t* mac, nx_time_us_t now) {
    uint32_t status = read_reg(mac, DMA_STATUS);
    if ((status & DMA_FATAL) != 0U) {
        mac->snapshot.fatal_bus_error = true;
        mac->snapshot.closing = true;
        close_tx(mac, NX_ERROR_IO, now);
        write_reg(mac, DMA_CONTROL, read_reg(mac, DMA_CONTROL) & ~DMA_RX);
        write_reg(mac, MAC_CONTROL, read_reg(mac, MAC_CONTROL) & ~4U);
    }
    if ((status & 0x20U) != 0U) {
        mac->snapshot.transmit_underflow = true;
        close_tx(mac, NX_ERROR_IO, now);
    }
    if ((status & 0x90U) != 0U) {
        saturate(&mac->snapshot.unavailable_events);
        mac->snapshot.receive_flags |= NX_ETH_RX_BACKPRESSURE;
    }
    write_reg(mac, DMA_STATUS, status & DMA_W1C);
    progress_tx(mac, now);
    progress_rx(mac, now);
}
void nx_eth_mac_irq(nx_eth_mac_t* mac) {
    if (mac == NULL)
        return;
    nx_arch_irq_state_t guard = nx_arch_irq_save();
    if (!mac->snapshot.started) {
        nx_arch_irq_restore(guard);
        return;
    }
    nx_time_us_t now = nx_time_now_us();
    progress(mac, now);
#ifdef NX_ETH_NORMAL_TX_SG
    const nx_eth_mac_request_t* next = mac->tx_slots[mac->tx_consumer].request;
    bool more_tx = next != NULL && !mac->tx_closing &&
                   (mac->tx_descriptors[tx_index(mac, mac->tx_consumer,
                                                 next->fragment_count - 1U)]
                        .status &
                    OWN) == 0U;
#else
    bool more_tx = mac->snapshot.pending_tx != 0U &&
#ifdef NX_ETH_RESET_RETIRE
                   !mac->tx_closing &&
#endif
                   mac->tx_slots[mac->tx_consumer].request != NULL &&
                   (mac->tx_descriptors[mac->tx_consumer].status & OWN) == 0U;
#endif
    bool more_rx = !mac->snapshot.closing && mac->snapshot.link.up &&
                   mac->rx_slots[mac->rx_producer].state == NX_ETH_RX_DMA &&
                   (mac->rx_descriptors[mac->rx_producer].status & OWN) == 0U;
    if ((more_tx || more_rx) && mac->pend_irq != NULL)
        mac->pend_irq(mac);
    const nx_irq_wake_t* wake = mac->wake;
    if (wake != NULL && mac->wake_publishers != UINT16_MAX)
        mac->wake_publishers++;
    else
        wake = NULL;
    nx_arch_irq_restore(guard);
    (void)nx_irq_wake_signal(wake);
    if (wake != NULL) {
        guard = nx_arch_irq_save();
        mac->wake_publishers--;
        nx_arch_irq_restore(guard);
    }
}
#ifdef NX_ETH_NORMAL_VLAN
/** \brief Admit a complete untagged IPv4 header for TDES0.CIC = 01. */
static nx_result_t validate_ipv4_checksum(const nx_eth_fragment_t* fragment) {
    const uint8_t* frame = fragment->data;
    if (frame[12] != 0x08U || frame[13] != 0x00U)
        return NX_ERROR_UNSUPPORTED;
    const size_t available = fragment->length - 14U;
    if (available < 20U || frame[14] >> 4U != 4U)
        return NX_ERROR_INVALID;
    const size_t header = (size_t)(frame[14] & 0x0fU) * 4U;
    const size_t packet = ((size_t)frame[16] << 8U) | frame[17];
    return header >= 20U && packet >= header && packet <= available
               ? NX_SUCCESS
               : NX_ERROR_INVALID;
}
#endif

#ifdef NX_ETH_NORMAL_TX_SG
/** \brief Validate each DMA loan before inspecting the split frame header. */
static nx_result_t validate_tx_fragments(nx_eth_mac_t* mac,
                                         const nx_eth_mac_request_t* request) {
    const nx_eth_fragment_t* fragments = request->fragments;
    const size_t bytes = request->fragment_count * sizeof(*fragments);
    if (output_overlap(mac, fragments, bytes) ||
        overlaps(request, sizeof(*request), fragments, bytes))
        return NX_ERROR_INVALID;
    for (size_t i = 0U; i < request->fragment_count; ++i) {
        const nx_eth_fragment_t* fragment = &fragments[i];
        if (output_overlap(mac, fragment->data, fragment->length) ||
            overlaps(request, sizeof(*request), fragment->data,
                     fragment->length) ||
            overlaps(fragments, bytes, fragment->data, fragment->length))
            return NX_ERROR_INVALID;
        nx_result_t result =
            domain(mac, fragment->data, fragment->length, NX_DMA_TO_DEVICE);
        if (result != NX_SUCCESS)
            return result;
    }
    return nx_eth_frames_valid(fragments, request->fragment_count, NULL, NULL)
               ? NX_SUCCESS
               : NX_ERROR_INVALID;
}
#endif

static nx_result_t submit(void* context, nx_eth_mac_request_t* request) {
    nx_eth_mac_t* mac = context;
    if (!task_context())
        return NX_ERROR_CONTEXT;
#ifdef NX_ETH_NORMAL_VLAN
    if (mac == NULL || !span(request, sizeof(*request)))
#else
    if (mac == NULL || request == NULL || !span(request, sizeof(*request)) ||
        !nx_eth_frame_valid(request->data, request->length))
#endif
        return NX_ERROR_INVALID;
    if (!mac->snapshot.started || mac->snapshot.closing || mac->tx_closing)
        return NX_ERROR_STATE;
    if (!mac->snapshot.link.up)
        return NX_ERROR_IO;
    uint32_t tx_status = TX_FRAME | OWN;
#ifdef NX_ETH_NORMAL_VLAN
    if (output_overlap(mac, request, sizeof(*request)) ||
        request->fragment_count == 0U ||
        (unsigned)request->checksum > NX_ETH_FRAMES_CHECKSUM_FULL)
        return NX_ERROR_INVALID;
    if (
#ifdef NX_ETH_NORMAL_TX_SG
        request->fragment_count > TX_MAX_FRAGMENTS ||
        request->fragment_count > mac->tx_count ||
#else
        request->fragment_count != 1U ||
#endif
#ifndef NX_ETH_NORMAL_PTP
        request->timestamp_requested ||
#endif
        (request->checksum != NX_ETH_FRAMES_CHECKSUM_NONE &&
         (
#ifdef NX_ETH_NORMAL_TX_SG
             request->fragment_count != 1U ||
#endif
             !mac->checksum_offload ||
             request->checksum != NX_ETH_FRAMES_CHECKSUM_IP_HEADER)))
        return NX_ERROR_UNSUPPORTED;
    const nx_eth_fragment_t* fragment = request->fragments;
#ifndef NX_ETH_NORMAL_TX_SG
    /* Validate metadata before reading it and keep all DMA/control spans
     * disjoint from the borrowed frame and its views. */
    if (output_overlap(mac, fragment, sizeof(*fragment)) ||
        overlaps(request, sizeof(*request), fragment, sizeof(*fragment)) ||
        output_overlap(mac, fragment->data, fragment->length) ||
        overlaps(request, sizeof(*request), fragment->data, fragment->length) ||
        overlaps(fragment, sizeof(*fragment), fragment->data, fragment->length))
        return NX_ERROR_INVALID;
#endif
#else
    if (control_overlap(mac, request, sizeof(*request)) ||
        control_overlap(mac, request->data, request->length) ||
        overlaps(request, sizeof(*request), request->data, request->length))
        return NX_ERROR_INVALID;
    for (size_t i = 0U; i < mac->rx_count; ++i)
        if (overlaps(request, sizeof(*request), mac->rx_slots[i].data,
                     mac->rx_slots[i].capacity) ||
            overlaps(request->data, request->length, mac->rx_slots[i].data,
                     mac->rx_slots[i].capacity))
            return NX_ERROR_INVALID;
    for (size_t i = 0U; i < mac->tx_count; ++i) {
        nx_arch_irq_state_t exclusion = nx_arch_irq_save();
        const nx_eth_mac_request_t* active = mac->tx_slots[i].request;
        bool conflict =
            active != NULL &&
            (overlaps(request, sizeof(*request), active, sizeof(*active)) ||
             overlaps(request, sizeof(*request), active->data,
                      active->length) ||
             overlaps(request->data, request->length, active, sizeof(*active)));
        nx_arch_irq_restore(exclusion);
        if (conflict)
            return NX_ERROR_INVALID;
    }
#endif
#ifdef NX_ETH_NORMAL_TX_SG
    nx_result_t result = validate_tx_fragments(mac, request);
#else
    nx_result_t result = domain(mac, request_data(request),
                                request_length(request), NX_DMA_TO_DEVICE);
#endif
    if (result != NX_SUCCESS)
        return result;
#ifdef NX_ETH_NORMAL_VLAN
#ifndef NX_ETH_NORMAL_TX_SG
    if (!nx_eth_frames_valid(fragment, 1U, NULL, NULL))
        return NX_ERROR_INVALID;
#endif
    if (request->checksum == NX_ETH_FRAMES_CHECKSUM_IP_HEADER) {
        result = validate_ipv4_checksum(fragment);
        if (result != NX_SUCCESS)
            return result;
        /* TSF and full-duplex admission cover ES022 §§2.14.2–2.14.4.
         * Normal Ethernet frames fit the 2-KiB TX FIFO.
         */
        tx_status |= TX_CHECKSUM_IPV4_HEADER;
    }
#endif
    nx_arch_irq_state_t guard = nx_arch_irq_save();
    const nx_time_us_t now = nx_time_now_us();
    if (nx_deadline_expired(request->base.deadline, now)) {
        nx_arch_irq_restore(guard);
        return NX_ERROR_TIMEOUT;
    }
    if (mac->snapshot.closing || mac->tx_closing || !mac->snapshot.link.up) {
        nx_arch_irq_restore(guard);
        return NX_ERROR_STATE;
    }
    size_t index = mac->tx_producer;
    nx_eth_tx_slot_t* slot = &mac->tx_slots[index];
#ifdef NX_ETH_NORMAL_TX_SG
    const size_t fragments = request->fragment_count;
    if (fragments > mac->tx_count - mac->tx_descriptors_used) {
        nx_arch_irq_restore(guard);
        return NX_ERROR_BUSY;
    }
    for (size_t i = 0U; i < fragments; ++i) {
        const size_t candidate = tx_index(mac, index, i);
        if (mac->tx_slots[candidate].request != NULL ||
            (mac->tx_descriptors[candidate].status & OWN) != 0U) {
            nx_arch_irq_restore(guard);
            return NX_ERROR_BUSY;
        }
    }
#else
    nx_eth_descriptor_t* d = &mac->tx_descriptors[index];
    if (slot->request != NULL || (d->status & OWN) != 0U) {
        nx_arch_irq_restore(guard);
        return NX_ERROR_BUSY;
    }
#endif
    result = nx_request_admit(&request->base, NX_REQUEST_ACTIVE);
    if (result == NX_SUCCESS) {
#ifdef NX_ETH_NORMAL_VLAN
        request->stamp = (nx_io_timestamp_t){0};
        request->capture_flags = 0U;
#endif
        slot->request = request;
        slot->terminal = NX_SUCCESS;
#ifdef NX_ETH_NORMAL_PTP
        slot->admitted_us = now;
#endif
        mac->snapshot.pending_tx++;
#ifdef NX_ETH_NORMAL_TX_SG
        mac->tx_descriptors_used += fragments;
        mac->tx_producer = tx_index(mac, index, fragments);
        /* Publish from the last descriptor toward the head. The first OWN
         * exposes an already complete frame to the running DMA engine. */
        for (size_t i = fragments; i != 0U; --i) {
            const size_t candidate = tx_index(mac, index, i - 1U);
            nx_eth_descriptor_t* d = &mac->tx_descriptors[candidate];
            uint32_t status =
                i == 1U ? tx_status & ~(TX_LAST | TX_IRQ) : TX_CHAIN | OWN;
            if (i == fragments)
                status |= TX_LAST | TX_IRQ;
#ifdef NX_ETH_NORMAL_PTP
            status &= ~TX_CHAIN;
            if (candidate + 1U == mac->tx_count)
                status |= TX_RING_END;
            if (i == 1U && request->timestamp_requested)
                status |= TX_STAMP_ENABLE;
            d->next = 0U;
#endif
            d->control = (uint32_t)fragment[i - 1U].length;
            d->buffer = address(fragment[i - 1U].data);
            nx_arch_dmb();
            NX_ETH_DESCRIPTOR_STATUS(d, status);
        }
#else
        mac->tx_producer = ring_next(index, mac->tx_count);
        d->control = (uint32_t)request_length(request);
        d->buffer = address(request_data(request));
        nx_arch_dmb();
        NX_ETH_DESCRIPTOR_STATUS(d, tx_status);
#endif
        nx_arch_dsb();
        write_reg(mac, DMA_TX_POLL, 0U);
    }
    nx_arch_irq_restore(guard);
    return result;
}
static nx_result_t service(void* context) {
    nx_eth_mac_t* mac = context;
    if (!task_context())
        return NX_ERROR_CONTEXT;
    if (mac == NULL)
        return NX_ERROR_INVALID;
    if (!mac->snapshot.started)
        return NX_ERROR_STATE;
    nx_arch_irq_state_t guard = nx_arch_irq_save();
    progress(mac, nx_time_now_us());
    nx_arch_irq_restore(guard);
    return NX_SUCCESS;
}
static nx_result_t cancel(void* context, nx_eth_mac_request_t* request) {
    nx_eth_mac_t* mac = context;
    if (!task_context())
        return NX_ERROR_CONTEXT;
    if (mac == NULL || request == NULL)
        return NX_ERROR_INVALID;
    if (!mac->snapshot.started)
        return NX_ERROR_STATE;
    size_t index;
    for (index = 0U; index < mac->tx_count; ++index)
        if (mac->tx_slots[index].request == request)
            break;
    if (index == mac->tx_count)
        return NX_ERROR_STATE;
    nx_arch_irq_state_t guard = nx_arch_irq_save();
    nx_time_us_t now = nx_time_now_us();
    progress(mac, now);
    if (mac->tx_slots[index].request == request) {
        mac->tx_slots[index].terminal = NX_ERROR_CANCELLED;
        (void)nx_request_transition(&request->base, NX_REQUEST_DRAINING);
        close_tx(mac, NX_ERROR_CANCELLED, now);
        progress_tx(mac, now);
    }
    nx_arch_irq_restore(guard);
    return NX_SUCCESS;
}
#ifdef NX_ETH_NORMAL_VLAN
static nx_result_t acquire(void* context, nx_eth_frames_rx_loan_t* frame,
                           nx_eth_fragment_t* fragments, size_t capacity) {
#else
static nx_result_t acquire(void* context, nx_eth_rx_frame_t* frame) {
#endif
    nx_eth_mac_t* mac = context;
    if (!task_context())
        return NX_ERROR_CONTEXT;
    if (mac == NULL || frame == NULL || !span(frame, sizeof(*frame)))
        return NX_ERROR_INVALID;
    if (output_overlap(mac, frame, sizeof(*frame)))
        return NX_ERROR_INVALID;
#ifdef NX_ETH_NORMAL_VLAN
    if (capacity == 0U || capacity > SIZE_MAX / sizeof(*fragments) ||
        output_overlap(mac, fragments, capacity * sizeof(*fragments)) ||
        overlaps(frame, sizeof(*frame), fragments,
                 capacity * sizeof(*fragments)))
        return NX_ERROR_INVALID;
#endif
    nx_arch_irq_state_t guard = nx_arch_irq_save();
    if (!mac->snapshot.started || mac->snapshot.closing) {
        nx_arch_irq_restore(guard);
        return NX_ERROR_STATE;
    }
    size_t selected = mac->rx_consumer;
    if (selected == SIZE_MAX) {
        nx_arch_irq_restore(guard);
        return NX_ERROR_EMPTY;
    }
    nx_eth_rx_slot_t* slot = &mac->rx_slots[selected];
    mac->rx_consumer = slot->ready_next;
    if (mac->rx_consumer == SIZE_MAX)
        mac->rx_ready_tail = SIZE_MAX;
    slot->state = NX_ETH_RX_HELD;
    mac->snapshot.held_rx++;
#ifdef NX_ETH_NORMAL_VLAN
    slot->timestamp_us = nx_time_now_us();
    *frame = (nx_eth_frames_rx_loan_t){
        .identity = mac,
        .epoch = slot->epoch,
        .first_slot = selected,
        .descriptor_count = 1U,
        .fragment_count = 1U,
        .length = slot->length,
        .acquired_us = slot->timestamp_us,
        .acquired_source = NX_IO_TIMESTAMP_ACQUIRE_OBSERVATION,
        .vlan = slot->vlan,
#ifdef NX_ETH_NORMAL_PTP
        .stamp = slot->stamp,
        .capture_flags = slot->capture_flags,
#endif
    };
    fragments[0] = (nx_eth_fragment_t){slot->data, slot->length};
#else
    *frame = (nx_eth_rx_frame_t){.data = slot->data,
                                 .length = slot->length,
                                 .slot = selected,
                                 .identity = mac,
                                 .epoch = slot->epoch,
                                 .timestamp_us = slot->timestamp_us};
#endif
    nx_arch_irq_restore(guard);
    return NX_SUCCESS;
}
#ifdef NX_ETH_NORMAL_VLAN
/** \brief Validate the actual metadata from the acquisition, excluding padding.
 */
static bool exact_loan(const nx_eth_rx_slot_t* slot,
                       const nx_eth_frames_rx_loan_t* frame) {
    return frame->descriptor_count == 1U && frame->fragment_count == 1U &&
           frame->acquired_us == slot->timestamp_us &&
           frame->acquired_source == NX_IO_TIMESTAMP_ACQUIRE_OBSERVATION &&
           frame->vlan.present == slot->vlan.present &&
           frame->vlan.tci == slot->vlan.tci && frame->checksum_flags == 0U &&
#ifdef NX_ETH_NORMAL_PTP
           frame->capture_flags == slot->capture_flags &&
           frame->stamp.source == slot->stamp.source &&
           frame->stamp.ticks == slot->stamp.ticks &&
           frame->stamp.ticks_per_second == slot->stamp.ticks_per_second &&
           frame->stamp.domain == slot->stamp.domain &&
           frame->stamp.epoch == slot->stamp.epoch &&
           frame->stamp.uncertainty_ticks == slot->stamp.uncertainty_ticks &&
           frame->stamp.uncertainty_known == slot->stamp.uncertainty_known;
#else
           frame->capture_flags == 0U &&
           frame->stamp.source == NX_IO_TIMESTAMP_UNKNOWN &&
           frame->stamp.ticks == 0U && frame->stamp.ticks_per_second == 0U &&
           frame->stamp.domain == 0U && frame->stamp.epoch == 0U &&
           frame->stamp.uncertainty_ticks == 0U &&
           !frame->stamp.uncertainty_known;
#endif
}

#define RX_LOAN_INDEX(frame) ((frame)->first_slot)
static nx_result_t release(void* context,
                           const nx_eth_frames_rx_loan_t* frame) {
#else
#define RX_LOAN_INDEX(frame) ((frame)->slot)
static nx_result_t release(void* context, const nx_eth_rx_frame_t* frame) {
#endif
    nx_eth_mac_t* mac = context;
    if (!task_context())
        return NX_ERROR_CONTEXT;
    if (mac == NULL || frame == NULL ||
#ifdef NX_ETH_NORMAL_VLAN
        !span(frame, sizeof(*frame)) ||
#endif
        RX_LOAN_INDEX(frame) >= mac->rx_count)
        return NX_ERROR_INVALID;
    nx_arch_irq_state_t guard = nx_arch_irq_save();
    nx_eth_rx_slot_t* slot = &mac->rx_slots[RX_LOAN_INDEX(frame)];
    if (slot->state != NX_ETH_RX_HELD || frame->identity != mac ||
        slot->epoch != frame->epoch ||
#ifdef NX_ETH_NORMAL_VLAN
        slot->length != frame->length || !exact_loan(slot, frame)) {
#else
        slot->data != frame->data || slot->length != frame->length ||
        slot->timestamp_us != frame->timestamp_us) {
#endif
        nx_arch_irq_restore(guard);
        return NX_ERROR_STATE;
    }
    mac->snapshot.held_rx--;
    if (!mac->snapshot.closing)
        rearm(mac, RX_LOAN_INDEX(frame));
    else
        slot->state = NX_ETH_RX_DMA;
    nx_arch_irq_restore(guard);
    return NX_SUCCESS;
}
#undef RX_LOAN_INDEX
#ifdef NX_ETH_NORMAL_VLAN
static nx_result_t state(void* context, nx_eth_frames_state_t* output) {
#else
static nx_result_t state(void* context, nx_eth_state_t* output) {
#endif
    nx_eth_mac_t* mac = context;
    if (!task_context())
        return NX_ERROR_CONTEXT;
    if (mac == NULL || output == NULL ||
        output_overlap(mac, output, sizeof(*output)))
        return NX_ERROR_INVALID;
    nx_arch_irq_state_t guard = nx_arch_irq_save();
#ifdef NX_ETH_NORMAL_VLAN
    *output = (nx_eth_frames_state_t){
        .mac = mac->snapshot,
#ifdef NX_ETH_NORMAL_PTP
        .clock_epoch = mac->clock_epoch,
        .timestamp_resolution_ns =
            (uint32_t)((PTP_INCREMENT_BINARY * PTP_NS_PER_SECOND +
                        PTP_BINARY_SECOND - 1U) >>
                       31U),
#endif
        .quarantined = mac->quarantined};
#else
    *output = mac->snapshot;
#endif
    nx_arch_irq_restore(guard);
    return NX_SUCCESS;
}
#ifdef NX_ETH_NORMAL_PTP
static nx_result_t ptp_clock(void* context, nx_io_timestamp_t* output) {
    nx_eth_mac_t* mac = context;
    if (!task_context())
        return NX_ERROR_CONTEXT;
    if (mac == NULL || output_overlap(mac, output, sizeof(*output)))
        return NX_ERROR_INVALID;
    nx_arch_irq_state_t guard = nx_arch_irq_save();
    nx_result_t result = mac->snapshot.started && !mac->snapshot.closing
                             ? ptp_observe(mac, nx_time_now_us(), output)
                             : NX_ERROR_STATE;
    nx_arch_irq_restore(guard);
    return result;
}
#endif
static nx_result_t apply_link(void* context, const nx_eth_link_t* link) {
    nx_eth_mac_t* mac = context;
    if (!task_context())
        return NX_ERROR_CONTEXT;
    if (mac == NULL || link == NULL ||
        (link->up && link->speed_mbps != 10U && link->speed_mbps != 100U))
        return NX_ERROR_INVALID;
    if (!mac->snapshot.started || mac->snapshot.closing)
        return NX_ERROR_STATE;
#ifdef NX_ETH_RESET_RETIRE
    if (link->up && !link->full_duplex)
        return NX_ERROR_UNSUPPORTED;
    if (link->up && mac->snapshot.link.up &&
        mac->snapshot.link.speed_mbps != link->speed_mbps)
        return NX_ERROR_BUSY;
#endif
    nx_arch_irq_state_t guard = nx_arch_irq_save();
    if (!link->up) {
        mac->snapshot.link = *link;
        close_tx(mac, NX_ERROR_IO, nx_time_now_us());
        write_reg(mac, DMA_CONTROL, read_reg(mac, DMA_CONTROL) & ~DMA_RX);
        write_reg(mac, MAC_CONTROL, read_reg(mac, MAC_CONTROL) & ~4U);
        nx_arch_irq_restore(guard);
        return NX_SUCCESS;
    }
#ifdef NX_ETH_STANDARD_IFG
    if (read_reg(mac, MAC_CONTROL) & NX_ETH_IFG_MASK) {
        /* Reject a changed gap before starting or renewing the PHY link.
         * Existing descriptor loans stay with the drain/stop owner. */
        mac->snapshot.closing = true;
        close_tx(mac, NX_ERROR_IO, nx_time_now_us());
        nx_arch_irq_restore(guard);
        return NX_ERROR_STATE;
    }
#endif
#ifdef NX_ETH_SINGLE_FRAME
    /* Verify a stale mode before enabling either engine. */
    const uint32_t operation = read_reg(mac, DMA_CONTROL);
    if ((operation & DMA_SECOND_FRAME) &&
        !write_checked(mac, DMA_CONTROL, operation & ~DMA_SECOND_FRAME,
                       DMA_SECOND_FRAME)) {
        close_tx(mac, NX_ERROR_IO, nx_time_now_us());
        nx_arch_irq_restore(guard);
        return NX_ERROR_IO;
    }
#endif
    bool unchanged = mac->snapshot.link.up &&
                     mac->snapshot.link.speed_mbps == link->speed_mbps &&
                     mac->snapshot.link.full_duplex == link->full_duplex;
    if (unchanged && !mac->tx_closing) {
        nx_arch_irq_restore(guard);
        return NX_SUCCESS;
    }
    /* A different PHY mode cannot change a frame already in the MAC/FIFO.
     * The owner first applies link-down and observes both engines idle.
     * Reopening drained TX in the same mode leaves live RX untouched. */
    bool mode_quiet =
        unchanged ||
        ((read_reg(mac, DMA_STATUS) & DMA_PROCESS) == 0U &&
         (read_reg(mac, DMA_CONTROL) & (DMA_TX | DMA_RX)) == 0U &&
         (read_reg(mac, MAC_CONTROL) & 12U) == 0U
#ifndef NX_ETH_RESET_RETIRE
         && (read_reg(mac, MAC_DEBUG) & (TX_DEBUG | RX_DEBUG)) == 0U
#endif
        );
    if (!mode_quiet || mac->snapshot.pending_tx != 0U ||
#ifndef NX_ETH_RESET_RETIRE
        (mac->tx_closing && !tx_quiet(mac)) ||
#endif
        (read_reg(mac, DMA_STATUS) & TX_PROCESS) != 0U) {
        nx_arch_irq_restore(guard);
        return NX_ERROR_BUSY;
    }
    uint32_t control = (link->speed_mbps == 100U ? 0x4000U : 0U) |
                       (link->full_duplex ? 0x800U : 0U) | 12U;
    bool valid = write_checked(mac, MAC_CONTROL, control, 0x480CU) &&
                 write_checked(mac, DMA_CONTROL,
                               read_reg(mac, DMA_CONTROL) | DMA_TX | DMA_RX,
                               DMA_TX | DMA_RX);
    if (valid) {
        mac->snapshot.link = *link;
        mac->tx_closing = false;
        mac->flush_started = false;
    } else {
        mac->snapshot.closing = true;
        close_tx(mac, NX_ERROR_IO, nx_time_now_us());
    }
    nx_arch_irq_restore(guard);
    return valid ? NX_SUCCESS : NX_ERROR_IO;
}
#ifdef NX_ETH_RESET_RETIRE
/** \brief Advance request states without changing the DMA's storage lease. */
static void track_reset_retirement(nx_eth_mac_t* mac, nx_time_us_t now) {
    if (mac->snapshot.pending_tx == 0U)
        return;
    const bool expired = nx_deadline_expired(mac->drain_deadline, now);
    for (size_t index = 0U; index < mac->tx_count; ++index) {
        nx_eth_mac_request_t* request = mac->tx_slots[index].request;
        if (request != NULL) {
            (void)nx_request_transition(&request->base, NX_REQUEST_DRAINING);
            if (expired)
                quarantine(mac, request);
        }
    }
}

/** \brief A successful core reset releases both descriptor tables together. */
static nx_result_t stop_with_reset(nx_eth_mac_t* mac) {
    nx_arch_irq_state_t guard = nx_arch_irq_save();
    const nx_time_us_t now = nx_time_now_us();
    mac->snapshot.closing = true;
    if ((read_reg(mac, DMA_BUS) & 1U) != 0U) {
        track_reset_retirement(mac, now);
        nx_arch_irq_restore(guard);
        return NX_ERROR_BUSY;
    }
    const uint32_t status = read_reg(mac, DMA_STATUS);
    mac->snapshot.fatal_bus_error |= (status & DMA_FATAL) != 0U;
    mac->snapshot.transmit_underflow |= (status & 0x20U) != 0U;
    close_tx(mac, NX_ERROR_CANCELLED, now);
    track_reset_retirement(mac, now);
    write_reg(mac, DMA_INTERRUPTS, 0U);
    nx_arch_dsb();
    bool quiet = mac->snapshot.held_rx == 0U && mac->wake_publishers == 0U &&
                 (read_reg(mac, DMA_STATUS) & DMA_PROCESS) == 0U &&
                 (read_reg(mac, DMA_CONTROL) & (DMA_TX | DMA_RX)) == 0U &&
                 (read_reg(mac, MAC_CONTROL) & 12U) == 0U &&
                 (read_reg(mac, DMA_INTERRUPTS) & DMA_SOURCES) == 0U &&
                 (read_reg(mac, MDIO_CONTROL) & 1U) == 0U;
    nx_arch_irq_restore(guard);
    if (!quiet)
        return NX_ERROR_BUSY;
    if (mac->irq_control != NULL) {
        nx_result_t joined = mac->irq_control(mac, false);
        if (joined != NX_SUCCESS)
            return joined;
    }
    if (mac->wake_publishers != 0U)
        return NX_ERROR_BUSY;
    mac->snapshot.started = false;
    if (read_reg(mac, DMA_RX_TABLE) != 0U || read_reg(mac, DMA_TX_TABLE) != 0U
#ifdef NX_ETH_NORMAL_PTP
        || read_reg(mac, PTP_CONTROL) != 0U
#endif
    ) {
        /* ES022 §2.14.9: do not flush. Confirm the reset effect on table
         * addresses before touching any borrowed descriptor or TX buffer. */
        write_reg(mac, DMA_BUS, read_reg(mac, DMA_BUS) | 1U);
        nx_arch_dsb();
        return NX_ERROR_BUSY;
    }
    const bool io_fault = !mac->snapshot.link.up ||
                          mac->snapshot.fatal_bus_error ||
                          mac->snapshot.transmit_underflow;
#ifdef NX_ETH_NORMAL_TX_SG
    /* Clear every fragment reference before publishing any frame's receipt. */
    for (size_t index = 0U; index < mac->tx_count; ++index) {
        mac->tx_descriptors[index].buffer = 0U;
        mac->tx_descriptors[index].control = 0U;
#ifdef NX_ETH_NORMAL_PTP
        mac->tx_descriptors[index].next = 0U;
#endif
        NX_ETH_DESCRIPTOR_STATUS(&mac->tx_descriptors[index], 0U);
    }
    nx_arch_dsb();
#endif
    for (size_t index = 0U; index < mac->tx_count; ++index) {
        nx_eth_tx_slot_t* slot = &mac->tx_slots[index];
        nx_eth_mac_request_t* request = slot->request;
#ifndef NX_ETH_NORMAL_TX_SG
        mac->tx_descriptors[index].buffer = 0U;
        mac->tx_descriptors[index].control = 0U;
        NX_ETH_DESCRIPTOR_STATUS(&mac->tx_descriptors[index], 0U);
#endif
        slot->request = NULL;
        if (request != NULL) {
            const nx_result_t result =
                slot->terminal == NX_SUCCESS
                    ? (io_fault ? NX_ERROR_IO : NX_ERROR_CANCELLED)
                    : slot->terminal;
            nx_request_settle(&request->base, result, 0U);
        }
        slot->terminal = NX_SUCCESS;
    }
    for (size_t index = 0U; index < mac->rx_count; ++index) {
        NX_ETH_DESCRIPTOR_STATUS(&mac->rx_descriptors[index], 0U);
        mac->rx_slots[index].state = NX_ETH_RX_DMA;
    }
    nx_arch_dsb();
    mac->snapshot.pending_tx = 0U;
#ifdef NX_ETH_NORMAL_TX_SG
    mac->tx_descriptors_used = 0U;
#endif
    mac->snapshot.link.up = false;
    mac->rx_consumer = mac->rx_ready_tail = SIZE_MAX;
    mac->wake = NULL;
#ifdef NX_ETH_NORMAL_VLAN
    mac->quarantined = false;
#endif
    mac->retained = false;
    return NX_SUCCESS;
}
#endif
static nx_result_t stop(void* context) {
    nx_eth_mac_t* mac = context;
    if (!task_context())
        return NX_ERROR_CONTEXT;
    if (mac == NULL)
        return NX_ERROR_INVALID;
    if (!mac->retained)
        return NX_SUCCESS;
    if (mac->tx_descriptors == NULL || mac->rx_descriptors == NULL)
        return NX_ERROR_STATE;
#ifdef NX_ETH_RESET_RETIRE
    return stop_with_reset(mac);
#else
    nx_arch_irq_state_t guard = nx_arch_irq_save();
    mac->snapshot.closing = true;
    close_tx(mac, NX_ERROR_CANCELLED, nx_time_now_us());
    write_reg(mac, DMA_CONTROL, read_reg(mac, DMA_CONTROL) & ~DMA_RX);
    write_reg(mac, MAC_CONTROL, read_reg(mac, MAC_CONTROL) & ~4U);
    write_reg(mac, DMA_INTERRUPTS, 0U);
    nx_arch_dsb();
    progress_tx(mac, nx_time_now_us());
    bool quiet =
        tx_quiet(mac) && (read_reg(mac, DMA_STATUS) & DMA_PROCESS) == 0U &&
        (read_reg(mac, DMA_CONTROL) & (DMA_TX | DMA_RX | DMA_FLUSH)) == 0U &&
        (read_reg(mac, MAC_CONTROL) & 12U) == 0U &&
        (read_reg(mac, MAC_DEBUG) & RX_DEBUG) == 0U &&
        (read_reg(mac, DMA_INTERRUPTS) & DMA_SOURCES) == 0U &&
        (read_reg(mac, MDIO_CONTROL) & 1U) == 0U &&
        (read_reg(mac, DMA_BUS) & 1U) == 0U;
    size_t pending = mac->snapshot.pending_tx;
    size_t held = mac->snapshot.held_rx;
    uint16_t publishers = mac->wake_publishers;
    nx_arch_irq_restore(guard);
    if (!quiet || pending != 0U || held != 0U || publishers != 0U)
        return NX_ERROR_BUSY;
    if (mac->irq_control != NULL) {
        nx_result_t result = mac->irq_control(mac, false);
        if (result != NX_SUCCESS)
            return result;
    }
    /* A pending IRQ may have captured the old sink during NVIC withdrawal.
     * Join its final callback access before releasing any caller storage.
     * Mark dispatch closed under the same guard; variable ring cleanup then
     * runs unmasked after the actual hardware source has been detached. */
    guard = nx_arch_irq_save();
    if (mac->wake_publishers != 0U || mac->snapshot.pending_tx != 0U ||
        mac->snapshot.held_rx != 0U) {
        nx_arch_irq_restore(guard);
        return NX_ERROR_BUSY;
    }
    mac->snapshot.started = false;
    nx_arch_irq_restore(guard);
    for (size_t i = 0U; i < mac->rx_count; ++i) {
        NX_ETH_DESCRIPTOR_STATUS(&mac->rx_descriptors[i], 0U);
        nx_arch_dsb();
        if ((mac->rx_descriptors[i].status & OWN) != 0U)
            return NX_ERROR_BUSY;
        if (mac->rx_slots[i].state == NX_ETH_RX_READY)
            saturate(&mac->snapshot.discarded);
        mac->rx_slots[i].state = NX_ETH_RX_DMA;
    }
    write_reg(mac, DMA_RX_TABLE, 0U);
    write_reg(mac, DMA_TX_TABLE, 0U);
    write_reg(mac, DMA_STATUS, DMA_W1C);
    nx_arch_dsb();
    if (read_reg(mac, DMA_RX_TABLE) != 0U ||
        read_reg(mac, DMA_TX_TABLE) != 0U ||
        (read_reg(mac, DMA_STATUS) & DMA_W1C) != 0U)
        return NX_ERROR_BUSY;
    mac->wake = NULL;
    mac->rx_consumer = mac->rx_ready_tail = SIZE_MAX;
    mac->snapshot.started = false;
    mac->snapshot.link.up = false;
    mac->retained = false;
    return NX_SUCCESS;
#endif
}
static nx_result_t attach_wake(void* context, const nx_irq_wake_t* wake,
                               uint8_t syscall_ceiling) {
    nx_eth_mac_t* mac = context;
    if (!task_context())
        return NX_ERROR_CONTEXT;
    if (mac == NULL)
        return NX_ERROR_INVALID;
    nx_arch_irq_state_t guard = nx_arch_irq_save();
    bool busy = !mac->snapshot.started || mac->snapshot.closing ||
                mac->snapshot.pending_tx != 0U || mac->wake_publishers != 0U;
    nx_arch_irq_restore(guard);
    if (busy)
        return NX_ERROR_BUSY;
    if (wake != NULL && wake != mac->wake &&
        output_overlap(mac, wake, sizeof(*wake)))
        return NX_ERROR_INVALID;
    if (syscall_ceiling != mac->irq_policy.syscall_ceiling)
        return NX_ERROR_PERMISSION;
    nx_result_t result =
        mac->validate_wake != NULL
            ? mac->validate_wake(mac, wake, syscall_ceiling)
            : nx_irq_wake_validate(wake, &mac->irq_policy, &mac->source);
    if (result == NX_SUCCESS) {
        guard = nx_arch_irq_save();
        if (!mac->snapshot.started || mac->snapshot.closing ||
            mac->snapshot.pending_tx != 0U || mac->wake_publishers != 0U)
            result = NX_ERROR_BUSY;
        else
            mac->wake = wake;
        nx_arch_irq_restore(guard);
    }
    return result;
}
static nx_result_t mdio_transfer(nx_eth_mac_t* mac, uint8_t phy, uint8_t reg,
                                 uint16_t* value, bool write,
                                 nx_time_us_t deadline) {
    if (!task_context())
        return NX_ERROR_CONTEXT;
    if (mac == NULL || value == NULL || phy > 31U || reg > 31U ||
        deadline == NX_DEADLINE_NEVER)
        return NX_ERROR_INVALID;
    if (!mac->snapshot.started || mac->snapshot.closing)
        return NX_ERROR_STATE;
    if (!write && output_overlap(mac, value, sizeof(*value)))
        return NX_ERROR_INVALID;
    if (nx_deadline_expired(deadline, nx_time_now_us()))
        return NX_ERROR_TIMEOUT;
    if ((read_reg(mac, MDIO_CONTROL) & 1U) != 0U)
        return NX_ERROR_BUSY;
    if (write)
        write_reg(mac, MDIO_DATA, *value);
    write_reg(mac, MDIO_CONTROL,
              ((uint32_t)phy << 11U) | ((uint32_t)reg << 6U) |
                  mac->mdio_divider | (write ? 2U : 0U) | 1U);
    while ((read_reg(mac, MDIO_CONTROL) & 1U) != 0U) {
        if (nx_deadline_expired(deadline, nx_time_now_us()))
            return NX_ERROR_TIMEOUT;
        NX_ETH_POLL(mac);
    }
    if (nx_deadline_expired(deadline, nx_time_now_us()))
        return NX_ERROR_TIMEOUT;
    if (!write)
        *value = (uint16_t)read_reg(mac, MDIO_DATA);
    return NX_SUCCESS;
}
static nx_result_t mdio_read(void* context, uint8_t phy, uint8_t reg,
                             uint16_t* value, nx_time_us_t deadline) {
    return mdio_transfer(context, phy, reg, value, false, deadline);
}
static nx_result_t mdio_write(void* context, uint8_t phy, uint8_t reg,
                              uint16_t value, nx_time_us_t deadline) {
    return mdio_transfer(context, phy, reg, &value, true, deadline);
}
#ifdef NX_ETH_NORMAL_VLAN
const nx_eth_frames_ops_t nx_eth_mac_frames_ops = {
    submit,
    cancel,
    service,
    acquire,
    release,
    state,
#if defined(NX_ETH_NORMAL_PTP)
    ptp_clock,
#else
    NULL,
#endif
    apply_link,
    stop,
    NULL,
    attach_wake
};
#else
const nx_eth_ops_t nx_eth_mac_ops = {submit,     cancel,  service,
                                     acquire,    release, state,
                                     apply_link, stop,    attach_wake};
#endif
const nx_mdio_ops_t nx_eth_mdio_ops = {mdio_read, mdio_write};
