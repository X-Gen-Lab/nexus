/**
 * \file            sequence_test.cpp
 * \brief           Exercise timer shadow and fixed-DMA loan withdrawal.
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-11-30
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#include "drivers/timer_sequence/instance.h"
#include <cstring>
#include <gtest/gtest.h>
#include <sys/mman.h>

namespace {
constexpr size_t peripheral_size = 0x24000U;
#if defined(STM32F103xE)
auto* const timer = TIM8;
auto* const gpio = GPIOC;
auto* const dma = DMA2;
auto* const dma_lane = DMA2_Channel1;
auto* const neighbor_lane = DMA2_Channel2;
constexpr auto dma_vector = DMA2_Channel1_IRQn;
constexpr auto neighbor_vector = DMA2_Channel2_IRQn;
constexpr uintptr_t timer_base = TIM8_BASE;
constexpr uint32_t timer_reset = RCC_APB2RSTR_TIM8RST;
constexpr uint32_t dma_gate = RCC_AHBENR_DMA2EN;
constexpr uint32_t gpio_gate = RCC_APB2ENR_IOPCEN;
constexpr uint32_t dma_complete = DMA_ISR_TCIF1;
constexpr uint32_t dma_half = DMA_ISR_HTIF1;
constexpr uint32_t dma_error = DMA_ISR_TEIF1;
constexpr uint32_t dma_global = DMA_ISR_GIF1;
constexpr uint32_t neighbor_global = DMA_ISR_GIF2;
constexpr uint32_t neighbor_complete = DMA_ISR_TCIF2;
constexpr unsigned pad_number = 6U;
constexpr uint32_t pad_mode_bits = GPIO_CRL_MODE6;
constexpr uint32_t pad_config_bits = GPIO_CRL_CNF6;
#else
auto* const timer = TIM1;
auto* const gpio = GPIOA;
auto* const dma = DMA1;
auto* const dma_lane = DMA1_Channel5;
auto* const neighbor_lane = DMA1_Channel4;
constexpr auto dma_vector = DMA1_Channel5_IRQn;
constexpr auto neighbor_vector = DMA1_Channel4_IRQn;
constexpr uintptr_t timer_base = TIM1_BASE;
constexpr uint32_t timer_reset = RCC_APB2RSTR_TIM1RST;
constexpr uint32_t dma_gate = RCC_AHBENR_DMA1EN;
constexpr uint32_t gpio_gate = RCC_APB2ENR_IOPAEN;
constexpr uint32_t dma_complete = DMA_ISR_TCIF5;
constexpr uint32_t dma_half = DMA_ISR_HTIF5;
constexpr uint32_t dma_error = DMA_ISR_TEIF5;
constexpr uint32_t dma_global = DMA_ISR_GIF5;
constexpr uint32_t neighbor_global = DMA_ISR_GIF4;
constexpr uint32_t neighbor_complete = DMA_ISR_TCIF4;
constexpr unsigned pad_number = 8U;
constexpr uint32_t pad_mode_bits = GPIO_CRH_MODE8;
constexpr uint32_t pad_config_bits = GPIO_CRH_CNF8;
#endif
constexpr uint32_t pin = 1U << pad_number;
constexpr uint32_t native_items = 6U;
constexpr uint32_t dma_flags = dma_complete | dma_half | dma_error;
constexpr uint32_t neighbor_flags = neighbor_global | neighbor_complete;
constexpr uint32_t neighbor_channel = DMA_CCR_EN | DMA_CCR_TCIE;
constexpr uint32_t dma_sources =
    DMA_CCR_EN | DMA_CCR_TCIE | DMA_CCR_HTIE | DMA_CCR_TEIE;
constexpr uint32_t burst = 11U | (5U << TIM_DCR_DBL_Pos);
struct Vector {
    uint32_t enabled;
    uint32_t pending;
    uint32_t active;
    uint32_t priority;
};
Vector vectors[64]{};
bool hold_channel;
bool hold_address;
bool hold_reset_release;
bool system_live;
nx_time_us_t now;

volatile uint32_t& pad_control() {
    return pad_number < 8U ? gpio->CRL : gpio->CRH;
}

uint32_t device_address(const volatile void* field) {
    return static_cast<uint32_t>(reinterpret_cast<uintptr_t>(field));
}

class F103TimerSequence : public testing::Test {
  protected:
    void* mapping = MAP_FAILED;
    nx_stm32f1_timer_sequence_t owner{};
    const nx_timer_sequence_t port{&nx_stm32f1_timer_sequence_ops, &owner};
    nx_timer_sequence_request_t request{};
    nx_stream_slot_t slot{};
    nx_stream_t stream{};
    nx_frame_stream_t frames{};
    nx_frame_dma_loan_t loan{};
    uint16_t rows[2][native_items] = {{999U, 0U, 250U, 0U, 0U, 0U},
                                      {1199U, 0U, 500U, 0U, 0U, 0U}};
    const nx_dma_memory_region_t region{
        reinterpret_cast<uintptr_t>(rows), sizeof(rows),
        NX_DMA_MEMORY_READ | NX_DMA_MEMORY_WRITE};
    uint32_t active_reload = 0U;
    uint32_t active_compare = 0U;

    void SetUp() override {
        void* base = reinterpret_cast<void*>(PERIPH_BASE);
        mapping =
            mmap(base, peripheral_size, PROT_READ | PROT_WRITE,
                 MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE, -1, 0);
        ASSERT_EQ(mapping, base);
        for (auto& vector : vectors)
            vector = {};
        vectors[dma_vector].priority = 9U;
        vectors[neighbor_vector] = {1U, 1U, 0U, 7U};
        vectors[TIM2_IRQn] = {1U, 0U, 0U, 3U};
        hold_channel = hold_address = hold_reset_release = false;
        system_live = true;
        now = 100U;
        RCC->APB1ENR = RCC_APB1ENR_TIM2EN;
        RCC->APB2ENR = gpio_gate;
        RCC->AHBENR = dma_gate;
        pad_control() = 0x44444444U;
        gpio->ODR = pin;
        neighbor_lane->CCR = neighbor_channel;
        dma->ISR = neighbor_flags;
        TIM2->CR1 = TIM_CR1_CEN;
        TIM2->CNT = 41U;
#if defined(STM32F103xE)
        RCC->APB2ENR |= RCC_APB2ENR_TIM1EN;
        AFIO->MAPR = AFIO_MAPR_TIM1_REMAP;
        TIM1->CR1 = TIM_CR1_CEN;
        TIM1->CNT = 59U;
#endif
        nx_request_initialize(&request.base);
    }

    void TearDown() override {
        if (mapping != MAP_FAILED) {
#if defined(STM32F103xE)
            EXPECT_EQ(0U, RCC->APB2ENR & RCC_APB2ENR_AFIOEN);
            EXPECT_EQ(AFIO_MAPR_TIM1_REMAP, AFIO->MAPR);
            EXPECT_NE(0U, RCC->APB2ENR & RCC_APB2ENR_TIM1EN);
            EXPECT_EQ(TIM_CR1_CEN, TIM1->CR1);
            EXPECT_EQ(59U, TIM1->CNT);
#endif
            EXPECT_EQ(munmap(mapping, peripheral_size), 0);
        }
    }

    void prepare() {
        ASSERT_EQ(NX_SUCCESS, nx_stm32f1_timer_sequence_prepare(
                                  &owner, &region, 1U, 1000U, 128U, 5U));
        EXPECT_EQ(7U, timer->PSC);
        EXPECT_EQ(999U, timer->ARR);
        EXPECT_EQ(0U, timer->RCR | timer->CCR1);
        EXPECT_EQ(0U, timer->CR1 & TIM_CR1_CEN);
        EXPECT_EQ(0U, timer->DIER);
        EXPECT_EQ(0U, dma_lane->CCR & dma_sources);
        active_reload = timer->ARR;
        active_compare = timer->CCR1;
    }

    void publish() {
        slot.data = reinterpret_cast<uint8_t*>(rows);
        slot.capacity = sizeof(rows);
        ASSERT_EQ(NX_SUCCESS, nx_stream_initialize(&stream, &slot, 1U));
        const nx_frame_plane_t plane{0U, sizeof(rows[0]), sizeof(rows[0]), 2U};
        nx_frame_layout_t layout{};
        nx_stream_fill_t fill{};
        ASSERT_EQ(NX_SUCCESS, nx_frame_layout_planar(&plane, 1U, &layout));
        ASSERT_EQ(NX_SUCCESS,
                  nx_frame_stream_initialize(&frames, &stream, &layout));
        ASSERT_EQ(NX_SUCCESS, nx_stream_reserve(&stream, &fill));
        ASSERT_EQ(NX_SUCCESS, nx_frame_stream_publish(&frames, &fill, 0U));
        ASSERT_EQ(NX_SUCCESS, nx_frame_stream_acquire(&frames, &loan));
        request.source = &loan;
        ASSERT_EQ(NX_SUCCESS, nx_request_prepare(&request.base, 20000U));
    }

    void update() {
        ASSERT_NE(0U, timer->CR1 & TIM_CR1_CEN);
        EXPECT_NE(0U, timer->CR1 & TIM_CR1_ARPE);
        EXPECT_NE(0U, timer->CCMR1 & TIM_CCMR1_OC1PE);
        now += active_reload + 1U;
        active_reload = timer->ARR;
        active_compare = timer->CCR1;
        timer->SR |= TIM_SR_UIF;
        if ((timer->DIER & TIM_DIER_UDE) == 0U)
            return;
        ASSERT_NE(0U, dma_lane->CCR & DMA_CCR_EN);
        const uint32_t remaining = dma_lane->CNDTR;
        ASSERT_TRUE(remaining == native_items ||
                    remaining == 2U * native_items);
        const auto& row = rows[2U - remaining / native_items];
        volatile uint32_t* const registers[native_items] = {
            &timer->ARR,  &timer->RCR,  &timer->CCR1,
            &timer->CCR2, &timer->CCR3, &timer->CCR4};
        for (size_t item = 0U; item < native_items; ++item)
            *registers[item] = row[item];
        dma_lane->CNDTR = remaining - native_items;
        if (dma_lane->CNDTR == 0U)
            raise_dma(dma_complete);
    }

    void raise_dma(uint32_t flags) {
        dma->ISR |= dma_global | flags;
        vectors[dma_vector].pending = 1U;
    }

    void dma_irq() {
        Vector& vector = vectors[dma_vector];
        ASSERT_NE(0U, vector.enabled);
        ASSERT_NE(0U, vector.pending);
        vector.pending = 0U;
        vector.active = 1U;
        nx_stm32f1_timer_sequence_dma_irq(&owner);
        vector.active = 0U;
    }

    void owns_loan() {
        EXPECT_EQ(NX_STREAM_SLOT_BORROWED, slot.state);
        EXPECT_NE(NX_REQUEST_SETTLED, nx_request_state(&request.base));
    }

    void settled(nx_result_t expected, size_t bytes) {
        nx_result_t result = NX_ERROR_STATE;
        size_t staged = 0U;
        ASSERT_EQ(NX_SUCCESS,
                  nx_request_result(&request.base, &result, &staged));
        EXPECT_EQ(expected, result);
        EXPECT_EQ(bytes, staged);
        EXPECT_EQ(NX_STREAM_SLOT_FREE, slot.state);
        EXPECT_EQ(0U, timer->CR1 & TIM_CR1_CEN);
        EXPECT_EQ(0U, timer->CCER | timer->DIER | timer->DCR);
        EXPECT_EQ(0U, timer->BDTR & (TIM_BDTR_MOE | TIM_BDTR_AOE));
        EXPECT_EQ(0U, gpio->ODR & pin);
        EXPECT_NE(0U, pad_control() & pad_mode_bits);
        EXPECT_EQ(0U, pad_control() & pad_config_bits);
        EXPECT_EQ(0U, dma_lane->CCR & dma_sources);
        EXPECT_EQ(0U, dma_lane->CPAR | dma_lane->CMAR);
        EXPECT_EQ(0U, dma->ISR & dma_flags);
        EXPECT_EQ(0U,
                  vectors[dma_vector].enabled | vectors[dma_vector].pending);
        EXPECT_EQ(neighbor_channel, neighbor_lane->CCR);
        EXPECT_EQ(neighbor_flags, dma->ISR & neighbor_flags);
        EXPECT_EQ(1U, vectors[neighbor_vector].enabled);
        EXPECT_EQ(1U, vectors[neighbor_vector].pending);
        EXPECT_EQ(RCC_APB1ENR_TIM2EN, RCC->APB1ENR);
        EXPECT_EQ(TIM_CR1_CEN, TIM2->CR1);
        EXPECT_EQ(41U, TIM2->CNT);
    }
};

TEST_F(F103TimerSequence, EncodesPrimaryChannelIntoSixHalfwordsPerRow) {
    ASSERT_NO_FATAL_FAILURE(prepare());
    nx_timer_sequence_state_t state{};
    ASSERT_EQ(NX_SUCCESS, nx_timer_sequence_port_state(&port, &state));
    EXPECT_EQ(NX_TIMER_SEQUENCE_ARR_RCR_CCR1_CCR4, state.layout);
    EXPECT_EQ(16U, state.native_bits);
    EXPECT_EQ(native_items, state.items_per_frame);
    EXPECT_EQ(1U, state.channel_mask);
    EXPECT_EQ(65535U, state.max_dma_items);
    const uint32_t duty[] = {250U, 500U};
    const nx_timer_sequence_step_t steps[] = {{1000U, &duty[0], 1U},
                                              {1200U, &duty[1], 1U}};
    uint16_t encoded[13] = {};
    encoded[12] = 0xABCDU;
    size_t bytes = 0U;
    ASSERT_EQ(NX_SUCCESS,
              nx_timer_sequence_port_encode(&port, steps, 2U, encoded,
                                            sizeof(encoded), &bytes));
    EXPECT_EQ(sizeof(rows), bytes);
    for (size_t row = 0U; row < 2U; ++row)
        for (size_t item = 0U; item < native_items; ++item)
            EXPECT_EQ(rows[row][item], encoded[row * native_items + item]);
    EXPECT_EQ(0xABCDU, encoded[12]);
    EXPECT_EQ(0U, timer->DIER | timer->DCR | dma_lane->CNDTR);
}

TEST_F(F103TimerSequence, TerminalDmaNeedsTwoFreshUpdatesAndAddressWithdrawal) {
    ASSERT_NO_FATAL_FAILURE(prepare());
    ASSERT_NO_FATAL_FAILURE(publish());
    ASSERT_EQ(NX_SUCCESS, nx_timer_sequence_port_submit(&port, &request));
    EXPECT_EQ(burst, timer->DCR);
    EXPECT_EQ(TIM_DIER_UDE, timer->DIER);
    EXPECT_EQ(12U, dma_lane->CNDTR);
    EXPECT_EQ(device_address(&timer->DMAR), dma_lane->CPAR);
    EXPECT_EQ(device_address(rows), dma_lane->CMAR);
    EXPECT_EQ(DMA_CCR_PSIZE_0 | DMA_CCR_MSIZE_0 | DMA_CCR_MINC | DMA_CCR_DIR,
              dma_lane->CCR &
                  (DMA_CCR_PSIZE | DMA_CCR_MSIZE | DMA_CCR_MINC | DMA_CCR_PINC |
                   DMA_CCR_DIR | DMA_CCR_CIRC | DMA_CCR_MEM2MEM));
    EXPECT_EQ(0U, timer->BDTR & (TIM_BDTR_AOE | TIM_BDTR_BKE));
    ASSERT_NO_FATAL_FAILURE(update());
    EXPECT_EQ(0U, active_compare);
    ASSERT_NO_FATAL_FAILURE(update());
    EXPECT_EQ(250U, active_compare);
    EXPECT_EQ(500U, timer->CCR1);
    ASSERT_NO_FATAL_FAILURE(dma_irq());

    EXPECT_EQ(NX_ERROR_BUSY, nx_timer_sequence_port_service(&port));
    EXPECT_EQ(0U, timer->DIER & TIM_DIER_UDE);
    EXPECT_EQ(0U, timer->SR & TIM_SR_UIF);
    owns_loan();
    EXPECT_EQ(NX_ERROR_BUSY, nx_timer_sequence_port_service(&port));
    ASSERT_NO_FATAL_FAILURE(update());
    EXPECT_EQ(1199U, active_reload);
    EXPECT_EQ(500U, active_compare);
    EXPECT_EQ(NX_ERROR_BUSY, nx_timer_sequence_port_service(&port));
    owns_loan();
    ASSERT_NO_FATAL_FAILURE(update());
    hold_address = true;
    EXPECT_NE(NX_SUCCESS, nx_timer_sequence_port_service(&port));
    owns_loan();
    EXPECT_NE(0U, dma_lane->CMAR);
    hold_address = false;
    EXPECT_EQ(NX_SUCCESS, nx_timer_sequence_port_service(&port));
    ASSERT_NO_FATAL_FAILURE(settled(NX_SUCCESS, sizeof(rows)));
    EXPECT_EQ(NX_SUCCESS, nx_stm32f1_timer_sequence_close(&owner));
    EXPECT_EQ(9U, vectors[dma_vector].priority);
    EXPECT_EQ(dma_gate, RCC->AHBENR);
    EXPECT_EQ(0x44444444U, pad_control());
}

TEST_F(F103TimerSequence, ZeroCountWithoutCompletionDoesNotSettleLoan) {
    ASSERT_NO_FATAL_FAILURE(prepare());
    ASSERT_NO_FATAL_FAILURE(publish());
    ASSERT_EQ(NX_SUCCESS, nx_timer_sequence_port_submit(&port, &request));
    dma_lane->CNDTR = 0U;
    EXPECT_EQ(NX_ERROR_BUSY, nx_timer_sequence_port_service(&port));
    owns_loan();
}

TEST_F(F103TimerSequence, CancelAndCloseRetainLoanWhileDmaOrIrqIsLive) {
    ASSERT_NO_FATAL_FAILURE(prepare());
    ASSERT_NO_FATAL_FAILURE(publish());
    ASSERT_EQ(NX_SUCCESS, nx_timer_sequence_port_submit(&port, &request));
    hold_channel = true;
    EXPECT_NE(NX_SUCCESS, nx_timer_sequence_port_cancel(&port, &request));
    EXPECT_EQ(NX_REQUEST_QUARANTINED, nx_request_state(&request.base));
    EXPECT_EQ(0U, timer->DIER & TIM_DIER_UDE);
    owns_loan();
    EXPECT_NE(NX_SUCCESS, nx_stm32f1_timer_sequence_close(&owner));
    hold_channel = false;
    vectors[dma_vector].active = 1U;
    EXPECT_NE(NX_SUCCESS, nx_timer_sequence_port_service(&port));
    owns_loan();
    vectors[dma_vector].active = 0U;
    (void)nx_timer_sequence_port_service(&port);
    ASSERT_NO_FATAL_FAILURE(settled(NX_ERROR_CANCELLED, 0U));
    EXPECT_EQ(NX_SUCCESS, nx_stm32f1_timer_sequence_close(&owner));
}

TEST_F(F103TimerSequence,
       TransferErrorWinsOverCompleteWithoutTouchingNeighbor) {
    ASSERT_NO_FATAL_FAILURE(prepare());
    ASSERT_NO_FATAL_FAILURE(publish());
    ASSERT_EQ(NX_SUCCESS, nx_timer_sequence_port_submit(&port, &request));
    dma_lane->CNDTR = 0U;
    dma_lane->CCR &= ~static_cast<uint32_t>(DMA_CCR_EN);
    raise_dma(dma_error | dma_complete);
    ASSERT_NO_FATAL_FAILURE(dma_irq());
    (void)nx_timer_sequence_port_service(&port);
    ASSERT_NO_FATAL_FAILURE(settled(NX_ERROR_IO, 0U));
}

TEST_F(F103TimerSequence, FailedBurstResetRetainsTheLoanUntilItsRelease) {
    ASSERT_NO_FATAL_FAILURE(prepare());
    ASSERT_NO_FATAL_FAILURE(publish());
    ASSERT_EQ(NX_SUCCESS, nx_timer_sequence_port_submit(&port, &request));
    hold_reset_release = true;
    EXPECT_EQ(NX_ERROR_BUSY, nx_timer_sequence_port_cancel(&port, &request));
    EXPECT_NE(0U, RCC->APB2RSTR & timer_reset);
    EXPECT_EQ(NX_REQUEST_QUARANTINED, nx_request_state(&request.base));
    owns_loan();

    hold_reset_release = false;
    EXPECT_EQ(NX_ERROR_CANCELLED, nx_timer_sequence_port_service(&port));
    ASSERT_NO_FATAL_FAILURE(settled(NX_ERROR_CANCELLED, 0U));
    EXPECT_EQ(0U, RCC->APB2RSTR & timer_reset);
}

TEST_F(F103TimerSequence, RepetitionRowRejectsWithoutArmingTheHardware) {
    ASSERT_NO_FATAL_FAILURE(prepare());
    rows[1][1] = 1U;
    ASSERT_NO_FATAL_FAILURE(publish());
    EXPECT_EQ(NX_ERROR_INVALID, nx_timer_sequence_port_submit(&port, &request));
    EXPECT_EQ(NX_REQUEST_READY, nx_request_state(&request.base));
    EXPECT_EQ(NX_STREAM_SLOT_BORROWED, slot.state);
    EXPECT_EQ(0U, timer->DIER | timer->DCR | dma_lane->CNDTR);
    EXPECT_EQ(0U, dma_lane->CPAR | dma_lane->CMAR);
}
} /* namespace */

extern "C" {
bool nx_stm32f1_system_live(void) {
    return system_live;
}

nx_time_us_t nx_time_now_us(void) {
    return now;
}

void nx_f1_sequence_write(volatile uint32_t* reg, uint32_t value) {
#if defined(STM32F103xE)
    if (reg == &RCC->APB2ENR) {
        EXPECT_EQ(0U, (value ^ *reg) & RCC_APB2ENR_AFIOEN);
    }
#endif
    if (reg == &RCC->APB2RSTR) {
        if ((value & timer_reset) != 0U) {
            std::memset(timer, 0, sizeof(*timer));
            timer->ARR = 0xFFFFU;
        } else if (hold_reset_release && (*reg & timer_reset) != 0U) {
            return;
        }
    }
    const uintptr_t address = reinterpret_cast<uintptr_t>(reg);
    if (address >= timer_base && address < timer_base + sizeof(*timer) &&
        (RCC->APB2RSTR & timer_reset) != 0U)
        return;
    if (reg == &dma->IFCR) {
        EXPECT_EQ(0U, value & ~dma_flags);
        dma->ISR &= ~value;
        if ((dma->ISR & dma_flags) == 0U)
            dma->ISR &= ~static_cast<uint32_t>(dma_global);
    } else if (reg == &dma_lane->CCR && hold_channel) {
        value |= *reg & static_cast<uint32_t>(DMA_CCR_EN);
    } else if (reg == &dma_lane->CMAR && hold_address && value == 0U) {
        return;
    } else if (reg == &timer->SR) {
        value &= *reg;
    } else if (reg == &gpio->BSRR) {
        gpio->ODR = (gpio->ODR & ~(value >> 16U)) | (value & 0xFFFFU);
    }
    *reg = value;
}

uint32_t nx_f1_sequence_irq_enabled(IRQn_Type irq) {
    return vectors[irq].enabled;
}
uint32_t nx_f1_sequence_irq_pending(IRQn_Type irq) {
    return vectors[irq].pending;
}
uint32_t nx_f1_sequence_irq_active(IRQn_Type irq) {
    return vectors[irq].active;
}
uint32_t nx_f1_sequence_irq_priority(IRQn_Type irq) {
    return vectors[irq].priority;
}
void nx_f1_sequence_irq_enable(IRQn_Type irq) {
    vectors[irq].enabled = 1U;
}
void nx_f1_sequence_irq_disable(IRQn_Type irq) {
    vectors[irq].enabled = 0U;
}
void nx_f1_sequence_irq_clear(IRQn_Type irq) {
    vectors[irq].pending = 0U;
}
void nx_f1_sequence_irq_set_priority(IRQn_Type irq, uint32_t priority) {
    vectors[irq].priority = priority;
}
}
