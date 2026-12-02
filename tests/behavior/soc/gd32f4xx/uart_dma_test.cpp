/**
 * \file            uart_dma_test.cpp
 * \brief           GD32 USART0 DMA and wire completion tests
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-12-01
 * \copyright       Copyright (c) 2026 Nexus Team
 */
extern "C" {
#include "gd32f4xx_dma.h"
#include "gd32f4xx_dma_tx.h"
#include "nexus/arch/arch.h"
}
#include <gtest/gtest.h>
#include <sys/mman.h>
namespace {
constexpr unsigned shift = 22U;
nx_time_us_t now;
bool hold_dma;
unsigned masks;
bool enabled[96]{};
int ignored_priority_irq;
class DMA : public testing::Test {
  protected:
    nx_gd32_uart_dma_state_t state{};
    nx_uart_rx_event_t ring[2]{};
    nx_dma_memory_region_t region{0x20000000U, 4096U,
                                  NX_DMA_MEMORY_READ | NX_DMA_MEMORY_WRITE};
    nx_gd32_uart_dma_config_t config{
        {USART0, 115200U, ring, 2U, 5U, 0U}, &region, 1U};
    nx_uart_port_t port{&nx_gd32_uart_dma_ops, &state};
    nx_uart_tx_request_t request{};
    void* periph{MAP_FAILED};
    void* cortex{MAP_FAILED};
    void* ram{MAP_FAILED};
    void SetUp() override {
        const int flags = MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE;
        periph = mmap(reinterpret_cast<void*>(0x40000000U), 0x30000U,
                      PROT_READ | PROT_WRITE, flags, -1, 0);
        cortex = mmap(reinterpret_cast<void*>(0xe000e000U), 0x1000U,
                      PROT_READ | PROT_WRITE, flags, -1, 0);
        ram = mmap(reinterpret_cast<void*>(region.begin), region.size,
                   PROT_READ | PROT_WRITE, flags, -1, 0);
        ASSERT_NE(periph, MAP_FAILED);
        ASSERT_NE(cortex, MAP_FAILED);
        ASSERT_NE(ram, MAP_FAILED);
        RCU_CTL = RCU_CTL_IRC16MEN | RCU_CTL_IRC16MSTB;
        RCU_APB2EN = RCU_APB2EN_USART0EN;
        RCU_AHB1EN = RCU_AHB1EN_DMA1EN;
        USART_STAT0(USART0) = USART_STAT0_TC | USART_STAT0_TBE;
        ignored_priority_irq = -1;
        masks = 0U;
        now = 10U;
        hold_dma = false;
        enabled[USART0_IRQn] = enabled[DMA1_Channel7_IRQn] = false;
        ASSERT_EQ(nx_uart_tx_prepare(&request, static_cast<uint8_t*>(ram), 4U,
                                     NX_DEADLINE_NEVER),
                  NX_SUCCESS);
    }
    void TearDown() override {
        if (periph != MAP_FAILED) {
            EXPECT_EQ(munmap(periph, 0x30000U), 0);
        }
        if (cortex != MAP_FAILED) {
            EXPECT_EQ(munmap(cortex, 0x1000U), 0);
        }
        if (ram != MAP_FAILED) {
            EXPECT_EQ(munmap(ram, region.size), 0);
        }
    }
    void start() {
        ASSERT_EQ(nx_gd32_uart_dma_prepare(&state, &config), NX_SUCCESS);
        ASSERT_EQ(nx_uart_port_submit(&port, &request), NX_SUCCESS);
    }
    void finish_memory() {
        DMA_CH7CNT(DMA1) = 0U;
        DMA_INTF1(DMA1) = DMA_INTF_FTFIF << shift;
        nx_gd32_uart_dma_irq(&state);
    }
    void finish_wire() {
        USART_STAT0(USART0) = USART_STAT0_TC;
        nx_gd32_uart_dma_usart_irq(&state);
        nx_uart_port_service(&port);
    }
};
} /* namespace */
TEST_F(DMA, RejectedUsartPriorityCanAbortBeforeDmaIsEnabled) {
    ignored_priority_irq = USART0_IRQn;
    EXPECT_EQ(nx_gd32_uart_dma_prepare(&state, &config), NX_ERROR_IO);
    EXPECT_FALSE(enabled[DMA1_Channel7_IRQn]);
    EXPECT_EQ(nx_uart_port_stop(&port), NX_SUCCESS);
    EXPECT_FALSE(enabled[USART0_IRQn]);
    EXPECT_EQ(state.config, nullptr);
}

TEST_F(DMA, RejectedDmaPriorityCanAbortBothInterruptSources) {
    ignored_priority_irq = DMA1_Channel7_IRQn;
    EXPECT_EQ(nx_gd32_uart_dma_prepare(&state, &config), NX_ERROR_IO);
    EXPECT_FALSE(enabled[DMA1_Channel7_IRQn]);
    EXPECT_EQ(nx_uart_port_stop(&port), NX_SUCCESS);
    EXPECT_FALSE(enabled[DMA1_Channel7_IRQn]);
    EXPECT_FALSE(enabled[USART0_IRQn]);
    EXPECT_EQ(state.config, nullptr);
}

TEST_F(DMA, MemoryCompletionStillBorrowsUntilWireTC) {
    start();
    EXPECT_NE(DMA_CH7CTL(DMA1) & DMA_CHXCTL_CHEN, 0U);
    EXPECT_EQ(DMA_CH7PADDR(DMA1),
              static_cast<uint32_t>(
                  reinterpret_cast<uintptr_t>(&USART_DATA(USART0))));
    EXPECT_EQ(DMA_CH7M0ADDR(DMA1), region.begin);
    EXPECT_EQ(DMA_CH7CTL(DMA1) & DMA_CHXCTL_PERIEN, 4U << 25U);
    USART_STAT0(USART0) = 0U;
    finish_memory();
    nx_uart_port_service(&port);
    EXPECT_NE(nx_request_state(&request.base), NX_REQUEST_SETTLED);
    finish_wire();
    EXPECT_EQ(nx_request_state(&request.base), NX_REQUEST_SETTLED);
    EXPECT_EQ(request.base.result, NX_SUCCESS);
    EXPECT_EQ(request.base.transferred, 4U);
    EXPECT_EQ(nx_uart_port_stop(&port), NX_SUCCESS);
}
TEST_F(DMA, UndrainedCancelQuarantinesThenSettlesAfterDisableAndWire) {
    start();
    USART_STAT0(USART0) = 0U;
    DMA_CH7CNT(DMA1) = 2U;
    hold_dma = true;
    ASSERT_EQ(nx_uart_port_cancel(&port, &request), NX_SUCCESS);
    now += 1000U;
    nx_uart_port_service(&port);
    EXPECT_EQ(nx_request_state(&request.base), NX_REQUEST_QUARANTINED);
    EXPECT_EQ(nx_uart_port_stop(&port), NX_ERROR_BUSY);
    hold_dma = false;
    nx_uart_port_service(&port);
    EXPECT_NE(nx_request_state(&request.base), NX_REQUEST_SETTLED);
    finish_wire();
    EXPECT_EQ(request.base.result, NX_ERROR_CANCELLED);
    EXPECT_EQ(request.base.transferred, 0U);
    EXPECT_EQ(nx_uart_port_stop(&port), NX_SUCCESS);
}
TEST_F(DMA, UnclockedOrAlreadyBorrowedLaneCannotBeStarted) {
    RCU_AHB1EN = 0U;
    EXPECT_EQ(nx_gd32_uart_dma_prepare(&state, &config), NX_ERROR_STATE);
    RCU_AHB1EN = RCU_AHB1EN_DMA1EN;
    DMA_CH7CTL(DMA1) = DMA_CHXCTL_CHEN;
    EXPECT_EQ(nx_gd32_uart_dma_prepare(&state, &config), NX_ERROR_BUSY);
    EXPECT_EQ(USART_CTL0(USART0), 0U);
}
TEST_F(DMA, LateDmaCannotAccessSettledDescriptorOrClearOtherLane) {
    start();
    ASSERT_EQ(nx_uart_port_cancel(&port, &request), NX_SUCCESS);
    nx_uart_port_service(&port);
    ASSERT_EQ(nx_request_state(&request.base), NX_REQUEST_SETTLED);
    request.data = nullptr;
    request.length = 0U;
    DMA_INTF1(DMA1) = (DMA_INTF_FTFIF << shift) | DMA_INTF_FTFIF;
    nx_gd32_uart_dma_irq(&state);
    nx_uart_port_service(&port);
    EXPECT_EQ(DMA_INTF1(DMA1), DMA_INTF_FTFIF);
    EXPECT_EQ(request.base.result, NX_ERROR_CANCELLED);
    EXPECT_EQ(nx_uart_port_cancel(&port, &request), NX_SUCCESS);
    nx_uart_tx_request_t other{};
    EXPECT_EQ(nx_uart_port_cancel(&port, &other), NX_ERROR_STATE);
}
TEST_F(DMA, RejectsInaccessibleOrOversizedLoansBeforeAdmission) {
    ASSERT_EQ(nx_gd32_uart_dma_prepare(&state, &config), NX_SUCCESS);
    request.data = reinterpret_cast<uint8_t*>(0x10000000U);
    EXPECT_NE(nx_uart_port_submit(&port, &request), NX_SUCCESS);
    request.data = static_cast<uint8_t*>(ram);
    request.length = 65536U;
    EXPECT_EQ(nx_uart_port_submit(&port, &request), NX_ERROR_INVALID);
    EXPECT_EQ(nx_request_state(&request.base), NX_REQUEST_READY);
    EXPECT_EQ(DMA_CH7CTL(DMA1) & DMA_CHXCTL_CHEN, 0U);
}
TEST_F(DMA, TransferErrorOutranksCompletionAndReportsNoCommittedBytes) {
    start();
    USART_STAT0(USART0) = 0U;
    DMA_CH7CNT(DMA1) = 0U;
    DMA_INTF1(DMA1) = (DMA_INTF_TAEIF | DMA_INTF_FTFIF) << shift;
    nx_gd32_uart_dma_irq(&state);
    finish_wire();
    EXPECT_EQ(nx_request_state(&request.base), NX_REQUEST_SETTLED);
    EXPECT_EQ(request.base.result, NX_ERROR_IO);
    EXPECT_EQ(request.base.transferred, 0U);
}
TEST_F(DMA, FinishingMemoryBeforeDeadlineCannotCoverLateWire) {
    request.base.deadline = 30U;
    start();
    USART_STAT0(USART0) = 0U;
    finish_memory();
    now = 31U;
    nx_uart_port_service(&port);
    finish_wire();
    EXPECT_EQ(request.base.result, NX_ERROR_TIMEOUT);
    EXPECT_EQ(request.base.transferred, 0U);
}
TEST_F(DMA, AlreadyObservedWireCompletionOutranksCancellationBeforeService) {
    start();
    USART_STAT0(USART0) = 0U;
    finish_memory();
    USART_STAT0(USART0) = USART_STAT0_TC;
    nx_gd32_uart_dma_usart_irq(&state);
    ASSERT_EQ(nx_uart_port_cancel(&port, &request), NX_SUCCESS);
    nx_uart_port_service(&port);
    EXPECT_EQ(request.base.result, NX_SUCCESS);
    EXPECT_EQ(request.base.transferred, 4U);
}
TEST_F(DMA, LostGateHoldsBorrowThroughFalseIdleUntilRecovered) {
    start();
    USART_STAT0(USART0) = 0U;
    finish_memory();
    USART_STAT0(USART0) = USART_STAT0_TC;
    nx_gd32_uart_dma_usart_irq(&state);
    RCU_AHB1EN &= ~static_cast<uint32_t>(RCU_AHB1EN_DMA1EN);
    nx_uart_port_service(&port);
    EXPECT_EQ(nx_request_state(&request.base), NX_REQUEST_QUARANTINED);
    EXPECT_EQ(nx_uart_port_stop(&port), NX_ERROR_BUSY);
    RCU_AHB1EN |= RCU_AHB1EN_DMA1EN;
    nx_uart_port_service(&port);
    EXPECT_EQ(nx_request_state(&request.base), NX_REQUEST_SETTLED);
    EXPECT_EQ(request.base.result, NX_ERROR_IO);
}
TEST_F(DMA, ForeignRegistersAfterClockLossCannotBeDetachedAsOurLane) {
    start();
    USART_STAT0(USART0) = 0U;
    RCU_APB2EN = 0U;
    nx_uart_port_service(&port);
    RCU_APB2EN = RCU_APB2EN_USART0EN;
    DMA_CH7M0ADDR(DMA1) = 0x20000f00U;
    DMA_CH7CNT(DMA1) = 0U;
    USART_STAT0(USART0) = USART_STAT0_TC;
    nx_uart_port_service(&port);
    EXPECT_EQ(nx_request_state(&request.base), NX_REQUEST_QUARANTINED);
    EXPECT_EQ(DMA_CH7M0ADDR(DMA1), 0x20000f00U);
}
TEST_F(DMA, QueuedOwnerKeepsBorrowAndRxCannotOverwriteItsDmaExtension) {
    ASSERT_EQ(nx_gd32_uart_dma_prepare(&state, &config), NX_SUCCESS);
    ASSERT_EQ(nx_request_admit(&request.base, NX_REQUEST_QUEUED), NX_SUCCESS);
    ASSERT_EQ(nx_uart_port_start_admitted(&port, &request), NX_SUCCESS);
    size_t count = 99U;
    EXPECT_EQ(nx_uart_port_read_bytes(
                  &port, reinterpret_cast<uint8_t*>(&state.drain_deadline), 1U,
                  &count),
              NX_ERROR_INVALID);
    EXPECT_EQ(count, 99U);
    EXPECT_EQ(nx_uart_port_cancel(&port, &request), NX_SUCCESS);
    nx_uart_port_service(&port);
    EXPECT_EQ(request.base.result, NX_ERROR_CANCELLED);
}
extern "C" nx_time_us_t nx_time_now_us(void) {
    return now;
}
extern "C" bool nx_arch_is_privileged(void) {
    return true;
}
extern "C" bool nx_arch_in_isr(void) {
    return false;
}
extern "C" bool nx_arch_irq_is_masked(void) {
    return masks != 0U;
}
extern "C" nx_arch_irq_state_t nx_arch_irq_save(void) {
    return nx_arch_irq_state_t{masks++};
}
extern "C" void nx_arch_irq_restore(nx_arch_irq_state_t value) {
    masks = value.value;
}
extern "C" void nx_arch_isb(void) {
}
extern "C" void nx_arch_dsb(void) {
    DMA_INTF1(DMA1) &= ~DMA_INTC1(DMA1);
    DMA_INTC1(DMA1) = 0U;
    if (hold_dma)
        DMA_CH7CTL(DMA1) |= DMA_CHXCTL_CHEN;
    for (unsigned bank : {1U, 2U}) {
        NVIC->ISER[bank] &= ~NVIC->ICER[bank];
        NVIC->ICER[bank] = 0U;
        NVIC->ISPR[bank] &= ~NVIC->ICPR[bank];
        NVIC->ICPR[bank] = 0U;
    }
}

extern "C" uint32_t nx_gd32_system_irq_enabled(IRQn_Type irq) {
    return enabled[irq];
}
extern "C" uint32_t nx_gd32_system_irq_pending(IRQn_Type) {
    return 0U;
}
extern "C" uint32_t nx_gd32_system_irq_active(IRQn_Type) {
    return 0U;
}
extern "C" uint32_t nx_gd32_system_irq_get_priority(IRQn_Type irq) {
    return __NVIC_GetPriority(irq);
}
extern "C" void nx_gd32_system_irq_priority(IRQn_Type irq, uint32_t value) {
    if (irq != ignored_priority_irq)
        __NVIC_SetPriority(irq, value);
}
extern "C" void nx_gd32_system_irq_enable(IRQn_Type irq) {
    enabled[irq] = true;
}
extern "C" void nx_gd32_system_irq_disable(IRQn_Type irq) {
    enabled[irq] = false;
}
extern "C" void nx_gd32_system_irq_clear(IRQn_Type) {
}
