/**
 * \file            spi_dma_test.cpp
 * \brief           SPI0 DMA completion, cancellation and retained memory
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-12-02
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#include "drivers/spi/dma.h"
#include "gd32f4xx_dma.h"
#include "gd_spi_device.h"
#include "nexus/arch/arch.h"
#include <array>
#include <gtest/gtest.h>
#include <sys/mman.h>

namespace {
constexpr uint32_t selected_cs = GPIO_PIN_4;
constexpr uint32_t tx_ftf = DMA_INTF_FTFIF << 6U;
constexpr uint32_t rx_ftf = DMA_INTF_FTFIF;
nx_time_us_t now;
bool hold_rx_disable, drop_tx_pointer, hold_cs_high;
bool hold_owned_reset, reset_seen;
uint32_t hold_rx_address;
unsigned dma_started;
uint32_t irq_mask;
nx_gd32_spi_dma_t* inject_tx_irq;
nx_gd32_spi_dma_t *inject_start_loss, *inject_detach_loss;
unsigned interleaved_irqs;

volatile uint32_t* raw(uint32_t address) {
    return reinterpret_cast<volatile uint32_t*>(
        static_cast<uintptr_t>(address));
}

void transient_dma_loss(nx_gd32_spi_dma_t* owner) {
    const uint32_t saved = RCU_AHB1EN;
    RCU_AHB1EN = saved & ~static_cast<uint32_t>(RCU_AHB1EN_DMA1EN);
    nx_gd32_spi_dma_irq(owner, 0U);
    RCU_AHB1EN = saved;
}
} /* namespace */

extern "C" volatile uint32_t* nx_spi_test_register(uint32_t address) {
    if (address == DMA1 + 4U && inject_tx_irq != nullptr && irq_mask == 0U) {
        auto* const owner = inject_tx_irq;
        inject_tx_irq = nullptr;
        ++interleaved_irqs;
        nx_gd32_spi_dma_irq(owner, 0U);
    }
    if (address == GPIOA && inject_detach_loss != nullptr && irq_mask == 0U) {
        auto* const owner = inject_detach_loss;
        inject_detach_loss = nullptr;
        transient_dma_loss(owner);
    }
    return raw(address);
}

extern "C" bool nx_arch_is_privileged(void) {
    return true;
}
extern "C" bool nx_arch_in_isr(void) {
    return false;
}
extern "C" bool nx_arch_irq_is_masked(void) {
    return irq_mask != 0U;
}
extern "C" nx_arch_irq_state_t nx_arch_irq_save(void) {
    const uint32_t previous = irq_mask;
    if (inject_start_loss != nullptr && irq_mask == 0U) {
        auto* const owner = inject_start_loss;
        inject_start_loss = nullptr;
        transient_dma_loss(owner);
    }
    irq_mask = 1U;
    return {previous};
}
extern "C" void nx_arch_irq_restore(nx_arch_irq_state_t previous) {
    irq_mask = previous.value;
}
extern "C" void nx_arch_dmb(void) {
}
extern "C" bool nx_gd32_system_ready(void) {
    return true;
}
extern "C" nx_time_us_t nx_time_now_us(void) {
    return now;
}
extern "C" void nx_arch_dsb(void) {
    const uint32_t write = GPIO_BOP(GPIOA);
    if (!hold_cs_high)
        GPIO_OCTL(GPIOA) |= write & UINT16_MAX;
    GPIO_OCTL(GPIOA) &= ~(write >> 16U);
    GPIO_BOP(GPIOA) = 0U;
    DMA_INTF0(DMA1) &= ~DMA_INTC0(DMA1);
    *raw(DMA1 + 4U) &= ~DMA_INTC1(DMA1);
    DMA_INTC0(DMA1) = DMA_INTC1(DMA1) = 0U;
    if (hold_owned_reset &&
        (reset_seen || (RCU_APB2RST & RCU_APB2RST_SPI0RST))) {
        reset_seen = true;
        RCU_APB2RST |= RCU_APB2RST_SPI0RST;
    }
    if ((RCU_APB2RST & RCU_APB2RST_SPI0RST) != 0U) {
        SPI_CTL0(SPI0) = SPI_CTL1(SPI0) = 0U;
        SPI_STAT(SPI0) = SPI_STAT_TBE;
    }
    if (drop_tx_pointer)
        DMA_CH5M0ADDR(DMA1) = 0U;
    if (hold_rx_disable)
        DMA_CH0CTL(DMA1) |= DMA_CHXCTL_CHEN;
    if (hold_rx_address != 0U && DMA_CH0M0ADDR(DMA1) == 0U)
        DMA_CH0M0ADDR(DMA1) = hold_rx_address;
    if ((DMA_CH0CTL(DMA1) & DMA_CHXCTL_CHEN) &&
        (DMA_CH5CTL(DMA1) & DMA_CHXCTL_CHEN) && SPI_CTL1(SPI0) != 0U)
        ++dma_started;
}

namespace {
class SpiDma : public testing::Test {
  protected:
    nx_gd32_spi_dma_t owner{};
    struct PrimaryStorage {
        nx_spi_request_t request;
        std::array<uint8_t, 32> payload;
    } primary{};
    std::array<uint8_t, 32>& payload = primary.payload;
    nx_gd32_spi_dma_config_t config{
        {SPI0, GPIOA, 16000000U, 5U, 6U, 7U, 4U},
        {reinterpret_cast<uintptr_t>(&primary), sizeof(primary),
         NX_DMA_MEMORY_READ | NX_DMA_MEMORY_WRITE},
        1000000U,
        0U,
        false,
        5U,
    };
    nx_spi_port_t port{&nx_gd32_spi_dma_ops, &owner};
    nx_spi_endpoint_t end{&nx_gd32_spi_dma_endpoint_ops, &owner};
    nx_spi_request_t& request = primary.request;
    void* mmio{MAP_FAILED};
    void* core{MAP_FAILED};

    void SetUp() override {
        mmio = mmap(reinterpret_cast<void*>(0x40000000U), 0x30000U,
                    PROT_READ | PROT_WRITE,
                    MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE, -1, 0);
        core = mmap(reinterpret_cast<void*>(SCS_BASE), 0x2000U,
                    PROT_READ | PROT_WRITE,
                    MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE, -1, 0);
        ASSERT_NE(mmio, MAP_FAILED);
        ASSERT_NE(core, MAP_FAILED);
        now = 10U;
        dma_started = 0U;
        irq_mask = 0U;
        inject_tx_irq = nullptr;
        inject_start_loss = inject_detach_loss = nullptr;
        interleaved_irqs = 0U;
        hold_rx_disable = drop_tx_pointer = hold_cs_high = false;
        hold_owned_reset = reset_seen = false;
        hold_rx_address = 0U;
        RCU_AHB1EN = RCU_AHB1EN_PAEN | RCU_AHB1EN_DMA1EN;
        SPI_STAT(SPI0) = SPI_STAT_TBE;
        nx_request_initialize(&request.base);
        ASSERT_EQ(nx_gd32_spi_dma_prepare(&owner, &config), NX_SUCCESS);
    }

    void TearDown() override {
        if (mmio != MAP_FAILED)
            munmap(mmio, 0x30000U);
        if (core != MAP_FAILED)
            munmap(core, 0x2000U);
    }

    void Submit() {
        ASSERT_EQ(nx_spi_request_prepare(&request, payload.data(),
                                         payload.data() + 8U, 8U, 500U),
                  NX_SUCCESS);
        ASSERT_EQ(nx_spi_endpoint_submit(&end, &request), NX_SUCCESS);
    }

    void CompleteDma() {
        DMA_CH5CNT(DMA1) = DMA_CH0CNT(DMA1) = 0U;
        DMA_CH5CTL(DMA1) &= ~static_cast<uint32_t>(DMA_CHXCTL_CHEN);
        DMA_CH0CTL(DMA1) &= ~static_cast<uint32_t>(DMA_CHXCTL_CHEN);
        DMA_INTF1(DMA1) |= tx_ftf;
        DMA_INTF0(DMA1) |= rx_ftf;
        nx_gd32_spi_dma_irq(&owner, 0U);
        nx_gd32_spi_dma_irq(&owner, 1U);
    }

    void Result(nx_result_t expected, size_t expected_count) {
        nx_result_t result = NX_SUCCESS;
        size_t count = 12U;
        ASSERT_EQ(nx_request_result(&request.base, &result, &count),
                  NX_SUCCESS);
        EXPECT_EQ(result, expected);
        EXPECT_EQ(count, expected_count);
    }
};

TEST_F(SpiDma, RetainedVectorPrefixPreventsColdAdmission) {
    ASSERT_EQ(nx_gd32_spi_dma_close(&owner), NX_SUCCESS);
    owner.vector_count = 1U;
    EXPECT_EQ(nx_gd32_spi_dma_admit(&owner, &config), NX_ERROR_BUSY);
    EXPECT_EQ(owner.vector_count, 1U);
}

TEST_F(SpiDma, PartialAcquisitionMutesOnlyTheClaimedVectorOnClockLoss) {
    owner.vector_count = 1U;
    transient_dma_loss(&owner);
    EXPECT_EQ(NVIC_GetEnableIRQ(DMA1_Channel5_IRQn), 0U);
    EXPECT_NE(NVIC_GetEnableIRQ(DMA1_Channel0_IRQn), 0U);
    EXPECT_EQ(owner.vector_count, 1U);
    EXPECT_TRUE(owner.ownership_lost);
}

TEST_F(SpiDma, BothDmaEndsDoNotAllowCsReleaseUntilWireIdle) {
    Submit();
    ASSERT_NE(dma_started, 0U);
    SPI_STAT(SPI0) = SPI_STAT_TBE | SPI_STAT_TRANS;
    CompleteDma();
    nx_spi_port_service(&port);
    EXPECT_EQ(nx_request_state(&request.base), NX_REQUEST_DRAINING);
    EXPECT_EQ(GPIO_OCTL(GPIOA) & selected_cs, 0U);
    SPI_STAT(SPI0) = SPI_STAT_TBE;
    nx_spi_port_service(&port);
    Result(NX_SUCCESS, 8U);
    EXPECT_NE(GPIO_OCTL(GPIOA) & selected_cs, 0U);
    EXPECT_EQ(DMA_CH5M0ADDR(DMA1) | DMA_CH0M0ADDR(DMA1), 0U);
    EXPECT_EQ(nx_gd32_spi_dma_close(&owner), NX_SUCCESS);
}

TEST_F(SpiDma, TransferFinishFlagWithNonzeroCountCannotReportSuccess) {
    Submit();
    CompleteDma();
    DMA_CH0CNT(DMA1) = 1U;
    nx_spi_port_service(&port);
    Result(NX_ERROR_IO, 0U);
}

TEST_F(SpiDma, DelayedChannelDisableRetainsBorrowThroughQuarantine) {
    Submit();
    hold_rx_disable = true;
    EXPECT_EQ(nx_spi_port_cancel(&port, &request), NX_SUCCESS);
    EXPECT_EQ(nx_request_state(&request.base), NX_REQUEST_DRAINING);
    EXPECT_EQ(SPI_CTL1(SPI0), 0U);
    now += 101U;
    nx_spi_port_service(&port);
    EXPECT_EQ(nx_request_state(&request.base), NX_REQUEST_QUARANTINED);
    EXPECT_EQ(GPIO_OCTL(GPIOA) & selected_cs, 0U);
    EXPECT_EQ(nx_spi_port_stop(&port), NX_ERROR_BUSY);
    hold_rx_disable = false;
    nx_spi_port_service(&port);
    Result(NX_ERROR_CANCELLED, 0U);
    EXPECT_EQ(nx_gd32_spi_dma_close(&owner), NX_SUCCESS);
}

TEST_F(SpiDma, ExhaustedGraceQuarantinesAnOutstandingChannelImmediately) {
    Submit();
    ASSERT_EQ(nx_request_state(&request.base), NX_REQUEST_ACTIVE);
    hold_rx_disable = true;
    now = NX_DEADLINE_NEVER - 100U;
    ASSERT_EQ(nx_spi_port_cancel(&port, &request), NX_SUCCESS);
    EXPECT_EQ(nx_request_state(&request.base), NX_REQUEST_QUARANTINED);
    EXPECT_EQ(GPIO_OCTL(GPIOA) & selected_cs, 0U);
    EXPECT_NE(DMA_CH0M0ADDR(DMA1), 0U);
    EXPECT_EQ(nx_spi_port_stop(&port), NX_ERROR_BUSY);
    hold_rx_disable = false;
    nx_spi_port_service(&port);
    Result(NX_ERROR_CANCELLED, 0U);
    EXPECT_NE(GPIO_OCTL(GPIOA) & selected_cs, 0U);
    EXPECT_EQ(nx_gd32_spi_dma_close(&owner), NX_SUCCESS);
}

TEST_F(SpiDma, MissingTimeAfterAdmissionKeepsTheBorrowAndChipSelect) {
    Submit();
    hold_rx_disable = true;
    now = NX_DEADLINE_NEVER;
    ASSERT_EQ(nx_spi_port_cancel(&port, &request), NX_SUCCESS);
    EXPECT_EQ(nx_request_state(&request.base), NX_REQUEST_QUARANTINED);
    EXPECT_EQ(GPIO_OCTL(GPIOA) & selected_cs, 0U);
    EXPECT_NE(DMA_CH0M0ADDR(DMA1), 0U);
    EXPECT_EQ(nx_spi_port_stop(&port), NX_ERROR_BUSY);
}

TEST_F(SpiDma, StaleDmaMappingNeverStartsActiveChannels) {
    drop_tx_pointer = true;
    Submit();
    EXPECT_EQ(dma_started, 0U);
    EXPECT_EQ(SPI_CTL1(SPI0), 0U);
    EXPECT_EQ(DMA_CH5CTL(DMA1) & DMA_CHXCTL_CHEN, 0U);
    nx_spi_port_service(&port);
    Result(NX_ERROR_IO, 0U);
}

TEST_F(SpiDma, RejectedPayloadCannotAssertCsOrBorrowRequest) {
    const auto* unreachable = reinterpret_cast<const uint8_t*>(0x10000000U);
    ASSERT_EQ(
        nx_spi_request_prepare(&request, unreachable, payload.data(), 8U, 500U),
        NX_SUCCESS);
    EXPECT_EQ(nx_spi_endpoint_submit(&end, &request), NX_ERROR_PERMISSION);
    EXPECT_EQ(nx_request_state(&request.base), NX_REQUEST_READY);
    EXPECT_NE(GPIO_OCTL(GPIOA) & selected_cs, 0U);
    EXPECT_EQ(dma_started, 0U);
}

TEST_F(SpiDma, ForeignRequestStorageCannotBeBorrowedOrReadAsPrimaryMetadata) {
    nx_spi_request_t foreign;
    nx_request_initialize(&foreign.base);
    ASSERT_EQ(nx_spi_request_prepare(&foreign, payload.data(),
                                     payload.data() + 8U, 8U, 500U),
              NX_SUCCESS);
    EXPECT_EQ(nx_spi_endpoint_submit(&end, &foreign), NX_ERROR_PERMISSION);
    EXPECT_EQ(nx_request_state(&foreign.base), NX_REQUEST_READY);
    EXPECT_NE(GPIO_OCTL(GPIOA) & selected_cs, 0U);
    EXPECT_EQ(dma_started, 0U);
}

TEST_F(SpiDma, ObservedGateLossNeverDetachesBorrowAfterGateRestoration) {
    Submit();
    RCU_AHB1EN &= ~static_cast<uint32_t>(RCU_AHB1EN_DMA1EN);
    nx_spi_port_service(&port);
    EXPECT_EQ(nx_request_state(&request.base), NX_REQUEST_QUARANTINED);
    RCU_AHB1EN |= RCU_AHB1EN_DMA1EN;
    DMA_INTF0(DMA1) |= rx_ftf;
    nx_gd32_spi_dma_irq(&owner, 1U);
    EXPECT_NE(DMA_INTF0(DMA1) & rx_ftf, 0U);
    EXPECT_NE(DMA_CH0CTL(DMA1) & DMA_CHXCTL_CHEN, 0U);
    EXPECT_EQ(GPIO_OCTL(GPIOA) & selected_cs, 0U);
    nx_spi_port_service(&port);
    EXPECT_EQ(nx_request_state(&request.base), NX_REQUEST_QUARANTINED);
    EXPECT_EQ(nx_spi_port_stop(&port), NX_ERROR_BUSY);
}

TEST_F(SpiDma, FailedCsReleaseCannotPublishSettled) {
    Submit();
    CompleteDma();
    hold_cs_high = true;
    nx_spi_port_service(&port);
    EXPECT_EQ(nx_request_state(&request.base), NX_REQUEST_QUARANTINED);
    hold_cs_high = false;
    nx_spi_port_service(&port);
    Result(NX_ERROR_IO, 0U);
}

TEST_F(SpiDma, LateIrqErrorStillOverridesDmaAndWireCompletion) {
    Submit();
    CompleteDma();
    SPI_STAT(SPI0) = SPI_STAT_TBE | SPI_STAT_TRANS;
    nx_spi_port_service(&port);
    ASSERT_EQ(nx_request_state(&request.base), NX_REQUEST_DRAINING);
    DMA_INTF1(DMA1) |= DMA_INTF_TAEIF << 6U;
    nx_gd32_spi_dma_irq(&owner, 0U);
    EXPECT_EQ(DMA_INTF1(DMA1) & (DMA_INTF_TAEIF << 6U), 0U);
    SPI_STAT(SPI0) = SPI_STAT_TBE;
    nx_spi_port_service(&port);
    Result(NX_ERROR_IO, 0U);
}

TEST_F(SpiDma, OwnedResetDeassertionMayBeRetriedAfterChannelsWithdraw) {
    Submit();
    hold_owned_reset = true;
    ASSERT_EQ(nx_spi_port_cancel(&port, &request), NX_SUCCESS);
    ASSERT_EQ(nx_request_state(&request.base), NX_REQUEST_QUARANTINED);
    EXPECT_NE(RCU_APB2RST & RCU_APB2RST_SPI0RST, 0U);
    EXPECT_EQ(GPIO_OCTL(GPIOA) & selected_cs, 0U);
    hold_owned_reset = false;
    nx_spi_port_service(&port);
    Result(NX_ERROR_IO, 0U);
    EXPECT_EQ(RCU_APB2RST & RCU_APB2RST_SPI0RST, 0U);
}

TEST_F(SpiDma, IrqCannotHideAFlagBetweenFinalLatchAndRegisterReads) {
    Submit();
    CompleteDma();
    SPI_STAT(SPI0) = SPI_STAT_TBE | SPI_STAT_TRANS;
    nx_spi_port_service(&port);
    ASSERT_TRUE(owner.detached);
    DMA_INTF1(DMA1) |= DMA_INTF_TAEIF << 6U;
    inject_tx_irq = &owner;
    SPI_STAT(SPI0) = SPI_STAT_TBE;
    nx_spi_port_service(&port);
    inject_tx_irq = nullptr;
    EXPECT_EQ(interleaved_irqs, 0U);
    Result(NX_ERROR_IO, 0U);
}

TEST_F(SpiDma, PostDetachDmaGateLossRetainsBorrowAndDoesNotClearForeignLane) {
    Submit();
    CompleteDma();
    SPI_STAT(SPI0) = SPI_STAT_TBE | SPI_STAT_TRANS;
    nx_spi_port_service(&port);
    ASSERT_TRUE(owner.detached);
    RCU_AHB1EN &= ~static_cast<uint32_t>(RCU_AHB1EN_DMA1EN);
    nx_spi_port_service(&port);
    ASSERT_EQ(nx_request_state(&request.base), NX_REQUEST_QUARANTINED);
    RCU_AHB1EN |= RCU_AHB1EN_DMA1EN;
    DMA_CH5M0ADDR(DMA1) = 0x20001000U;
    SPI_STAT(SPI0) = SPI_STAT_TBE;
    nx_spi_port_service(&port);
    EXPECT_EQ(nx_request_state(&request.base), NX_REQUEST_QUARANTINED);
    EXPECT_EQ(DMA_CH5M0ADDR(DMA1), 0x20001000U);
    EXPECT_EQ(GPIO_OCTL(GPIOA) & selected_cs, 0U);
}

TEST_F(SpiDma, PostDetachSpiGateLossRetainsBorrowEvenWithOriginalDmaTargets) {
    Submit();
    CompleteDma();
    SPI_STAT(SPI0) = SPI_STAT_TBE | SPI_STAT_TRANS;
    nx_spi_port_service(&port);
    ASSERT_TRUE(owner.detached);
    RCU_APB2EN &= ~static_cast<uint32_t>(RCU_APB2EN_SPI0EN);
    nx_spi_port_service(&port);
    ASSERT_EQ(nx_request_state(&request.base), NX_REQUEST_QUARANTINED);
    RCU_APB2EN |= RCU_APB2EN_SPI0EN;
    SPI_STAT(SPI0) = SPI_STAT_TBE;
    nx_spi_port_service(&port);
    EXPECT_EQ(nx_request_state(&request.base), NX_REQUEST_QUARANTINED);
    EXPECT_EQ(GPIO_OCTL(GPIOA) & selected_cs, 0U);
}

TEST_F(SpiDma, ChangedLaneIdentityPreventsFinalDmaRegisterCleanup) {
    Submit();
    CompleteDma();
    SPI_STAT(SPI0) = SPI_STAT_TBE | SPI_STAT_TRANS;
    nx_spi_port_service(&port);
    ASSERT_TRUE(owner.detached);
    DMA_CH5M0ADDR(DMA1) = 0x20001000U;
    SPI_STAT(SPI0) = SPI_STAT_TBE;
    nx_spi_port_service(&port);
    EXPECT_EQ(nx_request_state(&request.base), NX_REQUEST_QUARANTINED);
    EXPECT_EQ(DMA_CH5M0ADDR(DMA1), 0x20001000U);
    EXPECT_EQ(GPIO_OCTL(GPIOA) & selected_cs, 0U);
}

TEST_F(SpiDma, RetainedOwnPartialCleanupCanBeRetriedAfterReadbackFailure) {
    Submit();
    CompleteDma();
    hold_rx_address = DMA_CH0M0ADDR(DMA1);
    nx_spi_port_service(&port);
    ASSERT_EQ(nx_request_state(&request.base), NX_REQUEST_QUARANTINED);
    EXPECT_EQ(DMA_CH5M0ADDR(DMA1), 0U);
    EXPECT_EQ(DMA_CH0M0ADDR(DMA1), hold_rx_address);
    hold_rx_address = 0U;
    nx_spi_port_service(&port);
    Result(NX_SUCCESS, 8U);
}

TEST_F(SpiDma, IrqObservedLossBeforeAdmissionCannotStartDmaOrAssertSelect) {
    ASSERT_EQ(nx_spi_request_prepare(&request, payload.data(),
                                     payload.data() + 8U, 8U, 500U),
              NX_SUCCESS);
    inject_start_loss = &owner;
    EXPECT_EQ(nx_spi_endpoint_submit(&end, &request), NX_ERROR_IO);
    EXPECT_EQ(dma_started, 0U);
    EXPECT_EQ(nx_request_state(&request.base), NX_REQUEST_READY);
    EXPECT_NE(GPIO_OCTL(GPIOA) & selected_cs, 0U);
}

TEST_F(SpiDma, IrqObservedLossBeforeDetachPreventsWritesToReturnedRegisters) {
    Submit();
    inject_detach_loss = &owner;
    EXPECT_EQ(nx_spi_port_cancel(&port, &request), NX_SUCCESS);
    EXPECT_EQ(nx_request_state(&request.base), NX_REQUEST_QUARANTINED);
    EXPECT_EQ(SPI_CTL1(SPI0), SPI_CTL1_DMAREN | SPI_CTL1_DMATEN);
    EXPECT_NE(DMA_CH0CTL(DMA1) & DMA_CHXCTL_CHEN, 0U);
    EXPECT_NE(DMA_CH5CTL(DMA1) & DMA_CHXCTL_CHEN, 0U);
}
} /* namespace */
