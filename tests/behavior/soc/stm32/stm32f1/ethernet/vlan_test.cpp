/**
 * \file            vlan_test.cpp
 * \brief           F107 VLAN normal-descriptor frame ownership
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-11-30
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#include "eth_mac.h"
#include "nexus/io/ethernet_frames.h"
#include <cstring>
#include <gtest/gtest.h>

namespace {
constexpr uint32_t own = UINT32_C(0x80000000);
constexpr unsigned dma_bus = 0x1000U;
constexpr unsigned rx_table = 0x100cU;
constexpr unsigned tx_table = 0x1010U;
constexpr unsigned dma_status = 0x1014U;
constexpr unsigned dma_mode = 0x1018U;
constexpr size_t row = 1524U;
nx_time_us_t now;
#ifdef NX_ETH_NORMAL_TX_SG
constexpr uint32_t first_segment = 1U << 28U;
constexpr uint32_t last_segment = 1U << 29U;
constexpr uint32_t interrupt = 1U << 30U;
constexpr uint32_t segments = first_segment | last_segment | interrupt;
nx_eth_descriptor_t* own_writes[4];
size_t own_writes_count;
unsigned irq_pends;
bool record_ownership;

void CountPend(nx_eth_mac_t*) {
    ++irq_pends;
}
#endif
#ifdef NX_ETH_NORMAL_PTP
constexpr unsigned ptp_control = 0x700U;
constexpr unsigned ptp_increment = 0x704U;
constexpr unsigned ptp_seconds = 0x708U;
constexpr unsigned ptp_subsecond = 0x70cU;
constexpr uint32_t half_second = UINT32_C(0x40000000);
constexpr uint32_t ptp_commands = (1U << 2U) | (1U << 5U);
constexpr uint32_t tx_timestamp_enable = 1U << 25U;
constexpr uint32_t tx_timestamp_status = 1U << 17U;
bool stall_ptp_commands;
#endif

class F107Vlan : public testing::Test {
  protected:
    uint32_t registers[0x1060U / 4U]{};
    nx_eth_descriptor_t tx[4]{}, rx[2]{};
    nx_eth_tx_slot_t tx_slots[4]{};
    nx_eth_rx_slot_t rx_slots[2]{};
    alignas(4) uint8_t buffers[2][row]{};
    alignas(4) uint8_t payload[1518U]{};
    nx_dma_memory_region_t region{1U, UINTPTR_MAX - 1U,
                                  NX_DMA_MEMORY_READ | NX_DMA_MEMORY_WRITE};
    nx_eth_mac_t mac{};
    const nx_eth_frames_port_t port{&nx_eth_mac_frames_ops, &mac};
#ifdef NX_ETH_NORMAL_PTP
    uint32_t captured_subsecond = UINT32_MAX;
    uint32_t captured_seconds = UINT32_MAX;
#endif

    void SetUp() override {
        now = 100U;
        mac.registers = reinterpret_cast<uintptr_t>(registers);
        mac.regions = &region;
        mac.region_count = 1U;
        mac.tx_descriptors = tx;
        mac.rx_descriptors = rx;
        mac.tx_slots = tx_slots;
        mac.rx_slots = rx_slots;
        mac.tx_count = mac.rx_count = 2U;
        mac.drain_timeout_us = 50U;
        mac.hclk_hz = 72000000U;
        mac.mii = true;
        mac.address[0] = 2U;
        mac.address[5] = 1U;
        mac.irq_policy = {NX_IRQ_KERNEL_NONE, 68U, 4U, 0U};
        mac.source = {61U, 5U, 0U};
#ifdef NX_ETH_NORMAL_TX_SG
        own_writes_count = 0U;
        irq_pends = 0U;
        record_ownership = false;
        mac.pend_irq = CountPend;
#endif
#ifdef NX_ETH_NORMAL_PTP
        mac.clock_domain = 1U;
        stall_ptp_commands = false;
#endif
        for (size_t i = 0U; i < mac.rx_count; ++i) {
            rx_slots[i].data = buffers[i];
            rx_slots[i].capacity = row;
        }
        Tag(payload, 0xA123U, 0x0800U);
    }

    static void Tag(uint8_t* bytes, uint16_t tci, uint16_t type) {
        bytes[12] = 0x81U;
        bytes[13] = 0U;
        bytes[14] = static_cast<uint8_t>(tci >> 8U);
        bytes[15] = static_cast<uint8_t>(tci);
        bytes[16] = static_cast<uint8_t>(type >> 8U);
        bytes[17] = static_cast<uint8_t>(type);
    }

    void Start() {
        ASSERT_EQ(NX_SUCCESS, nx_eth_mac_initialize(&mac, now + 100U));
        const nx_eth_link_t up{true, true, 100U};
        ASSERT_EQ(NX_SUCCESS, nx_eth_frames_port_apply_link(&port, &up));
        EXPECT_EQ(16U, sizeof(rx[0]));
        EXPECT_EQ(0U, registers[dma_bus / 4U] & (1U << 7U));
        EXPECT_NE(0U, registers[dma_mode / 4U] & (1U << 21U));
    }

    void Receive(size_t index, uint32_t wire, uint16_t tci,
                 uint16_t type = 0x0800U, bool tagged = true) {
        ASSERT_NE(0U, rx[index].status & own);
        std::memset(buffers[index], 0xA5, row);
        if (tagged) {
            Tag(buffers[index], tci, type);
        } else {
            buffers[index][12] = static_cast<uint8_t>(type >> 8U);
            buffers[index][13] = static_cast<uint8_t>(type);
        }
        std::memset(buffers[index] + wire - 4U, 0xFE, 4U);
#ifdef NX_ETH_NORMAL_PTP
        rx[index].buffer = captured_subsecond;
        rx[index].next = captured_seconds;
#endif
        rx[index].status = (wire << 16U) | 0x320U | (tagged ? 0x400U : 0U);
        nx_eth_mac_irq(&mac);
    }
};
} /* namespace */

extern "C" nx_time_us_t nx_time_now_us(void) {
    return now;
}

extern "C" uint32_t nx_eth_model_read(uintptr_t base, unsigned offset) {
    return reinterpret_cast<uint32_t*>(base)[offset / 4U];
}

extern "C" void nx_eth_model_write(uintptr_t base, unsigned offset,
                                   uint32_t value) {
    auto& reg = reinterpret_cast<uint32_t*>(base)[offset / 4U];
    if (offset == dma_status)
        reg &= ~value;
    else
        reg = value;
}

extern "C" void nx_eth_model_descriptor(void* descriptor, uint32_t value) {
#ifdef NX_ETH_NORMAL_TX_SG
    if (record_ownership && (value & own) != 0U) {
        if (own_writes_count < sizeof(own_writes) / sizeof(own_writes[0]))
            own_writes[own_writes_count] =
                static_cast<nx_eth_descriptor_t*>(descriptor);
        ++own_writes_count;
    }
#endif
    static_cast<nx_eth_descriptor_t*>(descriptor)->status = value;
}

extern "C" void nx_eth_model_poll(void* context) {
    auto* mac = static_cast<nx_eth_mac_t*>(context);
    ++now;
    auto* words = reinterpret_cast<uint32_t*>(mac->registers);
    words[dma_bus / 4U] &= ~1U;
#ifdef NX_ETH_NORMAL_PTP
    if (!stall_ptp_commands)
        words[ptp_control / 4U] &= ~ptp_commands;
#endif
}

TEST_F(F107Vlan, MaximumFrameRetainsInBandTciAndExcludesFcs) {
    ASSERT_NO_FATAL_FAILURE(Start());
    ASSERT_NO_FATAL_FAILURE(Receive(0U, 1522U, 0xB073U));
    now += 9U;
    nx_eth_frames_rx_loan_t first{}, second{};
    nx_eth_fragment_t view{};
    ASSERT_EQ(NX_SUCCESS, nx_eth_frames_port_acquire(&port, &first, &view, 1U));
    EXPECT_EQ(buffers[0], view.data);
    EXPECT_EQ(1518U, view.length);
    EXPECT_EQ(view.length, first.length);
    EXPECT_EQ(1U, first.descriptor_count);
    EXPECT_EQ(1U, first.fragment_count);
    EXPECT_TRUE(first.vlan.present);
    EXPECT_EQ(0xB073U, first.vlan.tci);
    EXPECT_EQ(0xB0U, view.data[14]);
    EXPECT_EQ(0xA5U, view.data[view.length - 1U]);
    EXPECT_EQ(now, first.acquired_us);
    EXPECT_EQ(NX_IO_TIMESTAMP_ACQUIRE_OBSERVATION, first.acquired_source);
    EXPECT_EQ(NX_IO_TIMESTAMP_UNKNOWN, first.stamp.source);
    EXPECT_EQ(0U, first.checksum_flags | first.capture_flags);
#ifndef NX_ETH_NORMAL_PTP
    nx_io_timestamp_t stamp{};
    EXPECT_EQ(NX_ERROR_UNSUPPORTED, nx_eth_frames_port_clock(&port, &stamp));
#endif

    ASSERT_NO_FATAL_FAILURE(Receive(1U, 68U, 0U, 0x0800U, false));
    ASSERT_EQ(NX_SUCCESS,
              nx_eth_frames_port_acquire(&port, &second, &view, 1U));
    EXPECT_FALSE(second.vlan.present);
    EXPECT_EQ(0U, second.vlan.tci);
    EXPECT_EQ(0U, rx[0].status & own);
    EXPECT_EQ(0U, rx[1].status & own);
    nx_eth_frames_rx_loan_t altered = first;
    altered.vlan.tci++;
    EXPECT_EQ(NX_ERROR_STATE, nx_eth_frames_port_release(&port, &altered));
    ASSERT_EQ(NX_SUCCESS, nx_eth_frames_port_release(&port, &first));
    EXPECT_EQ(own, rx[0].status & own);
    EXPECT_EQ(0U, rx[1].status & own);
    EXPECT_EQ(NX_SUCCESS, nx_eth_frames_port_release(&port, &second));
    EXPECT_EQ(NX_ERROR_STATE, nx_eth_frames_port_release(&port, &first));
}

TEST_F(F107Vlan, NestedTagsDiscardAndReturnTheDescriptorToDma) {
    ASSERT_NO_FATAL_FAILURE(Start());
    ASSERT_NO_FATAL_FAILURE(Receive(0U, 68U, 1U, 0x8100U));
    ASSERT_NO_FATAL_FAILURE(Receive(1U, 68U, 2U, 0x88A8U));
    nx_eth_frames_rx_loan_t loan{};
    nx_eth_fragment_t view{};
    EXPECT_EQ(NX_ERROR_EMPTY,
              nx_eth_frames_port_acquire(&port, &loan, &view, 1U));
    EXPECT_EQ(own, rx[0].status & own);
    EXPECT_EQ(own, rx[1].status & own);
    nx_eth_frames_state_t state{};
    ASSERT_EQ(NX_SUCCESS, nx_eth_frames_port_state(&port, &state));
    EXPECT_EQ(2U, state.mac.discarded);
    EXPECT_NE(0U, state.mac.receive_flags & NX_ETH_RX_UNSUPPORTED);
    ASSERT_NO_FATAL_FAILURE(Receive(0U, 68U, 3U));
    ASSERT_EQ(NX_SUCCESS, nx_eth_frames_port_acquire(&port, &loan, &view, 1U));
    EXPECT_EQ(3U, loan.vlan.tci);
    EXPECT_EQ(NX_SUCCESS, nx_eth_frames_port_release(&port, &loan));
}

TEST_F(F107Vlan, TxPublishesOneDescriptorAndRejectsUnselectedOptions) {
    ASSERT_NO_FATAL_FAILURE(Start());
    nx_eth_frames_tx_request_t first{}, second{};
    nx_request_initialize(&first.base);
    nx_request_initialize(&second.base);
    const nx_eth_fragment_t frame{payload, sizeof(payload)};
#ifndef NX_ETH_NORMAL_TX_SG
    const nx_eth_fragment_t split[2] = {{payload, 64U}, {payload + 64U, 64U}};
    ASSERT_EQ(NX_SUCCESS,
              nx_eth_frames_tx_prepare(&first, split, 2U, false, now + 100U));
    EXPECT_EQ(NX_ERROR_UNSUPPORTED, nx_eth_frames_port_submit(&port, &first));
#endif
#ifndef NX_ETH_NORMAL_PTP
    ASSERT_EQ(NX_SUCCESS,
              nx_eth_frames_tx_prepare(&first, &frame, 1U, true, now + 100U));
    EXPECT_EQ(NX_ERROR_UNSUPPORTED, nx_eth_frames_port_submit(&port, &first));
#endif
    ASSERT_EQ(NX_SUCCESS,
              nx_eth_frames_tx_prepare(&first, &frame, 1U, false, now + 100U));
    first.checksum = NX_ETH_FRAMES_CHECKSUM_FULL;
    EXPECT_EQ(NX_ERROR_UNSUPPORTED, nx_eth_frames_port_submit(&port, &first));
    EXPECT_EQ(NX_REQUEST_READY, nx_request_state(&first.base));
    EXPECT_EQ(0U, tx[0].status & own);
    first.checksum = NX_ETH_FRAMES_CHECKSUM_NONE;
    ASSERT_EQ(NX_SUCCESS, nx_eth_frames_port_submit(&port, &first));
    EXPECT_EQ(1518U, tx[0].control);
    EXPECT_EQ(own, tx[0].status & own);
    EXPECT_EQ(0U, tx[0].status & 0x0ec00000U);

    ASSERT_NO_FATAL_FAILURE(Receive(0U, 68U, 7U));
    nx_eth_frames_rx_loan_t loan{};
    nx_eth_fragment_t rx_memory{};
    ASSERT_EQ(NX_SUCCESS,
              nx_eth_frames_port_acquire(&port, &loan, &rx_memory, 1U));
    ASSERT_EQ(NX_SUCCESS, nx_eth_frames_tx_prepare(&second, &rx_memory, 1U,
                                                   false, now + 100U));
    EXPECT_EQ(NX_ERROR_INVALID, nx_eth_frames_port_submit(&port, &second));
    ASSERT_EQ(NX_SUCCESS, nx_eth_frames_port_release(&port, &loan));
    alignas(4) uint8_t second_payload[68U]{};
    Tag(second_payload, 7U, 0x0800U);
    const nx_eth_fragment_t another{second_payload, sizeof(second_payload)};
    ASSERT_EQ(NX_SUCCESS, nx_eth_frames_tx_prepare(&second, &another, 1U, false,
                                                   now + 100U));
    ASSERT_EQ(NX_SUCCESS, nx_eth_frames_port_submit(&port, &second));
    EXPECT_EQ(own, tx[1].status & own);
    /* RM0008 §29.6.7: final TDES0 writeback replaces the submitted controls. */
    tx[0].status = 1U << 7U;
    ASSERT_EQ(NX_SUCCESS, nx_eth_frames_port_service(&port));
    nx_result_t terminal = NX_ERROR_IO;
    size_t length = 0U;
    ASSERT_EQ(NX_SUCCESS, nx_request_result(&first.base, &terminal, &length));
    EXPECT_EQ(NX_SUCCESS, terminal);
    EXPECT_EQ(sizeof(payload), length);
    EXPECT_EQ(NX_REQUEST_ACTIVE, nx_request_state(&second.base));
    tx[1].status = 1U << 7U;
    ASSERT_EQ(NX_SUCCESS, nx_eth_frames_port_service(&port));
    EXPECT_EQ(NX_REQUEST_SETTLED, nx_request_state(&second.base));
    ASSERT_EQ(NX_SUCCESS, nx_request_result(&second.base, &terminal, &length));
    EXPECT_EQ(NX_SUCCESS, terminal);
    EXPECT_EQ(sizeof(second_payload), length);
}

TEST_F(F107Vlan, SelectedIpv4ChecksumUsesNormalTxControlAndWriteback) {
    mac.checksum_offload = true;
    ASSERT_NO_FATAL_FAILURE(Start());
    /* MACCR.IPCO controls RX checksum handling independently from TDES0.CIC. */
    EXPECT_EQ(0U, registers[0] & (1U << 10U));

    nx_eth_frames_tx_request_t request{};
    nx_request_initialize(&request.base);
    const nx_eth_fragment_t tagged{payload, 64U};
    ASSERT_EQ(NX_SUCCESS, nx_eth_frames_tx_prepare(&request, &tagged, 1U, false,
                                                   now + 100U));
    request.checksum = NX_ETH_FRAMES_CHECKSUM_IP_HEADER;
    EXPECT_EQ(NX_ERROR_UNSUPPORTED, nx_eth_frames_port_submit(&port, &request));
    EXPECT_EQ(NX_REQUEST_READY, nx_request_state(&request.base));
    EXPECT_EQ(0U, tx[0].status & own);

    alignas(4) uint8_t ipv4[64U]{};
    ipv4[12] = 0x08U;
    ipv4[14] = 0x45U;
    ipv4[17] = 20U;
    ipv4[22] = 64U;
    const nx_eth_fragment_t fragment{ipv4, sizeof(ipv4)};
    ASSERT_EQ(NX_SUCCESS, nx_eth_frames_tx_prepare(&request, &fragment, 1U,
                                                   false, now + 100U));
    request.checksum = NX_ETH_FRAMES_CHECKSUM_IP_HEADER;
    ipv4[14] = 0x44U;
    EXPECT_EQ(NX_ERROR_INVALID, nx_eth_frames_port_submit(&port, &request));
    EXPECT_EQ(NX_REQUEST_READY, nx_request_state(&request.base));
    EXPECT_EQ(0U, tx[0].status & own);
    ipv4[14] = 0x45U;
    ASSERT_EQ(NX_SUCCESS, nx_eth_frames_port_submit(&port, &request));
    EXPECT_EQ(own, tx[0].status & own);
    EXPECT_EQ(1U << 22U, tx[0].status & (3U << 22U));
    EXPECT_EQ(NX_REQUEST_ACTIVE, nx_request_state(&request.base));
    /* The returned descriptor carries ES and IHE, with no FS/LS controls. */
    tx[0].status = (1U << 15U) | (1U << 16U);
    ASSERT_EQ(NX_SUCCESS, nx_eth_frames_port_service(&port));
    nx_result_t terminal = NX_SUCCESS;
    size_t length = 1U;
    ASSERT_EQ(NX_SUCCESS, nx_request_result(&request.base, &terminal, &length));
    EXPECT_EQ(NX_ERROR_IO, terminal);
    EXPECT_EQ(0U, length);

    ASSERT_EQ(NX_SUCCESS, nx_eth_frames_tx_prepare(&request, &fragment, 1U,
                                                   false, now + 100U));
    EXPECT_EQ(NX_ETH_FRAMES_CHECKSUM_NONE, request.checksum);
    request.checksum = NX_ETH_FRAMES_CHECKSUM_IP_HEADER;
    ASSERT_EQ(NX_SUCCESS, nx_eth_frames_port_submit(&port, &request));
    EXPECT_EQ(1U << 22U, tx[1].status & (3U << 22U));
    tx[1].status = 0U;
    ASSERT_EQ(NX_SUCCESS, nx_eth_frames_port_service(&port));
    ASSERT_EQ(NX_SUCCESS, nx_request_result(&request.base, &terminal, &length));
    EXPECT_EQ(NX_SUCCESS, terminal);
    EXPECT_EQ(sizeof(ipv4), length);
}

TEST_F(F107Vlan, HeldLoanAndStuckResetRetainBothTablesAndTx) {
    ASSERT_NO_FATAL_FAILURE(Start());
    ASSERT_NO_FATAL_FAILURE(Receive(0U, 68U, 0x31U));
    nx_eth_fragment_t view{};
    nx_eth_frames_rx_loan_t loan{};
    ASSERT_EQ(NX_SUCCESS, nx_eth_frames_port_acquire(&port, &loan, &view, 1U));
    nx_eth_frames_tx_request_t request{};
    nx_request_initialize(&request.base);
    const nx_eth_fragment_t frame{payload, sizeof(payload)};
    ASSERT_EQ(NX_SUCCESS, nx_eth_frames_tx_prepare(&request, &frame, 1U, false,
                                                   now + 100U));
    ASSERT_EQ(NX_SUCCESS, nx_eth_frames_port_submit(&port, &request));
    ASSERT_EQ(NX_SUCCESS, nx_eth_frames_port_cancel(&port, &request));
    const uint32_t address = tx[0].buffer;
    EXPECT_EQ(NX_ERROR_BUSY, nx_eth_frames_port_stop(&port));
    EXPECT_EQ(0U, registers[dma_bus / 4U] & 1U);
    ASSERT_EQ(NX_SUCCESS, nx_eth_frames_port_release(&port, &loan));
    EXPECT_EQ(0U, rx[0].status & own);
    EXPECT_EQ(NX_ERROR_BUSY, nx_eth_frames_port_stop(&port));
    EXPECT_NE(0U, registers[dma_bus / 4U] & 1U);
    now += mac.drain_timeout_us;
    EXPECT_EQ(NX_ERROR_BUSY, nx_eth_frames_port_stop(&port));
    EXPECT_EQ(address, tx[0].buffer);
    EXPECT_EQ(NX_REQUEST_QUARANTINED, nx_request_state(&request.base));
    nx_eth_frames_state_t state{};
    ASSERT_EQ(NX_SUCCESS, nx_eth_frames_port_state(&port, &state));
    EXPECT_TRUE(state.quarantined);
    registers[dma_bus / 4U] &= ~1U;
    registers[tx_table / 4U] = 0U;
    EXPECT_EQ(NX_ERROR_BUSY, nx_eth_frames_port_stop(&port));
    EXPECT_EQ(address, tx[0].buffer);
    registers[dma_bus / 4U] &= ~1U;
    registers[rx_table / 4U] = 0U;
#ifdef NX_ETH_NORMAL_PTP
    registers[ptp_control / 4U] = 0U;
#endif
    ASSERT_EQ(NX_SUCCESS, nx_eth_frames_port_stop(&port));
    EXPECT_EQ(0U, tx[0].buffer);
    EXPECT_EQ(NX_REQUEST_SETTLED, nx_request_state(&request.base));
    EXPECT_EQ(NX_ERROR_CANCELLED, request.base.result);
    EXPECT_EQ(NX_ERROR_STATE, nx_eth_frames_port_release(&port, &loan));
}

#ifdef NX_ETH_NORMAL_TX_SG
TEST_F(F107Vlan, SplitVlanHeaderKeepsWholeFrameBorrowedUntilLastWriteback) {
    ASSERT_NO_FATAL_FAILURE(Start());
#ifndef NX_ETH_NORMAL_PTP
    constexpr uint32_t tx_chain = 1U << 20U;
    EXPECT_EQ(tx_chain, tx[0].status & tx_chain);
    EXPECT_EQ(tx_chain, tx[1].status & tx_chain);
#endif
    nx_eth_frames_tx_request_t request{};
    nx_request_initialize(&request.base);
    const nx_eth_fragment_t split[] = {{payload, 12U}, {payload + 12U, 52U}};
    ASSERT_EQ(NX_SUCCESS,
              nx_eth_frames_tx_prepare(&request, split, 2U, false, now + 100U));
    record_ownership = true;
    const auto submitted = nx_eth_frames_port_submit(&port, &request);
    record_ownership = false;
    ASSERT_EQ(NX_SUCCESS, submitted);

    ASSERT_EQ(2U, own_writes_count);
    EXPECT_EQ(&tx[1], own_writes[0]);
    EXPECT_EQ(&tx[0], own_writes[1]);
    EXPECT_EQ(first_segment, tx[0].status & segments);
    EXPECT_EQ(last_segment | interrupt, tx[1].status & segments);
    EXPECT_EQ(own, tx[0].status & own);
    EXPECT_EQ(own, tx[1].status & own);
    EXPECT_EQ(12U, tx[0].control);
    EXPECT_EQ(52U, tx[1].control);
    const auto first_address =
        static_cast<uint32_t>(reinterpret_cast<uintptr_t>(split[0].data));
    const auto last_address =
        static_cast<uint32_t>(reinterpret_cast<uintptr_t>(split[1].data));
    EXPECT_EQ(first_address, tx[0].buffer);
    EXPECT_EQ(last_address, tx[1].buffer);

    tx[0].status = 0U;
    nx_eth_mac_irq(&mac);
    EXPECT_EQ(NX_REQUEST_ACTIVE, nx_request_state(&request.base));
    EXPECT_EQ(0U, irq_pends);
    EXPECT_EQ(first_address, tx[0].buffer);
    EXPECT_EQ(last_address, tx[1].buffer);

    tx[1].status = 1U << 7U;
    nx_eth_mac_irq(&mac);
    nx_result_t terminal = NX_ERROR_IO;
    size_t bytes = 0U;
    ASSERT_EQ(NX_SUCCESS, nx_request_result(&request.base, &terminal, &bytes));
    EXPECT_EQ(NX_SUCCESS, terminal);
    EXPECT_EQ(64U, bytes);
    EXPECT_EQ(0U, tx[0].buffer | tx[1].buffer);
}

TEST_F(F107Vlan, WrapRequiresEverySlotAndUsesLastHardwareError) {
    ASSERT_NO_FATAL_FAILURE(Start());
    nx_eth_frames_tx_request_t single{}, wrapped{};
    nx_request_initialize(&single.base);
    nx_request_initialize(&wrapped.base);
    const nx_eth_fragment_t frame{payload, 64U};
    alignas(4) uint8_t wrapped_payload[64U]{};
    Tag(wrapped_payload, 0xA123U, 0x0800U);
    const nx_eth_fragment_t split[] = {{wrapped_payload, 16U},
                                       {wrapped_payload + 16U, 48U}};
    ASSERT_EQ(NX_SUCCESS,
              nx_eth_frames_tx_prepare(&single, &frame, 1U, false, now + 100U));
    ASSERT_EQ(NX_SUCCESS,
              nx_eth_frames_tx_prepare(&wrapped, split, 2U, false, now + 100U));
    ASSERT_EQ(NX_SUCCESS, nx_eth_frames_port_submit(&port, &single));
    const uint32_t committed = tx[0].status;
    EXPECT_EQ(NX_ERROR_BUSY, nx_eth_frames_port_submit(&port, &wrapped));
    EXPECT_EQ(NX_REQUEST_READY, nx_request_state(&wrapped.base));
    EXPECT_EQ(committed, tx[0].status);
    EXPECT_EQ(0U, tx[1].status & own);
    EXPECT_EQ(0U, tx[1].buffer);

    tx[0].status = 0U;
    ASSERT_EQ(NX_SUCCESS, nx_eth_frames_port_service(&port));
    ASSERT_EQ(NX_REQUEST_SETTLED, nx_request_state(&single.base));
    ASSERT_EQ(NX_SUCCESS, nx_eth_frames_port_submit(&port, &wrapped));
    EXPECT_EQ(own | first_segment, tx[1].status & (segments | own));
    EXPECT_EQ(own | last_segment | interrupt, tx[0].status & (segments | own));

    /* RM0008 updates final status after a frame spanning descriptors. */
    tx[0].status = 1U << 15U;
    ASSERT_EQ(NX_SUCCESS, nx_eth_frames_port_service(&port));
    nx_result_t terminal = NX_SUCCESS;
    size_t bytes = 1U;
    ASSERT_EQ(NX_SUCCESS, nx_request_result(&wrapped.base, &terminal, &bytes));
    EXPECT_EQ(NX_ERROR_IO, terminal);
    EXPECT_EQ(0U, bytes);
    EXPECT_EQ(0U, (tx[0].status | tx[1].status) & own);
    EXPECT_EQ(0U, tx[0].buffer | tx[1].buffer);
}

TEST_F(F107Vlan, CancelQuarantinesSplitFrameUntilResetWithdrawsBothTables) {
    ASSERT_NO_FATAL_FAILURE(Start());
    nx_eth_frames_tx_request_t request{};
    nx_request_initialize(&request.base);
    const nx_eth_fragment_t split[] = {{payload, 16U}, {payload + 16U, 48U}};
    ASSERT_EQ(NX_SUCCESS,
              nx_eth_frames_tx_prepare(&request, split, 2U, false, now + 100U));
    ASSERT_EQ(NX_SUCCESS, nx_eth_frames_port_submit(&port, &request));
    const uint32_t first_address = tx[0].buffer;
    const uint32_t last_address = tx[1].buffer;
    tx[0].status = 0U;

    ASSERT_EQ(NX_SUCCESS, nx_eth_frames_port_cancel(&port, &request));
    EXPECT_EQ(NX_REQUEST_DRAINING, nx_request_state(&request.base));
    EXPECT_EQ(NX_ERROR_BUSY, nx_eth_frames_port_stop(&port));
    now += mac.drain_timeout_us;
    EXPECT_EQ(NX_ERROR_BUSY, nx_eth_frames_port_stop(&port));
    EXPECT_EQ(NX_REQUEST_QUARANTINED, nx_request_state(&request.base));
    EXPECT_EQ(first_address, tx[0].buffer);
    EXPECT_EQ(last_address, tx[1].buffer);

    registers[dma_bus / 4U] &= ~1U;
    registers[tx_table / 4U] = 0U;
    EXPECT_EQ(NX_ERROR_BUSY, nx_eth_frames_port_stop(&port));
    EXPECT_EQ(first_address, tx[0].buffer);
    EXPECT_EQ(last_address, tx[1].buffer);
    registers[dma_bus / 4U] &= ~1U;
    registers[rx_table / 4U] = 0U;
#ifdef NX_ETH_NORMAL_PTP
    EXPECT_EQ(NX_ERROR_BUSY, nx_eth_frames_port_stop(&port));
    EXPECT_EQ(NX_REQUEST_QUARANTINED, nx_request_state(&request.base));
    EXPECT_EQ(first_address, tx[0].buffer);
    EXPECT_EQ(last_address, tx[1].buffer);
    registers[dma_bus / 4U] &= ~1U;
    registers[ptp_control / 4U] = 0U;
#endif
    ASSERT_EQ(NX_SUCCESS, nx_eth_frames_port_stop(&port));
    nx_result_t terminal = NX_SUCCESS;
    size_t bytes = 1U;
    ASSERT_EQ(NX_SUCCESS, nx_request_result(&request.base, &terminal, &bytes));
    EXPECT_EQ(NX_ERROR_CANCELLED, terminal);
    EXPECT_EQ(0U, bytes);
    EXPECT_EQ(0U, tx[0].buffer | tx[1].buffer);
}

TEST_F(F107Vlan, FourFragmentsPublishWhileAliasesAndFiveFragmentsReject) {
    mac.tx_count = 4U;
    ASSERT_NO_FATAL_FAILURE(Start());
    nx_eth_frames_tx_request_t request{};
    nx_request_initialize(&request.base);
    const nx_eth_fragment_t aliases[] = {
        {payload, 64U}, {reinterpret_cast<const uint8_t*>(rx), 4U}};
    ASSERT_EQ(NX_SUCCESS, nx_eth_frames_tx_prepare(&request, aliases, 2U, false,
                                                   now + 100U));
    EXPECT_EQ(NX_ERROR_INVALID, nx_eth_frames_port_submit(&port, &request));
    EXPECT_EQ(NX_REQUEST_READY, nx_request_state(&request.base));
    EXPECT_EQ(0U, (tx[0].status | tx[1].status) & own);

    const nx_eth_fragment_t unaligned[] = {{payload, 13U},
                                           {payload + 13U, 51U}};
    ASSERT_EQ(NX_SUCCESS, nx_eth_frames_tx_prepare(&request, unaligned, 2U,
                                                   false, now + 100U));
    EXPECT_EQ(NX_ERROR_INVALID, nx_eth_frames_port_submit(&port, &request));
    EXPECT_EQ(NX_REQUEST_READY, nx_request_state(&request.base));
    EXPECT_EQ(0U, (tx[0].status | tx[1].status) & own);

    const nx_eth_fragment_t split[] = {{payload, 12U},
                                       {payload + 12U, 4U},
                                       {payload + 16U, 4U},
                                       {payload + 20U, 4U},
                                       {payload + 24U, 40U}};
    ASSERT_EQ(NX_SUCCESS,
              nx_eth_frames_tx_prepare(&request, split, 5U, false, now + 100U));
    EXPECT_EQ(NX_ERROR_UNSUPPORTED, nx_eth_frames_port_submit(&port, &request));
    EXPECT_EQ(NX_REQUEST_READY, nx_request_state(&request.base));
    EXPECT_EQ(0U, (tx[0].status | tx[1].status | tx[2].status | tx[3].status) &
                      own);
    ASSERT_EQ(NX_SUCCESS,
              nx_eth_frames_tx_prepare(&request, split, 4U, false, now + 100U));
    ASSERT_EQ(NX_SUCCESS, nx_eth_frames_port_submit(&port, &request));
    EXPECT_EQ(own | first_segment, tx[0].status & (segments | own));
    EXPECT_EQ(own, tx[1].status & (segments | own));
    EXPECT_EQ(own, tx[2].status & (segments | own));
    EXPECT_EQ(own | last_segment | interrupt, tx[3].status & (segments | own));

    tx[3].status = 1U << 7U;
    ASSERT_EQ(NX_SUCCESS, nx_eth_frames_port_service(&port));
    nx_result_t terminal = NX_ERROR_IO;
    size_t bytes = 0U;
    ASSERT_EQ(NX_SUCCESS, nx_request_result(&request.base, &terminal, &bytes));
    EXPECT_EQ(NX_SUCCESS, terminal);
    EXPECT_EQ(24U, bytes);
}
#endif

#ifdef NX_ETH_NORMAL_PTP
TEST_F(F107Vlan, ReadsEventClockFromTheMacCounterInItsOwnDomain) {
    ASSERT_NO_FATAL_FAILURE(Start());
    EXPECT_EQ(64U, registers[ptp_increment / 4U]);
    EXPECT_EQ(0U, registers[ptp_control / 4U] & ptp_commands);
    registers[ptp_seconds / 4U] = 7U;
    registers[ptp_subsecond / 4U] = half_second;
    nx_io_timestamp_t stamp{};
    ASSERT_EQ(NX_SUCCESS, nx_eth_frames_port_clock(&port, &stamp));
    EXPECT_EQ(UINT64_C(7500000000), stamp.ticks);
    EXPECT_EQ(UINT64_C(1000000000), stamp.ticks_per_second);
    EXPECT_EQ(1U, stamp.domain);
    EXPECT_NE(0U, stamp.epoch);
    EXPECT_FALSE(stamp.uncertainty_known);
    EXPECT_EQ(NX_IO_TIMESTAMP_SERVICE_OBSERVATION, stamp.source);

    nx_eth_frames_state_t state{};
    ASSERT_EQ(NX_SUCCESS, nx_eth_frames_port_state(&port, &state));
    EXPECT_EQ(stamp.epoch, state.clock_epoch);
    EXPECT_EQ(30U, state.timestamp_resolution_ns);
}

TEST_F(F107Vlan, ClockExtendsSecondsWrapAndRejectsRegression) {
    ASSERT_NO_FATAL_FAILURE(Start());
    registers[ptp_seconds / 4U] = UINT32_MAX;
    registers[ptp_subsecond / 4U] = half_second;
    nx_io_timestamp_t before{}, after{};
    ASSERT_EQ(NX_SUCCESS, nx_eth_frames_port_clock(&port, &before));
    registers[ptp_seconds / 4U] = 0U;
    ++now;
    ASSERT_EQ(NX_SUCCESS, nx_eth_frames_port_clock(&port, &after));
    EXPECT_EQ(UINT64_C(1000000000), after.ticks - before.ticks);
    EXPECT_EQ(before.epoch, after.epoch);

    nx_io_timestamp_t unchanged = after;
    registers[ptp_subsecond / 4U] = half_second / 2U;
    EXPECT_EQ(NX_ERROR_STATE, nx_eth_frames_port_clock(&port, &after));
    EXPECT_EQ(unchanged.ticks, after.ticks);
    EXPECT_EQ(unchanged.epoch, after.epoch);
}

TEST_F(F107Vlan, FirstClockReadRejectsBlindIntervalAndCoreRegression) {
    ASSERT_NO_FATAL_FAILURE(Start());
    nx_io_timestamp_t stamp{};
    stamp.ticks = 123U;
    stamp.epoch = 456U;
    now += (UINT64_C(1) << 31U) * UINT64_C(1000000);
    EXPECT_EQ(NX_ERROR_STATE, nx_eth_frames_port_clock(&port, &stamp));
    EXPECT_EQ(123U, stamp.ticks);
    EXPECT_EQ(456U, stamp.epoch);

    now = 0U;
    EXPECT_EQ(NX_ERROR_STATE, nx_eth_frames_port_clock(&port, &stamp));
    EXPECT_EQ(123U, stamp.ticks);
    EXPECT_EQ(456U, stamp.epoch);
}

TEST_F(F107Vlan, LastDescriptorCapturesTxAndKeepsSequentialRing) {
    constexpr uint32_t tx_chain = 1U << 20U;
    constexpr uint32_t tx_ring_end = 1U << 21U;
    constexpr uint32_t rx_chain = 1U << 14U;
    constexpr uint32_t rx_ring_end = 1U << 15U;
    constexpr uint32_t rx_buffer_two_size = UINT32_C(0x1fff0000);
    ASSERT_NO_FATAL_FAILURE(Start());
    EXPECT_EQ(0U, tx[0].status & (tx_chain | tx_ring_end));
    EXPECT_EQ(tx_ring_end, tx[1].status & (tx_chain | tx_ring_end));
    EXPECT_EQ(0U, rx[0].control & (rx_chain | rx_ring_end));
    EXPECT_EQ(rx_ring_end, rx[1].control & (rx_chain | rx_ring_end));
    EXPECT_EQ(0U, (rx[0].control | rx[1].control) & rx_buffer_two_size);

    registers[ptp_seconds / 4U] = 7U;
    registers[ptp_subsecond / 4U] = half_second;
    nx_io_timestamp_t observed{};
    ASSERT_EQ(NX_SUCCESS, nx_eth_frames_port_clock(&port, &observed));

    nx_eth_frames_tx_request_t request{};
    nx_request_initialize(&request.base);
    const nx_eth_fragment_t split[] = {{payload, 12U}, {payload + 12U, 52U}};
    ASSERT_EQ(NX_SUCCESS,
              nx_eth_frames_tx_prepare(&request, split, 2U, true, now + 100U));
    ASSERT_EQ(NX_SUCCESS, nx_eth_frames_port_submit(&port, &request));
    EXPECT_EQ(tx_timestamp_enable,
              tx[0].status & (tx_timestamp_enable | tx_chain | tx_ring_end));
    EXPECT_EQ(tx_ring_end,
              tx[1].status & (tx_timestamp_enable | tx_chain | tx_ring_end));

    /* Timestamp overwrites the ordinary address words before final OWN. */
    tx[1].buffer = half_second / 2U;
    tx[1].next = 7U;
    tx[1].status = tx_timestamp_status;
    nx_eth_mac_irq(&mac);
    nx_result_t terminal = NX_ERROR_IO;
    size_t bytes = 0U;
    ASSERT_EQ(NX_SUCCESS, nx_request_result(&request.base, &terminal, &bytes));
    EXPECT_EQ(NX_SUCCESS, terminal);
    EXPECT_EQ(64U, bytes);
    EXPECT_EQ(UINT64_C(7250000000), request.stamp.ticks);
    EXPECT_EQ(NX_IO_TIMESTAMP_HARDWARE_EVENT, request.stamp.source);
    EXPECT_EQ(observed.domain, request.stamp.domain);
    EXPECT_EQ(observed.epoch, request.stamp.epoch);
    EXPECT_EQ(0U, request.capture_flags);
}

TEST_F(F107Vlan, RxKeepsValidCaptureAndRearmsOverwrittenBufferAddress) {
    ASSERT_NO_FATAL_FAILURE(Start());
    registers[ptp_seconds / 4U] = 6U;
    registers[ptp_subsecond / 4U] = half_second;
    const uint32_t buffer = rx[0].buffer;
    captured_seconds = 6U;
    captured_subsecond = half_second / 2U;
    ASSERT_NO_FATAL_FAILURE(Receive(0U, 68U, 7U));
    nx_eth_frames_rx_loan_t loan{};
    nx_eth_fragment_t view{};
    ASSERT_EQ(NX_SUCCESS, nx_eth_frames_port_acquire(&port, &loan, &view, 1U));
    EXPECT_EQ(NX_IO_TIMESTAMP_HARDWARE_EVENT, loan.stamp.source);
    EXPECT_EQ(UINT64_C(6250000000), loan.stamp.ticks);
    EXPECT_EQ(NX_IO_TIMESTAMP_ACQUIRE_OBSERVATION, loan.acquired_source);
    EXPECT_EQ(0U, loan.capture_flags);
    EXPECT_EQ(buffers[0], view.data);
    ASSERT_EQ(NX_SUCCESS, nx_eth_frames_port_release(&port, &loan));
    EXPECT_EQ(own, rx[0].status & own);
    EXPECT_EQ(buffer, rx[0].buffer);

    captured_subsecond = 1U << 31U;
    ASSERT_NO_FATAL_FAILURE(Receive(1U, 68U, 8U));
    ASSERT_EQ(NX_SUCCESS, nx_eth_frames_port_acquire(&port, &loan, &view, 1U));
    EXPECT_EQ(NX_IO_TIMESTAMP_UNKNOWN, loan.stamp.source);
    EXPECT_EQ(NX_ETH_FRAMES_CAPTURE_CORRUPT, loan.capture_flags);
    EXPECT_EQ(NX_SUCCESS, nx_eth_frames_port_release(&port, &loan));
}

TEST_F(F107Vlan, StuckTimestampCommandHonorsInitializationDeadline) {
    stall_ptp_commands = true;
    const nx_time_us_t deadline = now + 16U;
    EXPECT_EQ(NX_ERROR_TIMEOUT, nx_eth_mac_initialize(&mac, deadline));
    EXPECT_EQ(deadline, now);
    EXPECT_FALSE(mac.snapshot.started);
    EXPECT_EQ(NX_ERROR_BUSY, nx_eth_frames_port_stop(&port));
    registers[dma_bus / 4U] &= ~1U;
    registers[ptp_control / 4U] = 0U;
    EXPECT_EQ(NX_SUCCESS, nx_eth_frames_port_stop(&port));
}
#endif
