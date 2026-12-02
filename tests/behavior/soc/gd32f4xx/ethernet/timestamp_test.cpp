/**
 * \file            timestamp_test.cpp
 * \brief           Exact F470 enhanced clock, epoch, descriptor and gate
 * observations. \author          Nexus Team \version         1.0.0 \date
 * 2026-12-01 \copyright       Copyright (c) 2026 Nexus Team
 */
#include "drivers/ethernet/raw.h"
#include "gd32f4xx_enet.h"
#include "gd32f4xx_rcu.h"
#include <array>
#include <gtest/gtest.h>
#include <sys/mman.h>

namespace {
std::array<uint32_t, 4> nvic;
uint64_t now;
bool hold_ptp, hold_osf;
unsigned forbidden_writes;
constexpr uint32_t data_gates =
    RCU_AHB1EN_ENETEN | RCU_AHB1EN_ENETTXEN | RCU_AHB1EN_ENETRXEN;
constexpr uint32_t gates = data_gates | RCU_AHB1EN_ENETPTPEN;

class F470Ptp : public testing::Test {
  protected:
    nx_gd32_eth_mac_t mac{};
    nx_gd32_eth_config_t config{};
    nx_gd32_eth_receipt_t receipt{};
    nx_gd32_eth_tx_slot_t ts[2]{};
    nx_gd32_eth_rx_slot_t rs[2]{};
    nx_dma_memory_region_t region{0x20000000U, 196608U, 3U};
    nx_gd32_eth_descriptor_t* tx =
        reinterpret_cast<nx_gd32_eth_descriptor_t*>(0x20000100U);
    nx_gd32_eth_descriptor_t* rx =
        reinterpret_cast<nx_gd32_eth_descriptor_t*>(0x20000200U);
    uint8_t* buf = reinterpret_cast<uint8_t*>(0x20001000U);
    nx_eth_frames_port_t port{&nx_eth_frames_mac_ops, &mac};
    void* mmio{};
    void* ram{};
    void SetUp() override {
        const int flags = MAP_FIXED_NOREPLACE | MAP_PRIVATE | MAP_ANONYMOUS;
        mmio = mmap(reinterpret_cast<void*>(0x40000000U), 0x80000U, 3, flags,
                    -1, 0);
        ram = mmap(reinterpret_cast<void*>(region.begin), region.size, 3, flags,
                   -1, 0);
        ASSERT_NE(MAP_FAILED, mmio);
        ASSERT_NE(MAP_FAILED, ram);
        nvic = {0, 0, 0, 11};
        now = 10;
        hold_ptp = hold_osf = false;
        forbidden_writes = 0;
        config.regions = &region;
        config.tx_descriptors = tx;
        config.rx_descriptors = rx;
        config.tx_slots = ts;
        config.rx_slots = rs;
        config.storage = buf;
        config.rx_storage_bytes = 768;
        config.tx_count = config.rx_count = 2;
        config.init_timeout_us = config.drain_timeout_us = 16;
        config.irq_policy = {NX_IRQ_KERNEL_NONE, 91, 4, 0};
        config.priority = 5;
        config.clock_domain = 1;
        config.address[0] = 2;
        config.address[5] = 2;
    }
    void TearDown() override {
        if (mmio != MAP_FAILED)
            munmap(mmio, 0x80000U);
        if (ram != MAP_FAILED)
            munmap(ram, region.size);
    }
    nx_result_t start() {
        return nx_gd32_eth_prepare(&mac, &config, &receipt);
    }
    nx_result_t close() {
        nx_result_t result;
        do {
            result = nx_gd32_eth_close(&mac, &config, &receipt);
            nx_gd_eth_test_tick();
        } while (result == NX_ERROR_BUSY && now < 200);
        return result;
    }
};
} /* namespace */
extern "C" bool nx_gd32_pll240_ready(void) {
    return true;
}
extern "C" nx_time_us_t nx_time_now_us(void) {
    return now;
}
extern "C" uint32_t nx_gd_eth_test_irq(unsigned i) {
    return nvic.at(i);
}
extern "C" void nx_gd_eth_test_set_irq(unsigned i, uint32_t v) {
    nvic.at(i) = v;
}
extern "C" uint32_t nx_gd_eth_test_read(uintptr_t base, unsigned off) {
    return *reinterpret_cast<volatile uint32_t*>(base + off);
}
extern "C" void nx_gd_eth_test_write(uintptr_t base, unsigned off, uint32_t v) {
    auto* reg = reinterpret_cast<volatile uint32_t*>(base + off);
    if (off == 0x1014U) {
        *reg &= ~v;
        return;
    }
    if (off == 0x1018U) {
        if (v & ENET_DMA_CTL_OSF)
            ++forbidden_writes;
        if (hold_osf)
            v |= ENET_DMA_CTL_OSF;
    }
    *reg = v;
}
extern "C" void nx_gd_eth_test_tick(void) {
    ++now;
    ENET_DMA_BCTL &= ~ENET_DMA_BCTL_SWR;
    ENET_DMA_CTL &= ~ENET_DMA_CTL_FTF;
    if (!hold_ptp && (RCU_AHB1EN & RCU_AHB1EN_ENETPTPEN))
        ENET_PTP_TSCTL &= ~(ENET_PTP_TSCTL_TMSARU | ENET_PTP_TSCTL_TMSSTI);
}

TEST_F(F470Ptp, FineCounterDigitalRolloverFourGatesAndEpoch) {
    RCU_AHB1EN = RCU_AHB1EN_ENETPTPEN;
    EXPECT_EQ(NX_ERROR_BUSY, start());
    EXPECT_EQ(RCU_AHB1EN_ENETPTPEN, RCU_AHB1EN);
    RCU_AHB1EN = 0;
    ASSERT_EQ(NX_SUCCESS, start());
    EXPECT_EQ(gates, gates & RCU_AHB1EN);
    EXPECT_NE(0U, ENET_DMA_BCTL & ENET_DMA_BCTL_DFM);
    EXPECT_EQ(20U, ENET_PTP_SSINC);
    EXPECT_EQ(894784853U, ENET_PTP_TSADDEND);
    ENET_PTP_TSH = 3;
    ENET_PTP_TSL = 700;
    nx_io_timestamp_t stamp{};
    ASSERT_EQ(NX_SUCCESS, nx_eth_frames_port_clock(&port, &stamp));
    EXPECT_EQ(UINT64_C(3000000700), stamp.ticks);
    const auto epoch = mac.clock_epoch;
    ASSERT_EQ(NX_SUCCESS, close());
    EXPECT_EQ(0U, gates & RCU_AHB1EN);
    ASSERT_EQ(NX_SUCCESS, start());
    EXPECT_GT(mac.clock_epoch, epoch);
    EXPECT_EQ(NX_SUCCESS, close());
}
TEST_F(F470Ptp, StalledPtpUpdateCannotPublishAClockOrReleaseSomeoneElsesGate) {
    hold_ptp = true;
    ASSERT_EQ(NX_ERROR_TIMEOUT, start());
    nx_io_timestamp_t stamp{};
    EXPECT_NE(NX_SUCCESS, nx_eth_frames_port_clock(&port, &stamp));
    EXPECT_TRUE(mac.retained);
    ASSERT_EQ(NX_SUCCESS, close());
    EXPECT_EQ(0U, RCU_AHB1EN & gates);
}
TEST_F(F470Ptp, StaleSecondFrameModeIsClearedBeforeEnablingEitherEngine) {
    ASSERT_EQ(NX_SUCCESS, start());
    ENET_DMA_CTL |= ENET_DMA_CTL_OSF;
    const nx_eth_link_t link{true, true, 100};
    ASSERT_EQ(NX_SUCCESS, nx_eth_frames_port_apply_link(&port, &link));
    EXPECT_EQ(0U, ENET_DMA_CTL & ENET_DMA_CTL_OSF);
    EXPECT_EQ(0U, forbidden_writes);
    EXPECT_EQ(NX_SUCCESS, close());
}
TEST_F(F470Ptp, StuckSecondFrameModeBlocksTransmitAndReceive) {
    ASSERT_EQ(NX_SUCCESS, start());
    ENET_DMA_CTL |= ENET_DMA_CTL_OSF;
    hold_osf = true;
    const nx_eth_link_t link{true, true, 100};
    EXPECT_EQ(NX_ERROR_IO, nx_eth_frames_port_apply_link(&port, &link));
    EXPECT_EQ(0U, ENET_DMA_CTL & (ENET_DMA_CTL_STE | ENET_DMA_CTL_SRE));
    EXPECT_EQ(0U, forbidden_writes);
    hold_osf = false;
    EXPECT_EQ(NX_SUCCESS, close());
}

TEST_F(F470Ptp, TxReturnsHardwareCaptureOnlyFromCompletedLastSegment) {
    ASSERT_EQ(NX_SUCCESS, start());
    const nx_eth_link_t link{true, true, 100};
    ASSERT_EQ(NX_SUCCESS, nx_eth_frames_port_apply_link(&port, &link));
    auto* frame = reinterpret_cast<uint8_t*>(0x20004000U);
    frame[0] = 2;
    frame[6] = 2;
    frame[12] = 0x88;
    frame[13] = 0xb5;
    const nx_eth_fragment_t fragments[] = {{frame, 32U}, {frame + 32U, 32U}};
    nx_eth_frames_tx_request_t request{};
    nx_request_initialize(&request.base);
    ASSERT_EQ(NX_SUCCESS, nx_eth_frames_tx_prepare(&request, fragments, 2U,
                                                   true, now + 100U));
    ASSERT_EQ(NX_SUCCESS, nx_eth_frames_port_submit(&port, &request));
    EXPECT_EQ(ENET_TDES0_TTSEN | ENET_TDES0_FSG,
              tx[0].status &
                  (ENET_TDES0_TTSEN | ENET_TDES0_FSG | ENET_TDES0_LSG));
    EXPECT_NE(0U, tx[1].status & ENET_TDES0_LSG);
    tx[0].status = 0;
    tx[0].timestamp_high = 1234;
    nx_eth_frames_mac_irq(&mac);
    EXPECT_NE(NX_REQUEST_SETTLED, nx_request_state(&request.base));
    ENET_PTP_TSH = 7;
    ENET_PTP_TSL = 1000;
    tx[1].timestamp_high = 7;
    tx[1].timestamp_low = 800;
    tx[1].status = ENET_TDES0_TTMSS;
    for (unsigned i = 0; i < 2; ++i)
        ASSERT_EQ(NX_SUCCESS, nx_eth_frames_port_service(&port));
    ASSERT_EQ(NX_REQUEST_SETTLED, nx_request_state(&request.base));
    EXPECT_EQ(NX_SUCCESS, request.base.result);
    EXPECT_EQ(NX_IO_TIMESTAMP_HARDWARE_EVENT, request.stamp.source);
    EXPECT_EQ(UINT64_C(7000000800), request.stamp.ticks);
    EXPECT_EQ(mac.clock_epoch, request.stamp.epoch);
    ASSERT_EQ(NX_SUCCESS, close());
}
TEST_F(F470Ptp, TaggedRxCaptureAndHeldBuffersSurviveRetriedPlatformClose) {
    ASSERT_EQ(NX_SUCCESS, start());
    const nx_eth_link_t link{true, true, 100};
    ASSERT_EQ(NX_SUCCESS, nx_eth_frames_port_apply_link(&port, &link));
    buf[0] = 2;
    buf[6] = 2;
    buf[12] = 0x81;
    buf[13] = 0;
    buf[14] = 0xb0;
    buf[15] = 0x25;
    buf[16] = 0x88;
    buf[17] = 0xb5;
    ENET_PTP_TSH = 3;
    ENET_PTP_TSL = 2000;
    rx[0].status = ENET_RDES0_FDES;
    rx[0].timestamp_high = 1234;
    rx[1].timestamp_high = 3;
    rx[1].timestamp_low = 500;
    rx[1].status = (804U << 16U) | ENET_RDES0_LDES | ENET_RDES0_FRMT |
                   ENET_RDES0_TSV | ENET_RDES0_VTAG;
    for (unsigned i = 0; i < 2; ++i)
        ASSERT_EQ(NX_SUCCESS, nx_eth_frames_port_service(&port));
    nx_eth_frames_rx_loan_t loan{};
    nx_eth_fragment_t views[2]{};
    ASSERT_EQ(NX_SUCCESS, nx_eth_frames_port_acquire(&port, &loan, views, 2));
    EXPECT_EQ(NX_IO_TIMESTAMP_HARDWARE_EVENT, loan.stamp.source);
    EXPECT_EQ(UINT64_C(3000000500), loan.stamp.ticks);
    EXPECT_EQ(800U, loan.length);
    EXPECT_EQ(2U, loan.fragment_count);
    EXPECT_EQ(0xb025U, loan.vlan.tci);
    EXPECT_EQ(NX_ERROR_BUSY, nx_gd32_eth_close(&mac, &config, &receipt));
    EXPECT_EQ(gates, RCU_AHB1EN & gates);
    ASSERT_EQ(NX_SUCCESS, nx_eth_frames_port_release(&port, &loan));
    EXPECT_EQ(NX_SUCCESS, close());
}

TEST_F(F470Ptp, MissingTimestampGateOrHaltedCounterCannotPublishStaleTime) {
    ASSERT_EQ(NX_SUCCESS, start());
    nx_io_timestamp_t stamp{};
    stamp.ticks = 17U;
    RCU_AHB1EN &= ~RCU_AHB1EN_ENETPTPEN;
    EXPECT_EQ(NX_ERROR_STATE, nx_eth_frames_port_clock(&port, &stamp));
    EXPECT_EQ(17U, stamp.ticks);
    RCU_AHB1EN |= RCU_AHB1EN_ENETPTPEN;
    EXPECT_EQ(NX_ERROR_STATE, nx_eth_frames_port_clock(&port, &stamp));
    ASSERT_EQ(NX_SUCCESS, close());
    ASSERT_EQ(NX_SUCCESS, start());
    ENET_PTP_TSCTL &= ~ENET_PTP_TSCTL_TMSEN;
    EXPECT_EQ(NX_ERROR_STATE, nx_eth_frames_port_clock(&port, &stamp));
    EXPECT_EQ(17U, stamp.ticks);
    EXPECT_EQ(NX_SUCCESS, close());
}

TEST_F(F470Ptp, NonstandardInterframeGapCannotStartTimestampedTraffic) {
    ASSERT_EQ(NX_SUCCESS, start());
    EXPECT_EQ(0U, ENET_MAC_CFG & ENET_MAC_CFG_IGBS);
    ENET_MAC_CFG |= ENET_INTERFRAMEGAP_40BIT;
    const nx_eth_link_t wanted{true, true, 100};
    EXPECT_EQ(NX_ERROR_STATE, nx_eth_frames_port_apply_link(&port, &wanted));
    EXPECT_EQ(0U, ENET_DMA_CTL & (ENET_DMA_CTL_STE | ENET_DMA_CTL_SRE));
    EXPECT_EQ(NX_SUCCESS, close());
}
