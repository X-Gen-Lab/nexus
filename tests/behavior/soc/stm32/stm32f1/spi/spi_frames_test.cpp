/**
 * \file            spi_frames_test.cpp
 * \brief           Externally clocked F103 SPI2 frame and ownership contracts
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-11-30
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#include "drivers/spi/spi_frames.h"
#include "nexus/io/spi_frames.h"
#include "system/platform.h"
#include <gtest/gtest.h>
#include <sys/mman.h>

namespace {
constexpr uintptr_t peripheral_base = 0x40000000U;
constexpr size_t peripheral_bytes = 0x24000U;
constexpr uint32_t nss_pin = 1U << 12U;
constexpr uint32_t sources = SPI_CR2_RXNEIE | SPI_CR2_TXEIE | SPI_CR2_ERRIE |
                             SPI_CR2_RXDMAEN | SPI_CR2_TXDMAEN;
constexpr uint32_t previous_gpio = 0x82864444U;
constexpr uint32_t previous_latch = 1U << 15U;
constexpr uint32_t previous_irq_priority = 9U;
constexpr nx_time_us_t deadline = 10000U;

nx_time_us_t now;
bool irq_enabled;
bool irq_pending;
bool irq_active;
bool block_pending_clear;
uint32_t irq_priority;
uint16_t tx_word;
bool tx_loaded;
bool ovr_dr_read;
unsigned register_writes;
unsigned received_words;

/** \brief Only the external peer changes the sampled NSS input. */
void peer_select(bool active) {
    if (active) {
        GPIOB->IDR &= ~nss_pin;
    } else {
        GPIOB->IDR |= nss_pin;
        SPI2->SR &= ~static_cast<uint32_t>(SPI_SR_BSY);
    }
}

/** \brief The shifter requests the next transmit word before RXNE. */
uint16_t peer_start_word() {
    const uint16_t sent = tx_loaded ? tx_word : 0U;
    tx_loaded = false;
    SPI2->SR |= SPI_SR_TXE | SPI_SR_BSY;
    if ((SPI2->CR2 & SPI_CR2_TXEIE) != 0U)
        irq_pending = true;
    return sent;
}

/** \brief The receive register fills only at the end of the external word. */
void peer_end_word(uint16_t value) {
    if ((SPI2->SR & SPI_SR_RXNE) != 0U) {
        SPI2->SR |= SPI_SR_OVR;
    } else {
        SPI2->DR = value;
        SPI2->SR |= SPI_SR_RXNE;
    }
    if ((SPI2->CR2 & SPI_CR2_RXNEIE) != 0U ||
        ((SPI2->CR2 & SPI_CR2_ERRIE) != 0U && (SPI2->SR & SPI_SR_OVR) != 0U))
        irq_pending = true;
}

/** \brief One external word advances the shifter only while selected. */
uint16_t peer_clock(uint16_t value) {
    if ((GPIOB->IDR & nss_pin) != 0U || (SPI2->CR1 & SPI_CR1_SPE) == 0U)
        return 0U;
    const uint16_t sent = peer_start_word();
    peer_end_word(value);
    return sent;
}

class F103SpiFrames : public testing::Test {
  protected:
    void* mapping = MAP_FAILED;
    nx_stm32f1_spi_frames_t controller{};
    nx_stm32f1_spi_frames_config_t config{};
    const nx_spi_frames_port_t port{&nx_stm32f1_spi_frames_ops, &controller};

    void SetUp() override {
        mapping =
            mmap(reinterpret_cast<void*>(peripheral_base), peripheral_bytes,
                 PROT_READ | PROT_WRITE,
                 MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE, -1, 0);
        ASSERT_EQ(mapping, reinterpret_cast<void*>(peripheral_base));
        GPIOB->CRL = UINT32_C(0x44444444);
        GPIOB->CRH = previous_gpio;
        GPIOB->ODR = previous_latch;
        GPIOB->IDR = nss_pin;
        RCC->CR = RCC_CR_HSION | RCC_CR_HSIRDY;
        RCC->APB1ENR = RCC_APB1ENR_TIM2EN;
        RCC->APB2ENR = RCC_APB2ENR_IOPAEN;
        SPI2->SR = SPI_SR_TXE;
        irq_enabled = irq_pending = irq_active = block_pending_clear = false;
        irq_priority = previous_irq_priority;
        tx_word = 0U;
        tx_loaded = ovr_dr_read = false;
        register_writes = received_words = 0U;
        now = 10U;
    }

    void TearDown() override {
        if (mapping != MAP_FAILED) {
            EXPECT_EQ(munmap(mapping, peripheral_bytes), 0);
        }
    }

    void start(uint8_t bits) {
        config.registers = SPI2;
        config.gpio = GPIOB;
        config.clock_hz = 8000000U;
        config.maximum_hz = 100000U;
        config.priority = 5U;
        config.wire = {NX_SPI_FRAMES_SLAVE,
                       NX_SPI_FRAMES_TWO_LINE,
                       NX_SPI_FRAMES_MOTOROLA,
                       0U,
                       bits == 8U ? uint16_t{0xA5U} : uint16_t{0xA55AU},
                       25U,
                       bits,
                       0U,
                       false};
        ASSERT_EQ(NX_SUCCESS,
                  nx_stm32f1_spi_frames_prepare(&controller, &config));
    }

    void interrupt() {
        ASSERT_TRUE(irq_enabled);
        ASSERT_TRUE(irq_pending);
        irq_pending = false;
        nx_stm32f1_spi_frames_irq(&controller);
    }

    void expect_borrowed(const nx_spi_frames_request_t& request) const {
        nx_result_t result = NX_SUCCESS;
        size_t count = 99U;
        EXPECT_EQ(NX_ERROR_BUSY,
                  nx_request_result(&request.base, &result, &count));
    }

    void expect_settled(const nx_spi_frames_request_t& request,
                        nx_result_t expected, size_t words) const {
        nx_result_t result = NX_SUCCESS;
        size_t count = 99U;
        ASSERT_EQ(NX_SUCCESS,
                  nx_request_result(&request.base, &result, &count));
        EXPECT_EQ(expected, result);
        EXPECT_EQ(words, count);
        EXPECT_EQ(SPI2->CR2 & sources, 0U);
        EXPECT_EQ(SPI2->CR1 & SPI_CR1_SPE, 0U);
        EXPECT_FALSE(irq_pending);
        EXPECT_FALSE(irq_active);
    }
};

TEST_F(F103SpiFrames, ArmedTargetRequiresAnIdleHardwareNssInput) {
    ASSERT_NO_FATAL_FAILURE(start(8U));
    const uint32_t nss_mode = (GPIOB->CRH >> GPIO_CRH_MODE12_Pos) & 0xFU;
    const uint32_t miso_mode = (GPIOB->CRH >> GPIO_CRH_MODE14_Pos) & 0xFU;
    EXPECT_EQ(nss_mode & 3U, 0U);
    EXPECT_TRUE(nss_mode == 4U || nss_mode == 8U);
    EXPECT_EQ(miso_mode & 12U, 8U);
    EXPECT_NE(miso_mode & 3U, 0U);

    uint8_t input = 0xCCU;
    nx_spi_frames_request_t request{};
    nx_request_initialize(&request.base);
    ASSERT_EQ(NX_SUCCESS, nx_spi_frames_prepare(&port, &request, nullptr,
                                                &input, 1U, deadline));
    peer_select(true);
    const unsigned previous_writes = register_writes;
    EXPECT_EQ(NX_ERROR_BUSY, nx_spi_frames_submit(&port, &request));
    EXPECT_EQ(NX_REQUEST_READY, nx_request_state(&request.base));
    EXPECT_EQ(previous_writes, register_writes);
    EXPECT_EQ(0U, SPI2->CR1 & SPI_CR1_SPE);
    EXPECT_EQ(0U, SPI2->CR2 & sources);
    EXPECT_EQ(0xCCU, input);

    peer_select(false);
    ASSERT_EQ(NX_SUCCESS, nx_spi_frames_submit(&port, &request));
    nx_spi_frames_service(&port);
    expect_borrowed(request);
    now = deadline;
    nx_spi_frames_service(&port);
    expect_settled(request, NX_ERROR_TIMEOUT, 0U);
    EXPECT_EQ(0xCCU, input);
    EXPECT_EQ(NX_SUCCESS, nx_stm32f1_spi_frames_close(&controller));
}

TEST_F(F103SpiFrames, StopBeforeColdOpenLeavesTheNextArmUsable) {
    const unsigned previous_writes = register_writes;
    ASSERT_EQ(NX_SUCCESS, nx_spi_frames_stop(&port));
    EXPECT_EQ(previous_writes, register_writes);
    ASSERT_NO_FATAL_FAILURE(start(8U));
    uint8_t input = 0xCCU;
    nx_spi_frames_request_t request{};
    nx_request_initialize(&request.base);
    EXPECT_EQ(NX_SUCCESS, nx_spi_frames_prepare(&port, &request, nullptr,
                                                &input, 1U, deadline));
    EXPECT_EQ(NX_SUCCESS, nx_stm32f1_spi_frames_close(&controller));
}

TEST_F(F103SpiFrames, ExternallyClockedBytesSettleAfterNssRises) {
    ASSERT_NO_FATAL_FAILURE(start(8U));
    const uint8_t output[] = {0x12U, 0x98U};
    uint8_t input[] = {0xCCU, 0xCCU};
    nx_spi_frames_request_t request{};
    nx_request_initialize(&request.base);
    ASSERT_EQ(NX_SUCCESS, nx_spi_frames_prepare(&port, &request, output, input,
                                                2U, deadline));
    ASSERT_EQ(NX_SUCCESS, nx_spi_frames_submit(&port, &request));
    EXPECT_EQ(0U, peer_clock(0x10U));
    nx_spi_frames_service(&port);
    EXPECT_EQ(0U, received_words);
    expect_borrowed(request);

    peer_select(true);
    EXPECT_EQ(0x12U, peer_start_word());
    EXPECT_EQ(0U, SPI2->SR & SPI_SR_RXNE);
    interrupt();
    EXPECT_EQ(0U, received_words);
    EXPECT_TRUE(tx_loaded);
    peer_end_word(0x43U);
    interrupt();
    EXPECT_EQ(0x98U, peer_clock(0x96U));
    interrupt();
    SPI2->SR &= ~static_cast<uint32_t>(SPI_SR_BSY);
    nx_spi_frames_service(&port);
    expect_borrowed(request);
    EXPECT_EQ(0x43U, input[0]);
    EXPECT_EQ(0x96U, input[1]);

    peer_select(false);
    nx_spi_frames_service(&port);
    expect_settled(request, NX_SUCCESS, 2U);
    EXPECT_EQ(NX_SUCCESS, nx_stm32f1_spi_frames_close(&controller));
}

TEST_F(F103SpiFrames, SixteenBitDummyAndReceiveUseNumericWords) {
    ASSERT_NO_FATAL_FAILURE(start(16U));
    uint16_t input[] = {0xCCCCU, 0xCCCCU};
    nx_spi_frames_request_t request{};
    nx_request_initialize(&request.base);
    ASSERT_EQ(NX_SUCCESS, nx_spi_frames_prepare(&port, &request, nullptr, input,
                                                2U, deadline));
    ASSERT_EQ(NX_SUCCESS, nx_spi_frames_submit(&port, &request));
    EXPECT_NE(0U, SPI2->CR1 & SPI_CR1_DFF);
    peer_select(true);
    EXPECT_EQ(0xA55AU, peer_clock(0x4A38U));
    interrupt();
    EXPECT_EQ(0xA55AU, peer_clock(0xAC11U));
    interrupt();
    peer_select(false);
    nx_spi_frames_service(&port);
    expect_settled(request, NX_SUCCESS, 2U);
    EXPECT_EQ(0x4A38U, input[0]);
    EXPECT_EQ(0xAC11U, input[1]);
    EXPECT_EQ(NX_SUCCESS, nx_stm32f1_spi_frames_close(&controller));
}

TEST_F(F103SpiFrames, ExtraPeerWordPreservesTheReceiveExtent) {
    ASSERT_NO_FATAL_FAILURE(start(8U));
    uint8_t input[] = {0xCCU, 0xCCU};
    nx_spi_frames_request_t request{};
    nx_request_initialize(&request.base);
    ASSERT_EQ(NX_SUCCESS, nx_spi_frames_prepare(&port, &request, nullptr, input,
                                                1U, deadline));
    ASSERT_EQ(NX_SUCCESS, nx_spi_frames_submit(&port, &request));
    peer_select(true);
    EXPECT_EQ(0xA5U, peer_clock(0x43U));
    interrupt();
    (void)peer_clock(0x96U);
    peer_select(false);
    nx_spi_frames_service(&port);
    expect_settled(request, NX_ERROR_OVERFLOW, 1U);
    EXPECT_EQ(0x43U, input[0]);
    EXPECT_EQ(0xCCU, input[1]);
    EXPECT_EQ(0U, SPI2->SR & (SPI_SR_RXNE | SPI_SR_OVR));
    EXPECT_EQ(NX_SUCCESS, nx_stm32f1_spi_frames_close(&controller));
}

TEST_F(F103SpiFrames, HardwareOverrunPreservesPreviouslyReceivedPrefix) {
    ASSERT_NO_FATAL_FAILURE(start(8U));
    uint8_t input[] = {0xCCU, 0xCCU, 0xCCU};
    nx_spi_frames_request_t request{};
    nx_request_initialize(&request.base);
    ASSERT_EQ(NX_SUCCESS, nx_spi_frames_prepare(&port, &request, nullptr, input,
                                                3U, deadline));
    ASSERT_EQ(NX_SUCCESS, nx_spi_frames_submit(&port, &request));
    peer_select(true);
    (void)peer_clock(0x43U);
    interrupt();
    (void)peer_clock(0x96U);
    (void)peer_clock(0x51U);
    ASSERT_NE(0U, SPI2->SR & SPI_SR_OVR);
    interrupt();
    peer_select(false);
    nx_spi_frames_service(&port);
    expect_settled(request, NX_ERROR_IO, 1U);
    EXPECT_EQ(0x43U, input[0]);
    EXPECT_EQ(0xCCU, input[1]);
    EXPECT_EQ(0xCCU, input[2]);
    EXPECT_EQ(0U, SPI2->SR & (SPI_SR_RXNE | SPI_SR_OVR));
    EXPECT_EQ(NX_SUCCESS, nx_stm32f1_spi_frames_close(&controller));
}

TEST_F(F103SpiFrames, StopRetainsTheLoanUntilNssAndIrqAreIdle) {
    ASSERT_NO_FATAL_FAILURE(start(8U));
    uint8_t input[] = {0xCCU, 0xCCU};
    nx_spi_frames_request_t request{};
    nx_request_initialize(&request.base);
    ASSERT_EQ(NX_SUCCESS, nx_spi_frames_prepare(&port, &request, nullptr, input,
                                                2U, deadline));
    ASSERT_EQ(NX_SUCCESS, nx_spi_frames_submit(&port, &request));
    peer_select(true);
    (void)peer_clock(0x43U);
    interrupt();
    (void)peer_clock(0x96U);
    EXPECT_EQ(NX_ERROR_BUSY, nx_spi_frames_stop(&port));
    EXPECT_EQ(NX_ERROR_BUSY, nx_stm32f1_spi_frames_close(&controller));
    nx_spi_frames_service(&port);
    expect_borrowed(request);
    EXPECT_NE(0U, RCC->APB1ENR & RCC_APB1ENR_SPI2EN);
    EXPECT_EQ(0xCCU, input[1]);

    peer_select(false);
    irq_active = true;
    nx_spi_frames_service(&port);
    expect_borrowed(request);
    irq_active = false;
    irq_pending = block_pending_clear = true;
    nx_spi_frames_service(&port);
    expect_borrowed(request);
    EXPECT_EQ(NX_REQUEST_QUARANTINED, nx_request_state(&request.base));
    block_pending_clear = false;
    nx_spi_frames_service(&port);
    expect_settled(request, NX_ERROR_CANCELLED, 1U);

    input[1] = 0x5AU;
    nx_stm32f1_spi_frames_irq(&controller);
    EXPECT_EQ(0x43U, input[0]);
    EXPECT_EQ(0x5AU, input[1]);
    ASSERT_EQ(NX_SUCCESS, nx_stm32f1_spi_frames_close(&controller));
    EXPECT_EQ(GPIOB->CRH, previous_gpio);
    EXPECT_EQ(GPIOB->ODR, previous_latch);
    EXPECT_EQ(RCC->APB1ENR, RCC_APB1ENR_TIM2EN);
    EXPECT_EQ(RCC->APB2ENR, RCC_APB2ENR_IOPAEN);
    EXPECT_EQ(irq_priority, previous_irq_priority);
    EXPECT_FALSE(irq_enabled);
}
} /* namespace */

extern "C" {
bool nx_stm32f1_system_live(void) {
    return true;
}
nx_time_us_t nx_time_now_us(void) {
    return now;
}
void nx_spi_model_write(volatile uint32_t* reg, uint32_t value) {
    ++register_writes;
    if (reg == &RCC->APB1RSTR && (value & RCC_APB1RSTR_SPI2RST) != 0U) {
        SPI2->CR1 = SPI2->CR2 = SPI2->I2SCFGR = 0U;
        SPI2->SR = SPI_SR_TXE;
        tx_loaded = ovr_dr_read = false;
    }
    if (reg == &SPI2->CR1 && (value & SPI_CR1_SPE) != 0U) {
        EXPECT_EQ(value & (SPI_CR1_MSTR | SPI_CR1_SSM | SPI_CR1_CRCEN), 0U);
    }
    if (reg == &SPI2->CR2) {
        EXPECT_EQ(value & (SPI_CR2_SSOE | SPI_CR2_RXDMAEN | SPI_CR2_TXDMAEN),
                  0U);
    }
    *reg = value;
}
void nx_spi_model_bsrr(GPIO_TypeDef* reg, uint32_t value) {
    ++register_writes;
    reg->ODR = (reg->ODR & ~(value >> 16U)) | (value & 0xFFFFU);
}
uint32_t nx_spi_model_status(SPI_TypeDef* reg) {
    EXPECT_EQ(reg, SPI2);
    const uint32_t result = reg->SR;
    if (ovr_dr_read) {
        reg->SR &= ~static_cast<uint32_t>(SPI_SR_OVR);
        ovr_dr_read = false;
    }
    return result;
}
void nx_spi_model_send(SPI_TypeDef* reg, uint16_t value, uint8_t bits) {
    EXPECT_EQ(reg, SPI2);
    EXPECT_EQ(bits, (SPI2->CR1 & SPI_CR1_DFF) != 0U ? 16U : 8U);
    EXPECT_NE(reg->SR & SPI_SR_TXE, 0U);
    tx_word = value;
    tx_loaded = true;
    reg->SR &= ~static_cast<uint32_t>(SPI_SR_TXE);
}
uint16_t nx_spi_model_receive(SPI_TypeDef* reg, uint8_t bits) {
    EXPECT_EQ(reg, SPI2);
    EXPECT_EQ(bits, (SPI2->CR1 & SPI_CR1_DFF) != 0U ? 16U : 8U);
    ++received_words;
    ovr_dr_read = (reg->SR & SPI_SR_OVR) != 0U;
    reg->SR &= ~static_cast<uint32_t>(SPI_SR_RXNE);
    return static_cast<uint16_t>(reg->DR);
}
bool nx_spi_model_irq_enabled(IRQn_Type irq) {
    EXPECT_EQ(irq, SPI2_IRQn);
    return irq_enabled;
}
bool nx_spi_model_irq_pending(IRQn_Type irq) {
    EXPECT_EQ(irq, SPI2_IRQn);
    return irq_pending;
}
bool nx_spi_model_irq_active(IRQn_Type irq) {
    EXPECT_EQ(irq, SPI2_IRQn);
    return irq_active;
}
uint32_t nx_spi_model_irq_priority(IRQn_Type irq) {
    EXPECT_EQ(irq, SPI2_IRQn);
    return irq_priority;
}
void nx_spi_model_irq_priority_set(IRQn_Type irq, uint32_t priority) {
    EXPECT_EQ(irq, SPI2_IRQn);
    irq_priority = priority;
}
void nx_spi_model_irq_enable(IRQn_Type irq) {
    EXPECT_EQ(irq, SPI2_IRQn);
    irq_enabled = true;
}
void nx_spi_model_irq_disable(IRQn_Type irq) {
    EXPECT_EQ(irq, SPI2_IRQn);
    irq_enabled = false;
}
void nx_spi_model_irq_clear(IRQn_Type irq) {
    EXPECT_EQ(irq, SPI2_IRQn);
    if (!block_pending_clear)
        irq_pending = false;
}
}
