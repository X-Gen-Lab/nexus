/**
 * \file            ethernet_test.cpp
 * \brief           GD32 cold ownership, packet rings and PHY observations
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-12-01
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#include "drivers/ethernet/raw.h"
#include "gd32f4xx_enet.h"
#include "gd32f4xx_gpio.h"
#include "gd32f4xx_rcu.h"
#include "gd32f4xx_syscfg.h"
#include "nexus/dp83848/dp83848.h"
#ifdef NX_GD32_ETH_MAGIC_WAKE
#include "gd32f4xx_exti.h"
#include "nexus/soc/gd32f470_eth_wake.h"
#endif
#include <array>
#include <cstring>
#include <gtest/gtest.h>
#include <sys/mman.h>

namespace {
constexpr uint32_t mac_gates =
    RCU_AHB1EN_ENETEN | RCU_AHB1EN_ENETTXEN | RCU_AHB1EN_ENETRXEN;
constexpr uint32_t own = UINT32_C(0x80000000);
std::array<uint32_t, 7> irq;
std::array<uint16_t, 32> phy_regs;
uint64_t now;
unsigned bmsr_reads, transmitted_second_frame;
bool clock_ready, hold_reset, hold_flush, hold_mdio, hold_tables,
    stuck_second_frame;
#ifdef NX_ETH_HARDWARE_COUNTERS
bool hold_msc;
unsigned msc_reads;
#endif
#ifdef NX_GD32_ETH_MAGIC_WAKE
constexpr uint32_t wake_line = 1U << 19U;
constexpr uint32_t latched = ENET_MAC_WUM_MPKR | ENET_MAC_WUM_WUFR;
bool stuck_magic_ack, inject_magic;
uint64_t acknowledge_at;
#endif
class F470Rmii : public testing::Test {
  protected:
    void* mmio{};
    void* ram{};
    nx_eth_mac_t mac{};
    nx_eth_rx_slot_t rx_slots[2]{};
    nx_eth_tx_slot_t tx_slots[2]{};
    nx_dma_memory_region_t region{UINT32_C(0x20000000), 196608U, 3U};
    nx_gd32_eth_config_t config{};
    nx_gd32_eth_receipt_t receipt{};
    const nx_eth_port_t port{&nx_eth_mac_ops, &mac};
    const nx_mdio_port_t mdio{&nx_eth_mdio_ops, &mac};
    nx_eth_descriptor_t* tx =
        reinterpret_cast<nx_eth_descriptor_t*>(UINT32_C(0x20000100));
    nx_eth_descriptor_t* rx =
        reinterpret_cast<nx_eth_descriptor_t*>(UINT32_C(0x20000200));
    uint8_t* buffers = reinterpret_cast<uint8_t*>(UINT32_C(0x20001000));
    uint8_t* output = reinterpret_cast<uint8_t*>(UINT32_C(0x20004000));
    void SetUp() override {
        mmio = mmap(reinterpret_cast<void*>(UINT32_C(0x40000000)), 0x80000,
                    PROT_READ | PROT_WRITE,
                    MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE, -1, 0);
        ASSERT_EQ(reinterpret_cast<void*>(UINT32_C(0x40000000)), mmio);
        ram = mmap(reinterpret_cast<void*>(region.begin), region.size,
                   PROT_READ | PROT_WRITE,
                   MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE, -1, 0);
        ASSERT_EQ(reinterpret_cast<void*>(region.begin), ram);
        irq = {0, 0, 0, 11};
#ifdef NX_GD32_ETH_MAGIC_WAKE
        stuck_magic_ack = inject_magic = false;
        acknowledge_at = 0U;
#endif
        phy_regs = {};
        now = 100;
        bmsr_reads = transmitted_second_frame = 0;
        clock_ready = true;
        hold_reset = hold_flush = hold_mdio = hold_tables = stuck_second_frame =
            false;
#ifdef NX_ETH_HARDWARE_COUNTERS
        hold_msc = false;
        msc_reads = 0;
#endif
        config.regions = &region;
        config.tx_descriptors = tx;
        config.rx_descriptors = rx;
        config.tx_slots = tx_slots;
        config.rx_slots = rx_slots;
        config.storage = buffers;
        config.rx_storage_bytes = 1520;
        config.tx_count = config.rx_count = 2;
        config.init_timeout_us = 8;
        config.drain_timeout_us = 20;
        config.irq_policy = {NX_IRQ_KERNEL_NONE, 91, 4, 0};
        config.priority = 5;
        config.address[0] = 2;
        config.address[5] = 1;
    }
    void TearDown() override {
        if (ram != MAP_FAILED)
            munmap(ram, region.size);
        if (mmio != MAP_FAILED)
            munmap(mmio, 0x80000);
    }
    nx_result_t start() {
        return nx_gd32_eth_prepare(&mac, &config, &receipt);
    }
    nx_result_t close() {
        return nx_gd32_eth_close(&mac, &config, &receipt);
    }
    nx_result_t finish() {
        nx_result_t result = close();
        for (unsigned i = 0; i < 5 && result == NX_ERROR_BUSY; ++i) {
            nx_gd_eth_test_tick();
            result = close();
        }
        return result;
    }
    void link() {
        const nx_eth_link_t observed{true, true, 100};
        ASSERT_EQ(NX_SUCCESS, nx_eth_port_apply_link(&port, &observed));
    }
    void receive(unsigned slot, unsigned flags = 0x300U) {
        std::memset(buffers + slot * 1520U, 0, 64);
        buffers[slot * 1520U + 12U] = 8;
        rx[slot].status = (68U << 16U) | flags;
        ENET_DMA_STAT |= 0x40U;
        nx_eth_mac_irq(&mac);
    }
};
} /* namespace */
extern "C" bool nx_gd32_pll240_ready(void) {
    return clock_ready;
}
extern "C" nx_time_us_t nx_time_now_us(void) {
    return now;
}
extern "C" uint32_t nx_gd_eth_test_irq(unsigned field) {
    return irq.at(field);
}
extern "C" void nx_gd_eth_test_set_irq(unsigned field, uint32_t value) {
    irq.at(field) = value;
}
extern "C" uint32_t nx_gd_eth_test_read(uintptr_t base, unsigned offset) {
    return reinterpret_cast<volatile uint32_t*>(base)[offset / 4];
}
extern "C" void nx_gd_eth_test_write(uintptr_t base, unsigned offset,
                                     uint32_t value) {
    auto* regs = reinterpret_cast<volatile uint32_t*>(base);
    if (offset == 0x1014U) {
        regs[offset / 4] &= ~value;
        return;
    }
    if (hold_tables && value == 0U && (offset == 0x100cU || offset == 0x1010U))
        return;
    if (offset == 0x1018U && (value & ENET_DMA_CTL_OSF))
        ++transmitted_second_frame;
    if (offset == 0x1018U && stuck_second_frame)
        value |= ENET_DMA_CTL_OSF;
    regs[offset / 4] = value;
}
extern "C" void nx_gd_eth_test_tick(void) {
    ++now;
#ifdef NX_GD32_ETH_MAGIC_WAKE
    if (acknowledge_at && now >= acknowledge_at) {
        ENET_MAC_WUM &= ~latched;
        stuck_magic_ack = false;
        acknowledge_at = 0U;
    }
    if (inject_magic && (ENET_MAC_CFG & ENET_MAC_CFG_REN) &&
        (ENET_MAC_WUM & ENET_MAC_WUM_PWD)) {
        inject_magic = false;
        ENET_MAC_WUM = (ENET_MAC_WUM & ~ENET_MAC_WUM_PWD) | ENET_MAC_WUM_MPKR;
        EXTI_PD |= wake_line;
    }
#endif
#ifdef NX_ETH_HARDWARE_COUNTERS
    if ((ENET_MSC_CTL & ENET_MSC_CTL_CTR) && !hold_msc) {
        ENET_MSC_SCCNT = 0;
        ENET_MSC_MSCCNT = 0;
        ENET_MSC_TGFCNT = 0;
        ENET_MSC_RFCECNT = 0;
        ENET_MSC_RFAECNT = 0;
        ENET_MSC_RGUFCNT = 0;
        ENET_MSC_RINTF = 0;
        ENET_MSC_TINTF = 0;
        ENET_MSC_CTL &= ~ENET_MSC_CTL_CTR;
    }
#endif
    if (!hold_reset) {
#ifdef NX_GD32_ETH_MAGIC_WAKE
        if (ENET_DMA_BCTL & ENET_DMA_BCTL_SWR) {
            ENET_MAC_WUM = 0U;
            ENET_MAC_DBG = 0U;
        }
#endif
        ENET_DMA_BCTL &= ~UINT32_C(1);
    }
    if (!hold_flush)
        ENET_DMA_CTL &= ~ENET_DMA_CTL_FTF;
    if (hold_mdio || !(ENET_MAC_PHY_CTL & 1U))
        return;
    const unsigned addr = (ENET_MAC_PHY_CTL >> 11U) & 31U,
                   reg = (ENET_MAC_PHY_CTL >> 6U) & 31U;
    if (addr != 1U) {
        ENET_MAC_PHY_DATA = 0xffffU;
    } else if (ENET_MAC_PHY_CTL & 2U) {
        phy_regs[reg] = static_cast<uint16_t>(ENET_MAC_PHY_DATA);
    } else if (reg == 1U && bmsr_reads++ == 0U) {
        ENET_MAC_PHY_DATA = 0;
    } else {
        ENET_MAC_PHY_DATA = phy_regs[reg];
    }
    ENET_MAC_PHY_CTL &= ~UINT32_C(1);
}
TEST_F(F470Rmii, Div102StationFilterAndAf11RestorePreviousSettings) {
    RCU_AHB1EN = RCU_AHB1EN_PAEN;
    RCU_APB2EN = RCU_APB2EN_SYSCFGEN;
    GPIO_CTL(GPIOA) = UINT32_C(0xa0000000);
    GPIO_AFSEL1(GPIOG) = UINT32_C(0x12345678);
    const uint32_t old_af = GPIO_AFSEL1(GPIOG);
    ASSERT_EQ(NX_SUCCESS, start());
    EXPECT_EQ(0x20060U, ENET_MSC_RINTMSK);
    EXPECT_EQ(0x20c000U, ENET_MSC_TINTMSK);
    EXPECT_EQ(16U, mac.mdio_divider);
    EXPECT_EQ(0U, ENET_MAC_FRMF);
    EXPECT_EQ(2U, ENET_MAC_ADDR0L);
    EXPECT_EQ(0x100U, ENET_MAC_ADDR0H & 0xffffU);
    EXPECT_EQ(0U, ENET_MAC_CFG & ENET_MAC_CFG_IPFCO);
    EXPECT_EQ(0xBU, (GPIO_AFSEL0(GPIOA) >> 4U) & 0xfU);
    EXPECT_EQ(0xBU, (GPIO_AFSEL1(GPIOG) >> 12U) & 0xfU);
    EXPECT_EQ(mac_gates, RCU_AHB1EN & mac_gates);
    EXPECT_EQ(1U, irq[0]);
    EXPECT_EQ(5U, irq[3]);
    EXPECT_EQ(NX_SUCCESS, finish());
    EXPECT_EQ(old_af, GPIO_AFSEL1(GPIOG));
    EXPECT_EQ(UINT32_C(0xa0000000), GPIO_CTL(GPIOA));
    EXPECT_EQ(static_cast<uint32_t>(RCU_AHB1EN_PAEN), RCU_AHB1EN);
    EXPECT_EQ(static_cast<uint32_t>(RCU_APB2EN_SYSCFGEN), RCU_APB2EN);
    EXPECT_EQ(0U, irq[0]);
    EXPECT_EQ(11U, irq[3]);
}
TEST_F(F470Rmii,
       ForeignClockResetIrqAndInaccessibleMemoryRejectBeforeOwnership) {
    clock_ready = false;
    EXPECT_EQ(NX_ERROR_STATE, start());
    clock_ready = true;
    irq[1] = 1;
    EXPECT_EQ(NX_ERROR_BUSY, start());
    irq[1] = 0;
    RCU_AHB1EN = RCU_AHB1EN_ENETEN;
    EXPECT_EQ(NX_ERROR_BUSY, start());
    RCU_AHB1EN = 0;
    RCU_AHB1RST = RCU_AHB1RST_ENETRST;
    EXPECT_EQ(NX_ERROR_BUSY, start());
    RCU_AHB1RST = 0;
    config.storage = reinterpret_cast<uint8_t*>(UINT32_C(0x10000000));
    EXPECT_EQ(NX_ERROR_PERMISSION, start());
    EXPECT_EQ(0U, receipt.effects);
    EXPECT_EQ(0U, ENET_DMA_BCTL);
}
TEST_F(F470Rmii, StuckResetRetainsClockAndReleasesOnlyAfterObservedCompletion) {
    hold_reset = true;
    EXPECT_EQ(NX_ERROR_TIMEOUT, start());
    EXPECT_TRUE(mac.retained);
    EXPECT_NE(NX_SUCCESS, close());
    EXPECT_EQ(mac_gates, RCU_AHB1EN & mac_gates);
    hold_reset = false;
    nx_gd_eth_test_tick();
    EXPECT_EQ(NX_SUCCESS, finish());
    EXPECT_FALSE(mac.retained);
}
TEST_F(F470Rmii, RxLoanAndDescriptorTablesOutliveBusyStopAndReturnExactlyOnce) {
    ASSERT_EQ(NX_SUCCESS, start());
    link();
    receive(0);
    nx_eth_rx_frame_t loan{};
    ASSERT_EQ(NX_SUCCESS, nx_eth_port_acquire(&port, &loan));
    ASSERT_EQ(64U, loan.length);
    EXPECT_EQ(0U, rx[0].status & own);
    EXPECT_EQ(NX_ERROR_BUSY, close());
    EXPECT_TRUE(mac.retained);
    ASSERT_EQ(NX_SUCCESS, nx_eth_port_release(&port, &loan));
    EXPECT_EQ(NX_ERROR_STATE, nx_eth_port_release(&port, &loan));
    hold_tables = true;
    EXPECT_EQ(NX_ERROR_BUSY, finish());
    EXPECT_NE(0U, ENET_DMA_RDTADDR);
    EXPECT_EQ(mac_gates, RCU_AHB1EN & mac_gates);
    hold_tables = false;
    EXPECT_EQ(NX_SUCCESS, finish());
    EXPECT_EQ(0U, ENET_DMA_TDTADDR);
}
TEST_F(F470Rmii,
       HandedOffTransmitWaitsForCompletionAndCorruptReceiveIncrementsDiscard) {
    ASSERT_EQ(NX_SUCCESS, start());
    link();
    nx_eth_tx_request_t request{};
    nx_request_initialize(&request.base);
    output[12] = 8;
    ASSERT_EQ(NX_SUCCESS, nx_eth_tx_prepare(&request, output, 64, 1000));
    ASSERT_EQ(NX_SUCCESS, nx_eth_port_submit(&port, &request));
    EXPECT_EQ(own, tx[0].status & own);
    ASSERT_EQ(NX_SUCCESS, nx_eth_port_service(&port));
    EXPECT_EQ(NX_REQUEST_ACTIVE, nx_request_state(&request.base));
    tx[0].status &= ~own;
    ASSERT_EQ(NX_SUCCESS, nx_eth_port_service(&port));
    EXPECT_EQ(NX_REQUEST_SETTLED, nx_request_state(&request.base));
    EXPECT_EQ(64U, request.base.transferred);
    receive(0, 0x8302U);
    nx_eth_state_t state{};
    ASSERT_EQ(NX_SUCCESS, nx_eth_port_state(&port, &state));
    EXPECT_EQ(1U, state.discarded);
    EXPECT_EQ(0U, state.received);
    EXPECT_EQ(NX_SUCCESS, finish());
}
TEST_F(F470Rmii, Dp83848IdentityNegotiationAndLatchLowStatusUsePhysicalMdio) {
    ASSERT_EQ(NX_SUCCESS, start());
    nx_dp83848_t phy{};
    phy.mdio = &mdio;
    phy.expected_id = NX_DP83848_TI_ID;
    phy.address = 1;
    phy_regs[2] = 0x2000;
    phy_regs[3] = 0x5ca3;
    ASSERT_EQ(NX_SUCCESS, nx_dp83848_probe(&phy, 500));
    EXPECT_EQ(16U, ENET_MAC_PHY_CTL & 0x1cU);
    nx_dp83848_mode_t policy{};
    policy.autonegotiation = true;
    policy.advertisement = NX_DP83848_10_FULL | NX_DP83848_100_FULL;
    ASSERT_EQ(NX_SUCCESS, nx_dp83848_configure(&phy, &policy, 500));
    phy_regs[1] = 0x24;
    phy_regs[16] = 0x15;
    nx_eth_link_t observed{};
    ASSERT_EQ(NX_SUCCESS, nx_dp83848_link(&phy, &observed, 500));
    EXPECT_EQ(2U, bmsr_reads);
    ASSERT_TRUE(observed.up);
    EXPECT_EQ(100U, observed.speed_mbps);
    ASSERT_EQ(NX_SUCCESS, nx_eth_port_apply_link(&port, &observed));
    EXPECT_TRUE(mac.snapshot.link.up);
    uint16_t unread = 0x1234;
    hold_mdio = true;
    EXPECT_EQ(NX_ERROR_TIMEOUT, nx_mdio_read(&mdio, 1, 1, &unread, now + 2));
    EXPECT_EQ(0x1234U, unread);
    EXPECT_EQ(NX_ERROR_BUSY, close());
    hold_mdio = false;
    nx_gd_eth_test_tick();
    EXPECT_EQ(NX_SUCCESS, finish());
}
TEST_F(F470Rmii, OperatingModeNeverReplaysTheErratumSecondFrameBit) {
    ASSERT_EQ(NX_SUCCESS, start());
    ENET_DMA_CTL |= ENET_DMA_CTL_OSF;
    link();
    EXPECT_EQ(0U, ENET_DMA_CTL & ENET_DMA_CTL_OSF);
    EXPECT_EQ(0U, transmitted_second_frame);
    EXPECT_EQ(NX_SUCCESS, finish());
}

TEST_F(F470Rmii, StuckSecondFrameModeCannotStartEitherEngine) {
    ASSERT_EQ(NX_SUCCESS, start());
    ENET_DMA_CTL |= ENET_DMA_CTL_OSF;
    stuck_second_frame = true;
    const nx_eth_link_t observed{true, true, 100};
    EXPECT_EQ(NX_ERROR_IO, nx_eth_port_apply_link(&port, &observed));
    EXPECT_EQ(0U, ENET_DMA_CTL & (ENET_DMA_CTL_STE | ENET_DMA_CTL_SRE));
    EXPECT_EQ(0U, ENET_MAC_CFG & 12U);
    EXPECT_FALSE(mac.snapshot.link.up);
    stuck_second_frame = false;
    EXPECT_EQ(NX_SUCCESS, finish());
}
TEST_F(F470Rmii,
       StatisticsDistinguishGoodDiscardAndNoBufferAndDoNotDoubleCount) {
    ASSERT_EQ(NX_SUCCESS, start());
    link();
    receive(0);
    receive(1, 0x8302U);
    ENET_DMA_STAT |= 0x80U;
    nx_eth_mac_irq(&mac);
    for (unsigned observation = 0; observation < 2U; ++observation) {
        nx_eth_state_t state{};
        ASSERT_EQ(NX_SUCCESS, nx_eth_port_state(&port, &state));
        EXPECT_EQ(1U, state.received);
        EXPECT_EQ(1U, state.discarded);
        EXPECT_EQ(1U, state.unavailable_events);
        EXPECT_EQ(static_cast<uint32_t>(NX_ETH_RX_CRC | NX_ETH_RX_BACKPRESSURE),
                  state.receive_flags);
    }
    EXPECT_EQ(NX_SUCCESS, finish());
}
TEST_F(F470Rmii, LockedOrUngatedPadCannotBeSilentlyReleased) {
    ASSERT_EQ(NX_SUCCESS, start());
    GPIO_LOCK(GPIOG) = GPIO_LOCK_LKK | GPIO_PIN_11;
    EXPECT_EQ(NX_ERROR_IO, finish());
    EXPECT_TRUE(receipt.pads[2].captured);
    GPIO_LOCK(GPIOG) = 0U;
    RCU_AHB1EN &= ~RCU_AHB1EN_PGEN;
    EXPECT_EQ(NX_ERROR_IO, finish());
    RCU_AHB1EN |= RCU_AHB1EN_PGEN;
    EXPECT_EQ(NX_SUCCESS, finish());
}

TEST_F(F470Rmii, ChangedInterframeGapIsRejectedBeforeTrafficStarts) {
    ASSERT_EQ(NX_SUCCESS, start());
    EXPECT_EQ(0U, ENET_MAC_CFG & ENET_MAC_CFG_IGBS);
    ENET_MAC_CFG |= ENET_INTERFRAMEGAP_88BIT;
    const nx_eth_link_t wanted{true, true, 100};
    EXPECT_EQ(NX_ERROR_STATE, nx_eth_port_apply_link(&port, &wanted));
    EXPECT_EQ(0U, ENET_DMA_CTL & (ENET_DMA_CTL_STE | ENET_DMA_CTL_SRE));
    EXPECT_EQ(0U, ENET_MAC_CFG & (ENET_MAC_CFG_TEN | ENET_MAC_CFG_REN));
    EXPECT_EQ(NX_SUCCESS, finish());
}

#ifdef NX_ETH_HARDWARE_COUNTERS
extern "C" uint32_t nx_gd_eth_test_msc_read(volatile uint32_t* reg) {
    ++msc_reads;
    if (reg == &ENET_MSC_SCCNT)
        ENET_MSC_TINTF &= ~ENET_MSC_TINTMSK_TGFSCIM;
    if (reg == &ENET_MSC_MSCCNT)
        ENET_MSC_TINTF &= ~ENET_MSC_TINTMSK_TGFMSCIM;
    if (reg == &ENET_MSC_TGFCNT)
        ENET_MSC_TINTF &= ~ENET_MSC_TINTMSK_TGFIM;
    if (reg == &ENET_MSC_RFCECNT)
        ENET_MSC_RINTF &= ~ENET_MSC_RINTMSK_RFCEIM;
    if (reg == &ENET_MSC_RFAECNT)
        ENET_MSC_RINTF &= ~ENET_MSC_RINTMSK_RFAEIM;
    if (reg == &ENET_MSC_RGUFCNT)
        ENET_MSC_RINTF &= ~ENET_MSC_RINTMSK_RGUFIM;
    const uint32_t value = *reg;
    if (ENET_MSC_CTL & ENET_MSC_CTL_RTOR)
        *reg = 0;
    return value;
}
TEST_F(F470Rmii,
       HardwareCountersPreserveCountsAndAcknowledgeOnlyTheirThresholds) {
    const nx_eth_counters_port_t counters{nx_gd32_eth_msc_read, &mac};
    nx_eth_counters_t observed{};
    ENET_MSC_TGFCNT = 20;
    ASSERT_EQ(NX_SUCCESS, start());
    EXPECT_EQ(0U, ENET_MSC_TGFCNT);
    EXPECT_EQ(2U, ENET_MSC_CTL);
    ENET_MSC_SCCNT = 11;
    ENET_MSC_MSCCNT = 22;
    ENET_MSC_TGFCNT = 33;
    ENET_MSC_RFCECNT = 44;
    ENET_MSC_RFAECNT = 55;
    ENET_MSC_RGUFCNT = UINT32_MAX;
    ENET_MSC_RINTF = 0x20060U;
    ENET_MSC_TINTF = 0x20c000U;
    for (unsigned i = 0; i < 2U; ++i) {
        ASSERT_EQ(NX_SUCCESS, nx_eth_counters_read(&counters, &observed));
        EXPECT_EQ(11U, observed.tx_single_collision_good);
        EXPECT_EQ(22U, observed.tx_multiple_collision_good);
        EXPECT_EQ(33U, observed.tx_good);
        EXPECT_EQ(44U, observed.rx_crc_error);
        EXPECT_EQ(55U, observed.rx_alignment_error);
        EXPECT_EQ(UINT32_MAX, observed.rx_unicast_good);
    }
    EXPECT_EQ(12U, msc_reads);
    EXPECT_EQ(0U, ENET_MSC_RINTF);
    EXPECT_EQ(0U, ENET_MSC_TINTF);
    EXPECT_EQ(NX_SUCCESS, finish());
}
TEST_F(F470Rmii, RejectedReadPreservesAllCountsFlagsAndCallerOutput) {
    const nx_eth_counters_port_t counters{nx_gd32_eth_msc_read, &mac};
    nx_eth_counters_t value{};
    value.tx_good = 99U;
    EXPECT_EQ(NX_ERROR_STATE, nx_eth_counters_read(&counters, &value));
    ASSERT_EQ(NX_SUCCESS, start());
    ENET_MSC_RINTF = 0x20060U;
    ENET_MSC_CTL |= ENET_MSC_CTL_RTOR;
    EXPECT_EQ(NX_ERROR_STATE, nx_eth_counters_read(&counters, &value));
    EXPECT_EQ(99U, value.tx_good);
    ENET_MSC_CTL &= ~ENET_MSC_CTL_RTOR;
    ENET_MSC_RINTMSK &= ~ENET_MSC_RINTMSK_RGUFIM;
    EXPECT_EQ(NX_ERROR_STATE, nx_eth_counters_read(&counters, &value));
    ENET_MSC_RINTMSK |= ENET_MSC_RINTMSK_RGUFIM;
    EXPECT_EQ(NX_ERROR_INVALID,
              nx_eth_counters_read(
                  &counters, reinterpret_cast<nx_eth_counters_t*>(buffers)));
    EXPECT_EQ(NX_ERROR_INVALID,
              nx_eth_counters_read(&counters,
                                   reinterpret_cast<nx_eth_counters_t*>(&mac)));
    EXPECT_EQ(0U, msc_reads);
    EXPECT_EQ(0x20060U, ENET_MSC_RINTF);
    EXPECT_EQ(NX_SUCCESS, finish());
    EXPECT_EQ(NX_ERROR_STATE, nx_eth_counters_read(&counters, &value));
}
TEST_F(F470Rmii, LateCounterResetCannotPublishATimedOutSession) {
    const nx_eth_counters_port_t counters{nx_gd32_eth_msc_read, &mac};
    nx_eth_counters_t value{};
    hold_msc = true;
    EXPECT_EQ(NX_ERROR_TIMEOUT, start());
    EXPECT_TRUE(mac.retained);
    hold_msc = false;
    nx_gd_eth_test_tick();
    EXPECT_EQ(NX_ERROR_STATE, nx_eth_counters_read(&counters, &value));
    EXPECT_EQ(0U, msc_reads);
    EXPECT_EQ(NX_SUCCESS, finish());
}
#endif

#ifdef NX_GD32_ETH_MAGIC_WAKE
extern "C" uint32_t nx_gd_eth_test_wum_read(void) {
    uint32_t result = ENET_MAC_WUM;
    if (!stuck_magic_ack)
        ENET_MAC_WUM &= ~latched;
    return result;
}
extern "C" void nx_gd_eth_test_wum_write(uint32_t value) {
    /* RM Rev3.5 §27.4.10: PWD is read/set. A zero store cannot wake MAC. */
    ENET_MAC_WUM =
        (ENET_MAC_WUM & (latched | ENET_MAC_WUM_PWD)) | (value & ~latched);
}
extern "C" void nx_gd_eth_test_wum_clear_line(void) {
    EXTI_PD &= ~wake_line;
}
TEST_F(F470Rmii,
       MagicDetectionRequiresQuiescedDmaAndLeavesOtherExtiOwnersAlone) {
    ASSERT_EQ(NX_SUCCESS, start());
    link();
    EXTI_RTEN = 1U;
    EXTI_EVEN = 1U;
    EXTI_PD = 1U;
    ASSERT_EQ(NX_SUCCESS, nx_gd32_eth_magic_arm(&port, now + 30));
    EXPECT_EQ(0U, ENET_DMA_CTL & (ENET_DMA_CTL_SRE | ENET_DMA_CTL_STE));
    EXPECT_EQ(0U, ENET_DMA_RDTADDR);
    EXPECT_EQ(0U, ENET_DMA_TDTADDR);
    EXPECT_EQ(ENET_MAC_CFG_REN,
              ENET_MAC_CFG & (ENET_MAC_CFG_TEN | ENET_MAC_CFG_REN));
    EXPECT_EQ(wake_line | 1U, EXTI_EVEN);
    EXPECT_EQ(0U, EXTI_INTEN & wake_line);
    inject_magic = true;
    ASSERT_EQ(NX_SUCCESS, nx_gd32_eth_magic_wait(&port, now + 12));
    EXPECT_EQ(0U,
              ENET_MAC_WUM & (latched | ENET_MAC_WUM_MPEN | ENET_MAC_WUM_PWD));
    EXPECT_EQ(1U, EXTI_RTEN);
    EXPECT_EQ(1U, EXTI_EVEN);
    EXPECT_EQ(1U, EXTI_PD);
    EXPECT_EQ(NX_SUCCESS, finish());
}
TEST_F(F470Rmii, PendingEventForeignVectorAndHeldRxBlockArmingBeforeRawStop) {
    ASSERT_EQ(NX_SUCCESS, start());
    link();
    RCU_AHB1EN |= RCU_AHB1EN_ENETPTPEN;
    EXPECT_EQ(NX_ERROR_BUSY, nx_gd32_eth_magic_arm(&port, now + 10));
    RCU_AHB1EN &= ~RCU_AHB1EN_ENETPTPEN;
    EXTI_PD = wake_line;
    EXPECT_EQ(NX_ERROR_BUSY, nx_gd32_eth_magic_arm(&port, now + 10));
    EXTI_PD = 0;
    irq[4] = 1;
    EXPECT_EQ(NX_ERROR_BUSY, nx_gd32_eth_magic_arm(&port, now + 10));
    irq[4] = 0;
    receive(0);
    nx_eth_rx_frame_t frame{};
    ASSERT_EQ(NX_SUCCESS, nx_eth_port_acquire(&port, &frame));
    EXPECT_EQ(NX_ERROR_BUSY, nx_gd32_eth_magic_arm(&port, now + 10));
    EXPECT_TRUE(mac.snapshot.link.up);
    EXPECT_EQ(NX_SUCCESS, nx_eth_port_release(&port, &frame));
    EXPECT_EQ(NX_SUCCESS, finish());
}
TEST_F(F470Rmii, TimeoutCannotInventAMagicPacketAndReleasesOnlyOwnedBits) {
    ASSERT_EQ(NX_SUCCESS, start());
    link();
    ASSERT_EQ(NX_SUCCESS, nx_gd32_eth_magic_arm(&port, now + 30));
    EXTI_PD |= wake_line;
    EXPECT_EQ(NX_ERROR_TIMEOUT, nx_gd32_eth_magic_wait(&port, now + 3));
    ASSERT_EQ(NX_SUCCESS, nx_gd32_eth_magic_cancel(&port, now + 5));
    EXPECT_EQ(0U, EXTI_RTEN & wake_line);
    EXPECT_EQ(0U, ENET_MAC_CFG & ENET_MAC_CFG_REN);
    EXPECT_EQ(NX_SUCCESS, finish());
}
TEST_F(F470Rmii, LateRxClockAcknowledgementPreservesTheObservedEventForRetry) {
    ASSERT_EQ(NX_SUCCESS, start());
    link();
    ASSERT_EQ(NX_SUCCESS, nx_gd32_eth_magic_arm(&port, now + 30));
    inject_magic = stuck_magic_ack = true;
    EXPECT_EQ(NX_ERROR_TIMEOUT, nx_gd32_eth_magic_wait(&port, now + 5));
    EXPECT_EQ(mac_gates, RCU_AHB1EN & mac_gates);
    EXPECT_NE(0U, EXTI_EVEN & wake_line);
    stuck_magic_ack = false;
    EXPECT_EQ(NX_SUCCESS, nx_gd32_eth_magic_wait(&port, now + 8));
    EXPECT_EQ(0U, EXTI_EVEN & wake_line);
    EXPECT_EQ(NX_SUCCESS, finish());
}
TEST_F(F470Rmii, PlatformStopDisarmsTheDetectorAndGatesOnlyAfterReadClear) {
    ASSERT_EQ(NX_SUCCESS, start());
    link();
    ASSERT_EQ(NX_SUCCESS, nx_gd32_eth_magic_arm(&port, now + 30));
    stuck_magic_ack = true;
    ENET_MAC_WUM = (ENET_MAC_WUM & ~ENET_MAC_WUM_PWD) | ENET_MAC_WUM_MPKR;
    EXPECT_EQ(NX_ERROR_TIMEOUT, close());
    EXPECT_EQ(mac_gates, RCU_AHB1EN & mac_gates);
    stuck_magic_ack = false;
    EXPECT_EQ(NX_SUCCESS, finish());
    EXPECT_EQ(0U, RCU_AHB1EN & mac_gates);
    EXPECT_EQ(0U, EXTI_EVEN & wake_line);
}
TEST_F(F470Rmii,
       TimedOutMagicCancellationRetainsOwnershipUntilCoreResetAcknowledges) {
    ASSERT_EQ(NX_SUCCESS, start());
    link();
    ASSERT_EQ(NX_SUCCESS, nx_gd32_eth_magic_arm(&port, now + 30));
    hold_reset = true;
    EXPECT_EQ(NX_ERROR_TIMEOUT, nx_gd32_eth_magic_cancel(&port, now + 3));
    EXPECT_EQ(mac_gates, RCU_AHB1EN & mac_gates);
    EXPECT_NE(0U, ENET_DMA_BCTL & ENET_DMA_BCTL_SWR);
    EXPECT_NE(0U, EXTI_EVEN & wake_line);
    hold_reset = false;
    ASSERT_EQ(NX_SUCCESS, nx_gd32_eth_magic_cancel(&port, now + 6));
    EXPECT_EQ(0U, ENET_MAC_WUM);
    EXPECT_EQ(0U, EXTI_EVEN & wake_line);
    EXPECT_EQ(NX_SUCCESS, finish());
}
TEST_F(F470Rmii, PostWakeFifoStateRequiresResetBeforeReleasingTheEventOwner) {
    ASSERT_EQ(NX_SUCCESS, start());
    link();
    ASSERT_EQ(NX_SUCCESS, nx_gd32_eth_magic_arm(&port, now + 30));
    ENET_MAC_WUM = (ENET_MAC_WUM & ~ENET_MAC_WUM_PWD) | ENET_MAC_WUM_MPKR;
    ENET_MAC_DBG |= ENET_MAC_DBG_RXFS;
    hold_reset = true;
    EXPECT_EQ(NX_ERROR_TIMEOUT, nx_gd32_eth_magic_wait(&port, now + 3));
    EXPECT_EQ(mac_gates, RCU_AHB1EN & mac_gates);
    EXPECT_NE(0U, ENET_DMA_BCTL & ENET_DMA_BCTL_SWR);
    hold_reset = false;
    EXPECT_EQ(NX_SUCCESS, nx_gd32_eth_magic_wait(&port, now + 7));
    EXPECT_EQ(NX_SUCCESS, finish());
}
TEST_F(F470Rmii, AcknowledgementAtDeadlineRetainsAnEarlierObservedMagicEvent) {
    ASSERT_EQ(NX_SUCCESS, start());
    link();
    ASSERT_EQ(NX_SUCCESS, nx_gd32_eth_magic_arm(&port, now + 30));
    ENET_MAC_WUM = (ENET_MAC_WUM & ~ENET_MAC_WUM_PWD) | ENET_MAC_WUM_MPKR;
    stuck_magic_ack = true;
    acknowledge_at = now + 2U;
    EXPECT_EQ(NX_ERROR_TIMEOUT, nx_gd32_eth_magic_wait(&port, acknowledge_at));
    EXPECT_NE(0U, EXTI_EVEN & wake_line);
    EXPECT_EQ(NX_SUCCESS, nx_gd32_eth_magic_wait(&port, now + 7));
    EXPECT_EQ(0U, EXTI_EVEN & wake_line);
    EXPECT_EQ(NX_SUCCESS, finish());
}

/* External frame-level WUM model for the configured perfect station and
 * broadcast destination filter. A separate event/flag oracle above models
 * register crossing and read-clear independently of frame classification. */
static bool deliver_wake_frame(const uint8_t* frame, size_t size) {
    constexpr size_t sync_bytes = 6U, copies = 16U;
    constexpr size_t pattern_size = sync_bytes * (1U + copies);
    if (size < 12U + pattern_size || ENET_MAC_FRMF != 0U ||
        (ENET_MAC_WUM & (ENET_MAC_WUM_PWD | ENET_MAC_WUM_MPEN)) !=
            (ENET_MAC_WUM_PWD | ENET_MAC_WUM_MPEN) ||
        !(ENET_MAC_CFG & ENET_MAC_CFG_REN))
        return false;
    const uint32_t low = ENET_MAC_ADDR0L, high = ENET_MAC_ADDR0H;
    const uint8_t station[6] = {
        static_cast<uint8_t>(low),        static_cast<uint8_t>(low >> 8U),
        static_cast<uint8_t>(low >> 16U), static_cast<uint8_t>(low >> 24U),
        static_cast<uint8_t>(high),       static_cast<uint8_t>(high >> 8U)};
    const uint8_t broadcast[6] = {255, 255, 255, 255, 255, 255};
    if (std::memcmp(frame, station, 6U) && std::memcmp(frame, broadcast, 6U))
        return false;
    for (size_t offset = 12U; offset <= size - pattern_size; ++offset) {
        if (std::memcmp(frame + offset, broadcast, sync_bytes))
            continue;
        size_t matched = 0U;
        while (matched < copies &&
               !std::memcmp(frame + offset + (matched + 1U) * 6U, station, 6U))
            ++matched;
        if (matched == copies) {
            ENET_MAC_WUM =
                (ENET_MAC_WUM & ~ENET_MAC_WUM_PWD) | ENET_MAC_WUM_MPKR;
            if ((EXTI_RTEN & EXTI_EVEN & wake_line) != 0U)
                EXTI_PD |= wake_line;
            return true;
        }
    }
    return false;
}
TEST_F(F470Rmii, AddressFilterAndCompleteMagicSequenceMustBothMatch) {
    std::array<uint8_t, 136> frame{};
    constexpr size_t offset = 23U;
    std::memcpy(frame.data(), config.address, 6U);
    frame[6] = 2U;
    frame[11] = 9U;
    std::memset(frame.data() + offset, 0xff, 6U);
    for (unsigned copy = 0U; copy < 16U; ++copy)
        std::memcpy(frame.data() + offset + (copy + 1U) * 6U, config.address,
                    6U);
    for (bool broadcast : {false, true}) {
        ASSERT_EQ(NX_SUCCESS, start());
        link();
        ASSERT_EQ(NX_SUCCESS, nx_gd32_eth_magic_arm(&port, now + 30U));
        frame[5] ^= 1U;
        EXPECT_FALSE(deliver_wake_frame(frame.data(), frame.size()));
        frame[5] ^= 1U;
        frame[offset + 15U * 6U] ^= 1U;
        EXPECT_FALSE(deliver_wake_frame(frame.data(), frame.size()));
        frame[offset + 15U * 6U] ^= 1U;
        EXPECT_FALSE(deliver_wake_frame(frame.data(), offset + 101U));
        EXPECT_EQ(0U, EXTI_PD & wake_line);
        if (broadcast)
            std::memset(frame.data(), 0xff, 6U);
        EXPECT_TRUE(deliver_wake_frame(frame.data(), frame.size()));
        EXPECT_NE(0U, EXTI_PD & wake_line);
        ASSERT_EQ(NX_SUCCESS, nx_gd32_eth_magic_wait(&port, now + 10U));
        ASSERT_EQ(NX_SUCCESS, finish());
    }
}
#endif
