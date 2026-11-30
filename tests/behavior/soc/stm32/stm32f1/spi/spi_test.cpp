/**
 * \file            spi_test.cpp
 * \brief           STM32F1 SPI polling, routing and CS recovery.
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-11-28
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#include "drivers/spi/instance.h"
#if defined(STM32F103xB)
#include "drivers/spi/spi_irq.h"
#endif
#include "system/platform.h"
#include <gtest/gtest.h>
#include <sys/mman.h>

namespace {
constexpr uintptr_t peripheral_base = 0x40000000U;
constexpr size_t peripheral_bytes = 0x24000U;
constexpr uint32_t select_pin = 1U << 12U;
constexpr uint32_t spi1_select_pin = 1U << 4U;
constexpr uint32_t br_divider4 = SPI_CR1_BR_0;
unsigned selects;
unsigned deselects;
unsigned frames;
unsigned tail_ticks;
bool stuck_busy;
bool blocked_reset;
bool blocked_cs_release;
bool blocked_afio_release;
SPI_TypeDef* last_registers;
unsigned mapr_writes;
#if defined(STM32F107xC)
constexpr uint32_t spi3_select_pin = 1U << 9U;
bool blocked_remap;
#endif
nx_time_us_t now;
uint16_t last_word;
uint32_t last_controls;
uint8_t last_width;
#if defined(STM32F103xB)
unsigned hardware_writes;
bool irq_enabled;
bool irq_pending;
bool irq_active;
bool irq_source_stuck_until_reset;
uint32_t irq_priority;
#endif

class F1Spi : public testing::Test {
  protected:
    void* mapping = MAP_FAILED;
    nx_stm32f1_spi_t bus{};
    const nx_stm32f1_spi_config_t config{SPI2, GPIOB, 8000000U, 13U,
                                         14U,  15U,   12U};
    nx_stm32f1_spi_endpoint_t selected{&bus, GPIOB, 3000000U, 12U, 3U, false};
    const nx_spi_port_t port{&nx_stm32f1_spi_ops, &bus};
    const nx_spi_endpoint_t bytes{&nx_stm32f1_spi_endpoint_ops, &selected};
    const nx_spi_transaction_endpoint_t transaction{
        &nx_stm32f1_spi_transaction_ops, &selected};
#if defined(STM32F103xB)
    nx_stm32f1_spi_irq_t irq_bus{};
    nx_stm32f1_spi_irq_endpoint_t irq_selected{&irq_bus, GPIOB, 1000000U,
                                               12U,      0U,    false};
    const nx_spi_port_t irq_port{&nx_stm32f1_spi_irq_ops, &irq_bus};
    const nx_spi_endpoint_t irq_bytes{&nx_stm32f1_spi_irq_endpoint_ops,
                                      &irq_selected};
#endif

    void SetUp() override {
        mapping =
            mmap(reinterpret_cast<void*>(peripheral_base), peripheral_bytes,
                 PROT_READ | PROT_WRITE,
                 MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE, -1, 0);
        ASSERT_EQ(mapping, reinterpret_cast<void*>(peripheral_base));
        GPIOA->CRL = GPIOA->CRH = UINT32_C(0x44444444);
        GPIOB->CRL = GPIOB->CRH = UINT32_C(0x44444444);
        SPI1->SR = SPI2->SR = SPI_SR_TXE;
#if defined(STM32F107xC)
        GPIOC->CRL = GPIOC->CRH = UINT32_C(0x44444444);
        SPI3->SR = SPI_SR_TXE;
        blocked_remap = false;
#endif
        RCC->CR = RCC_CR_HSION | RCC_CR_HSIRDY;
        stuck_busy = blocked_reset = blocked_cs_release = false;
        blocked_afio_release = false;
        last_registers = nullptr;
        mapr_writes = 0U;
        now = 10U;
        frames = selects = deselects = tail_ticks = 0U;
        last_word = 0U;
        last_controls = 0U;
        last_width = 0U;
#if defined(STM32F103xB)
        hardware_writes = 0U;
        irq_enabled = irq_pending = irq_active = false;
        irq_source_stuck_until_reset = false;
        irq_priority = 9U;
#endif
    }

    void TearDown() override {
        if (mapping != MAP_FAILED) {
            EXPECT_EQ(munmap(mapping, peripheral_bytes), 0);
        }
    }

    void prepare() {
        ASSERT_EQ(nx_stm32f1_spi_prepare(&bus, &config), NX_SUCCESS);
        EXPECT_NE(RCC->APB1ENR & RCC_APB1ENR_SPI2EN, 0U);
        EXPECT_NE(GPIOB->ODR & select_pin, 0U);
        selects = deselects = 0U;
    }
};

TEST_F(F1Spi, ByteFacePreservesInPlaceBytesAndOneCsInterval) {
    prepare();
    EXPECT_TRUE(nx_spi_endpoint_on_port(&bytes, &port));
    uint8_t packet[] = {0x12U, 0x98U};
    size_t complete = 37U;
    ASSERT_EQ(
        nx_spi_endpoint_transfer(&bytes, packet, packet, 2U, 1000U, &complete),
        NX_SUCCESS);
    EXPECT_EQ(packet[0], 0xB7U);
    EXPECT_EQ(packet[1], 0x3DU);
    EXPECT_EQ(complete, 2U);
    EXPECT_EQ(last_controls & SPI_CR1_BR, br_divider4);
    EXPECT_EQ(last_controls & (SPI_CR1_CPOL | SPI_CR1_CPHA),
              SPI_CR1_CPOL | SPI_CR1_CPHA);
    EXPECT_EQ(last_controls & SPI_CR1_DFF, 0U);
    EXPECT_EQ(selects, 1U);
    EXPECT_EQ(deselects, 1U);
    ASSERT_EQ(nx_stm32f1_spi_close(&bus), NX_SUCCESS);
    EXPECT_EQ(RCC->APB1ENR & RCC_APB1ENR_SPI2EN, 0U);
    EXPECT_EQ(GPIOB->CRH, UINT32_C(0x44444444));
}

TEST_F(F1Spi, BothControllersUseIndependentClockResetAndSelections) {
    prepare();
    nx_stm32f1_spi_t primary{};
    const nx_stm32f1_spi_config_t primary_config{SPI1, GPIOA, 8000000U, 5U,
                                                 6U,   7U,    4U};
    nx_stm32f1_spi_endpoint_t primary_device{&primary, GPIOA, 3000000U,
                                             4U,       0U,    false};
    const nx_spi_endpoint_t primary_bytes{&nx_stm32f1_spi_endpoint_ops,
                                          &primary_device};
    /* SPI1's apparent I2S slot is reserved and outside the SPI contract. */
    SPI1->I2SCFGR = 0xA55AU;
    ASSERT_EQ(nx_stm32f1_spi_prepare(&primary, &primary_config), NX_SUCCESS);
    EXPECT_EQ(RCC->APB2ENR & (RCC_APB2ENR_AFIOEN | RCC_APB2ENR_SPI1EN),
              RCC_APB2ENR_AFIOEN | RCC_APB2ENR_SPI1EN);
    EXPECT_EQ(GPIOA->CRL, UINT32_C(0xB4B24444));
    EXPECT_NE(GPIOA->ODR & spi1_select_pin, 0U);
    EXPECT_NE(GPIOB->ODR & select_pin, 0U);

    const uint8_t tx = 0x17U;
    uint8_t rx = 0U;
    size_t complete = 0U;
    ASSERT_EQ(nx_spi_endpoint_transfer(&primary_bytes, &tx, &rx, 1U, 1000U,
                                       &complete),
              NX_SUCCESS);
    EXPECT_EQ(last_registers, SPI1);
    EXPECT_EQ(rx, static_cast<uint8_t>(tx ^ 0xA5U));
    EXPECT_EQ(complete, 1U);
    ASSERT_EQ(nx_spi_endpoint_transfer(&bytes, &tx, &rx, 1U, 1000U, &complete),
              NX_SUCCESS);
    EXPECT_EQ(last_registers, SPI2);
    ASSERT_EQ(nx_stm32f1_spi_close(&primary), NX_SUCCESS);
    EXPECT_EQ(RCC->APB2ENR & (RCC_APB2ENR_AFIOEN | RCC_APB2ENR_SPI1EN), 0U);
    EXPECT_EQ(GPIOA->CRL, UINT32_C(0x44444444));
    EXPECT_NE(RCC->APB1ENR & RCC_APB1ENR_SPI2EN, 0U);
    EXPECT_NE(GPIOB->ODR & select_pin, 0U);
    EXPECT_EQ(SPI1->I2SCFGR, 0xA55AU);
    ASSERT_EQ(nx_stm32f1_spi_close(&bus), NX_SUCCESS);
    EXPECT_EQ(RCC->APB1ENR & RCC_APB1ENR_SPI2EN, 0U);
}

TEST_F(F1Spi, RejectsInheritedSpi1RemapAndReleasesOnlyItsAfioGate) {
    nx_stm32f1_spi_t primary{};
    const nx_stm32f1_spi_config_t primary_config{SPI1, GPIOA, 8000000U, 5U,
                                                 6U,   7U,    4U};
    AFIO->MAPR = AFIO_MAPR_SPI1_REMAP | AFIO_MAPR_USART1_REMAP;
    EXPECT_EQ(nx_stm32f1_spi_prepare(&primary, &primary_config), NX_ERROR_BUSY);
    EXPECT_EQ(RCC->APB2ENR & RCC_APB2ENR_SPI1EN, 0U);
    EXPECT_EQ(GPIOA->CRL, UINT32_C(0x44444444));
    blocked_afio_release = true;
    EXPECT_EQ(nx_stm32f1_spi_close(&primary), NX_ERROR_IO);
    blocked_afio_release = false;
    EXPECT_EQ(nx_stm32f1_spi_close(&primary), NX_SUCCESS);
    EXPECT_EQ(RCC->APB2ENR & RCC_APB2ENR_AFIOEN, 0U);

    RCC->APB2ENR = RCC_APB2ENR_AFIOEN;
    EXPECT_EQ(nx_stm32f1_spi_prepare(&primary, &primary_config), NX_ERROR_BUSY);
    EXPECT_EQ(nx_stm32f1_spi_close(&primary), NX_SUCCESS);
    EXPECT_EQ(RCC->APB2ENR, RCC_APB2ENR_AFIOEN);
    EXPECT_EQ(AFIO->MAPR, AFIO_MAPR_SPI1_REMAP | AFIO_MAPR_USART1_REMAP);
    EXPECT_EQ(mapr_writes, 0U);
}

#if defined(STM32F103xB)
TEST_F(F1Spi, Spi1RejectsLiveUsart2ClockBeforeTouchingPa4) {
    const nx_stm32f1_spi_config_t primary{SPI1, GPIOA, 8000000U, 5U,
                                          6U,   7U,    4U};
    const uint32_t uart_pads = UINT32_C(0x444A4A44);
    const uint32_t uart_control = USART_CR1_UE | USART_CR1_TE | USART_CR1_RE;
    const uint32_t uart_clock = USART_CR2_CLKEN | USART_CR2_LBCL;
    RCC->APB1ENR = RCC_APB1ENR_USART2EN;
    RCC->APB2ENR = RCC_APB2ENR_IOPAEN;
    GPIOA->CRL = uart_pads;
    GPIOA->ODR = 1U << 2U;
    USART2->CR1 = uart_control;
    USART2->CR2 = uart_clock;

    EXPECT_EQ(nx_stm32f1_spi_admit(&bus, &primary), NX_ERROR_BUSY);
    EXPECT_EQ(nx_stm32f1_spi_prepare(&bus, &primary), NX_ERROR_BUSY);
    EXPECT_EQ(hardware_writes, 0U);
    EXPECT_EQ(bus.config, nullptr);
    EXPECT_EQ(GPIOA->CRL, uart_pads);
    EXPECT_EQ(GPIOA->ODR, 1U << 2U);
    EXPECT_EQ(RCC->APB1ENR, RCC_APB1ENR_USART2EN);
    EXPECT_EQ(RCC->APB2ENR, RCC_APB2ENR_IOPAEN);
    EXPECT_EQ(USART2->CR1, uart_control);
    EXPECT_EQ(USART2->CR2, uart_clock);
}

TEST_F(F1Spi, Spi1CoexistsWithAsynchronousUsart2) {
    const nx_stm32f1_spi_config_t primary{SPI1, GPIOA, 8000000U, 5U,
                                          6U,   7U,    4U};
    const uint32_t uart_pads = UINT32_C(0x44444A44);
    const uint32_t uart_control = USART_CR1_UE | USART_CR1_TE | USART_CR1_RE;
    RCC->APB1ENR = RCC_APB1ENR_USART2EN;
    RCC->APB2ENR = RCC_APB2ENR_IOPAEN;
    GPIOA->CRL = uart_pads;
    GPIOA->ODR = 1U << 2U;
    USART2->CR1 = uart_control;

    ASSERT_EQ(nx_stm32f1_spi_prepare(&bus, &primary), NX_SUCCESS);
    EXPECT_EQ(GPIOA->CRL, UINT32_C(0xB4B24A44));
    EXPECT_NE(GPIOA->ODR & spi1_select_pin, 0U);
    EXPECT_EQ(nx_stm32f1_spi_close(&bus), NX_SUCCESS);
    EXPECT_EQ(GPIOA->CRL, uart_pads);
    EXPECT_EQ(GPIOA->ODR, 1U << 2U);
    EXPECT_EQ(RCC->APB1ENR, RCC_APB1ENR_USART2EN);
    EXPECT_EQ(RCC->APB2ENR, RCC_APB2ENR_IOPAEN);
    EXPECT_EQ(USART2->CR1, uart_control);
    EXPECT_EQ(USART2->CR2, 0U);
}
#endif

TEST_F(F1Spi, WordTransactionUsesOneSelectionAcrossSegments) {
    prepare();
    const uint16_t address = 0xAB89U;
    uint16_t response[2]{};
    const nx_spi_segment_t phases[] = {{&address, nullptr, 1U, 0U},
                                       {nullptr, response, 2U, 0x5555U}};
    size_t complete = 0U;
    ASSERT_EQ(nx_spi_transaction_transfer(&transaction, phases, 2U, 16U, 1000U,
                                          &complete),
              NX_SUCCESS);
    EXPECT_EQ(complete, 3U);
    EXPECT_EQ(frames, 3U);
    EXPECT_EQ(last_width, 16U);
    EXPECT_NE(last_controls & SPI_CR1_DFF, 0U);
    EXPECT_EQ(last_word, 0x5555U);
    EXPECT_EQ(response[0], 0xF0F0U);
    EXPECT_EQ(response[1], 0xF0F0U);
    EXPECT_EQ(selects, 1U);
    EXPECT_EQ(deselects, 1U);
}

TEST_F(F1Spi, RejectedSpansAndDeadlineHaveNoElectricalEffect) {
    prepare();
    uint8_t packet[8]{};
    size_t complete = 50U;
    EXPECT_EQ(nx_spi_endpoint_transfer(&bytes, packet, packet + 1U, 2U, 1000U,
                                       &complete),
              NX_ERROR_INVALID);
    EXPECT_EQ(
        nx_spi_endpoint_transfer(&bytes, packet, nullptr, 2U, now, &complete),
        NX_ERROR_TIMEOUT);
    EXPECT_EQ(complete, 50U);
    EXPECT_EQ(selects, 0U);
    EXPECT_EQ(frames, 0U);
    EXPECT_EQ(SPI2->CR1, 0U);
}

TEST_F(F1Spi, TimeoutUsesPrivateDrainGraceBeforeReleasingCs) {
    prepare();
    uint8_t packet = 0xACU;
    size_t complete = 13U;
    stuck_busy = true;
    EXPECT_EQ(nx_spi_endpoint_transfer(&bytes, &packet, nullptr, 1U, now + 8U,
                                       &complete),
              NX_ERROR_TIMEOUT);
    EXPECT_TRUE(complete <= 1U);
    EXPECT_EQ(selects, 1U);
    EXPECT_EQ(deselects, 1U);
    EXPECT_EQ(SPI2->SR & SPI_SR_BSY, 0U);
    EXPECT_EQ(SPI2->CR1 & SPI_CR1_SPE, 0U);
}

TEST_F(F1Spi, FailedCsReleaseRetainsOnlyTheStaticRecoveryDuty) {
    prepare();
    uint8_t packet = 0xACU;
    size_t complete = 13U;
    blocked_cs_release = true;
    EXPECT_EQ(nx_spi_endpoint_transfer(&bytes, &packet, nullptr, 1U, 1000U,
                                       &complete),
              NX_ERROR_IO);
    EXPECT_EQ(GPIOB->ODR & select_pin, 0U);
    const unsigned prior = frames;
    EXPECT_EQ(nx_spi_endpoint_transfer(&bytes, &packet, nullptr, 1U, 1000U,
                                       &complete),
              NX_ERROR_STATE);
    EXPECT_EQ(frames, prior);
    EXPECT_EQ(nx_spi_port_recover(&port), NX_ERROR_IO);
    blocked_cs_release = false;
    ASSERT_EQ(nx_spi_port_recover(&port), NX_SUCCESS);
    EXPECT_NE(GPIOB->ODR & select_pin, 0U);
    EXPECT_EQ(nx_spi_endpoint_transfer(&bytes, &packet, nullptr, 1U, 1000U,
                                       &complete),
              NX_SUCCESS);
}

TEST_F(F1Spi, StuckWireAndResetHoldSelectionUntilExplicitRecovery) {
    prepare();
    uint8_t packet = 0x43U;
    size_t complete = 0U;
    blocked_reset = stuck_busy = true;
    EXPECT_EQ(nx_spi_endpoint_transfer(&bytes, &packet, nullptr, 1U, now + 8U,
                                       &complete),
              NX_ERROR_IO);
    EXPECT_EQ(GPIOB->ODR & select_pin, 0U);
    EXPECT_NE(SPI2->SR & SPI_SR_BSY, 0U);
    const unsigned transmitted = frames;
    EXPECT_EQ(nx_spi_port_recover(&port), NX_ERROR_IO);
    blocked_reset = false;
    EXPECT_EQ(nx_spi_port_recover(&port), NX_SUCCESS);
    EXPECT_NE(GPIOB->ODR & select_pin, 0U);
    EXPECT_EQ(frames, transmitted);
}
#if defined(STM32F103xB)
TEST_F(F1Spi, IrqReceivesOneFrameAtATimeAndWaitsForWireIdle) {
    ASSERT_EQ(NX_SUCCESS, nx_stm32f1_spi_irq_prepare(&irq_bus, &config));
    EXPECT_TRUE(nx_spi_endpoint_on_port(&irq_bytes, &irq_port));
    uint8_t packet[] = {0x12U, 0x98U};
    nx_spi_request_t request{};
    nx_request_initialize(&request.base);
    ASSERT_EQ(NX_SUCCESS,
              nx_spi_request_prepare(&request, packet, packet, 2U, 1000U));
    ASSERT_EQ(NX_SUCCESS, nx_spi_endpoint_submit(&irq_bytes, &request));
    EXPECT_EQ(1U, frames);
    EXPECT_EQ(NX_REQUEST_ACTIVE, nx_request_state(&request.base));
    EXPECT_EQ(0x12U, packet[0]);
    nx_stm32f1_spi_irq(&irq_bus);
    EXPECT_EQ(2U, frames);
    EXPECT_EQ(0x98U, last_word);
    EXPECT_EQ(0xB7U, packet[0]);
    EXPECT_EQ(0x98U, packet[1]);
    nx_stm32f1_spi_irq(&irq_bus);
    EXPECT_EQ(0x3DU, packet[1]);
    EXPECT_EQ(NX_REQUEST_DRAINING, nx_request_state(&request.base));
    stuck_busy = true;
    nx_spi_port_service(&irq_port);
    EXPECT_EQ(NX_REQUEST_DRAINING, nx_request_state(&request.base));
    EXPECT_EQ(0U, GPIOB->ODR & select_pin);
    stuck_busy = false;
    tail_ticks = 1U;
    nx_spi_port_service(&irq_port);
    EXPECT_EQ(NX_REQUEST_SETTLED, nx_request_state(&request.base));
    EXPECT_EQ(NX_SUCCESS, request.base.result);
    EXPECT_EQ(2U, request.base.transferred);
    EXPECT_EQ(1U, selects);
    EXPECT_NE(0U, GPIOB->ODR & select_pin);
    EXPECT_EQ(NX_SUCCESS, nx_stm32f1_spi_irq_close(&irq_bus));
    EXPECT_EQ(9U, irq_priority);
}

TEST_F(F1Spi, IrqCancellationWithdrawsHardwareBeforeReleasingBuffers) {
    ASSERT_EQ(NX_SUCCESS, nx_stm32f1_spi_irq_prepare(&irq_bus, &config));
    uint8_t output[] = {0x12U, 0x98U};
    uint8_t input[2] = {0xCCU, 0xCCU};
    nx_spi_request_t request{};
    nx_request_initialize(&request.base);
    ASSERT_EQ(NX_SUCCESS,
              nx_spi_request_prepare(&request, output, input, 2U, 1000U));
    ASSERT_EQ(NX_SUCCESS, nx_spi_endpoint_submit(&irq_bytes, &request));
    EXPECT_EQ(NX_SUCCESS, nx_spi_port_cancel(&irq_port, &request));
    EXPECT_EQ(NX_REQUEST_DRAINING, nx_request_state(&request.base));
    EXPECT_FALSE(irq_enabled);
    EXPECT_EQ(0U, SPI2->CR2);
    nx_stm32f1_spi_irq(&irq_bus);
    EXPECT_EQ(1U, frames);
    EXPECT_EQ(0xCCU, input[0]);
    irq_active = true;
    nx_spi_port_service(&irq_port);
    EXPECT_EQ(NX_REQUEST_DRAINING, nx_request_state(&request.base));
    irq_active = false;
    tail_ticks = 1U;
    nx_spi_port_service(&irq_port);
    EXPECT_EQ(NX_REQUEST_SETTLED, nx_request_state(&request.base));
    EXPECT_EQ(NX_ERROR_CANCELLED, request.base.result);
    EXPECT_EQ(0U, request.base.transferred);
    EXPECT_EQ(0xCCU, input[0]);
    EXPECT_EQ(NX_SUCCESS, nx_stm32f1_spi_irq_close(&irq_bus));
}

TEST_F(F1Spi, IrqFailedResetRetainsSelectionAndLoanUntilRetry) {
    ASSERT_EQ(NX_SUCCESS, nx_stm32f1_spi_irq_prepare(&irq_bus, &config));
    uint8_t input = 0xCCU;
    nx_spi_request_t request{};
    nx_request_initialize(&request.base);
    ASSERT_EQ(NX_SUCCESS,
              nx_spi_request_prepare(&request, nullptr, &input, 1U, 1000U));
    ASSERT_EQ(NX_SUCCESS, nx_spi_endpoint_submit(&irq_bytes, &request));
    EXPECT_EQ(0xFFU, last_word);
    stuck_busy = blocked_reset = true;
    SPI2->SR |= SPI_SR_MODF;
    nx_stm32f1_spi_irq(&irq_bus);
    now = 2000U;
    nx_spi_port_service(&irq_port);
    EXPECT_EQ(NX_REQUEST_QUARANTINED, nx_request_state(&request.base));
    EXPECT_EQ(0U, GPIOB->ODR & select_pin);
    EXPECT_EQ(0xCCU, input);
    blocked_reset = false;
    nx_spi_port_service(&irq_port);
    EXPECT_EQ(NX_REQUEST_SETTLED, nx_request_state(&request.base));
    EXPECT_EQ(NX_ERROR_IO, request.base.result);
    EXPECT_EQ(0xCCU, input);
    EXPECT_EQ(NX_SUCCESS, nx_spi_port_recover(&irq_port));
    EXPECT_EQ(NX_SUCCESS, nx_stm32f1_spi_irq_close(&irq_bus));
}

TEST_F(F1Spi, IrqLatePendingAfterResetRetainsSelectionAndLoanUntilRetry) {
    ASSERT_EQ(NX_SUCCESS, nx_stm32f1_spi_irq_prepare(&irq_bus, &config));
    uint8_t input = 0xCCU;
    nx_spi_request_t request{};
    nx_request_initialize(&request.base);
    ASSERT_EQ(NX_SUCCESS,
              nx_spi_request_prepare(&request, nullptr, &input, 1U, 1000U));
    ASSERT_EQ(NX_SUCCESS, nx_spi_endpoint_submit(&irq_bytes, &request));
    stuck_busy = true;
    irq_source_stuck_until_reset = true;
    ASSERT_EQ(NX_SUCCESS, nx_spi_port_cancel(&irq_port, &request));
    EXPECT_FALSE(irq_pending);
    EXPECT_NE(0U, SPI2->CR2);

    now = 2000U;
    nx_spi_port_service(&irq_port);
    EXPECT_TRUE(irq_pending);
    EXPECT_FALSE(irq_enabled);
    EXPECT_EQ(0U, SPI2->CR2);
    EXPECT_EQ(NX_REQUEST_QUARANTINED, nx_request_state(&request.base));
    EXPECT_EQ(0U, GPIOB->ODR & select_pin);
    EXPECT_EQ(0xCCU, input);
    nx_result_t result = NX_SUCCESS;
    size_t count = 1U;
    EXPECT_EQ(NX_ERROR_BUSY, nx_request_result(&request.base, &result, &count));

    irq_source_stuck_until_reset = false;
    nx_spi_port_service(&irq_port);
    EXPECT_FALSE(irq_pending);
    EXPECT_NE(0U, GPIOB->ODR & select_pin);
    ASSERT_EQ(NX_SUCCESS, nx_request_result(&request.base, &result, &count));
    EXPECT_EQ(NX_ERROR_CANCELLED, result);
    EXPECT_EQ(0U, count);
    EXPECT_EQ(0xCCU, input);
    EXPECT_EQ(NX_SUCCESS, nx_spi_port_recover(&irq_port));
    EXPECT_EQ(NX_SUCCESS, nx_stm32f1_spi_irq_close(&irq_bus));
}

TEST_F(F1Spi, IrqRefusesPartialOverlapBeforeArming) {
    ASSERT_EQ(NX_SUCCESS, nx_stm32f1_spi_irq_prepare(&irq_bus, &config));
    uint8_t bytes_shared[3]{};
    nx_spi_request_t request{};
    nx_request_initialize(&request.base);
    ASSERT_EQ(NX_SUCCESS, nx_spi_request_prepare(&request, bytes_shared,
                                                 bytes_shared + 1U, 2U, 1000U));
    EXPECT_EQ(NX_ERROR_INVALID, nx_spi_endpoint_submit(&irq_bytes, &request));
    EXPECT_EQ(NX_REQUEST_READY, nx_request_state(&request.base));
    EXPECT_FALSE(irq_enabled);
    EXPECT_EQ(0U, SPI2->CR2);
    EXPECT_NE(0U, GPIOB->ODR & select_pin);
    EXPECT_EQ(0U, frames);
    EXPECT_EQ(NX_SUCCESS, nx_stm32f1_spi_irq_close(&irq_bus));
}
#endif
#if defined(STM32F107xC)
TEST_F(F1Spi, Spi3RemapPreservesDebugAndSharesBothTransactionWidths) {
    const nx_stm32f1_spi_config_t route{SPI3, GPIOC, 36000000U, 10U,
                                        11U,  12U,   9U};
    const uint32_t original =
        AFIO_MAPR_USART2_REMAP | AFIO_MAPR_SWJ_CFG_NOJNTRST;
    AFIO->MAPR = original;
    GPIOC->ODR = spi3_select_pin;
    ASSERT_EQ(nx_stm32f1_spi_prepare(&bus, &route), NX_SUCCESS);
    EXPECT_EQ(AFIO->MAPR, original | AFIO_MAPR_SPI3_REMAP);
    EXPECT_EQ(RCC->APB1ENR, RCC_APB1ENR_SPI3EN);
    EXPECT_EQ(GPIOC->CRH, UINT32_C(0x444B4B24));
    EXPECT_EQ(GPIOB->CRL, UINT32_C(0x44444444));
    EXPECT_EQ(GPIOA->CRH, UINT32_C(0x44444444));
    nx_stm32f1_spi_endpoint_t device{&bus, GPIOC, 4500000U, 9U, 0U, false};
    const nx_spi_transaction_endpoint_t target{&nx_stm32f1_spi_transaction_ops,
                                               &device};
    const uint8_t tx8 = 0xABU;
    uint8_t rx8 = 0U;
    const uint16_t tx16 = 0x9BCDU;
    uint16_t rx16 = 0U;
    const nx_spi_segment_t byte{&tx8, &rx8, 1U, 0U};
    const nx_spi_segment_t word{&tx16, &rx16, 1U, 0U};
    size_t completed = 0U;
    ASSERT_EQ(
        nx_spi_transaction_transfer(&target, &byte, 1U, 8U, 1000U, &completed),
        NX_SUCCESS);
    EXPECT_EQ(completed, 1U);
    EXPECT_EQ(last_registers, SPI3);
    EXPECT_EQ(last_width, 8U);
    EXPECT_EQ(rx8, tx8 ^ 0xA5U);
    ASSERT_EQ(
        nx_spi_transaction_transfer(&target, &word, 1U, 16U, 1000U, &completed),
        NX_SUCCESS);
    EXPECT_EQ(last_width, 16U);
    EXPECT_EQ(last_controls & (SPI_CR1_CRCEN | SPI_CR1_BIDIMODE), 0U);
    EXPECT_EQ(SPI3->CR2, 0U);
    EXPECT_EQ(rx16, tx16 ^ 0xA5A5U);
    EXPECT_EQ(selects, 2U);
    EXPECT_EQ(deselects, 2U);
    EXPECT_EQ(SPI2->CR1, 0U);
    EXPECT_EQ(SPI3->CR1 & SPI_CR1_SPE, 0U);
    ASSERT_EQ(nx_stm32f1_spi_close(&bus), NX_SUCCESS);
    EXPECT_EQ(AFIO->MAPR, original);
    EXPECT_EQ(mapr_writes, 2U);
    EXPECT_EQ(RCC->APB1ENR, 0U);
    EXPECT_EQ(RCC->APB2ENR, 0U);
    EXPECT_EQ(GPIOC->CRH, UINT32_C(0x44444444));
}

TEST_F(F1Spi, Spi3RemapAndGatesSurviveFailedCloseForRetry) {
    const nx_stm32f1_spi_config_t route{SPI3, GPIOC, 36000000U, 10U,
                                        11U,  12U,   9U};
    const uint32_t original =
        AFIO_MAPR_ETH_REMAP | AFIO_MAPR_SWJ_CFG_JTAGDISABLE;
    AFIO->MAPR = original;
    blocked_remap = true;
    EXPECT_EQ(nx_stm32f1_spi_prepare(&bus, &route), NX_ERROR_IO);
    EXPECT_EQ(AFIO->MAPR, original);
    EXPECT_EQ(GPIOC->CRH, UINT32_C(0x44444444));
    EXPECT_EQ(nx_stm32f1_spi_close(&bus), NX_SUCCESS);
    EXPECT_EQ(RCC->APB2ENR, 0U);

    blocked_remap = false;
    ASSERT_EQ(nx_stm32f1_spi_prepare(&bus, &route), NX_SUCCESS);
    blocked_remap = true;
    EXPECT_EQ(nx_stm32f1_spi_close(&bus), NX_ERROR_IO);
    EXPECT_EQ(AFIO->MAPR, original | AFIO_MAPR_SPI3_REMAP);
    EXPECT_NE(RCC->APB2ENR & RCC_APB2ENR_AFIOEN, 0U);
    blocked_remap = false;
    ASSERT_EQ(nx_stm32f1_spi_close(&bus), NX_SUCCESS);
    EXPECT_EQ(AFIO->MAPR, original);
    EXPECT_EQ(RCC->APB1ENR, 0U);
    EXPECT_EQ(RCC->APB2ENR, 0U);
}
#endif
} /* namespace */

extern "C" {
bool nx_stm32f1_system_live(void) {
    return true;
}
nx_time_us_t nx_time_now_us(void) {
    return now;
}
void nx_spi_model_write(volatile uint32_t* reg, uint32_t value) {
#if defined(STM32F103xB)
    ++hardware_writes;
#endif
    if (reg == &AFIO->MAPR) {
        ++mapr_writes;
#if defined(STM32F107xC)
        EXPECT_EQ(value & AFIO_MAPR_SWJ_CFG, AFIO_MAPR_SWJ_CFG);
        EXPECT_EQ((value ^ *reg) & ~(AFIO_MAPR_SWJ_CFG | AFIO_MAPR_SPI3_REMAP),
                  0U);
        if (blocked_remap)
            return;
        value = (value & ~static_cast<uint32_t>(AFIO_MAPR_SWJ_CFG)) |
                (*reg & AFIO_MAPR_SWJ_CFG);
#endif
    }
    if (reg == &RCC->APB2ENR && blocked_afio_release &&
        (value & RCC_APB2ENR_AFIOEN) == 0U) {
        return;
    }
    if ((reg == &SPI1->CR1 || reg == &SPI2->CR1) &&
        (value & SPI_CR1_SPE) != 0U) {
        const uint32_t framing =
            SPI_CR1_DFF | SPI_CR1_CPOL | SPI_CR1_CPHA | SPI_CR1_LSBFIRST;
        EXPECT_EQ((value ^ *reg) & framing, 0U);
    }
    if (reg == &RCC->APB1RSTR && (value & RCC_APB1RSTR_SPI2RST) != 0U) {
        if (blocked_reset) {
            return;
        }
        SPI2->CR1 = SPI2->CR2 = SPI2->I2SCFGR = 0U;
        SPI2->SR = SPI_SR_TXE;
        tail_ticks = 0U;
    }
#if defined(STM32F107xC)
    if (reg == &RCC->APB1RSTR && (value & RCC_APB1RSTR_SPI3RST) != 0U) {
        if (blocked_reset)
            return;
        SPI3->CR1 = SPI3->CR2 = SPI3->I2SCFGR = 0U;
        SPI3->SR = SPI_SR_TXE;
        tail_ticks = 0U;
    }
#endif
    if (reg == &RCC->APB2RSTR && (value & RCC_APB2RSTR_SPI1RST) != 0U) {
        if (blocked_reset) {
            return;
        }
        SPI1->CR1 = SPI1->CR2 = 0U;
        SPI1->SR = SPI_SR_TXE;
        tail_ticks = 0U;
    }
#if defined(STM32F103xB)
    if (irq_source_stuck_until_reset && reg == &SPI2->CR2 && value == 0U &&
        *reg != 0U) {
        return;
    }
    /* The asserted source can latch late despite a disabled NVIC line. */
    if (irq_source_stuck_until_reset && reg == &RCC->APB1RSTR &&
        (*reg & RCC_APB1RSTR_SPI2RST) != 0U &&
        (value & RCC_APB1RSTR_SPI2RST) == 0U) {
        irq_pending = true;
    }
#endif
    *reg = value;
}
void nx_spi_model_bsrr(GPIO_TypeDef* reg, uint32_t value) {
#if defined(STM32F103xB)
    ++hardware_writes;
#endif
    if (reg == GPIOB && (value & select_pin) != 0U && blocked_cs_release) {
        return;
    }
    const uint32_t previous = reg->ODR;
    reg->ODR = (previous & ~(value >> 16U)) | (value & 0xFFFFU);
#if defined(STM32F107xC)
    if (reg == GPIOC && ((previous ^ reg->ODR) & spi3_select_pin) != 0U) {
        if ((reg->ODR & spi3_select_pin) != 0U) {
            EXPECT_EQ(SPI3->SR & SPI_SR_BSY, 0U);
            ++deselects;
        } else {
            ++selects;
        }
    }
#endif
    if (reg == GPIOB && ((previous ^ reg->ODR) & select_pin) != 0U) {
        if ((reg->ODR & select_pin) != 0U) {
            EXPECT_EQ(SPI2->SR & SPI_SR_BSY, 0U);
            ++deselects;
        } else {
            ++selects;
        }
    }
}
uint32_t nx_spi_model_status(SPI_TypeDef* reg) {
    ++now;
    if (tail_ticks != 0U && !stuck_busy && --tail_ticks == 0U) {
        reg->SR &= ~static_cast<uint32_t>(SPI_SR_BSY);
    }
    return reg->SR;
}
void nx_spi_model_send(SPI_TypeDef* reg, uint16_t value, uint8_t bits) {
#if defined(STM32F107xC)
    if (reg == SPI3) {
        EXPECT_EQ(GPIOC->ODR & spi3_select_pin, 0U);
        EXPECT_NE(RCC->APB1ENR & RCC_APB1ENR_SPI3EN, 0U);
        EXPECT_NE(AFIO->MAPR & AFIO_MAPR_SPI3_REMAP, 0U);
    } else
#endif
        if (reg == SPI1) {
        EXPECT_EQ(GPIOA->ODR & spi1_select_pin, 0U);
        EXPECT_NE(GPIOB->ODR & select_pin, 0U);
    } else {
        EXPECT_EQ(reg, SPI2);
        EXPECT_EQ(GPIOB->ODR & select_pin, 0U);
        if ((RCC->APB2ENR & RCC_APB2ENR_SPI1EN) != 0U) {
            EXPECT_NE(GPIOA->ODR & spi1_select_pin, 0U);
        }
    }
    last_registers = reg;
    EXPECT_NE(reg->CR1 & SPI_CR1_SPE, 0U);
    last_word = value;
    last_controls = reg->CR1;
    last_width = bits;
    ++frames;
    tail_ticks = 3U;
    reg->SR = SPI_SR_RXNE | SPI_SR_TXE | SPI_SR_BSY;
    reg->DR = value ^ (bits == 8U ? 0xA5U : 0xA5A5U);
}
uint16_t nx_spi_model_receive(SPI_TypeDef* reg, uint8_t bits) {
    EXPECT_EQ(bits, last_width);
    reg->SR &= ~static_cast<uint32_t>(SPI_SR_RXNE);
    return static_cast<uint16_t>(reg->DR);
}
#if defined(STM32F103xB)
bool nx_spi_model_irq_enabled(IRQn_Type irq) {
    EXPECT_EQ(SPI2_IRQn, irq);
    return irq_enabled;
}
bool nx_spi_model_irq_pending(IRQn_Type irq) {
    EXPECT_EQ(SPI2_IRQn, irq);
    return irq_pending;
}
bool nx_spi_model_irq_active(IRQn_Type irq) {
    EXPECT_EQ(SPI2_IRQn, irq);
    return irq_active;
}
uint32_t nx_spi_model_irq_priority(IRQn_Type irq) {
    EXPECT_EQ(SPI2_IRQn, irq);
    return irq_priority;
}
void nx_spi_model_irq_priority_set(IRQn_Type irq, uint32_t priority) {
    EXPECT_EQ(SPI2_IRQn, irq);
    irq_priority = priority;
}
void nx_spi_model_irq_enable(IRQn_Type irq) {
    EXPECT_EQ(SPI2_IRQn, irq);
    irq_enabled = true;
}
void nx_spi_model_irq_disable(IRQn_Type irq) {
    EXPECT_EQ(SPI2_IRQn, irq);
    irq_enabled = false;
}
void nx_spi_model_irq_clear(IRQn_Type irq) {
    EXPECT_EQ(SPI2_IRQn, irq);
    irq_pending = false;
}
#endif
}
